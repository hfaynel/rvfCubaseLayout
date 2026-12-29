#include "platform/ReaperWindows.h"
#include "core/ReaperApi.h"

#include <commctrl.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace rvf::rw {

namespace {
HWND g_arrange = nullptr, g_tcp = nullptr, g_ruler = nullptr;
std::function<void()> g_onChange;
bool g_inCallback = false;
constexpr UINT_PTR kSubclassId = 0x52564653;   // 'RVFS'

struct FindCtx { const char* cls; HWND found; };
BOOL CALLBACK FindClassProc(HWND h, LPARAM lp)
{
    auto* ctx = (FindCtx*)lp;
    char cls[64] = {};
    GetClassNameA(h, cls, sizeof(cls));
    if (std::strcmp(cls, ctx->cls) == 0 && GetParent(h) == GetMainHwnd()) { ctx->found = h; return FALSE; }
    return TRUE;
}
HWND FindChildByClass(const char* cls)
{
    FindCtx ctx{ cls, nullptr };
    EnumChildWindows(GetMainHwnd(), FindClassProc, (LPARAM)&ctx);
    if (!ctx.found)   // pas enfant direct : on accepte n'importe quel niveau
    {
        struct Any { const char* cls; HWND found; } any{ cls, nullptr };
        EnumChildWindows(GetMainHwnd(), [](HWND h, LPARAM lp) -> BOOL {
            auto* a = (Any*)lp;
            char c[64] = {};
            GetClassNameA(h, c, sizeof(c));
            if (std::strcmp(c, a->cls) == 0) { a->found = h; return FALSE; }
            return TRUE; }, (LPARAM)&any);
        ctx.found = any.found;
    }
    return ctx.found;
}

struct SavedStyle { HWND h; LONG_PTR style; };
std::vector<SavedStyle> g_saved;   // fenêtres natives dont on a ajouté WS_CLIPSIBLINGS

std::function<void()> g_onPaint;
std::function<bool()> g_cursorHook;
std::function<bool(POINT)> g_dblHook;

LRESULT CALLBACK SubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    // Curseur des outils (Split, Glue...) dans la zone des pistes, à la place de celui de REAPER
    if (msg == WM_SETCURSOR && h == g_arrange && LOWORD(lp) == HTCLIENT && g_cursorHook && g_cursorHook()) return TRUE;
    if (msg == WM_LBUTTONDBLCLK && h == g_arrange && g_dblHook)
    {
        POINT pt{ (short)LOWORD(lp), (short)HIWORD(lp) };
        ClientToScreen(h, &pt);
        if (g_dblHook(pt)) return 0;
    }
    const LRESULT r = DefSubclassProc(h, msg, wp, lp);
    switch (msg)
    {
    case WM_SIZE: case WM_WINDOWPOSCHANGED:   // changement de disposition seulement (pas les repeints)
        if (g_onChange && !g_inCallback)
        {
            g_inCallback = true;
            g_onChange();
            g_inCallback = false;
        }
        break;
    case WM_PAINT:   // REAPER vient de se redessiner (curseur, défilement) : on suit tout de suite
        if (g_onPaint && !g_inCallback && (h == g_ruler || h == g_arrange))
        {
            g_inCallback = true;
            g_onPaint();
            g_inCallback = false;
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, SubclassProc, kSubclassId);
        if (h == g_arrange) g_arrange = nullptr;
        if (h == g_tcp) g_tcp = nullptr;
        if (h == g_ruler) g_ruler = nullptr;
        break;
    }
    return r;
}
} // namespace

HWND Arrange()
{
    if (!g_arrange || !IsWindow(g_arrange)) g_arrange = GetDlgItem(GetMainHwnd(), 1000);   // « trackview »
    return g_arrange;
}

HWND Tcp()
{
    if (!g_tcp || !IsWindow(g_tcp)) g_tcp = FindChildByClass("REAPERTCPDisplay");
    return g_tcp;
}

HWND Ruler()
{
    if (!g_ruler || !IsWindow(g_ruler)) g_ruler = FindChildByClass("REAPERTimeDisplay");
    return g_ruler;
}

bool ArrangeAreaInMain(RECT* out)
{
    HWND main = GetMainHwnd();
    RECT u{};
    bool any = false;
    for (HWND h : { Arrange(), Tcp(), Ruler() })
    {
        if (!h || !IsWindowVisible(h)) continue;
        RECT r{};
        GetWindowRect(h, &r);
        MapWindowPoints(nullptr, main, (POINT*)&r, 2);
        if (!any) { u = r; any = true; }
        else UnionRect(&u, &u, &r);
    }
    if (any) *out = u;
    return any;
}

void SetClipSiblings(bool on, HWND exclude)
{
    if (on)
    {
        // Tous les enfants directs de la fenêtre principale (arrange, TCP, règle, barre d'outils,
        // dockers...) : avec WS_CLIPSIBLINGS, ils ne dessinent plus par-dessus notre vue.
        for (HWND h = GetWindow(GetMainHwnd(), GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
        {
            if (h == exclude) continue;
            if (std::any_of(g_saved.begin(), g_saved.end(), [&](const SavedStyle& v) { return v.h == h; })) continue;
            const LONG_PTR st = GetWindowLongPtr(h, GWL_STYLE);
            if (st & WS_CLIPSIBLINGS) continue;
            g_saved.push_back({ h, st });
            SetWindowLongPtr(h, GWL_STYLE, st | WS_CLIPSIBLINGS);
        }
    }
    else
    {
        // On n'enlève que le bit ajouté (g_saved ne contient que les fenêtres qui ne l'avaient pas) :
        // le reste du style (WS_VISIBLE...) a pu changer depuis, REAPER ayant pu cacher la fenêtre
        for (const SavedStyle& v : g_saved)
            if (IsWindow(v.h))
            {
                SetWindowLongPtr(v.h, GWL_STYLE, GetWindowLongPtr(v.h, GWL_STYLE) & ~(LONG_PTR)WS_CLIPSIBLINGS);
                InvalidateRect(v.h, nullptr, TRUE);   // REAPER redessine ses vues natives
            }
        g_saved.clear();
    }
}

void RepaintArrangeUnclipped()
{
    HWND a = Arrange();
    if (!a || !IsWindowVisible(a)) return;
#ifdef _WIN32
    // REAPER recalcule la place des items compris dans le rectangle à peindre (rcPaint), c'est-à-dire le
    // rectangle qui englobe la partie visible à redessiner. On réduit donc la fenêtre, le temps du repeint, à
    // deux pixels dans des coins opposés : le rectangle couvre toute la zone, mais rien d'autre n'arrive à
    // l'écran (sinon ses pistes clignotent par-dessus notre vue). Ne pas utiliser LockWindowUpdate : rcPaint
    // est alors vide, REAPER ne recalcule rien et les items gardent leur ancienne hauteur (souris perdue).
    RECT wr{}, cr{};
    GetWindowRect(a, &wr);
    GetClientRect(a, &cr);
    if (cr.right < 2 || cr.bottom < 2) return;
    POINT o{ 0, 0 };
    ClientToScreen(a, &o);
    const int x = o.x - wr.left, y = o.y - wr.top;   // région : coordonnées de la fenêtre
    HRGN old = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(a, old) == ERROR) { DeleteObject(old); old = nullptr; }
    HRGN rgn = CreateRectRgn(x, y, x + 1, y + 1);
    HRGN br = CreateRectRgn(x + cr.right - 1, y + cr.bottom - 1, x + cr.right, y + cr.bottom);
    CombineRgn(rgn, rgn, br, RGN_OR);
    DeleteObject(br);
    const bool wasIn = g_inCallback;
    g_inCallback = true;   // SetWindowRgn envoie WM_WINDOWPOSCHANGED : pas un changement de disposition
    if (!SetWindowRgn(a, rgn, FALSE)) DeleteObject(rgn);
#endif
    const LONG_PTR st = GetWindowLongPtr(a, GWL_STYLE);
    if (st & WS_CLIPSIBLINGS) SetWindowLongPtr(a, GWL_STYLE, st & ~WS_CLIPSIBLINGS);
    RedrawWindow(a, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOCHILDREN);
    if (st & WS_CLIPSIBLINGS) SetWindowLongPtr(a, GWL_STYLE, st);
#ifdef _WIN32
    if (!SetWindowRgn(a, old, FALSE) && old) DeleteObject(old);
    g_inCallback = wasIn;
    InvalidateRect(a, nullptr, FALSE);   // trous de notre vue : REAPER les repeint, découpés normalement
#endif
}

bool TrackAreaScreen(RECT* out, bool* fromTcp)
{
    HWND ref = Tcp();
    const bool tcp = ref && IsWindowVisible(ref);
    if (!tcp) ref = Arrange();
    if (!ref) return false;
    RECT rc{};
    GetClientRect(ref, &rc);
    POINT tl{ rc.left, rc.top }, br{ rc.right, rc.bottom };
    ClientToScreen(ref, &tl);
    ClientToScreen(ref, &br);
    *out = RECT{ tl.x, tl.y, br.x, br.y };
    if (fromTcp) *fromTcp = tcp;
    return true;
}

void WatchPaint(std::function<void()> onPaint) { g_onPaint = std::move(onPaint); }

void SetCursorHook(std::function<bool()> hook) { g_cursorHook = std::move(hook); }
void SetDblClickHook(std::function<bool(POINT)> hook) { g_dblHook = std::move(hook); }

void Watch(std::function<void()> onChange)
{
    g_onChange = std::move(onChange);
    if (HWND a = Arrange()) SetWindowSubclass(a, SubclassProc, kSubclassId, 0);
    if (HWND t = Tcp())     SetWindowSubclass(t, SubclassProc, kSubclassId, 0);
    if (HWND r = Ruler())   SetWindowSubclass(r, SubclassProc, kSubclassId, 0);
}

void Unwatch()
{
    g_onChange = nullptr;
    if (g_arrange && IsWindow(g_arrange)) RemoveWindowSubclass(g_arrange, SubclassProc, kSubclassId);
    if (g_tcp && IsWindow(g_tcp))         RemoveWindowSubclass(g_tcp, SubclassProc, kSubclassId);
    if (g_ruler && IsWindow(g_ruler))     RemoveWindowSubclass(g_ruler, SubclassProc, kSubclassId);
}

bool GetNativeRects(NativeRects* out)
{
    *out = NativeRects{};
    if (HWND t = Tcp(); t && IsWindowVisible(t)) { GetWindowRect(t, &out->tcp); out->hasTcp = true; }
    if (HWND r = Ruler(); r && IsWindowVisible(r)) { GetWindowRect(r, &out->ruler); out->hasRuler = true; }
    if (HWND a = Arrange())
    {
        GetWindowRect(a, &out->arrangeWnd);
        RECT c{};
        GetClientRect(a, &c);
        POINT tl{ c.left, c.top }, br{ c.right, c.bottom };
        ClientToScreen(a, &tl);
        ClientToScreen(a, &br);
        out->arrangeClient = RECT{ tl.x, tl.y, br.x, br.y };
        out->hasArrange = true;
    }
    return out->hasArrange;
}

bool ArrangeScrollInfo(int bar, SCROLLINFO* out)
{
    HWND a = Arrange();
    if (!a) return false;
    out->cbSize = sizeof(SCROLLINFO);
    out->fMask = SIF_ALL;
    if (CoolSB_GetScrollInfoFn) return CoolSB_GetScrollInfoFn(a, bar, out) != FALSE;
    return GetScrollInfo(a, bar, out) != FALSE;
}

void SetArrangeScroll(int bar, int pos)
{
    HWND a = Arrange();
    SCROLLINFO si{};
    if (!a || !ArrangeScrollInfo(bar, &si)) return;
    pos = std::clamp(pos, si.nMin, std::max(si.nMin, si.nMax - (int)si.nPage + 1));
    if (pos == si.nPos) return;
    if (CoolSB_SetScrollPosFn) CoolSB_SetScrollPosFn(a, bar, pos, TRUE);
    else SetScrollPos(a, bar, pos, TRUE);
    SendMessage(a, bar == SB_VERT ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, (WORD)pos), 0);
}

int ArrangeClientWidth()
{
    RECT rc{};
    if (HWND a = Arrange()) GetClientRect(a, &rc);
    return std::max<LONG>(1, rc.right - rc.left);
}

POINT ClientOrigin(HWND host)
{
    POINT o{ 0, 0 };
    ClientToScreen(host, &o);
    return o;
}

void ScrollTracks(float wheel, bool ctrl, bool shift, bool alt)
{
    HWND t = Tcp();
    if (t && IsWindowVisible(t))
    {
        // On rejoue la molette au centre de la TCP : REAPER y applique son propre comportement
        // (défilement vertical, Ctrl = hauteur des pistes, etc., selon les préférences).
        RECT rc{};
        GetWindowRect(t, &rc);
        WORD keys = 0;
        if (ctrl)  keys |= MK_CONTROL;
        if (shift) keys |= MK_SHIFT;
        const short delta = (short)(wheel * WHEEL_DELTA);
        LPARAM pos = MAKELPARAM((short)((rc.left + rc.right) / 2), (short)((rc.top + rc.bottom) / 2));
#ifndef _WIN32
        pos = rvf::mac::FlipScreenLParam(pos);   // REAPER attend le point écran de SWELL (y vers le haut)
#endif
        (void)alt;   // REAPER relit Alt lui-même via l'état du clavier
        SendMessage(t, WM_MOUSEWHEEL, MAKEWPARAM(keys, (WORD)delta), pos);
        return;
    }
    // Pas de TCP visible : défilement direct de l'arrange
    const int steps = wheel > 0.f ? -1 : 1;
    CSurf_OnScroll(0, steps);
}

} // namespace rvf::rw
