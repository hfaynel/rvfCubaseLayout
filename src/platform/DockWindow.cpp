#include "platform/DockWindow.h"
#include "core/Prof.h"
#include "core/ReaperApi.h"
#include "core/Deferred.h"
#include "core/CrashLog.h"
#include "ui/Theme.h"
#include "core/Host.h"

#include "imgui.h"
#ifdef _WIN32
#include <dwmapi.h>     // DwmFlush (cadence de l'écran)
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#else
#include <cfloat>       // macOS : entrées traduites ici (MacInput), rendu Metal (platform/mac/Metal.mm)
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#ifdef _WIN32
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
#endif

namespace rvf {

namespace {
#ifdef _WIN32
// Classe de fenêtre propre à chaque extension : nom + "DockWindow"
const wchar_t* ClassName()
{
    static wchar_t name[96] = {};
    if (!name[0])
    {
        char tmp[96];
        std::snprintf(tmp, sizeof(tmp), "%sDockWindow", host::Name());
        MultiByteToWideChar(CP_UTF8, 0, tmp, -1, name, 96);
    }
    return name;
}
#endif
constexpr UINT_PTR kTimerId   = 1;
constexpr UINT     kTimerMs   = 16;    // ~60 fps max pendant l'interaction
constexpr DWORD    kIdleMs    = 250;   // au repos : 4 fps (filet de sécurité)
constexpr DWORD    kActiveMs  = 600;   // durée « active » après une entrée souris/clavier
constexpr double   kAnimMs    = 33.3;  // animation seule, sans la cadence de l'écran (Pacer) : ~30 fps

// Temps précis en ms (GetTickCount avance par pas de ~15,6 ms : trop grossier pour cadencer à 30 fps)
double NowMs()
{
    static const double k = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1000.0 / (double)f.QuadPart; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * k;
}

#ifdef _WIN32
// Cadence de l'écran pour les animations (vu-mètres, curseur de lecture) : WM_TIMER ne passe que toutes les
// ~25 ms. Un petit thread attend chaque image de Windows (DwmFlush) et poste UN message au thread de REAPER ;
// tout le dessin reste sur ce dernier. Jamais deux messages en attente : si REAPER est occupé, des images
// sautent, rien ne s'accumule. Le thread dort dès que plus aucune vue n'est animée.
class Pacer
{
public:
    // Thread principal : une vue s'anime, la cadence est voulue encore un moment
    void Want(HINSTANCE inst, void (*tick)())
    {
        m_wantUntil.store(GetTickCount64() + 250);
        if (m_thread.joinable()) { SetEvent(m_wake); return; }
        if (m_failed) return;
        m_tick = tick;
        m_wnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
        m_wake = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        if (!m_wnd || !m_wake) { Stop(); m_failed = true; return; }
        SetWindowLongPtrW(m_wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowLongPtrW(m_wnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Proc));
        m_quit.store(false);
        m_pending.store(false);
        m_thread = std::thread([this] { Run(); });
    }
    // Déchargement de l'extension (thread principal) : attend la fin du thread
    void Stop()
    {
        m_quit.store(true);
        if (m_wake) SetEvent(m_wake);
        if (m_thread.joinable()) m_thread.join();
        if (m_wnd) DestroyWindow(m_wnd);
        if (m_wake) CloseHandle(m_wake);
        m_wnd = nullptr;
        m_wake = nullptr;
    }
    bool InTick() const { return m_inTick; }
    // La cadence tourne-t-elle ? (sinon le timer de chaque fenêtre garde ses ~30 images/s)
    bool Alive() const { return m_lastTickMs > 0.0 && NowMs() - m_lastTickMs < 100.0; }

private:
    static constexpr UINT kMsg = WM_APP + 1;

    void Run()
    {
        double last = 0.0;
        while (!m_quit.load())
        {
            if (GetTickCount64() > m_wantUntil.load()) { WaitForSingleObject(m_wake, INFINITE); continue; }
            const double t0 = NowMs();
            // Écran éteint ou composition absente : DwmFlush rend la main aussitôt
            if (FAILED(DwmFlush()) || NowMs() - t0 < 1.0) Sleep(8);
            const double t = NowMs();
            if (t - last < 13.0) continue;   // écran rapide (120, 144, 240 Hz) : ~60 à 72 images/s
            last = t;
            if (!m_pending.exchange(true) && !PostMessageW(m_wnd, kMsg, 0, 0)) m_pending.store(false);
        }
    }

    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        auto* self = reinterpret_cast<Pacer*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg != kMsg || !self) return DefWindowProcW(h, msg, wp, lp);
        self->Tick();
        return 0;
    }

    void Tick()
    {
        const double t0 = NowMs();
        m_lastTickMs = t0;
        // Gros projet, machine lente : dessin de toutes les fenêtres trop long, une image sur deux
        m_odd = !m_odd;
        if (!m_inTick && (!m_half || m_odd))
        {
            m_inTick = true;
            m_tick();
            m_inTick = false;
            m_avgMs += (NowMs() - t0 - m_avgMs) * 0.1;
            if (m_avgMs > 8.0) m_half = true;
            else if (m_avgMs < 5.0) m_half = false;
        }
        m_pending.store(false);
    }

    std::thread             m_thread;
    std::atomic<bool>       m_quit{ false }, m_pending{ false };
    std::atomic<ULONGLONG>  m_wantUntil{ 0 };
    HANDLE m_wake = nullptr;
    HWND   m_wnd = nullptr;
    void (*m_tick)() = nullptr;
    double m_lastTickMs = 0.0, m_avgMs = 0.0;
    bool   m_inTick = false, m_half = false, m_odd = false, m_failed = false;
};
#else
// macOS : pas de DwmFlush, le timer de chaque fenêtre garde la cadence (échéances de 33 ms)
class Pacer
{
public:
    void Want(HINSTANCE, void (*)()) {}
    void Stop() {}
    bool InTick() const { return false; }
    bool Alive() const { return false; }
};
#endif

// Jamais détruit à la sortie du processus (le thread n'y existe déjà plus) : arrêté par UnregisterWindowClass
Pacer& ScreenPace() { static Pacer* p = new Pacer; return *p; }

float DpiScaleFor(HWND hwnd)
{
#ifndef _WIN32
    // macOS : ImGui travaille en points ; l'écran Retina est géré par la taille des images Metal
    // (DisplayFramebufferScale) et des polices (ApplyScale)
    (void)hwnd;
    return 1.f;
#else
    // GetDpiForWindow est Windows 10+ ; chargé dynamiquement pour rester compatible.
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    UINT dpi = fn ? fn(hwnd) : 96;
    return dpi ? dpi / 96.f : 1.f;
#endif
}

// Fenêtres indépendantes qui restent devant nos vues (View::StaysAboveViews) : à chaque changement de
// fenêtre au premier plan dans REAPER, si la nouvelle contient une de nos vues dockées (docker flottant
// du MixConsole...), elles sont remises devant elle, sans activation. Les autres fenêtres de REAPER
// (dialogues, fenêtres de plugins) ne sont pas recouvertes.
#ifdef _WIN32
HWINEVENTHOOK g_foregroundHook = nullptr;

void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND fg, LONG, LONG, DWORD, DWORD)
{
    if (!fg) return;
    bool holdsView = false;
    for (DockWindow* w : DockWindow::All())
        if (w->Hwnd() && !w->GetView().IsStandalone() && GetAncestor(w->Hwnd(), GA_ROOT) == fg) { holdsView = true; break; }
    if (!holdsView) return;
    for (DockWindow* w : DockWindow::All())
        if (w->Hwnd() && w->Hwnd() != fg && w->GetView().IsStandalone() && w->GetView().StaysAboveViews() && w->IsShown())
            SetWindowPos(w->Hwnd(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
#endif

// Petit garde : rend le contexte ImGui de la fenêtre courant, et restaure l'ancien.
struct ContextScope
{
    ImGuiContext* prev;
    explicit ContextScope(ImGuiContext* c) : prev(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(c); }
    ~ContextScope() { ImGui::SetCurrentContext(prev); }
};
} // namespace

DockWindow::DockWindow(std::unique_ptr<View> view) : m_view(std::move(view)) {}

DockWindow::~DockWindow() { Close(false); }

void DockWindow::RegisterWindowClass(HINSTANCE inst)
{
    s_inst = inst;
#ifndef _WIN32
}   // macOS : pas de classe de fenêtre, chaque fenêtre est un dialogue SWELL sans ressource (MacDlgProc)
void DockWindow::UnregisterWindowClass(HINSTANCE) {}
#else
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DBLCLKS;
    wc.lpfnWndProc   = &DockWindow::WndProc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = ClassName();
    RegisterClassExW(&wc);
}

void DockWindow::UnregisterWindowClass(HINSTANCE inst)
{
    ScreenPace().Stop();   // le thread de cadence ne doit pas survivre à la DLL
    ::UnregisterClassW(ClassName(), inst);
}
#endif

// Image de l'écran : toutes les vues animées ensemble. Un rendu peut ouvrir ou fermer une fenêtre
// (actions différées) : on suit une copie, en vérifiant chaque fenêtre.
void DockWindow::PaceAll()
{
    static std::vector<DockWindow*> list;
    list = s_all;
    for (DockWindow* w : list)
        if (std::find(s_all.begin(), s_all.end(), w) != s_all.end()) w->Render(false);
}

bool DockWindow::Open()
{
    crash::Note("open %s", m_view->Ident());
    if (m_hwnd && m_view->IsStandalone())
    {
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(m_hwnd);
        return true;
    }
    if (m_hwnd)
    {
        DockWindowActivate(m_hwnd);
        // Docker masqué par REAPER (croix d'un docker flottant) : la fenêtre existe mais reste cachée.
        // On la remet dans son docker, ce qui le réaffiche.
        if (!IsWindowVisible(m_hwnd) && !m_view->IsOverlay() && !m_view->IsFloatingPopup() && !m_fullscreen)
        {
            DockWindowRemove(m_hwnd);
            DockWindowAddEx(m_hwnd, m_view->Title(), m_view->Ident(), true);
            DockWindowActivate(m_hwnd);
            ShowWindow(m_hwnd, SW_SHOWNA);
        }
        return true;
    }
#ifdef _WIN32
    if (!d3d::Init()) { Log("%s: Direct3D 11 initialization failed\n", host::Name()); return false; }
#else
    if (!metal::Init()) { Log("%s: Metal initialization failed\n", host::Name()); return false; }
#endif

    // Fenêtre enfant cachée : DockWindowAddEx la re-parente dans un docker REAPER
    // (dock fixe ou docker flottant), et REAPER mémorise son emplacement via Ident().
    // En mode overlay, elle reste enfant de la fenêtre principale, posée sur son rectangle.
    RECT orc{ 0, 0, 300, 600 };
    const bool overlay = m_view->IsOverlay();
    const bool popup = m_view->IsFloatingPopup();
    const bool standalone = m_view->IsStandalone();
    if (overlay) m_view->OverlayRect(&orc);
    if (standalone)
    {
        // Position mémorisée, sinon au centre de REAPER (taille donnée à 100 %, agrandie selon le DPI)
        const std::string rk = std::string(m_view->Ident()) + "_rect";
        RECT r{};
        long rl = 0, rt = 0, rr = 0, rb = 0;   // RECT : long sous Windows, int sous macOS (SWELL)
        const char* v = GetExtState(host::Section(), rk.c_str());
        if (v && std::sscanf(v, "%ld %ld %ld %ld", &rl, &rt, &rr, &rb) == 4)
            r = RECT{ (LONG)rl, (LONG)rt, (LONG)rr, (LONG)rb };
        if (v && r.right - r.left > 100 && r.bottom - r.top > 80)
            orc = r;
        else
        {
            RECT mr{};
            GetWindowRect(GetMainHwnd(), &mr);
            const float k = DpiScaleFor(GetMainHwnd()) * host::UiScale();
            int dw = 560, dh = 640;
            m_view->DefaultSize(&dw, &dh);
            const LONG w = (LONG)(dw * k), h = (LONG)(dh * k);
            orc.left = mr.left + ((mr.right - mr.left) - w) / 2;
            orc.top = mr.top + std::max<LONG>(0, ((mr.bottom - mr.top) - h) / 2);
            orc.right = orc.left + w;
            orc.bottom = orc.top + h;
        }
        // Toujours visible sur un écran (écran débranché depuis...)
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfo(MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST), &mi))
        {
            const RECT& wa = mi.rcWork;
            if (orc.right > wa.right)   OffsetRect(&orc, wa.right - orc.right, 0);
            if (orc.bottom > wa.bottom) OffsetRect(&orc, 0, wa.bottom - orc.bottom);
            if (orc.left < wa.left)     OffsetRect(&orc, wa.left - orc.left, 0);
            if (orc.top < wa.top)       OffsetRect(&orc, 0, wa.top - orc.top);
        }
    }
    if (popup)
    {
        // Taille donnée à 100 % : agrandie selon le DPI de l'écran visé
        m_view->PopupRect(&orc);
        const float k = DpiScaleFor(GetMainHwnd()) * host::UiScale();
        orc.right  = orc.left + (LONG)((orc.right - orc.left) * k);
        orc.bottom = orc.top + (LONG)((orc.bottom - orc.top) * k);
        // Une fois agrandie (DPI, taille d'interface), elle doit encore tenir dans l'écran : ouverte
        // près du bord droit (slot du master), elle débordait et sa liste était coupée
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        const POINT tl{ orc.left, orc.top };
        if (GetMonitorInfo(MonitorFromPoint(tl, MONITOR_DEFAULTTONEAREST), &mi))
        {
            const RECT& wa = mi.rcWork;
            if (orc.right > wa.right)   OffsetRect(&orc, wa.right - orc.right, 0);
            if (orc.bottom > wa.bottom) OffsetRect(&orc, 0, wa.bottom - orc.bottom);
            if (orc.left < wa.left)     OffsetRect(&orc, wa.left - orc.left, 0);
            if (orc.top < wa.top)       OffsetRect(&orc, 0, wa.top - orc.top);
            if (orc.bottom > wa.bottom) orc.bottom = wa.bottom;   // plus grande que l'écran : réduite
            if (orc.right > wa.right)   orc.right = wa.right;
        }
    }
#ifdef _WIN32
    wchar_t wtitle[128] = L"rvfStudio";
    if (standalone) MultiByteToWideChar(CP_UTF8, 0, m_view->Title(), -1, wtitle, 128);
    m_hwnd = CreateWindowExW(popup ? WS_EX_TOOLWINDOW : 0, ClassName(), wtitle,
                             popup ? (WS_POPUP | WS_BORDER | WS_CLIPCHILDREN | WS_CLIPSIBLINGS)
                             : standalone ? (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_CLIPCHILDREN)
                                          : (WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS),
                             orc.left, orc.top, std::max<LONG>(1, orc.right - orc.left), std::max<LONG>(1, orc.bottom - orc.top),
                             GetMainHwnd(), nullptr, s_inst, this);   // popup : la fenêtre principale est propriétaire
    if (!m_hwnd) { Log("%s: CreateWindowEx failed (error %lu)\n", host::Name(), GetLastError()); return false; }
#else
    // macOS : dialogue SWELL sans ressource. Enfant de la fenêtre principale (DockWindowAddEx le
    // re-parente dans un docker), ou fenêtre Cocoa à elle (0x400000 + styles : titre, redimensionnable)
    const char* res = standalone ? (const char*)(INT_PTR)0x400001 : popup ? (const char*)(INT_PTR)0x400006 : nullptr;
    m_hwnd = CreateDialogParam(s_inst, res, popup ? nullptr : GetMainHwnd(), &DockWindow::MacDlgProc, (LPARAM)this);
    if (!m_hwnd) { Log("%s: could not create the window\n", host::Name()); return false; }
    // Sans ressource, SWELL envoie WM_CREATE et pas WM_INITDIALOG : le lien fenêtre -> objet est posé ici
    SetWindowLongPtr(m_hwnd, GWLP_USERDATA, (LONG_PTR)this);
    if (standalone || popup)
    {
        SetWindowText(m_hwnd, m_view->Title());
        SetWindowPos(m_hwnd, nullptr, orc.left, orc.top, std::max(1, (int)(orc.right - orc.left)),
                     std::max(1, (int)(orc.bottom - orc.top)), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else
        SetWindowPos(m_hwnd, nullptr, orc.left, orc.top, std::max(1, (int)(orc.right - orc.left)),
                     std::max(1, (int)(orc.bottom - orc.top)), SWP_NOZORDER | SWP_NOACTIVATE);
#endif

    m_ctx = ImGui::CreateContext();
    {
        ContextScope scope(m_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;                       // l'état d'interface vit dans le projet / ExtState
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#ifdef _WIN32
        ImGui_ImplWin32_Init(m_hwnd);
        m_dx11 = ImGui_ImplDX11_Init(d3d::Device(), d3d::Context());
#else
        // SWELL donne Cmd pour Ctrl (VK_CONTROL) : les raccourcis et Ctrl+clic restent ceux de Windows
        io.ConfigMacOSXBehaviors = false;
        io.BackendPlatformName = "rvf_swell";
        io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
        m_dx11 = metal::ImGuiInit();
#endif
    }
    if (!m_surface.Create(m_hwnd))
    {
        Log("%s: could not create the swap chain\n", host::Name());
        Close(false);
        return false;
    }

    ApplyScale(DpiScaleFor(m_hwnd) * host::UiScale() * m_view->ScaleFactor());
    s_all.push_back(this);
    // Rendu « si besoin » sur les repeints de REAPER (règle / arrange), au plus toutes les 16 ms.
    // AUSSI pendant la lecture : notre curseur de lecture est alors dessiné au même moment que celui
    // de REAPER (lanes d'automation). Le timer seul (WM_TIMER, ~15,6 ms de résolution et passé après
    // les autres messages pendant que REAPER repeint) donnait un curseur saccadé et décalé.
    m_view->Attach(m_hwnd, [this] { RenderNow(); }, [this] {
        if (GetTickCount() - m_lastRenderTick >= 16) Render(false);
    });

    if (!popup && m_view->RestoreAtStartup())
        SetExtState(host::Section(), m_view->Ident(), "1", true);   // rouvert au prochain lancement
    m_view->OnOpen();

    if (standalone)   // fenêtre à elle (propriétaire : REAPER, donc toujours devant lui), pas de docker
    {
#ifdef _WIN32
        if (m_view->StaysAboveViews() && !g_foregroundHook)
            g_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground,
                                               GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
#endif
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        SetTimer(m_hwnd, kTimerId, kTimerMs, nullptr);
        Render(true);
        return true;
    }
    if (popup)
    {
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
        SetTimer(m_hwnd, kTimerId, kTimerMs, nullptr);
        Render(true);
        return true;
    }

    if (overlay)
    {
#ifndef _WIN32
        metal::EnablePassThrough(m_hwnd);
#endif
        SetWindowPos(m_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        SetTimer(m_hwnd, kTimerId, kTimerMs, nullptr);
        Render(true);
        return true;
    }

    // Premier lancement de cette version : on place la fenêtre dans un docker du côté voulu
    // (la Left Zone doit être à gauche pour que la liste de pistes s'aligne sur l'arrange).
    if (const int side = m_view->PreferredDockSide(); side >= 0)
    {
        const std::string key = std::string(m_view->Ident()) + "_dockplaced";
        const char* done = GetExtState(host::Section(), key.c_str());
        if (!done || !*done)
        {
            // REAPER n'offre pas d'API pour déplacer un docker : on ne peut que choisir un docker
            // déjà placé de ce côté. S'il n'y en a pas (installation neuve), on réessaiera au
            // prochain lancement et on explique comment faire à la main.
            bool placed = false;
            for (int d = 0; d < 16 && !placed; ++d)
                if (DockGetPosition(d) == side) { Dock_UpdateDockID(m_view->Ident(), d); placed = true; }
            if (placed) SetExtState(host::Section(), key.c_str(), "1", true);
            else
            {
                static const char* const kSides[] = { "bottom", "left", "top", "right" };
                const char* sideName = side < 4 ? kSides[side] : "floating";
                Log("%s: no docker on the %s yet. Right-click the \"%s\" tab > "
                    "Docker position > %s (REAPER remembers it).\n", host::Name(), sideName, m_view->Title(), sideName);
            }
        }
    }
    DockWindowAddEx(m_hwnd, m_view->Title(), m_view->Ident(), true);
    DockWindowActivate(m_hwnd);
    ShowWindow(m_hwnd, SW_SHOWNA);   // au cas où le docker ne l'aurait pas rendue visible
    SetTimer(m_hwnd, kTimerId, kTimerMs, nullptr);
    Render(true);
    // Fenêtre laissée en plein écran : on la remet en plein écran, sur le même écran
    const std::string fsKey = std::string(m_view->Ident()) + "_fullscreen";
    if (const char* fs = GetExtState(host::Section(), fsKey.c_str()); fs && fs[0] == '1') SetFullscreen(true);
    return true;
}

// Position et taille d'une fenêtre autonome (Hub...), relues à la prochaine ouverture
void DockWindow::SaveStandaloneRect()
{
    if (!m_hwnd) return;
#ifdef _WIN32
    WINDOWPLACEMENT wpl{};
    wpl.length = sizeof(wpl);
    if (!GetWindowPlacement(m_hwnd, &wpl)) return;
    const RECT& r = wpl.rcNormalPosition;
#else
    RECT r{};   // macOS : pas de position « normale » distincte (fenêtre jamais agrandie par Windows)
    if (!GetWindowRect(m_hwnd, &r)) return;
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%ld %ld %ld %ld", (long)r.left, (long)r.top, (long)r.right, (long)r.bottom);
    SetExtState(host::Section(), (std::string(m_view->Ident()) + "_rect").c_str(), buf, true);
}

void DockWindow::Close(bool persist)
{
    if (m_hwnd) crash::Note("close %s", m_view->Ident());
    if (!m_hwnd || m_closing) return;
    const bool popup = m_view->IsFloatingPopup();
    if (persist && !popup) SetExtState(host::Section(), m_view->Ident(), "0", true);
    m_closing = true;
    HWND h = m_hwnd;
    const bool standalone = m_view->IsStandalone();
    if (standalone) SaveStandaloneRect();
    if (!m_view->IsOverlay() && !m_fullscreen && !popup && !standalone) DockWindowRemove(h);
    m_fullscreen = false;
    m_view->SetFullscreenState(false);
    DestroyWindow(h);          // WM_DESTROY -> DestroyResources()
    m_closing = false;
}

void DockWindow::RecoverDevice()
{
#ifndef _WIN32
    // macOS : Metal ne perd pas son device comme D3D11 (pilote réinstallé...) ; rien à refaire
    s_deviceLost = false;
#else
    static bool busy = false;
    // Jamais au milieu de la frame d'une fenêtre (on libérerait ce qu'elle utilise) : s_deviceLost
    // reste vrai et Render réessaiera hors de toute frame. Idem si la recréation échoue.
    s_deviceLost = true;
    if (busy || s_renderDepth > 0) return;
    busy = true;
    s_lastRecoverTry = GetTickCount();
    // 1. Tout ce qui dépend de l'ancien device est libéré (backends ImGui, swap chains).
    //    m_dx11 : un backend n'est arrêté qu'une fois (un second Shutdown plantait à la fermeture)
    for (DockWindow* w : s_all)
        if (w->m_ctx)
        {
            ContextScope scope(w->m_ctx);
            if (w->m_dx11) ImGui_ImplDX11_Shutdown();
            w->m_dx11 = false;
            w->m_surface.Destroy();
        }
    // 2. Nouveau device, puis ressources de chaque fenêtre (police : refaite au prochain NewFrame)
    d3d::Shutdown();
    if (!d3d::Init()) { Log("%s: Direct3D 11 could not be recreated (will retry)\n", host::Name()); busy = false; return; }
    s_deviceLost = false;
    for (DockWindow* w : s_all)
        if (w->m_ctx && w->m_hwnd)
        {
            ContextScope scope(w->m_ctx);
            w->m_dx11 = ImGui_ImplDX11_Init(d3d::Device(), d3d::Context());
            if (!w->m_dx11 || !w->m_surface.Create(w->m_hwnd))
            {
                Log("%s: could not recreate a swap chain (will retry)\n", host::Name());
                s_deviceLost = true;   // tout sera refait à la prochaine tentative
            }
            w->m_forceNext = true;
        }
    busy = false;
#endif
}

void DockWindow::DestroyResources()
{
    m_view->OnClose();
    m_view->Attach(nullptr, {});
    if (m_hwnd) KillTimer(m_hwnd, kTimerId);
    if (m_ctx)
    {
        {
            ContextScope scope(m_ctx);
#ifdef _WIN32
            if (m_dx11) ImGui_ImplDX11_Shutdown();   // déjà arrêté si la recréation du device a échoué
            m_dx11 = false;
            ImGui_ImplWin32_Shutdown();
#else
            if (m_dx11) metal::ImGuiShutdown();
            m_dx11 = false;
            ImGui::GetIO().BackendPlatformName = nullptr;
#endif
        }
        ImGui::DestroyContext(m_ctx);
        m_ctx = nullptr;
    }
    m_surface.Destroy();
    s_all.erase(std::remove(s_all.begin(), s_all.end(), this), s_all.end());
#ifdef _WIN32
    if (g_foregroundHook && std::none_of(s_all.begin(), s_all.end(),
                                         [](DockWindow* w) { return w->GetView().IsStandalone() && w->GetView().StaysAboveViews(); }))
    {
        UnhookWinEvent(g_foregroundHook);
        g_foregroundHook = nullptr;
    }
#endif
    m_hwnd = nullptr;
    m_scale = 0.f;
}

bool DockWindow::WantsTextInput() const
{
    if (!m_ctx) return false;
    ContextScope scope(m_ctx);
    return ImGui::GetIO().WantTextInput;
}

void DockWindow::ApplyScale(float scale)
{
    if (!m_ctx) return;
    const unsigned gen = theme::Generation();
#ifdef _WIN32
    if (scale == m_scale && gen == m_themeGen) return;
    ContextScope scope(m_ctx);
    if (scale != m_scale)
    {
        theme::LoadFonts(ImGui::GetIO(), scale);
        ImGui_ImplDX11_InvalidateDeviceObjects();   // l'atlas de polices sera re-uploadé au prochain NewFrame
    }
#else
    // macOS : polices dessinées à la résolution de l'écran (Retina : x2) puis ramenées en points
    // (FontGlobalScale), sinon le texte serait flou
    const float backing = m_hwnd ? metal::BackingScale(m_hwnd) : 1.f;
    if (scale == m_scale && gen == m_themeGen && backing == m_macBacking) return;
    ContextScope scope(m_ctx);
    if (scale != m_scale || backing != m_macBacking)
    {
        theme::LoadFonts(ImGui::GetIO(), scale * backing);
        ImGui::GetIO().FontGlobalScale = 1.f / backing;
        if (m_dx11) metal::ImGuiInvalidate();   // l'atlas de polices sera re-uploadé au prochain NewFrame
        m_macBacking = backing;
    }
#endif
    m_scale = scale;
    m_themeGen = gen;
    theme::ApplyStyle(ImGui::GetStyle(), scale);   // couleurs du thème (fenêtre Settings)
}

void DockWindow::RenderNow() { Render(true); }

// Région de la fenêtre = zone cliente moins les trous demandés par la vue. Le swap chain en mode
// « blt » (DXGI_SWAP_EFFECT_DISCARD) respecte la région, et REAPER se redessine dans les trous.
void DockWindow::ApplyHoles()
{
#ifndef _WIN32
    // macOS : masque de la couche Metal (transparente dans les trous) ; la souris y traverse
    // (EnablePassThrough, WM_NCHITTEST -> HTTRANSPARENT)
    static const std::vector<RECT> none;
    const std::vector<RECT>* wh = m_view->Holes();
    const std::vector<RECT>* ws = m_view->Solids();
    const std::vector<RECT>& h = wh ? *wh : none;
    const std::vector<RECT>& so = ws ? *ws : none;
    auto same = [](const std::vector<RECT>& a, const std::vector<RECT>& b) {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(RECT)) == 0);
    };
    if (same(h, m_holes) && same(so, m_solids)) return;
    m_holes = h;
    m_solids = so;
    m_surface.SetHoles(h.data(), (int)h.size(), so.data(), (int)so.size());
#else
    static const std::vector<RECT> none;
    const std::vector<RECT>* wh = m_view->Holes();
    const std::vector<RECT>* ws = m_view->Solids();
    const std::vector<RECT>& h = wh ? *wh : none;
    const std::vector<RECT>& so = ws ? *ws : none;
    auto same = [](const std::vector<RECT>& a, const std::vector<RECT>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].left != b[i].left || a[i].top != b[i].top || a[i].right != b[i].right || a[i].bottom != b[i].bottom) return false;
        return true;
    };
    // La région est taillée à la taille de la fenêtre : si la fenêtre grandit (dockers qui se
    // placent au démarrage...), il faut la refaire, sinon la partie ajoutée laisse voir REAPER dessous.
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const bool resized = rc.right != m_rgnW || rc.bottom != m_rgnH;
    if (!resized && same(h, m_holes) && same(so, m_solids)) return;
    m_holes = h;
    m_solids = so;
    m_rgnW = (int)rc.right; m_rgnH = (int)rc.bottom;
    if (h.empty()) { SetWindowRgn(m_hwnd, nullptr, TRUE); return; }
    HRGN rgn = CreateRectRgn(0, 0, rc.right, rc.bottom);
    for (const RECT& r : h)
    {
        HRGN hole = CreateRectRgn(r.left, r.top, r.right, r.bottom);
        CombineRgn(rgn, rgn, hole, RGN_DIFF);
        DeleteObject(hole);
    }
    for (const RECT& r : so)   // un menu par-dessus un trou reste visible (et cliquable)
    {
        HRGN keep = CreateRectRgn(r.left, r.top, r.right, r.bottom);
        CombineRgn(rgn, rgn, keep, RGN_OR);
        DeleteObject(keep);
    }
    SetWindowRgn(m_hwnd, rgn, TRUE);   // la région appartient désormais au système
#endif
}

void DockWindow::Render(bool force)
{
    // GPU perdu et recréation ratée : nouvelle tentative au plus une fois par seconde, hors de toute
    // frame (sinon les fenêtres restaient noires jusqu'au redémarrage de REAPER)
#ifdef _WIN32
    if (s_deviceLost && s_renderDepth == 0 && !m_inRender && GetTickCount() - s_lastRecoverTry >= 1000)
        RecoverDevice();
    // Redimensionnement raté (cible encore utilisée) : refait maintenant
    if (!m_inRender && m_hwnd && m_surface.swapChain && m_surface.width == 0)
    {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        m_surface.Resize((UINT)std::max<LONG>(1, rc.right), (UINT)std::max<LONG>(1, rc.bottom));
    }
    if (m_inRender || !m_hwnd || !m_ctx || !m_surface.rtv || !IsWindowVisible(m_hwnd)) return;
#else
    if (m_inRender || !m_hwnd || !m_ctx || !m_surface.Ready() || !IsWindowVisible(m_hwnd)) return;
#endif
    // REAPER réduit dans la barre des tâches (ou notre fenêtre) : rien n'est visible, on ne dessine pas
    if (IsIconic(m_hwnd) || IsIconic(GetAncestor(m_hwnd, GA_ROOTOWNER))) { m_wasIconic = true; return; }
    if (m_wasIconic)
    {
        // REAPER rouvert : Windows réaffiche ses fenêtres flottantes dans un autre ordre (une fenêtre
        // Actions cachée derrière le mixer en plein écran passait devant) ; la nôtre reprend sa place
        m_wasIconic = false;
        if (m_fullscreen) SetWindowPos(m_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        m_forceNext = true;
    }
    // Projet en cours de chargement / sauvegarde : REAPER peut nous faire redessiner au milieu
    // (redimensionnements, boîtes de dialogue, plugins qui s'ouvrent) alors que pistes et items ne
    // sont pas encore cohérents. On attend la fin.
    if (GetCurrentProjectInLoadSave())
    {
        if (!m_loadNoted) crash::Note("render paused: project load/save (%s)", m_view->Ident());
        m_loadNoted = true;
        return;
    }
    if (m_loadNoted) { crash::Note("render resumed (%s)", m_view->Ident()); m_loadNoted = false; }

    const DWORD now = GetTickCount();
    const unsigned long long gen = host::Generation();
    const bool active = (now - m_lastInputTick) < kActiveMs;
    const bool changed = gen != m_lastGeneration || theme::Generation() != m_themeGen || m_forceNext;
    m_forceNext = false;
    {
        // IsAnimating / NeedsRender peuvent lire ImGui (ex. ImGui::GetTime) : avec NOTRE contexte.
        // Sinon le contexte courant est celui d'une autre fenêtre, ou aucun (fenêtre fermée juste
        // avant : DestroyContext remet le contexte courant à nul) -> crash.
        ContextScope check(m_ctx);
        // NeedsRender toujours appelé : certaines vues y font un suivi nécessaire (focus de
        // l'Inspector, fin des aperçus MIDI), qui ne doit pas s'arrêter pendant la lecture
        bool needs = false;
        { RVF_PROF("win.needsrender"); needs = m_view->NeedsRender(); }
        if (!force)
        {
            // Animation (lecture : vu-mètres, curseur) : une image par image de l'écran (~60/s). Un changement
            // de REAPER est toujours dessiné tout de suite.
            const bool animating = m_view->IsAnimating();
            if (animating) ScreenPace().Want(s_inst, &PaceAll);
            if (!changed && !needs)
            {
                if (animating && ScreenPace().Alive())
                {
                    if (!ScreenPace().InTick() || NowMs() - m_lastDrawMs < 8.0) return;   // déjà dessinée pour cette image
                }
                else if (!active)
                {
                    if (animating)
                    {
                        // Pas encore de cadence : échéances toutes les 33 ms ; le timer passe toutes les
                        // ~25 ms, on dessine au premier passage proche de l'échéance (~30 images/s, sans dérive)
                        const double t = NowMs();
                        if (t < m_nextAnimMs - 10.0) return;
                        m_nextAnimMs = t > m_nextAnimMs + kAnimMs ? t + kAnimMs : m_nextAnimMs + kAnimMs;   // en retard (pause) : on repart de maintenant
                    }
                    else if (ScreenPace().InTick() || (now - m_lastRenderTick) < kIdleMs)
                        return;   // rien à redessiner : on laisse le CPU à l'audio
                }
                else if (ScreenPace().InTick()) return;   // vue non animée : son timer suffit
            }
        }
    }
    m_lastDrawMs = NowMs();
    m_lastGeneration = gen;
    m_lastRenderTick = now;

    m_inRender = true;
    ++s_renderDepth;   // une fenêtre ouverte pendant ce dessin rend « à l'intérieur » de celui-ci
    LARGE_INTEGER qf, q0;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);
    crash::Phase phase(m_view->Ident());
    UpdateOverlayPosition();
    ApplyScale(DpiScaleFor(m_hwnd) * host::UiScale() * m_view->ScaleFactor());   // DPI ou taille d'interface changée
    ContextScope scope(m_ctx);
    ResyncLostInput();
    {
        RVF_PROF("win.newframe");
#ifdef _WIN32
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
#else
        if (!m_surface.BeginFrame())   // pas d'image disponible (fenêtre cachée...) : prochain tick
        {
            m_inRender = false;
            --s_renderDepth;
            m_forceNext = true;
            return;
        }
        MacNewFrame();
#endif
    }
    {
        // Les touches vont à REAPER (raccourcis) : ImGui ne voit pas Ctrl / Alt / Shift appuyés.
        // On les relit à chaque image (Ctrl+clic, Alt+clic... sur nos boutons).
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl,  (GetKeyState(VK_CONTROL) & 0x8000) != 0);
        io.AddKeyEvent(ImGuiMod_Shift, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        io.AddKeyEvent(ImGuiMod_Alt,   (GetKeyState(VK_MENU) & 0x8000) != 0);
    }
    ImGui::NewFrame();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    const float pad = m_view->Padding() * m_scale;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(3);
    { RVF_PROF("win.draw"); m_view->Draw(m_scale); }
    ImGui::End();

    { RVF_PROF("win.imgui_render"); ImGui::Render(); }
    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    const float clear[4] = { bg.x, bg.y, bg.z, 1.f };
#ifndef _WIN32
    m_surface.EndFrame(ImGui::GetDrawData(), clear);
    if (m_view->IsOverlay()) ApplyHoles();   // trous changés sans redimensionnement (lane d'automation ouverte...)
    m_inRender = false;
    --s_renderDepth;
#else
    auto* ctx = d3d::Context();
    ctx->OMSetRenderTargets(1, &m_surface.rtv, nullptr);
    ctx->ClearRenderTargetView(m_surface.rtv, clear);
    { RVF_PROF("win.gpu_submit"); ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData()); }

    // Present(0) : JAMAIS de vsync ici. On est sur le thread UI de REAPER ;
    // attendre la synchro verticale (x fenêtres) ralentirait toute l'interface.
    HRESULT presented = S_OK;
    { RVF_PROF("win.present"); presented = m_surface.swapChain->Present(0, 0); }
    if (m_view->IsOverlay()) { RVF_PROF("win.holes"); ApplyHoles(); }
    m_inRender = false;
    --s_renderDepth;
    if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET)
    {
        crash::Note("d3d: device lost (0x%08X), recreating", (unsigned)presented);
        deferred::Post([] { RecoverDevice(); });   // après la frame : toutes les fenêtres sont refaites
        m_forceNext = true;
    }
#endif
    {
        LARGE_INTEGER q1;
        QueryPerformanceCounter(&q1);
        const double ms = double(q1.QuadPart - q0.QuadPart) * 1000.0 / double(qf.QuadPart);
        if (!m_stats.since) m_stats.since = now;
        ++m_stats.frames;
        m_stats.totalMs += ms;
        m_stats.maxMs = std::max(m_stats.maxMs, ms);
    }

    // Changements de structure demandés pendant la frame (supprimer des pistes...) : maintenant,
    // la frame est finie. Puis on redessine aussitôt avec l'état à jour.
    // Jamais de rendu récursif ici (une action qui en reposte une à chaque image faisait déborder
    // la pile) : on redessine simplement au prochain tick du timer.
    // Rendu imbriqué (fenêtre ouverte pendant le dessin d'une autre : sélecteur de plugins depuis la
    // MixConsole) : la file n'est PAS exécutée au milieu de la frame de l'autre fenêtre ; le rendu le
    // plus externe la videra à la fin de la sienne.
    if (s_renderDepth == 0) { if (deferred::Run()) m_forceNext = true; }
    else if (!deferred::Queue().empty()) m_forceNext = true;
    if (const int req = m_view->TakeFullscreenRequest()) SetFullscreen(req == 1);
    if (m_view->TakeCloseRequest() && m_hwnd) PostMessage(m_hwnd, WM_CLOSE, 0, 0);   // pas pendant le rendu
}

// Plein écran : la fenêtre quitte le docker et devient une fenêtre sans cadre (appartenant à la
// fenêtre principale de REAPER, donc au-dessus d'elle) couvrant la zone de travail de son écran.
// Au retour, elle reprend sa place dans le docker (mémorisée par REAPER via Ident()).
void DockWindow::SetFullscreen(bool on)
{
    if (!m_hwnd || m_view->IsOverlay() || on == m_fullscreen) return;
    if (on)
    {
        // Écran : celui de la fenêtre ; à la réouverture, celui du dernier plein écran (mémorisé)
        const std::string monKey = std::string(m_view->Ident()) + "_fullscreen_rect";
        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        long sl = 0, st = 0, sr = 0, sb = 0;   // RECT : long sous Windows, int sous macOS (SWELL)
        if (const char* r = GetExtState(host::Section(), monKey.c_str()); r && *r && !m_fullscreenRestored &&
            std::sscanf(r, "%ld %ld %ld %ld", &sl, &st, &sr, &sb) == 4)
        {
            const RECT saved{ (LONG)sl, (LONG)st, (LONG)sr, (LONG)sb };
            mon = MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST);
        }
        m_fullscreenRestored = true;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfo(mon, &mi)) return;
        const RECT rc = mi.rcWork;
        char rbuf[64];
        std::snprintf(rbuf, sizeof(rbuf), "%ld %ld %ld %ld", (long)rc.left, (long)rc.top, (long)rc.right, (long)rc.bottom);
        SetExtState(host::Section(), monKey.c_str(), rbuf, true);
        DockWindowRemove(m_hwnd);
        SetParent(m_hwnd, nullptr);
#ifdef _WIN32
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
        SetWindowLongPtr(m_hwnd, GWLP_HWNDPARENT, (LONG_PTR)GetMainHwnd());   // propriétaire
#else
        // macOS : SetParent(nullptr) de SWELL fait de la vue une fenêtre Cocoa à elle (titrée), posée
        // sur la zone utile de l'écran (barre de menus et Dock exclus)
        SetWindowText(m_hwnd, m_view->Title());
#endif
        SetWindowPos(m_hwnd, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetFocus(m_hwnd);
    }
    else
    {
        ShowWindow(m_hwnd, SW_HIDE);
#ifdef _WIN32
        SetWindowLongPtr(m_hwnd, GWLP_HWNDPARENT, 0);
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
#endif
        SetParent(m_hwnd, GetMainHwnd());   // macOS : SWELL referme la fenêtre Cocoa devenue inutile
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        DockWindowAddEx(m_hwnd, m_view->Title(), m_view->Ident(), true);
        DockWindowActivate(m_hwnd);
        ShowWindow(m_hwnd, SW_SHOWNA);
    }
    m_fullscreen = on;
    m_view->SetFullscreenState(on);
    m_forceNext = true;
    // Retenu pour le prochain lancement (une fermeture de REAPER ne passe pas par ici)
    SetExtState(host::Section(), (std::string(m_view->Ident()) + "_fullscreen").c_str(), on ? "1" : "0", true);
}

// Overlay : suit le rectangle voulu par la vue (redimensionnement de REAPER, dockers...)
// et reste au-dessus des fenêtres natives qu'il recouvre.
void DockWindow::UpdateOverlayPosition()
{
    if (!m_view->IsOverlay()) return;
    RECT want{};
    if (!m_view->OverlayRect(&want)) return;
    RECT cur{};
    GetWindowRect(m_hwnd, &cur);
    MapWindowPoints(nullptr, GetParent(m_hwnd), (POINT*)&cur, 2);
    const bool moved = std::memcmp(&cur, &want, sizeof(RECT)) != 0;
    const bool covered = GetWindow(m_hwnd, GW_HWNDPREV) != nullptr;   // une fenêtre native est passée devant
    if (moved || covered)
        SetWindowPos(m_hwnd, HWND_TOP, want.left, want.top, std::max<LONG>(1, want.right - want.left),
                     std::max<LONG>(1, want.bottom - want.top), SWP_NOACTIVATE | (moved ? 0 : SWP_NOMOVE | SWP_NOSIZE));
}

// Filet de sécurité : REAPER (docker, raccourcis) peut intercepter un relâchement de
// bouton ou de touche avant qu'il n'arrive à notre fenêtre. ImGui croirait alors le
// bouton encore enfoncé et ignorerait les clics suivants. On compare avec l'état réel.
void DockWindow::ResyncLostInput()
{
    ImGuiIO& io = ImGui::GetIO();
    const bool swap = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const int vk[3] = { swap ? VK_RBUTTON : VK_LBUTTON, swap ? VK_LBUTTON : VK_RBUTTON, VK_MBUTTON };
    for (int b = 0; b < 3; ++b)
        if (io.MouseDown[b] && !(GetAsyncKeyState(vk[b]) & 0x8000))
            io.AddMouseButtonEvent(b, false);

    struct { ImGuiKey key; int vk; } keys[] = {
        { ImGuiKey_Enter, VK_RETURN }, { ImGuiKey_KeypadEnter, VK_RETURN }, { ImGuiKey_Escape, VK_ESCAPE },
        { ImGuiKey_Tab, VK_TAB }, { ImGuiKey_Space, VK_SPACE }, { ImGuiKey_Backspace, VK_BACK },
        { ImGuiKey_Delete, VK_DELETE }, { ImGuiKey_LeftArrow, VK_LEFT }, { ImGuiKey_RightArrow, VK_RIGHT },
        { ImGuiKey_UpArrow, VK_UP }, { ImGuiKey_DownArrow, VK_DOWN },
    };
    for (auto& k : keys)
        if (ImGui::IsKeyDown(k.key) && !(GetAsyncKeyState(k.vk) & 0x8000))
            io.AddKeyEvent(k.key, false);
}

#ifndef _WIN32
// macOS : procédure du dialogue SWELL. WM_INITDIALOG apporte la fenêtre (comme WM_NCCREATE).
INT_PTR DockWindow::MacDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{

    if (msg == WM_INITDIALOG)
    {
        auto* self = reinterpret_cast<DockWindow*>(lp);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->m_hwnd = hwnd;
        return 0;
    }
    auto* self = reinterpret_cast<DockWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    if (!self || !self->m_hwnd) return 0;
    // Point écran de SWELL (y vers le haut) -> nos coordonnées (WinCompat.h). La molette garde le sien :
    // elle n'est lue que pour être renvoyée telle quelle à une fenêtre de REAPER.
    if (msg == WM_NCHITTEST || (msg == WM_CONTEXTMENU && lp != -1)) lp = rvf::mac::FlipScreenLParam(lp);
    const LRESULT r = self->HandleMessage(msg, wp, lp);
    // Test de zone : le DefWindowProc de SWELL ne répond pas HTCLIENT pour notre vue, les clics devenaient
    // alors des messages de cadre (WM_NCLBUTTONDOWN...) jamais vus par ImGui. Seul le passage à REAPER
    // (HTTRANSPARENT, vues posées sur l'arrange) est gardé.
    if (msg == WM_NCHITTEST)
    {
        return r == HTTRANSPARENT ? HTTRANSPARENT : HTCLIENT;
    }
    // Touches : REAPER a déjà choisi (TranslateAccel, -1) de nous les donner ; on les garde
    if (msg == WM_KEYDOWN || msg == WM_KEYUP) return 1;
    return (INT_PTR)r;
}

namespace {
ImGuiKey VkToImGuiKey(int vk)
{
    if (vk >= 'A' && vk <= 'Z') return (ImGuiKey)(ImGuiKey_A + (vk - 'A'));
    if (vk >= 'a' && vk <= 'z') return (ImGuiKey)(ImGuiKey_A + (vk - 'a'));
    if (vk >= '0' && vk <= '9') return (ImGuiKey)(ImGuiKey_0 + (vk - '0'));
    if (vk >= VK_F1 && vk <= VK_F12) return (ImGuiKey)(ImGuiKey_F1 + (vk - VK_F1));
    switch (vk)
    {
    case VK_TAB: return ImGuiKey_Tab;
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown;
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_INSERT: return ImGuiKey_Insert;
    case VK_DELETE: return ImGuiKey_Delete;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ImGuiKey_Enter;
    case VK_ESCAPE: return ImGuiKey_Escape;
    default: return ImGuiKey_None;
    }
}
}

// macOS : messages SWELL -> événements ImGui (rôle de ImGui_ImplWin32_WndProcHandler). Coordonnées de la
// souris : clientes (SWELL) ; molette : HIWORD(wp) = delta Cocoa x 60 ; touches : wp = code (touche
// virtuelle si FVIRTKEY, sinon le caractère), lp = FVIRTKEY | FSHIFT | FCONTROL | FALT.
bool DockWindow::MacInput(UINT msg, WPARAM wp, LPARAM lp)
{
    ImGuiIO& io = ImGui::GetIO();
    auto button = [&](int b, bool down) {
        if (down && !ImGui::IsAnyMouseDown() && GetCapture() == nullptr) SetCapture(m_hwnd);
        io.AddMousePosEvent((float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
        io.AddMouseButtonEvent(b, down);
        if (!down && !ImGui::IsAnyMouseDown() && GetCapture() == m_hwnd) ReleaseCapture();
    };
    switch (msg)
    {
    case WM_MOUSEMOVE:
        io.AddMousePosEvent((float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
        return false;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: button(0, true); return false;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: button(1, true); return false;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: button(2, true); return false;
    case WM_LBUTTONUP: button(0, false); return false;
    case WM_RBUTTONUP: button(1, false); return false;
    case WM_MBUTTONUP: button(2, false); return false;
    case WM_MOUSEWHEEL:
        io.AddMouseWheelEvent(0.f, (float)(short)HIWORD(wp) / 60.f);
        return false;
    case WM_MOUSEHWHEEL:
        io.AddMouseWheelEvent((float)(short)HIWORD(wp) / 60.f, 0.f);
        return false;
    case WM_KEYDOWN: case WM_KEYUP:
    {
        const bool down = msg == WM_KEYDOWN;
        const int code = (int)wp;
        const ImGuiKey key = VkToImGuiKey(code);
        if (key != ImGuiKey_None) io.AddKeyEvent(key, down);
        // Caractère tapé (pas une touche virtuelle, ni un raccourci Cmd)
        if (down && !(lp & FVIRTKEY) && !(lp & FCONTROL) && code >= 32 && code != 127) io.AddInputCharacter((unsigned)code);
        return false;
    }
    case WM_SETFOCUS:  io.AddFocusEvent(true);  return false;
    case WM_KILLFOCUS: io.AddFocusEvent(false); return false;
    case WM_SETCURSOR:
    {
        if (LOWORD(lp) != HTCLIENT) return false;
        const char* id = IDC_ARROW;
        switch (ImGui::GetMouseCursor())
        {
        case ImGuiMouseCursor_TextInput:  id = IDC_IBEAM; break;
        case ImGuiMouseCursor_ResizeAll:  id = IDC_SIZEALL; break;
        case ImGuiMouseCursor_ResizeNS:   id = IDC_SIZENS; break;
        case ImGuiMouseCursor_ResizeEW:   id = IDC_SIZEWE; break;
        case ImGuiMouseCursor_ResizeNESW: id = IDC_SIZENESW; break;
        case ImGuiMouseCursor_ResizeNWSE: id = IDC_SIZENWSE; break;
        case ImGuiMouseCursor_Hand:       id = IDC_HAND; break;
        case ImGuiMouseCursor_NotAllowed: id = IDC_NO; break;
        default: break;
        }
        SetCursor(LoadCursor(nullptr, id));
        return true;
    }
    default:
        return false;
    }
}

// macOS : début d'image côté plateforme (rôle de ImGui_ImplWin32_NewFrame)
void DockWindow::MacNewFrame()
{
    ImGuiIO& io = ImGui::GetIO();
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    io.DisplaySize = ImVec2((float)std::max<LONG>(1, (long)(rc.right - rc.left)), (float)std::max<LONG>(1, (long)(rc.bottom - rc.top)));
    io.DisplayFramebufferScale = ImVec2(m_surface.backing, m_surface.backing);
    const double now = NowMs() / 1000.0;
    io.DeltaTime = m_macTime > 0.0 ? (float)std::max(1e-4, now - m_macTime) : 1.f / 60.f;
    m_macTime = now;
    // Position de la souris relue à chaque image : SWELL n'envoie WM_MOUSEMOVE qu'au-dessus de la fenêtre
    float mx = 0.f, my = 0.f;
    metal::CursorInView(m_hwnd, &mx, &my);
    const bool inside = mx >= 0.f && my >= 0.f && mx < io.DisplaySize.x && my < io.DisplaySize.y;
    if (inside || ImGui::IsAnyMouseDown())
    {
        // Pas d'événement si rien n'a bougé : il passerait après un clic encore en file d'attente
        if (io.MousePos.x != mx || io.MousePos.y != my) io.AddMousePosEvent(mx, my);
    }
    else if (io.MousePos.x != -FLT_MAX)
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}
#endif

LRESULT CALLBACK DockWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
#ifndef _WIN32
    (void)hwnd; (void)msg; (void)wp; (void)lp;
    return 0;   // macOS : MacDlgProc
#else
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE)
    {
        self = static_cast<DockWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->m_hwnd = hwnd;
    }
    else
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->HandleMessage(msg, wp, lp);
#endif
}

LRESULT DockWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    // Les rappels de la vue ci-dessous (curseur, molette, zones transparentes) peuvent lire ImGui (échelle
    // ui::S()...) : toujours avec NOTRE contexte. Sans cela, ils tombaient sur le contexte courant global,
    // celui d'une autre fenêtre, ou aucun (première fenêtre ouverte puis fermée) : plantage.
    // Curseur propre à la vue (outils de la souris), avant celui d'ImGui
    if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && m_view && m_ctx)
    {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(m_hwnd, &pt);
        HCURSOR c = nullptr;
        { ContextScope cs(m_ctx); c = m_view->CustomCursor(pt); }
        if (c) { SetCursor(c); return TRUE; }
    }
    // Molette et bouton du milieu : renvoyés à la fenêtre native voulue par la vue (défilement, zoom,
    // glisser au bouton du milieu de REAPER, même au-dessus de nos propres zones)
    if (m_view && (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL || msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP || msg == WM_MBUTTONDBLCLK))
    {
        POINT scr{};
        GetCursorPos(&scr);
        POINT cl = scr;
        ScreenToClient(m_hwnd, &cl);
        HWND target = nullptr;
        if (m_ctx) { ContextScope cs(m_ctx); target = m_view->MouseWheelTarget(cl); }
        if (target)
        {
            LPARAM l = lp;   // molette : coordonnées écran ; boutons : coordonnées clientes de la cible
            if (msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) { POINT c = scr; ScreenToClient(target, &c); l = MAKELPARAM(c.x, c.y); }
            // Alt + molette : sans touche fantôme, Windows activerait la barre de menu au relâchement d'Alt
#ifdef _WIN32
            if ((msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) && (GetKeyState(VK_MENU) & 0x8000))
            {
                INPUT in[2] = {};
                in[0].type = in[1].type = INPUT_KEYBOARD;
                in[0].ki.wVk = in[1].ki.wVk = 0xE8;
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, in, sizeof(INPUT));
            }
#endif
            return SendMessage(target, msg, wp, l);
        }
    }
    // Entrées souris/clavier -> ImGui (dans le bon contexte)
    if (m_ctx)
    {
        ContextScope scope(m_ctx);
        // Clic sans mouvement de souris : le backend Win32 ne connaît la position que par WM_MOUSEMOVE, et
        // l'efface sur WM_MOUSELEAVE (par exemple quand une autre fenêtre s'est ouverte ou activée). Notre
        // fenêtre est une fenêtre enfant : le backend ne relit jamais le curseur lui-même. Sans cela, un
        // second clic au même endroit (rouvrir / fermer Settings depuis la Toolbar) tombait dans le vide.
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK ||
            msg == WM_LBUTTONUP || msg == WM_RBUTTONUP)
        {
            const ImVec2 mp((float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
            ImGuiIO& io = ImGui::GetIO();
            if (io.MousePos.x != mp.x || io.MousePos.y != mp.y)
            {
                io.AddMousePosEvent(mp.x, mp.y);
                // Une image d'abord pour la position (survol), puis le bouton à l'image suivante
                // (ImGui ne traite pas un déplacement et un bouton dans la même image)
                Render(true);
            }
        }
        // Glisser-déposer ImGui en cours (pistes...), bouton toujours enfoncé : une perte de focus est
        // ignorée. REAPER prend le focus quand on fait défiler sa vue (défilement automatique au glisser) ;
        // ImGui relâchait alors la souris de lui-même et le glisser s'arrêtait après quelques pixels.
        const int vkLeft = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        if (msg == WM_KILLFOCUS && ImGui::GetDragDropPayload() && (GetAsyncKeyState(vkLeft) & 0x8000))
            return DefWindowProcW(m_hwnd, msg, wp, lp);
#ifdef _WIN32
        if (ImGui_ImplWin32_WndProcHandler(m_hwnd, msg, wp, lp))
#else
        if (MacInput(msg, wp, lp))
#endif
        {
            m_lastInputTick = GetTickCount();
            return 1;
        }
    }

    switch (msg)
    {
    case WM_MOUSEMOVE: case WM_MOUSELEAVE:
        m_lastInputTick = GetTickCount();   // le timer prend le relais (~60 fps)
        return 0;

    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR:
        m_lastInputTick = GetTickCount();
        // Alt + molette (zooms) : au relâchement d'Alt, Windows croirait à un « Alt seul » et
        // activerait la barre de menu de REAPER, qui mangerait le clic suivant (glisser au bouton du
        // milieu sans effet). Une touche virtuelle non attribuée (0xE8) pendant qu'Alt est enfoncé
        // l'en empêche.
#ifdef _WIN32
        if ((msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) && (GetKeyState(VK_MENU) & 0x8000))
        {
            INPUT in[2] = {};
            in[0].type = in[1].type = INPUT_KEYBOARD;
            in[0].ki.wVk = in[1].ki.wVk = 0xE8;
            in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
        }
#endif
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN) SetFocus(m_hwnd);
        Render(true);   // clic / touche : réaction immédiate, sans attendre le timer
        return 0;

    case WM_TIMER:
        if (wp == kTimerId) { UpdateOverlayPosition(); Render(false); }
        return 0;

    case WM_SIZE:
#ifdef _WIN32
        m_surface.Resize(LOWORD(lp), HIWORD(lp));
#else
    {
        RECT rc{};   // macOS : SWELL n'envoie pas la taille dans lp
        GetClientRect(m_hwnd, &rc);
        m_surface.Resize((UINT)std::max<LONG>(1, (long)rc.right), (UINT)std::max<LONG>(1, (long)rc.bottom));
    }
#endif
        if (m_view->IsOverlay()) ApplyHoles();   // région à la nouvelle taille
        Render(true);
        return 0;

#ifdef _WIN32
    case WM_DPICHANGED:
    case WM_PARENTNOTIFY:
#endif
    case WM_SHOWWINDOW:
        ApplyScale(DpiScaleFor(m_hwnd) * host::UiScale() * m_view->ScaleFactor());
        Render(true);
        break;

    case WM_NCHITTEST:
    {
        POINT pt{ (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(m_hwnd, &pt);
        bool through = false;
        if (m_ctx) { ContextScope cs(m_ctx); through = m_view->PassThrough(pt); }
        else through = m_view->PassThrough(pt);   // fenêtre pas encore prête : comme avant
        if (through) return HTTRANSPARENT;   // la souris va à REAPER, dessous
        break;
    }

    case WM_ERASEBKGND:
        return 1;   // pas de flash blanc : D3D repeint tout

    case WM_PAINT:
    {
        PAINTSTRUCT ps; BeginPaint(m_hwnd, &ps); EndPaint(m_hwnd, &ps);
        Render(true);
        return 0;
    }

#ifdef _WIN32
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
#endif

    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) { Close(); return 0; }
        break;

    case WM_ACTIVATE:  // fenêtre flottante : un clic ailleurs la ferme, comme un menu
        if (m_view->IsFloatingPopup() && LOWORD(wp) == WA_INACTIVE && !m_closing) PostMessage(m_hwnd, WM_CLOSE, 0, 0);
        break;

#ifdef _WIN32
    case WM_EXITSIZEMOVE:   // fenêtre autonome déplacée / redimensionnée : position gardée tout de suite
        if (m_view->IsStandalone() && !m_view->IsFloatingPopup()) SaveStandaloneRect();
        break;
#endif

    case WM_CLOSE:     // fermeture depuis le menu du docker
        Close();
        return 0;

    case WM_DESTROY:
        DestroyResources();
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

} // namespace rvf
