#include "core/CrashLog.h"
#include "core/ReaperApi.h"
#include "core/Host.h"

#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rvf::crash {

namespace {
// Tout est préparé à l'avance : dans le gestionnaire de crash, pas d'allocation.
wchar_t g_dmpPath[MAX_PATH], g_logPath[MAX_PATH], g_dmpPrev[MAX_PATH], g_logPrev[MAX_PATH];
constexpr int kLines = 64, kLineLen = 160;
char  g_lines[kLines][kLineLen];
volatile long g_next = 0;
const char* volatile g_phase = "idle";
LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;
HMODULE g_self = nullptr;   // notre DLL
PVOID g_vectored = nullptr;
volatile long g_written = 0;

bool InOurModule(void* addr)
{
    HMODULE m = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCWSTR)addr, &m) && m == g_self;
}

// Le minidump est écrit par un thread préparé d'avance : écrire depuis le thread qui plante échoue
// souvent (pile épuisée, verrous tenus) et donne un fichier vide.
HANDLE g_dumpThread = nullptr, g_dumpGo = nullptr, g_dumpDone = nullptr;
EXCEPTION_POINTERS* volatile g_dumpEp = nullptr;
DWORD volatile g_dumpTid = 0;

DWORD WINAPI DumpThread(LPVOID)
{
    WaitForSingleObject(g_dumpGo, INFINITE);
    HANDLE f = CreateFileW(g_dmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE)
    {
        MINIDUMP_EXCEPTION_INFORMATION mei{ g_dumpTid, g_dumpEp, FALSE };
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                          (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                          &mei, nullptr, nullptr);
        CloseHandle(f);
    }
    SetEvent(g_dumpDone);
    return 0;
}

void WriteLog(EXCEPTION_POINTERS* ep)
{
    HANDLE f = CreateFileW(g_logPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[1024];
    DWORD w = 0;
    auto put = [&](const char* str) { WriteFile(f, str, (DWORD)std::strlen(str), &w, nullptr); };
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    HMODULE mod = nullptr;
    char modName[MAX_PATH] = "?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &mod))
        GetModuleFileNameA(mod, modName, MAX_PATH);
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::snprintf(buf, sizeof(buf),
                  "%s crash  %04d-%02d-%02d %02d:%02d:%02d\r\n"
                  "Exception code : 0x%08lX\r\n"
                  "Module         : %s\r\n"
                  "Offset         : 0x%llX\r\n"
                  "Phase          : %s\r\n\r\nLast notes (oldest first):\r\n",
                  host::Name(), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                  (unsigned long)ep->ExceptionRecord->ExceptionCode, modName,
                  (unsigned long long)((char*)addr - (char*)mod), g_phase ? g_phase : "?");
    put(buf);
    const long n = g_next;
    for (long i = (n > kLines ? n - kLines : 0); i < n; ++i)
    {
        put(g_lines[i % kLines]);
        put("\r\n");
    }
    CloseHandle(f);
}

void WriteAll(EXCEPTION_POINTERS* ep)
{
    if (InterlockedExchange(&g_written, 1)) return;   // une seule fois
    MoveFileExW(g_dmpPath, g_dmpPrev, MOVEFILE_REPLACE_EXISTING);
    MoveFileExW(g_logPath, g_logPrev, MOVEFILE_REPLACE_EXISTING);
    WriteLog(ep);   // d'abord le journal : rapide, et utile même si le minidump échoue
    if (g_dumpThread)
    {
        g_dumpEp = ep;
        g_dumpTid = GetCurrentThreadId();
        SetEvent(g_dumpGo);
        WaitForSingleObject(g_dumpDone, 30000);
    }
}

LONG WINAPI Unhandled(EXCEPTION_POINTERS* ep)
{
    WriteAll(ep);
    return g_prevFilter ? g_prevFilter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

// Une violation d'accès DANS notre DLL est toujours un vrai crash : on l'enregistre tout de suite,
// même si REAPER (ou autre chose) l'intercepte ensuite.
LONG WINAPI Vectored(EXCEPTION_POINTERS* ep)
{
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    const bool fatal = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_STACK_OVERFLOW ||
                       code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_INT_DIVIDE_BY_ZERO ||
                       code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
    if (fatal && InOurModule(ep->ExceptionRecord->ExceptionAddress)) WriteAll(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

void MakePath(wchar_t* out, const char* dir, const char* name)
{
    char tmp[MAX_PATH];
    std::snprintf(tmp, sizeof(tmp), "%s\\%s", dir, name);
    MultiByteToWideChar(CP_UTF8, 0, tmp, -1, out, MAX_PATH);
}
} // namespace

void Install()
{
    const char* dir = GetResourcePath();
    if (!dir || !*dir) return;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void*)&Install, &g_self);
    // Fichiers au nom de l'extension (rvfCubaseLayout_crash.log)
    char nm[128];
    std::snprintf(nm, sizeof(nm), "%s_crash.dmp", host::Name()); MakePath(g_dmpPath, dir, nm);
    std::snprintf(nm, sizeof(nm), "%s_crash.log", host::Name()); MakePath(g_logPath, dir, nm);
    std::snprintf(nm, sizeof(nm), "%s_crash.prev.dmp", host::Name()); MakePath(g_dmpPrev, dir, nm);
    std::snprintf(nm, sizeof(nm), "%s_crash.prev.log", host::Name()); MakePath(g_logPrev, dir, nm);
    g_dumpGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_dumpDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_dumpThread = CreateThread(nullptr, 256 * 1024, &DumpThread, nullptr, 0, nullptr);
    g_prevFilter = SetUnhandledExceptionFilter(&Unhandled);
    g_vectored = AddVectoredExceptionHandler(1, &Vectored);
    Note("%s loaded", host::Name());
}

void StopWatch();   // plus bas

void Uninstall()
{
    StopWatch();
    if (g_vectored) RemoveVectoredExceptionHandler(g_vectored);
    g_vectored = nullptr;
    SetUnhandledExceptionFilter(g_prevFilter);
    if (g_dumpThread)   // thread en attente : on le termine proprement (sans écrire)
    {
        TerminateThread(g_dumpThread, 0);
        CloseHandle(g_dumpThread);
        g_dumpThread = nullptr;
    }
}

void Note(const char* fmt, ...)
{
    const long i = InterlockedIncrement(&g_next) - 1;
    char* line = g_lines[i % kLines];
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
    localtime_s(&tmv, &now);
    const int n = std::snprintf(line, kLineLen, "%02d:%02d:%02d  ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line + n, kLineLen - n, fmt, ap);
    va_end(ap);
}

// --- Détecteur de gel ---------------------------------------------------------------------------
namespace {
std::atomic<ULONGLONG> g_beat{ 0 };
std::atomic<bool> g_watchStop{ false };
HANDLE g_watchThread = nullptr;
DWORD g_mainTid = 0;
wchar_t g_freezePath[MAX_PATH];

// Pile du thread principal (adresses). Pendant la suspension on ne fait QUE lire les registres et
// copier la pile (appels système, aucun verrou en mode utilisateur) : le thread suspendu peut tenir le
// verrou du tas ou celui du chargeur de DLL (ouverture d'un projet = chargement des plugins), et
// RtlLookupFunctionEntry prend un verrou de ce genre — appelé thread suspendu, les deux threads se
// bloquaient pour toujours. Le déroulage (RtlLookupFunctionEntry / RtlVirtualUnwind) se fait après
// la reprise, sur la copie : les registres qui pointent dans la pile d'origine sont décalés vers elle.
constexpr size_t kStackCopy = 512 * 1024;
BYTE g_stackCopy[kStackCopy + 4096];   // + marge : le déroulage peut lire un peu au-delà de la fin

int SampleMain(HANDLE th, DWORD64* out, int maxN)
{
    if (SuspendThread(th) == (DWORD)-1) return 0;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_FULL;
    DWORD64 lo = 0;
    size_t copied = 0;
    if (GetThreadContext(th, &ctx))
    {
        lo = ctx.Rsp;
        MEMORY_BASIC_INFORMATION mbi{};
        if (lo && VirtualQuery((const void*)lo, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT)
        {
            const DWORD64 end = (DWORD64)mbi.BaseAddress + mbi.RegionSize;
            copied = (size_t)std::min<DWORD64>(end - lo, kStackCopy);
            memcpy(g_stackCopy, (const void*)lo, copied);
        }
    }
    ResumeThread(th);
    if (!copied) return 0;

    const DWORD64 hi = lo + copied;
    const DWORD64 clo = (DWORD64)g_stackCopy, chi = clo + copied;
    auto reloc = [&](DWORD64& r) { if (r >= lo && r < hi) r = r - lo + clo; };
    auto relocAll = [&] {
        reloc(ctx.Rsp); reloc(ctx.Rbp); reloc(ctx.Rbx); reloc(ctx.Rsi); reloc(ctx.Rdi);
        reloc(ctx.R12); reloc(ctx.R13); reloc(ctx.R14); reloc(ctx.R15);
        reloc(ctx.Rax); reloc(ctx.Rcx); reloc(ctx.Rdx); reloc(ctx.R8); reloc(ctx.R9);
        reloc(ctx.R10); reloc(ctx.R11);
    };
    relocAll();
    int n = 0;
    while (n < maxN && ctx.Rip)
    {
        out[n++] = ctx.Rip;
        if (ctx.Rsp < clo || ctx.Rsp + 8 > chi) break;   // sorti de la copie
        DWORD64 base = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
        if (!fn)
        {
            // Fonction feuille : l'adresse de retour est au sommet de la pile
            ctx.Rip = *(DWORD64*)ctx.Rsp;
            ctx.Rsp += 8;
            continue;
        }
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handlerData, &establisher, nullptr);
        relocAll();   // registres restaurés depuis la copie : adresses de la pile d'origine
    }
    return n;
}

// « module!fonction+0x.. » (ou module+0x.. sans symboles)
std::string Describe(DWORD64 a)
{
    char mod[MAX_PATH] = "?";
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &m))
    {
        char full[MAX_PATH] = {};
        GetModuleFileNameA(m, full, MAX_PATH);
        const char* b = std::strrchr(full, '\\');
        std::snprintf(mod, sizeof(mod), "%s", b ? b + 1 : full);
    }
    alignas(SYMBOL_INFO) char sb[sizeof(SYMBOL_INFO) + 256] = {};
    SYMBOL_INFO* si = (SYMBOL_INFO*)sb;
    si->SizeOfStruct = sizeof(SYMBOL_INFO);
    si->MaxNameLen = 255;
    DWORD64 disp = 0;
    char line[512];
    if (SymFromAddr(GetCurrentProcess(), a, &disp, si))
        std::snprintf(line, sizeof(line), "%s!%s+0x%llx", mod, si->Name, (unsigned long long)disp);
    else
        std::snprintf(line, sizeof(line), "%s+0x%llx", mod, (unsigned long long)(a - (DWORD64)m));
    return line;
}

void WriteFreeze(double sec, const char* phase, const std::vector<std::vector<DWORD64>>& samples)
{
    // Journal borné : au-delà de 2 Mo, on repart d'un fichier vide
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(g_freezePath, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 2u * 1024 * 1024) DeleteFileW(g_freezePath);
    FILE* f = _wfopen(g_freezePath, L"ab");
    if (!f) return;
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
    localtime_s(&tmv, &now);
    std::fprintf(f, "=== %04d-%02d-%02d %02d:%02d:%02d  gel de %.1f s  (phase au début : %s)\r\n", tmv.tm_year + 1900,
                 tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec, sec, phase ? phase : "?");
    // Fonctions les plus vues (toutes profondeurs) : la coupable apparaît dans presque tous les relevés
    std::map<std::string, int> hits;
    for (const auto& st : samples)
    {
        std::set<std::string> seen;
        for (DWORD64 a : st) { std::string d = Describe(a); const size_t p = d.find("+0x"); if (p != std::string::npos && d.find('!') != std::string::npos) d.resize(p); if (seen.insert(d).second) ++hits[d]; }
    }
    std::vector<std::pair<int, std::string>> top;
    for (const auto& h : hits) top.push_back({ h.second, h.first });
    std::sort(top.begin(), top.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    std::fprintf(f, "Fonctions présentes dans les %d relevés :\r\n", (int)samples.size());
    for (size_t i = 0; i < top.size() && i < 25; ++i) std::fprintf(f, "  %3d  %s\r\n", top[i].first, top[i].second.c_str());
    // Deux piles complètes (début et milieu du gel)
    for (size_t k : { (size_t)0, samples.size() / 2 })
    {
        if (k >= samples.size()) continue;
        std::fprintf(f, "Pile, relevé %d :\r\n", (int)k + 1);
        for (DWORD64 a : samples[k]) std::fprintf(f, "    %s\r\n", Describe(a).c_str());
        if (samples.size() < 2) break;
    }
    std::fprintf(f, "\r\n");
    std::fclose(f);
}

DWORD WINAPI WatchThread(void*)
{
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_mainTid);
    if (!th) return 0;
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(GetCurrentProcess(), nullptr, TRUE);
    std::vector<std::vector<DWORD64>> samples;
    const char* phase = nullptr;
    ULONGLONG start = 0;
    while (!g_watchStop.load())
    {
        Sleep(100);
        const ULONGLONG now = GetTickCount64(), beat = g_beat.load();
        if (now - beat > 700)
        {
            if (samples.empty()) { start = beat; phase = g_phase; }
            if (samples.size() < 60)   // un relevé toutes les 100 ms, 6 s au plus
            {
                DWORD64 st[64];
                const int n = SampleMain(th, st, 64);
                if (n > 0) samples.emplace_back(st, st + n);
            }
        }
        else if (!samples.empty())
        {
            if (samples.size() >= 3) WriteFreeze((beat - start) / 1000.0, phase, samples);
            samples.clear();
        }
    }
    SymCleanup(GetCurrentProcess());
    CloseHandle(th);
    return 0;
}
} // namespace

void Heartbeat()
{
    g_beat.store(GetTickCount64());
    if (g_watchThread || g_watchStop.load()) return;
    const char* dir = GetResourcePath();
    if (!dir || !*dir) return;
    char nm[128];
    std::snprintf(nm, sizeof(nm), "%s_freeze.log", host::Name());
    MakePath(g_freezePath, dir, nm);
    g_mainTid = GetCurrentThreadId();
    g_watchThread = CreateThread(nullptr, 512 * 1024, &WatchThread, nullptr, 0, nullptr);
}

void StopWatch()
{
    g_watchStop = true;
    if (g_watchThread)
    {
        WaitForSingleObject(g_watchThread, 2000);
        CloseHandle(g_watchThread);
        g_watchThread = nullptr;
    }
}

Phase::Phase(const char* name) : prev(g_phase) { g_phase = name; }
Phase::~Phase() { g_phase = prev; }

} // namespace rvf::crash
