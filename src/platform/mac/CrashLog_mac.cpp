// macOS : journal de crash (équivalent réduit de core/CrashLog.cpp, voir docs/MAC.md). Pas de minidump ni
// de détecteur de gel : sur un signal fatal (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT), on écrit
// <ressources>/<extension>_crash.log avec la phase de rendu et les dernières notes, puis on laisse le
// gestionnaire précédent (REAPER, rapport de plantage de macOS) faire son travail.
#include "core/CrashLog.h"
#include "core/ReaperApi.h"
#include "core/Host.h"

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

namespace rvf::crash {

namespace {
constexpr int kLines = 64, kLineLen = 160;
char g_lines[kLines][kLineLen];
std::atomic<long> g_next{ 0 };
const char* volatile g_phase = "idle";
char g_logPath[1024], g_logPrev[1024];
std::atomic<bool> g_written{ false };
constexpr int kSignals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
struct sigaction g_prev[sizeof(kSignals) / sizeof(kSignals[0])];
bool g_installed = false;

// Écriture « signal-safe » : write() seulement
void Put(int fd, const char* s) { if (s) { const ssize_t r = write(fd, s, std::strlen(s)); (void)r; } }

void OnSignal(int sig, siginfo_t* info, void* uctx)
{
    if (!g_written.exchange(true))
    {
        rename(g_logPath, g_logPrev);
        const int fd = open(g_logPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
        {
            char buf[512];
            Dl_info di{};
            const void* addr = info ? info->si_addr : nullptr;
            // Module : celui de notre code (adresse fautive pas toujours dans un module)
            dladdr((const void*)&OnSignal, &di);
            std::snprintf(buf, sizeof(buf), "%s crash\nSignal         : %d\nAddress        : %p\nModule         : %s (base %p)\n"
                          "Phase          : %s\n\nLast notes (oldest first):\n",
                          host::Name(), sig, addr, di.dli_fname ? di.dli_fname : "?", di.dli_fbase,
                          g_phase ? g_phase : "?");
            Put(fd, buf);
            const long n = g_next.load();
            for (long i = (n > kLines ? n - kLines : 0); i < n; ++i)
            {
                Put(fd, g_lines[i % kLines]);
                Put(fd, "\n");
            }
            close(fd);
        }
    }
    // Gestionnaire précédent (ou comportement par défaut : arrêt avec rapport de macOS)
    for (size_t k = 0; k < sizeof(kSignals) / sizeof(kSignals[0]); ++k)
        if (kSignals[k] == sig)
        {
            const struct sigaction& p = g_prev[k];
            if ((p.sa_flags & SA_SIGINFO) && p.sa_sigaction) { p.sa_sigaction(sig, info, uctx); return; }
            if (p.sa_handler != SIG_DFL && p.sa_handler != SIG_IGN && p.sa_handler) { p.sa_handler(sig); return; }
            sigaction(sig, &p, nullptr);
            raise(sig);
            return;
        }
}
} // namespace

void Install()
{
    const char* dir = GetResourcePath();
    if (!dir || !*dir || g_installed) return;
    std::snprintf(g_logPath, sizeof(g_logPath), "%s/%s_crash.log", dir, host::Name());
    std::snprintf(g_logPrev, sizeof(g_logPrev), "%s/%s_crash.prev.log", dir, host::Name());
    struct sigaction sa{};
    sa.sa_sigaction = &OnSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (size_t k = 0; k < sizeof(kSignals) / sizeof(kSignals[0]); ++k) sigaction(kSignals[k], &sa, &g_prev[k]);
    g_installed = true;
    Note("%s loaded", host::Name());
}

void Uninstall()
{
    if (!g_installed) return;
    for (size_t k = 0; k < sizeof(kSignals) / sizeof(kSignals[0]); ++k) sigaction(kSignals[k], &g_prev[k], nullptr);
    g_installed = false;
}

void Note(const char* fmt, ...)
{
    const long i = g_next.fetch_add(1);
    char* line = g_lines[i % kLines];
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
    localtime_r(&now, &tmv);
    const int n = std::snprintf(line, kLineLen, "%02d:%02d:%02d  ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line + n, (size_t)(kLineLen - n), fmt, ap);
    va_end(ap);
}

void Heartbeat() {}   // détecteur de gel : Windows seulement (pile du thread principal)

Phase::Phase(const char* name) : prev(g_phase) { g_phase = name; }
Phase::~Phase() { g_phase = prev; }

} // namespace rvf::crash
