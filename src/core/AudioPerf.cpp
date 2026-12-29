#include "core/AudioPerf.h"
#include "core/ReaperApi.h"

#ifdef _WIN32
#include <tlhelp32.h>
#else
#include <sys/resource.h>   // macOS : temps CPU du processus (getrusage)
#endif
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <chrono>
#include <future>
#include <unordered_map>
#include <vector>

namespace rvf::perf {

namespace {

State g_state;
audio_hook_register_t g_hook{};
bool g_attached = false;

// --- Fil audio : ne fait que lire l'horloge et garder le maximum (aucune allocation, aucun verrou)
std::atomic<uint32_t> g_peakBits{ 0 };   // float (ratio) : maximum depuis la dernière lecture
std::atomic<uint32_t> g_blockUs{ 0 };    // durée d'un bloc (µs)
double g_qpcToSec = 0.0;

void OnAudioBuffer(bool isPost, int len, double srate, audio_hook_register_t*)
{
    static thread_local long long t0 = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!isPost) { t0 = now.QuadPart; return; }
    if (t0 == 0 || len <= 0 || srate <= 0.0) return;
    const double block = (double)len / srate;
    const float ratio = (float)((double)(now.QuadPart - t0) * g_qpcToSec / block);
    g_blockUs.store((uint32_t)(block * 1e6), std::memory_order_relaxed);
    uint32_t cur = g_peakBits.load(std::memory_order_relaxed);
    for (;;)
    {
        float f;
        std::memcpy(&f, &cur, 4);
        if (ratio <= f) break;
        uint32_t want;
        std::memcpy(&want, &ratio, 4);
        if (g_peakBits.compare_exchange_weak(cur, want, std::memory_order_relaxed)) break;
    }
}

#ifdef _WIN32
// --- Charge moyenne : temps CPU des threads de calcul de REAPER ---------------------------
// La liste des threads (capture de tous les threads de la machine : coûteuse, jusqu'à des dizaines de
// ms) est relue toutes les 10 s dans un thread d'arrière-plan ; entre deux, on garde les poignées des
// threads de calcul et on ne lit que leur temps CPU.
struct Tracked { HANDLE h = nullptr; unsigned long long cpu = 0; };
std::unordered_map<DWORD, Tracked> g_threads;
unsigned long long g_lastWall = 0;   // 100 ns
DWORD g_lastAvgTick = 0;
DWORD g_lastScanTick = 0;
int g_cpus = 1;

unsigned long long FileTime(const FILETIME& f) { return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime; }

bool ThreadCpu(HANDLE h, unsigned long long* cpu)
{
    FILETIME c, e, k, u;
    if (!GetThreadTimes(h, &c, &e, &k, &u)) return false;
    *cpu = FileTime(k) + FileTime(u);
    return true;
}

// Threads de calcul de REAPER : priorité relative HIGHEST ou plus (REAPER tourne en classe « haute » :
// ses threads de calcul y sont en HIGHEST, le thread audio en MMCSS ; l'interface et les autres
// threads restent en NORMAL). Appelé dans un thread d'arrière-plan : n'utilise rien de partagé.
std::vector<DWORD> CollectThreadIds(DWORD pid)
{
    std::vector<DWORD> ids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return ids;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
    {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        const int prio = GetThreadPriority(h);
        if (prio != THREAD_PRIORITY_ERROR_RETURN && prio >= THREAD_PRIORITY_HIGHEST) ids.push_back(te.th32ThreadID);
        CloseHandle(h);
    }
    CloseHandle(snap);
    return ids;
}

std::future<std::vector<DWORD>> g_scan;   // capture en cours

// Liste relue : nouveaux threads suivis (leur temps compte à partir de maintenant), disparus retirés
void ApplyScan(const std::vector<DWORD>& ids)
{
    std::unordered_map<DWORD, Tracked> next;
    for (DWORD id : ids)
    {
        if (auto it = g_threads.find(id); it != g_threads.end())
        {
            next[id] = it->second;   // déjà suivi : on garde sa poignée et son temps
            g_threads.erase(it);
            continue;
        }
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (!h) continue;
        unsigned long long cpu = 0;
        if (ThreadCpu(h, &cpu)) next[id] = Tracked{ h, cpu };
        else CloseHandle(h);
    }
    for (auto& kv : g_threads) CloseHandle(kv.second.h);   // threads disparus
    g_threads.swap(next);
}

void CloseThreads()
{
    if (g_scan.valid()) g_scan.wait();
    g_scan = {};
    for (auto& kv : g_threads) CloseHandle(kv.second.h);
    g_threads.clear();
    g_lastWall = 0;
    g_lastScanTick = 0;
}

float MeasureAverage()
{
    FILETIME wallFt;
    GetSystemTimeAsFileTime(&wallFt);
    const unsigned long long wall = FileTime(wallFt);
    unsigned long long used = 0;
    for (auto it = g_threads.begin(); it != g_threads.end();)
    {
        unsigned long long cpu = 0;
        if (!ThreadCpu(it->second.h, &cpu)) { CloseHandle(it->second.h); it = g_threads.erase(it); continue; }
        if (cpu >= it->second.cpu) used += cpu - it->second.cpu;
        it->second.cpu = cpu;
        ++it;
    }
    const DWORD now = GetTickCount();
    if (g_scan.valid() && g_scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        ApplyScan(g_scan.get());
    else if (!g_scan.valid() && (!g_lastScanTick || now - g_lastScanTick >= 10000))
    {
        g_scan = std::async(std::launch::async, CollectThreadIds, GetCurrentProcessId());
        g_lastScanTick = now;
    }
    const bool first = g_lastWall == 0;
    const unsigned long long dt = wall - g_lastWall;
    g_lastWall = wall;
    if (first || dt == 0) return 0.f;
    return std::clamp((float)((double)used / ((double)dt * g_cpus)), 0.f, 1.f);
}
#else
// --- macOS : charge moyenne = temps CPU de tout le processus REAPER (getrusage), faute de pouvoir
// distinguer ses threads de calcul comme sous Windows (priorité des threads) : un peu plus haute
unsigned long long g_lastWall = 0, g_lastCpu = 0;   // 100 ns
DWORD g_lastAvgTick = 0;
int g_cpus = 1;

void CloseThreads() { g_lastWall = 0; }

float MeasureAverage()
{
    FILETIME wallFt;
    GetSystemTimeAsFileTime(&wallFt);
    const unsigned long long wall = ((unsigned long long)wallFt.dwHighDateTime << 32) | wallFt.dwLowDateTime;
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    auto tv = [](const timeval& t) { return (unsigned long long)t.tv_sec * 10000000ULL + (unsigned long long)t.tv_usec * 10ULL; };
    const unsigned long long cpu = tv(ru.ru_utime) + tv(ru.ru_stime);
    const bool first = g_lastWall == 0;
    const unsigned long long dt = wall - g_lastWall, used = cpu - g_lastCpu;
    g_lastWall = wall;
    g_lastCpu = cpu;
    if (first || dt == 0) return 0.f;
    return std::clamp((float)((double)used / ((double)dt * g_cpus)), 0.f, 1.f);
}
#endif

// --- Dropouts -------------------------------------------------------------------------------------
unsigned int g_lastAudioXrun = 0, g_lastMediaXrun = 0;
bool g_xrunInit = false;

} // namespace

void Start()
{
    if (g_attached) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcToSec = 1.0 / (double)f.QuadPart;
#ifdef _WIN32
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    g_cpus = std::max(1, (int)si.dwNumberOfProcessors);
#else
    g_cpus = std::max(1, (int)sysconf(_SC_NPROCESSORS_ONLN));
#endif
    g_hook = audio_hook_register_t{};
    g_hook.OnAudioBuffer = OnAudioBuffer;
    g_attached = Audio_RegHardwareHook(true, &g_hook) > 0;
}

void Stop()
{
    if (g_attached) Audio_RegHardwareHook(false, &g_hook);
    g_attached = false;
    CloseThreads();
}

bool Poll()
{
    const State before = g_state;

    // Temps réel : maximum depuis la dernière lecture ; l'affichage retombe doucement (lisible),
    // au même rythme quel que soit le nombre d'appels (lecture : à chaque image)
    static LARGE_INTEGER lastPoll{};
    LARGE_INTEGER nowQpc;
    QueryPerformanceCounter(&nowQpc);
    const double dt = lastPoll.QuadPart ? (double)(nowQpc.QuadPart - lastPoll.QuadPart) * g_qpcToSec : 0.0;
    lastPoll = nowQpc;
    const uint32_t bits = g_peakBits.exchange(0, std::memory_order_relaxed);
    float peak;
    std::memcpy(&peak, &bits, 4);
    g_state.realtime = std::max(peak, g_state.realtime * (float)std::exp(-dt / 0.8));
    if (g_state.realtime < 0.005f) g_state.realtime = 0.f;
    g_state.blockMs = g_blockUs.load(std::memory_order_relaxed) / 1000.0;

    // Moyenne : deux fois par seconde (une capture des threads du processus)
    const DWORD now = GetTickCount();
    if (now - g_lastAvgTick >= 500)
    {
        g_lastAvgTick = now;
        // Lissée sur ~2 s (mesures de 0,5 s trop nerveuses pour une moyenne)
        const float m = MeasureAverage();
        g_state.average = g_state.average <= 0.f ? m : g_state.average * 0.65f + m * 0.35f;
    }

    // Dropouts : un horodatage qui change = un nouveau dropout
    unsigned int ax = 0, mx = 0, cur = 0;
    GetUnderrunTime(&ax, &mx, &cur);
    if (!g_xrunInit) { g_xrunInit = true; g_lastAudioXrun = ax; g_lastMediaXrun = mx; }
    if (ax != g_lastAudioXrun) { g_lastAudioXrun = ax; if (ax) ++g_state.audioDropouts; }
    if (mx != g_lastMediaXrun) { g_lastMediaXrun = mx; if (mx) ++g_state.mediaDropouts; }
    const unsigned int last = std::max(ax, mx);
    g_state.recentDropout = last != 0 && cur >= last && cur - last < 3000;

    auto pct = [](float v) { return (int)std::lround(v * 100.f); };
    return pct(before.realtime) != pct(g_state.realtime) || pct(before.average) != pct(g_state.average)
        || before.audioDropouts != g_state.audioDropouts || before.mediaDropouts != g_state.mediaDropouts
        || before.recentDropout != g_state.recentDropout;
}

const State& Get() { return g_state; }

void ResetDropouts()
{
    g_state.audioDropouts = 0;
    g_state.mediaDropouts = 0;
}

} // namespace rvf::perf
