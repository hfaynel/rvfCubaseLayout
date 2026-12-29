#include "core/MouseTools.h"
#include "core/ReaperApi.h"
#include "core/CrashLog.h"
#include "platform/ReaperWindows.h"
#include "ui/Theme.h"
#include "ui/RvfIconsData.h"
#ifndef _WIN32
#include "platform/mac/MacExtras.h"
#endif

#include <windows.h>
#include <map>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace rvf::tools {

namespace {

constexpr const char* kSection = "rvfStudio";        // ancien nom gardé (compatibilité)
constexpr const char* kKeyTool = "mouse_tool";
constexpr const char* kKeySaved = "mouse_tool_saved";  // réglages de l'utilisateur (Object Selection)

const ToolInfo kInfo[Count] = {
    { "OBJECT", "Object Selection", "#toolSelect", "Ob", "Object Selection (1)\nREAPER's own mouse behavior: select, move, resize..." },
    { "RANGE",  "Range Selection",  "#toolRange",  "Rg", "Range Selection (2)\nDrag: razor edit area (cut, copy, delete the area)" },
    { "SPLIT",  "Split",            "#toolSplit",  "Sp", "Split (3)\nClick on an event: split it there (on the grid if Snap is on)" },
    { "GLUE",   "Glue",             "#toolGlue",   "Gl", "Glue (4)\nClick on an event: glue it to the next event of the track" },
    { "ERASE",  "Erase",            "#erase",  "Er", "Erase (5)\nClick on an event: delete it" },
    { "ZOOM",   "Zoom",             "#toolZoom",   "Zm", "Zoom (6)\nClick: zoom in   Alt+click: zoom out   Drag: zoom to the area" },
    { "MUTE",   "Mute",             "#toolMute",   "Mt", "Mute (7)\nClick on an event: mute / unmute it" },
    { "DRAW",   "Draw",             "#toolDraw",   "Dr", "Draw (8)\nDrag in an empty part of a track: draw an empty MIDI event" },
};

// Mouse modifiers que les outils changent (contexte, touches : 0 = aucune, 4 = Alt)
struct Slot { const char* ctx; int flag; };
const Slot kSlots[] = {
    { "MM_CTX_ITEM", 0 },       // item : glisser
    { "MM_CTX_ITEM_CLK", 0 },   // item : clic
    { "MM_CTX_ITEM_CLK", 4 },   // item : Alt+clic
    { "MM_CTX_TRACK", 0 },      // vide d'une piste : glisser
    { "MM_CTX_TRACK_CLK", 0 },  // vide d'une piste : clic
    { "MM_CTX_TRACK_CLK", 4 },  // vide d'une piste : Alt+clic
};

// Ce que chaque outil met dans un slot. Libellés non localisés de REAPER (Preferences > Mouse
// modifiers) ou identifiant d'action pour un clic.
struct Assign { const char* ctx; int flag; const char* action; };
std::vector<Assign> AssignsFor(Tool t)
{
    switch (t)
    {
    case Range: return { { "MM_CTX_ITEM", 0, "Select razor edit area" }, { "MM_CTX_TRACK", 0, "Select razor edit area" } };
    case Split: return { { "MM_CTX_ITEM", 0, "No action" }, { "MM_CTX_ITEM_CLK", 0, "_RVF_STUDIO_TOOLDO_SPLIT" } };
    case Glue:  return { { "MM_CTX_ITEM", 0, "No action" }, { "MM_CTX_ITEM_CLK", 0, "_RVF_STUDIO_TOOLDO_GLUE" } };
    case Erase: return { { "MM_CTX_ITEM", 0, "No action" }, { "MM_CTX_ITEM_CLK", 0, "_RVF_STUDIO_TOOLDO_ERASE" } };
    case Mute:  return { { "MM_CTX_ITEM", 0, "No action" }, { "MM_CTX_ITEM_CLK", 0, "_RVF_STUDIO_TOOLDO_MUTE" } };
    case Zoom:  return { { "MM_CTX_ITEM", 0, "Marquee zoom" }, { "MM_CTX_TRACK", 0, "Marquee zoom" },
                         { "MM_CTX_ITEM_CLK", 0, "_RVF_STUDIO_TOOLDO_ZOOMIN" }, { "MM_CTX_TRACK_CLK", 0, "_RVF_STUDIO_TOOLDO_ZOOMIN" },
                         { "MM_CTX_ITEM_CLK", 4, "_RVF_STUDIO_TOOLDO_ZOOMOUT" }, { "MM_CTX_TRACK_CLK", 4, "_RVF_STUDIO_TOOLDO_ZOOMOUT" } };
    case Draw:  return { { "MM_CTX_TRACK", 0, "Draw an empty MIDI item" } };
    default:    return {};
    }
}

Tool g_tool = Count;   // Count = pas encore lu

std::string Key(const Slot& s) { return std::string(s.ctx) + "," + std::to_string(s.flag); }

// Mémorise les réglages actuels (ceux de l'utilisateur, outil Object Selection)
void SaveUserModifiers()
{
    std::string out;
    for (const Slot& s : kSlots)
    {
        char buf[256] = {};
        GetMouseModifier(s.ctx, s.flag, buf, sizeof(buf));
        if (std::strchr(buf, ';') || std::strchr(buf, '=')) continue;   // ne devrait pas arriver
        out += Key(s) + "=" + buf + ";";
    }
    SetExtState(kSection, kKeySaved, out.c_str(), true);
}

// Remet les réglages de l'utilisateur. Rien de mémorisé : valeur par défaut de REAPER.
void RestoreUserModifiers()
{
    const char* saved = HasExtState(kSection, kKeySaved) ? GetExtState(kSection, kKeySaved) : "";
    const std::string all = saved ? saved : "";
    for (const Slot& s : kSlots)
    {
        std::string val;
        const std::string k = Key(s) + "=";
        if (const size_t p = all.find(k); p != std::string::npos)
        {
            const size_t a = p + k.size(), e = all.find(';', a);
            val = all.substr(a, e == std::string::npos ? std::string::npos : e - a);
        }
        // Vide = « aucune action » mémorisée pour ce slot : on rend la valeur par défaut
        SetMouseModifier(s.ctx, s.flag, val.empty() ? "-1" : val.c_str());
    }
}

// --- Position de la souris dans l'arrange de REAPER -------------------------------------------
bool MouseTime(double* t)
{
    HWND arr = rw::Arrange();
    if (!arr) return false;
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(arr, &pt);
    double start = 0.0, end = 0.0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, &start, &end);
    const double pps = GetHZoomLevel();
    if (pps <= 0.0) return false;
    *t = start + pt.x / pps;
    return true;
}

// Item sous la souris, calculé nous-mêmes : piste d'après I_TCPY / I_TCPH (relatifs au haut de
// l'arrange, épinglées comprises) puis l'item de cette piste à l'instant de la souris.
// GetItemFromPoint ne marchait que sur la piste sélectionnée (nos vues recouvrent l'arrange).
MediaItem* MouseItem()
{
    HWND arr = rw::Arrange();
    double t = 0.0;
    if (!arr || !MouseTime(&t)) return nullptr;
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(arr, &pt);
    MediaTrack* found = nullptr;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const int h = (int)GetMediaTrackInfo_Value(tr, "I_TCPH");
        if (h <= 0) continue;
        const int ty = (int)GetMediaTrackInfo_Value(tr, "I_TCPY");
        if (pt.y < ty || pt.y >= ty + h) continue;   // lanes d'automation exclues
        // Une piste épinglée passe devant celles qui défilent dessous
        if (!found || GetMediaTrackInfo_Value(tr, "B_TCPPIN") != 0.0) found = tr;
    }
    if (!found) return nullptr;
    // Lanes fixes / positionnement libre : chaque item a sa propre bande verticale dans la piste
    // (I_LASTY / I_LASTH, relatifs au haut de la piste, tels que REAPER les a dessinés). Un item sans
    // hauteur (lane masquée, non jouée) n'est pas sous la souris.
    // Items qui se chevauchent sans lanes (« Offset overlapping media items vertically ») : chacun a
    // aussi sa bande ; on prend celui dont la bande contient la souris, sinon (bandes pas encore
    // relues par REAPER, chevauchement non décalé) le dernier, dessiné au-dessus.
    const bool lanes = GetMediaTrackInfo_Value(found, "I_FREEMODE") != 0.0;
    const int fy = (int)GetMediaTrackInfo_Value(found, "I_TCPY");
    MediaItem* inBand = nullptr;
    MediaItem* last = nullptr;
    for (int i = 0, n = CountTrackMediaItems(found); i < n; ++i)
    {
        MediaItem* it = GetTrackMediaItem(found, i);
        const double pos = GetMediaItemInfo_Value(it, "D_POSITION");
        if (pos > t) break;   // triés par position
        if (t >= pos + GetMediaItemInfo_Value(it, "D_LENGTH")) continue;
        const int ly = fy + (int)GetMediaItemInfo_Value(it, "I_LASTY");
        const int lh = (int)GetMediaItemInfo_Value(it, "I_LASTH");
        const bool hit = lh > 0 && pt.y >= ly && pt.y < ly + lh;
        if (lanes && !hit) continue;   // lane masquée ou autre lane
        if (hit) inBand = it;
        last = it;
    }
    return inBand ? inBand : last;
}

bool SnapOn() { return GetToggleCommandState(1157) == 1; }   // Options: Toggle snapping

// « Item: Glue items, ignoring time selection » (40362), sinon « Item: Glue items » (41588).
// Identifiants numériques natifs (indépendants du pack de langue) ; on vérifie seulement qu'ils
// existent (nom non vide, dans n'importe quelle langue).
int GlueCommand()
{
    for (int cmd : { 40362, 41588 })
        if (const char* n = kbd_getTextFromCmd(cmd, nullptr); n && *n) return cmd;
    return 0;
}

} // namespace

const ToolInfo& Info(Tool t) { return kInfo[(t >= 0 && t < Count) ? t : Object]; }

Tool Current()
{
    if (g_tool == Count)
    {
        g_tool = Object;
        if (const char* v = GetExtState(kSection, kKeyTool); v && *v)
        {
            const int i = std::atoi(v);
            if (i > 0 && i < Count) g_tool = (Tool)i;
        }
    }
    return g_tool;
}

void Set(Tool t)
{
    if (t < 0 || t >= Count) return;
    const Tool cur = Current();
    if (t == cur) return;
    crash::Note("tool %s", kInfo[t].id);
    if (cur == Object) SaveUserModifiers();   // on quitte les réglages de l'utilisateur
    RestoreUserModifiers();                   // base propre avant d'appliquer l'outil
    for (const Assign& a : AssignsFor(t)) SetMouseModifier(a.ctx, a.flag, a.action);
    g_tool = t;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%d", (int)t);
    SetExtState(kSection, kKeyTool, buf, true);
    // Curseur de l'outil tout de suite (Windows ne le redemande qu'au mouvement suivant de la souris)
#ifdef _WIN32
    POINT p{};
    if (GetCursorPos(&p)) SetCursorPos(p.x, p.y);
#endif
}

// --- Curseurs des outils ------------------------------------------------------------------------
namespace {

#ifdef _WIN32
HANDLE s_fontAdded = nullptr;   // police rvf ajoutée pour GDI (privée au processus), retirée à l'arrêt
#endif

// Icône de la police rvf en curseur : glyphe blanc, contour noir (lisible sur tout fond),
// à la taille de curseur de l'écran. nullptr sans le glyphe (curseur standard en repli).
HCURSOR GlyphCursor(unsigned cp, int size, float hx, float hy)
{
#ifndef _WIN32
    return mac::GlyphCursor(kRvfIconsFont, kRvfIconsFontSize, cp, size, hx, hy);
#else
    if (!cp) return nullptr;
    if (!s_fontAdded)
    {
        DWORD count = 0;
        s_fontAdded = AddFontMemResourceEx((void*)kRvfIconsFont, kRvfIconsFontSize, nullptr, &count);
        if (!s_fontAdded) return nullptr;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;   // de haut en bas
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) { if (dib) DeleteObject(dib); DeleteDC(dc); return nullptr; }
    HGDIOBJ oldBmp = SelectObject(dc, dib);
    std::memset(bits, 0, (size_t)size * size * 4);
    const int pad = std::max(2, size / 12);   // place pour le contour
    HFONT font = CreateFontW(-(size - 2 * pad), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"rvf Icons");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    const wchar_t ch = (wchar_t)cp;
    RECT rc{ 0, 0, size, size };
    DrawTextW(dc, &ch, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();

    // Couverture du glyphe (A), contour = A dilaté ; couleur prémultipliée (blanc * A)
    uint32_t* px = (uint32_t*)bits;
    const int n = size * size;
    std::vector<uint8_t> a((size_t)n);
    bool any = false;
    for (int i = 0; i < n; ++i) { a[(size_t)i] = (uint8_t)(px[i] & 0xFF); any |= a[(size_t)i] != 0; }
    const int r = std::max(1, size / 24);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
        {
            uint8_t o = 0;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                {
                    const int xx = x + dx, yy = y + dy;
                    if (xx >= 0 && yy >= 0 && xx < size && yy < size && dx * dx + dy * dy <= r * r + r)
                        o = std::max(o, a[(size_t)(yy * size + xx)]);
                }
            const uint32_t c = a[(size_t)(y * size + x)];
            const uint32_t al = std::max<uint32_t>(c, o);
            px[y * size + x] = al << 24 | c << 16 | c << 8 | c;
        }
    SelectObject(dc, oldFont);
    DeleteObject(font);
    SelectObject(dc, oldBmp);
    DeleteDC(dc);
    HCURSOR cur = nullptr;
    if (any)
    {
        std::vector<uint8_t> zeros((size_t)((size + 15) / 16 * 2 * size), 0);
        HBITMAP mask = CreateBitmap(size, size, 1, 1, zeros.data());
        ICONINFO ii{};
        ii.fIcon = FALSE;
        ii.xHotspot = (DWORD)std::clamp((int)(hx * size), 0, size - 1);
        ii.yHotspot = (DWORD)std::clamp((int)(hy * size), 0, size - 1);
        ii.hbmMask = mask;
        ii.hbmColor = dib;
        cur = (HCURSOR)CreateIconIndirect(&ii);
        DeleteObject(mask);
    }
    DeleteObject(dib);
    return cur;
#endif
}

std::map<int, HCURSOR> g_cursors;   // clé : outil * 1000 + taille
std::vector<HCURSOR>   g_owned;     // créés ici (à détruire) ; pas les curseurs standard

HCURSOR CursorFor(Tool t)
{
#ifdef _WIN32
    const UINT dpi = GetDpiForWindow(GetMainHwnd());
    // 75 % de la taille de curseur de l'écran (plus discrets)
    const int size = std::max(16, (int)std::lround(GetSystemMetricsForDpi(SM_CXCURSOR, dpi ? dpi : 96) * 0.75));
#else
    const int size = 24;
#endif
    const int key = (int)t * 1000 + size;
    if (const auto it = g_cursors.find(key); it != g_cursors.end()) return it->second;
    // Point actif : bout du crayon / de la gomme / du tube de colle en bas à gauche, sinon au centre
    float hx = 0.5f, hy = 0.5f;
    if (t == Draw || t == Erase || t == Glue) { hx = 0.18f; hy = 0.82f; }
    else if (t == Zoom) { hx = 0.42f; hy = 0.42f; }
    HCURSOR c = GlyphCursor(theme::ExternalGlyph(kInfo[t].icon), size, hx, hy);
    if (c) g_owned.push_back(c);
#ifdef _WIN32
    if (!c) c = LoadCursor(nullptr, t == Range ? IDC_IBEAM : IDC_CROSS);   // sans le glyphe
#else
    if (!c) c = LoadCursor(nullptr, t == Range ? IDC_IBEAM : IDC_ARROW);   // pas de croix dans SWELL
#endif
    g_cursors[key] = c;
    return c;
}

} // namespace

HCURSOR ToolCursor(Tool t) { return CursorFor(t); }

void ResetAtStartup()
{
    if (Current() == Object) return;
    RestoreUserModifiers();
    g_tool = Object;
    SetExtState(kSection, kKeyTool, "0", true);
}

void SyncDoubleClick(bool on)
{
    static bool s_on = false;
    if (on == s_on) return;   // au changement seulement : on ne contredit pas un réglage fait entre-temps
    s_on = on;
    constexpr const char* kCtx = "MM_CTX_ITEM_DBLCLK";
    constexpr const char* kAction = "_RVF_STUDIO_EDIT_ITEM";
    constexpr const char* kKeyDbl = "dblclick_saved";   // réglage d'avant (rendu aussi après un plantage)
    char cur[256] = {};
    GetMouseModifier(kCtx, 0, cur, sizeof(cur));
    const int own = NamedCommandLookup(kAction);
    const bool ours = std::strcmp(cur, kAction) == 0 || (own && std::atoi(cur) == own && !std::strstr(cur, " m"));
    if (on)
    {
        // Gestes d'origine de REAPER : « <n> m » ; une action : numéro seul ou « _NOM »
        if (ours || (cur[0] && !std::strstr(cur, " m") && std::strcmp(cur, "-1") != 0)) return;
        SetExtState(kSection, kKeyDbl, cur, true);
        SetMouseModifier(kCtx, 0, kAction);
    }
    else if (HasExtState(kSection, kKeyDbl))
    {
        const std::string saved = GetExtState(kSection, kKeyDbl);
        if (ours) SetMouseModifier(kCtx, 0, saved.empty() ? "-1" : saved.c_str());
        DeleteExtState(kSection, kKeyDbl, true);
    }
}

void InstallCursors()
{
    rw::SetCursorHook([] {
        const Tool t = Current();
        if (t == Object) return false;   // curseurs de REAPER (bords, fondus, volume...)
        if (HCURSOR c = CursorFor(t)) { SetCursor(c); return true; }
        return false;
    });
}

void ShutdownCursors()
{
    // Déchargement sur un autre outil qu'Object Selection : on rend tout de suite à REAPER les mouse
    // modifiers de l'utilisateur (sinon ils restent ceux de l'outil si l'extension n'est plus chargée
    // au lancement suivant). ResetAtStartup reste le filet si REAPER s'est arrêté sans passer ici.
    if (g_tool != Count && g_tool != Object)
    {
        RestoreUserModifiers();
        g_tool = Object;
        SetExtState(kSection, kKeyTool, "0", true);
    }
    rw::SetCursorHook({});
#ifdef _WIN32
    for (HCURSOR c : g_owned) DestroyCursor(c);
    if (s_fontAdded) { RemoveFontMemResourceEx(s_fontAdded); s_fontAdded = nullptr; }
#else
    for (HCURSOR c : g_owned) mac::FreeCursor(c);
#endif
    g_owned.clear();
    g_cursors.clear();
}

// --- Actions des outils -----------------------------------------------------------------------
void SplitAtMouse()
{
    MediaItem* item = MouseItem();
    double t = 0.0;
    if (!item || !MouseTime(&t)) return;
    if (SnapOn()) t = SnapToGrid(nullptr, t);
    const double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
    if (t <= pos + 1e-6 || t >= pos + len - 1e-6) return;   // pas à l'intérieur de l'item
    Undo_BeginBlock2(nullptr);
    SplitMediaItem(item, t);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: split event", 4 /* items */);
}

void SplitHoveredAtMouse()
{
    // La souris doit être au-dessus de l'arrange (pas sur la MixConsole, l'Inspector, un éditeur...)
    HWND arr = rw::Arrange();
    if (!arr) return;
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(arr, &pt);
    RECT rc{};
    GetClientRect(arr, &rc);
    if (!PtInRect(&rc, pt)) return;

    MediaItem* item = MouseItem();
    double t = 0.0;
    if (!item || !MouseTime(&t)) return;
    if (SnapOn()) t = SnapToGrid(nullptr, t);
    const double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
    if (t <= pos + 1e-6 || t >= pos + len - 1e-6) return;   // pas à l'intérieur de l'item
    Undo_BeginBlock2(nullptr);
    // Seul l'item sous la souris est coupé ; la sélection n'est pas touchée (la partie droite prend
    // l'état de sélection de l'item d'origine, comme dans REAPER)
    SplitMediaItem(item, t);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: split event under mouse", 4 /* items */);
}

void GlueAtMouse()
{
    MediaItem* item = MouseItem();
    if (!item) return;
    MediaTrack* tr = GetMediaItem_Track(item);
    const double pos = GetMediaItemInfo_Value(item, "D_POSITION");
    // Item suivant sur la piste : celui qui commence juste après (comme Cubase)
    MediaItem* next = nullptr;
    double best = 1e300;
    for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i)
    {
        MediaItem* it = GetTrackMediaItem(tr, i);
        const double p = GetMediaItemInfo_Value(it, "D_POSITION");
        if (it != item && p > pos && p < best) { best = p; next = it; }
    }
    const int cmd = GlueCommand();
    if (!next || !cmd) return;
    Undo_BeginBlock2(nullptr);
    SelectAllMediaItems(nullptr, false);
    SetMediaItemSelected(item, true);
    SetMediaItemSelected(next, true);
    Main_OnCommand(cmd, 0);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: glue events", -1);
}

void EraseAtMouse()
{
    MediaItem* item = MouseItem();
    if (!item) return;
    Undo_BeginBlock2(nullptr);
    DeleteTrackMediaItem(GetMediaItem_Track(item), item);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: erase event", 4);
}

void ZoomAtMouse(bool in)
{
    adjustZoom(in ? 1.0 : -1.0, 0, true, 3 /* autour de la souris */);
}

void MuteAtMouse()
{
    MediaItem* item = MouseItem();
    if (!item) return;
    Undo_BeginBlock2(nullptr);
    SetMediaItemInfo_Value(item, "B_MUTE", GetMediaItemInfo_Value(item, "B_MUTE") != 0.0 ? 0.0 : 1.0);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: mute event", 4);
}

} // namespace rvf::tools
