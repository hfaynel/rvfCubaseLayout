#include "views/PaletteView.h"
#include "core/Deferred.h"
#include "platform/ReaperWindows.h"
#include "views/MixConsoleView.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"

#ifndef _WIN32
#include "platform/mac/MacExtras.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

namespace rvf {

using namespace rvf::theme;

namespace {

constexpr const char* kExt = "rvf_ColorPalette";   // section du script : réglages repris

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// --- Couleurs ------------------------------------------------------------------------------------------
PaletteColor Hsv(float h, float s, float v)
{
    const int i = (int)std::floor(h * 6.f);
    const float f = h * 6.f - (float)i;
    const float p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
    float R = v, G = t, B = p;
    switch (((i % 6) + 6) % 6)
    {
    case 0: R = v; G = t; B = p; break;
    case 1: R = q; G = v; B = p; break;
    case 2: R = p; G = v; B = t; break;
    case 3: R = p; G = q; B = v; break;
    case 4: R = t; G = p; B = v; break;
    default: R = v; G = p; B = q; break;
    }
    PaletteColor c;
    c.r = (int)std::lround(R * 255.f); c.g = (int)std::lround(G * 255.f); c.b = (int)std::lround(B * 255.f);
    return c;
}

bool FromHex(const std::string& s, PaletteColor* out)
{
    std::string h = s;
    if (!h.empty() && h[0] == '#') h.erase(0, 1);
    if (h.size() < 6) return false;
    for (int i = 0; i < 6; ++i) if (!std::isxdigit((unsigned char)h[(size_t)i])) return false;
    const unsigned n = (unsigned)std::strtoul(h.substr(0, 6).c_str(), nullptr, 16);
    out->r = (int)((n >> 16) & 0xFF); out->g = (int)((n >> 8) & 0xFF); out->b = (int)(n & 0xFF);
    out->name = h.size() > 7 && h[6] == ':' ? h.substr(7) : std::string();
    return true;
}

std::string ToHex(const PaletteColor& c)
{
    char b[8];
    std::snprintf(b, sizeof(b), "%02X%02X%02X", c.r, c.g, c.b);
    return b;
}

ImU32 Im(const PaletteColor& c) { return c.isDefault ? IM_COL32(0x50, 0x50, 0x50, 255) : IM_COL32(c.r, c.g, c.b, 255); }
int Native(const PaletteColor& c) { return c.isDefault ? 0 : (ColorToNative(c.r, c.g, c.b) | 0x1000000); }

// f > 0 : vers le blanc, f < 0 : vers le noir
PaletteColor Shade(const PaletteColor& c, float f)
{
    auto one = [f](int v) {
        const float x = f >= 0.f ? (float)v + (255.f - (float)v) * f : (float)v * (1.f + f);
        return (int)std::lround(std::clamp(x, 0.f, 255.f));
    };
    PaletteColor o = c;
    o.r = one(c.r); o.g = one(c.g); o.b = one(c.b);
    return o;
}

std::vector<PaletteColor> Gen(int n, float s, float v)
{
    std::vector<PaletteColor> t;
    for (int i = 0; i < n; ++i) t.push_back(Hsv((float)i / (float)n, s, v));
    return t;
}

std::vector<PaletteColor> List(std::initializer_list<const char*> l)
{
    std::vector<PaletteColor> t;
    for (const char* s : l) { PaletteColor c; if (FromHex(s, &c)) t.push_back(c); }
    return t;
}

constexpr int kSlots = 16;   // chaque palette : 16 couleurs (une ligne)

// defaults : couleurs d'origine ; colors : celles de l'utilisateur (modifiées, enregistrées)
struct Palette { const char* name; const char* key; std::vector<PaletteColor> defaults, colors; };

void Fill16(std::vector<PaletteColor>& v)
{
    while ((int)v.size() < kSlots) { PaletteColor c; c.r = c.g = c.b = 128; v.push_back(c); }
    v.resize(kSlots);
}

// « hex,hex,... » ; les noms restent ceux d'origine (même case)
void LoadColors(const char* key, const std::vector<PaletteColor>& defaults, std::vector<PaletteColor>* out)
{
    *out = defaults;
    const char* v = GetExtState(kExt, key);
    if (!v || !*v) return;
    std::string all(v);
    size_t pos = 0;
    int i = 0;
    while (pos < all.size() && i < kSlots)
    {
        size_t end = all.find(',', pos);
        if (end == std::string::npos) end = all.size();
        PaletteColor c;
        if (FromHex(all.substr(pos, end - pos), &c)) { c.name = (*out)[(size_t)i].name; (*out)[(size_t)i] = c; }
        ++i;
        pos = end + 1;
    }
}

void SavePalette(const Palette& pal)
{
    std::string v;
    for (const PaletteColor& c : pal.colors) { if (!v.empty()) v += ','; v += ToHex(c); }
    SetExtState(kExt, pal.key, v.c_str(), true);
}

std::vector<Palette>& Palettes()
{
    static std::vector<Palette> p;
    if (!p.empty()) return p;
    auto add = [&](const char* name, const char* key, std::vector<PaletteColor> def) {
        Fill16(def);
        Palette pal{ name, key, def, {} };
        LoadColors(key, pal.defaults, &pal.colors);
        p.push_back(pal);
    };
    add("Game Audio", "pal_gameaudio", List({ "D95454:SFX", "E8913A:Foley", "E8D13A:Ambiance", "6CC24A:Music", "3AB7C2:Dialogue",
                                             "4A7BE0:UI", "9B5DE5:VO Processing", "E05DB4:Stingers", "8A8F98:Bus", "5A5F66:Print / Render",
                                             "B5E048:Vehicles", "48C9B0:Creatures", "F28EA8:Magic", "7FC8F8:Water", "C0A060:Environment", "D0D0D0:Temp" }));
    add("Studio", "pal_studio", List({ "C0392B:Drums", "E74C3C:Percussion", "E67E22:Bass", "F1C40F:Guitars", "27AE60:Keys",
                                       "16A085:Synths", "2980B9:Lead Vox", "5DADE2:BG Vox", "8E44AD:Strings", "D35400:Brass",
                                       "7F8C8D:FX Returns", "34495E:Busses", "F39C12:Lead Guitar", "1ABC9C:Pads", "C39BD3:Choir", "BDC3C7:Reference" }));
    add("Vivid", "pal_vivid", Gen(kSlots, 0.75f, 0.90f));
    add("Pastel", "pal_pastel", Gen(kSlots, 0.35f, 0.95f));
    add("Dark", "pal_dark", Gen(kSlots, 0.65f, 0.55f));
    add("Earth", "pal_earth", List({ "6B4226", "8B5A2B", "A0522D", "C68642", "D2B48C", "BDB76B", "6B8E23", "556B2F",
                                     "2F4F4F", "708090", "8B7D6B", "4A3C31", "8FBC8F", "A9A9A9", "CD853F", "DEB887" }));
    {
        std::vector<PaletteColor> g;
        for (int i = 0; i < kSlots; ++i) { PaletteColor c; c.r = c.g = c.b = 30 + i * 205 / (kSlots - 1); g.push_back(c); }
        add("Grayscale", "pal_grayscale", g);
    }
    return p;
}


std::vector<void*> SelTracks()
{
    std::vector<void*> t;
    for (int i = 0, n = CountSelectedTracks2(nullptr, true); i < n; ++i) t.push_back(GetSelectedTrack2(nullptr, i, true));
    return t;
}

std::vector<void*> SelItems()
{
    std::vector<void*> t;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) t.push_back(GetSelectedMediaItem(nullptr, i));
    return t;
}

// Ce qui est sous la souris : item (timeline), piste (liste de pistes, MixConsole), libellé
bool TargetAt(POINT pt, bool* items, std::vector<void*>* objs, std::string* label)
{
    if (MediaItem* it = GetItemFromPoint(pt.x, pt.y, true, nullptr))
    {
        *items = true;
        *objs = IsMediaItemSelected(it) ? SelItems() : std::vector<void*>{ it };
        if (objs->size() > 1) { *label = std::to_string(objs->size()) + " selected items"; return true; }
        char tn[256] = "item";
        if (MediaItem_Take* tk = GetActiveTake(it)) std::snprintf(tn, sizeof(tn), "%s", GetTakeName(tk));
        *label = std::string("Item: ") + tn;
        return true;
    }
    MediaTrack* tr = trk::TrackAtScreen(pt);
    if (!tr) return false;
    *items = false;
    *objs = IsTrackSelected(tr) ? SelTracks() : std::vector<void*>{ tr };
    if (objs->size() > 1) { *label = std::to_string(objs->size()) + " selected tracks"; return true; }
    char tn[256] = {};
    GetTrackName(tr, tn, sizeof(tn));
    *label = std::string("Track: ") + (tr == GetMasterTrack(nullptr) ? "MASTER" : tn);
    return true;
}

PaletteView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

constexpr float kShades[] = { -0.45f, -0.22f, 0.f, 0.30f, 0.55f };

} // namespace

// =============================================================================================
namespace palette {

void Toggle(RECT button)
{
    if (!s_wnd)
    {
        auto v = std::make_unique<PaletteView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) { s_wnd->Close(false); return; }
    // Juste sous le bouton ; taille à 100 % (la fenêtre l'agrandit selon le DPI et la taille
    // d'interface), hauteur ajustée ensuite au contenu
    const int w = 470, h = 300;   // 16 cases sur une ligne
    const RECT rc{ button.left, button.bottom + 2, button.left + w, button.bottom + 2 + h };   // gardée dans l'écran par la fenêtre
    s_view->Place(rc);
    s_wnd->Open();
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

} // namespace palette

// =============================================================================================
PaletteView::PaletteView()
{
    const int n = (int)Palettes().size();
    auto get = [](const char* k, const char* d) { const char* v = GetExtState(kExt, k); return std::string(v && *v ? v : d); };
    m_pal = std::clamp(std::atoi(get("palette", "1").c_str()) - 1, 0, n - 1);   // le script comptait à partir de 1
    m_shades = get("shades", "1") == "1";
    m_wheel = get("wheel", "0") == "1";
    if (!FromHex(get("pick", "40AAE8"), &m_pick)) { m_pick.r = 64; m_pick.g = 170; m_pick.b = 232; }
    m_pick.name = "Picked";
}

void PaletteView::Save() const
{
    char b[16];
    std::snprintf(b, sizeof(b), "%d", m_pal + 1);
    SetExtState(kExt, "palette", b, true);
    SetExtState(kExt, "shades", m_shades ? "1" : "0", true);
    SetExtState(kExt, "pick", ToHex(m_pick).c_str(), true);
    SetExtState(kExt, "wheel", m_wheel ? "1" : "0", true);
}

// Couleur appliquée (hors du dessin) : pistes (et leurs items avec Alt) ou items
void PaletteView::Apply(bool items, std::vector<void*> objs, const PaletteColor& c, bool withItems)
{
    if (objs.empty()) { m_status = items ? "No item selected" : "No track selected"; return; }
    const int v = Native(c);
    deferred::Post([items, objs, v, withItems] {
        Undo_BeginBlock2(nullptr);
        PreventUIRefresh(1);
        for (void* o : objs)
        {
            if (items)
            {
                if (ValidatePtr2(nullptr, o, "MediaItem*")) SetMediaItemInfo_Value((MediaItem*)o, "I_CUSTOMCOLOR", v);
                continue;
            }
            MediaTrack* tr = (MediaTrack*)o;
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*") && tr != GetMasterTrack(nullptr)) continue;
            SetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR", v);
            if (withItems)
                for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i) SetMediaItemInfo_Value(GetTrackMediaItem(tr, i), "I_CUSTOMCOLOR", v);
        }
        PreventUIRefresh(-1);
        TrackList_AdjustWindows(false);
        UpdateArrange();
        char what[64];
        std::snprintf(what, sizeof(what), "rvfCubaseLayout: color %d %s%s", (int)objs.size(), items ? "item" : "track", objs.size() > 1 ? "s" : "");
        Undo_EndBlock2(nullptr, what, -1);
    });
    char st[96];
    std::snprintf(st, sizeof(st), "%s %d %s%s%s", c.isDefault ? "Reset" : "Colored", (int)objs.size(), items ? "item" : "track",
                  objs.size() > 1 ? "s" : "", withItems ? " + items" : "");
    m_status = st;
}

// Pastille : clic = pistes sélectionnées, Ctrl+clic = items, glisser = sur une piste / un item
void PaletteView::Swatch(const char* id, PaletteColor& c, int editIdx)
{
    const float s = ui::S(), sz = std::floor((float)m_size * s);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(sz, sz));
    const bool hov = ImGui::IsItemHovered();
    const ImVec2 q(p.x + sz, p.y + sz);
    DL()->AddRectFilled(p, q, Im(c), 3.f * s);
    DL()->AddRect(p, q, hov ? col::Text : IM_COL32(0, 0, 0, 90), 3.f * s, 0, hov ? 1.5f * s : 1.f);
    if (c.isDefault)
    {
        const float m = sz * 0.26f;
        DL()->AddLine(ImVec2(p.x + m, p.y + m), ImVec2(q.x - m, q.y - m), IM_COL32(0xC0, 0xC0, 0xC0, 255), 1.5f * s);
        DL()->AddLine(ImVec2(p.x + m, q.y - m), ImVec2(q.x - m, p.y + m), IM_COL32(0xC0, 0xC0, 0xC0, 255), 1.5f * s);
    }
    if (ImGui::IsItemActive() && !m_drag && !m_dragged && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.f))
    {
        m_drag = m_dragged = true;
        m_dragColor = c;
    }
    if (ImGui::IsItemDeactivated())
    {
        if (m_dragged) m_dragged = false;
        else if (ImGui::GetIO().KeyCtrl) Apply(true, SelItems(), c, false);
        else Apply(false, SelTracks(), c, false);
    }
    if (!m_drag && hov)
    {
        if (c.isDefault) ImGui::SetTooltip("Default color (reset)\nDrag onto a track or item\nClick: selected tracks  |  Ctrl+click: selected items");
        else ImGui::SetTooltip("%s%s#%s\nDrag onto a track or item\nClick: selected tracks  |  Ctrl+click: selected items%s",
                               c.name.c_str(), c.name.empty() ? "" : "\n", ToHex(c).c_str(), editIdx >= 0 ? "\nRight-click: edit this color" : "");
    }
    if (editIdx >= 0 && ImGui::IsItemClicked(ImGuiMouseButton_Right))
        m_editIdx = m_editIdx == editIdx ? -1 : editIdx;   // éditeur de la case sous la grille
    if (editIdx >= 0 && editIdx == m_editIdx)
        DL()->AddRect(ImVec2(p.x - 2.f * s, p.y - 2.f * s), ImVec2(q.x + 2.f * s, q.y + 2.f * s), col::Accent, 4.f * s, 0, 2.f * s);
}

void PaletteView::Grid(std::vector<PaletteColor>& colors, const char* prefix)
{
    const float s = ui::S(), sz = std::floor((float)m_size * s), sp = std::floor(3.f * s);
    const int per = std::max(1, (int)((ImGui::GetContentRegionAvail().x + sp) / (sz + sp)));
    char id[48];
    for (size_t i = 0; i < colors.size(); ++i)
    {
        if (i % (size_t)per != 0) ImGui::SameLine(0.f, sp);
        std::snprintf(id, sizeof(id), "%s%d", prefix, (int)i);
        Swatch(id, colors[i], (int)i);
    }
}

// Glisser en cours : cible sous la souris (hors de la boîte), dépôt au relâchement
void PaletteView::HandleDrag()
{
    if (!m_drag) return;
    POINT pt{};
    GetCursorPos(&pt);
    RECT wr{};
    GetWindowRect(GetAncestor(m_host, GA_ROOT), &wr);
    bool items = false;
    std::vector<void*> objs;
    std::string label;
    const bool inside = PtInRect(&wr, pt) != FALSE;
    const bool found = !inside && TargetAt(pt, &items, &objs, &label);
    const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    m_target = found ? label + (items ? "" : (alt ? "  (+ items)" : "  (Alt: + items)")) : std::string("Drop on a track or item");
    if (!(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000))
    {
        if (found) Apply(items, objs, m_dragColor, !items && alt);
        m_drag = false;
        m_target.clear();
    }
}

#ifndef _WIN32
// Résultat de la pipette du système (reçu plus tard, la boîte a pu se fermer) : lu par HandleEyedrop
struct EyeResult { bool done = false, ok = false; int rgb[3] = {}; };
static EyeResult s_eyeResult;
#endif

// Pipette sur tout l'écran : clic gauche = prendre, clic droit / Échap = annuler
void PaletteView::HandleEyedrop()
{
    if (!m_eyedrop) return;
#ifndef _WIN32
    if (!s_eyeResult.done) return;
    s_eyeResult.done = false;
    m_eyedrop = false;
    if (!s_eyeResult.ok) { m_status = "Eyedropper cancelled"; return; }
    m_pick.r = s_eyeResult.rgb[0]; m_pick.g = s_eyeResult.rgb[1]; m_pick.b = s_eyeResult.rgb[2];
    m_status = "Picked #" + ToHex(m_pick);
    Save();
#else
    POINT pt{};
    GetCursorPos(&pt);
    if (HDC dc = GetDC(nullptr))
    {
        const COLORREF c = GetPixel(dc, pt.x, pt.y);
        ReleaseDC(nullptr, dc);
        if (c != CLR_INVALID) { m_eye[0] = GetRValue(c); m_eye[1] = GetGValue(c); m_eye[2] = GetBValue(c); }
    }
    const bool left = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool right = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    const bool esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    if (m_eyeWait) { if (!left) m_eyeWait = false; return; }
    if (right || esc) { m_eyedrop = false; m_status = "Eyedropper cancelled"; ReleaseCapture(); return; }
    if (left)
    {
        m_pick.r = m_eye[0]; m_pick.g = m_eye[1]; m_pick.b = m_eye[2];
        m_eyedrop = false;
        m_status = "Picked #" + ToHex(m_pick);
        ReleaseCapture();
        Save();
    }
#endif
}

// Hauteur de la boîte = son contenu (palette, nuances, roue)
void PaletteView::FitHeight(float contentBottom)
{
    const float want = std::ceil(contentBottom + Padding() * ui::S());
    if (std::fabs(want - m_lastH) < 2.f) return;
    m_lastH = want;
    HWND root = GetAncestor(m_host, GA_ROOT);
    RECT wr{}, cr{};
    GetWindowRect(root, &wr);
    GetClientRect(m_host, &cr);
    const int extra = (wr.bottom - wr.top) - (cr.bottom - cr.top);   // bords de la fenêtre
    const int h = (int)want + extra;
    if (std::abs(h - (wr.bottom - wr.top)) > 2)
        deferred::Post([root, h] { RECT r{}; if (IsWindow(root) && GetWindowRect(root, &r)) SetWindowPos(root, nullptr, 0, 0, r.right - r.left, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); });
}

void PaletteView::Draw(float /*scale*/)
{
    const float s = ui::S();
    std::vector<Palette>& pals = Palettes();
    Palette& pal = pals[(size_t)m_pal];
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !m_eyedrop && !m_drag) { RequestClose(); return; }

    // Bouton icône (allumé = couleur d'accent)
    auto iconButton = [&](const char* id, const char* icon, bool on, const char* tip) {
        const float h = ImGui::GetFrameHeight();
        const bool clicked = ui::ToggleButton(id, icon, on, col::Accent, ImVec2(h, h), tip);
        return clicked;
    };

    // --- Palette, nuances, Default, couleur par défaut ------------------------------------------------
    const float sz = std::floor((float)m_size * s), fh = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(std::floor(150.f * s));
    if (ImGui::BeginCombo("##pal", pal.name))
    {
        for (size_t i = 0; i < pals.size(); ++i)
            if (ImGui::Selectable(pals[i].name, (int)i == m_pal)) { m_pal = (int)i; m_editIdx = -1; Save(); }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.f, 6.f * s);
    if (iconButton("##shades", ICON_BLEND, m_shades, "Shades: darker and lighter rows")) { m_shades = !m_shades; Save(); }
    ImGui::SameLine(0.f, 2.f * s);
    if (iconButton("##defaults", ICON_ROTATE_CCW, false, "Default: back to the original colors of all palettes"))
    {
        for (Palette& x : pals) { x.colors = x.defaults; SetExtState(kExt, x.key, "", true); }
        m_status = "Palettes reset";
    }
    ImGui::Dummy(ImVec2(0.f, 3.f * s));

    // --- Palette (16 cases), avec ses nuances --------------------------------------------------------
    if (m_shades)
    {
        char prefix[16];
        for (int si = 0; si < (int)std::size(kShades); ++si)
        {
            std::vector<PaletteColor> row;
            for (const PaletteColor& c : pal.colors) row.push_back(kShades[si] == 0.f ? c : Shade(c, kShades[si]));
            std::snprintf(prefix, sizeof(prefix), "##s%d_", si);
            Grid(row, prefix);
        }
    }
    else Grid(pal.colors, "##c");

    // --- Case en cours de modification (clic droit sur une couleur) -----------------------------------
    if (m_editIdx >= 0 && m_editIdx < (int)pal.colors.size())
    {
        PaletteColor& e = pal.colors[(size_t)m_editIdx];
        ImGui::Dummy(ImVec2(0.f, 2.f * s));
        ImGui::Separator();
        ImGui::TextUnformatted(e.name.empty() ? "Color" : e.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("#%s", ToHex(e).c_str());
        float f[3] = { e.r / 255.f, e.g / 255.f, e.b / 255.f };
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 220.f * s));
        if (ImGui::ColorPicker3("##edit", f, ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoAlpha))
        {
            e.r = (int)std::lround(f[0] * 255.f); e.g = (int)std::lround(f[1] * 255.f); e.b = (int)std::lround(f[2] * 255.f);
            m_editDirty = true;
        }
        if (m_editDirty && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { SavePalette(pal); m_editDirty = false; }   // au relâchement
        {
            const PaletteColor& d = pal.defaults[(size_t)m_editIdx];
            ImGui::BeginDisabled(ToHex(d) == ToHex(e));
            if (iconButton("##resetone", ICON_ROTATE_CCW, false, "Back to the original color")) { e = d; SavePalette(pal); }
            ImGui::EndDisabled();
            ImGui::SameLine(0.f, 2.f * s);
        }
        {
            // Remplacer la case par la couleur libre (pipette / roue, pastille du bas) ; le nom de la case reste
            ImGui::BeginDisabled(ToHex(m_pick) == ToHex(e));
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetFrameHeight();
            if (ImGui::InvisibleButton("##usepick", ImVec2(h, h)))
            {
                e.r = m_pick.r; e.g = m_pick.g; e.b = m_pick.b;
                SavePalette(pal);
                m_status = "Replaced with #" + ToHex(m_pick);
            }
            const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            DL()->AddRectFilled(p, ImVec2(p.x + h, p.y + h), Im(m_pick), 3.f * s);
            DL()->AddRect(p, ImVec2(p.x + h, p.y + h), hov ? col::Text : IM_COL32(0, 0, 0, 90), 3.f * s);
            const ImVec2 ts = ImGui::CalcTextSize(ICON_PIPETTE);
            const ImU32 ic = (0.299f * m_pick.r + 0.587f * m_pick.g + 0.114f * m_pick.b) > 150.f ? IM_COL32(0, 0, 0, 200) : IM_COL32(255, 255, 255, 220);
            DL()->AddText(ImVec2(p.x + (h - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), ic, ICON_PIPETTE);
            if (hov) ui::Tooltip("Replace this color with the picked color (#%s)\nPick one with the eyedropper or the wheel below", ToHex(m_pick).c_str());
            ImGui::EndDisabled();
            ImGui::SameLine(0.f, 2.f * s);
        }
        if (iconButton("##copyone", ICON_COPY, false, "Copy hex")) ImGui::SetClipboardText(("#" + ToHex(e)).c_str());
        ImGui::SameLine(0.f, 2.f * s);
        if (iconButton("##doneone", ICON_X, false, "Close the editor")) m_editIdx = -1;
    }

    // --- Couleur libre : roue, pipette ---------------------------------------------------------------
    ImGui::Dummy(ImVec2(0.f, 2.f * s));
    ImGui::Separator();
    const float pickY = ImGui::GetCursorPosY();
    Swatch("##pick", m_pick, -1);
    const float midY = pickY + (sz - fh) * 0.5f;   // icônes centrées sur la pastille
    ImGui::SameLine(0.f, 6.f * s);
    ImGui::SetCursorPosY(midY);
    if (iconButton("##wheel", ICON_APERTURE, m_wheel, "Color wheel for the picked color")) { m_wheel = !m_wheel; Save(); }
    ImGui::SameLine(0.f, 2.f * s);
    ImGui::SetCursorPosY(midY);
    if (iconButton("##eye", ICON_PIPETTE, m_eyedrop, m_eyedrop ? "Click: pick  |  Right-click / Esc: cancel" : "Eyedropper: pick a color anywhere on the screen"))
    {
#ifndef _WIN32
        // Loupe du système : clic = prendre, Échap = annuler ; elle prend la souris elle-même
        if (!m_eyedrop)
        {
            m_eyedrop = true;
            s_eyeResult = {};
            deferred::Post([] { mac::SampleScreenColor([](bool ok, int r, int g, int b) { s_eyeResult = { true, ok, { r, g, b } }; }); });
        }
#else
        m_eyedrop = !m_eyedrop;
        m_eyeWait = true;
        if (m_eyedrop) SetCapture(m_host);   // les clics hors de la boîte reviennent ici (la boîte reste ouverte)
        else ReleaseCapture();
#endif
    }
    ImGui::SameLine(0.f, 8.f * s);
    ImGui::SetCursorPosY(midY);
    ImGui::AlignTextToFramePadding();
#ifdef _WIN32
    if (m_eyedrop)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetFrameHeight();
        DL()->AddRectFilled(p, ImVec2(p.x + h, p.y + h), IM_COL32(m_eye[0], m_eye[1], m_eye[2], 255), 3.f * s);
        ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine(0.f, 6.f * s);
        ImGui::TextDisabled("#%02X%02X%02X", m_eye[0], m_eye[1], m_eye[2]);
    }
    else
#endif
    {
        ImGui::TextDisabled("#%s", ToHex(m_pick).c_str());
        ImGui::SameLine(0.f, 4.f * s);
        ImGui::SetCursorPosY(midY);
        if (iconButton("##copypick", ICON_COPY, false, "Copy hex")) ImGui::SetClipboardText(("#" + ToHex(m_pick)).c_str());
    }
    {
        // Couleur par défaut (remise à zéro) au bout de la ligne de la couleur libre (pas en haut à
        // droite : elle ressemblait à la croix de fermeture)
        static PaletteColor kDefault = [] { PaletteColor c; c.r = c.g = c.b = 80; c.name = "Default color (reset)"; c.isDefault = true; return c; }();
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - sz));
        ImGui::SetCursorPosY(pickY);
        Swatch("##default", kDefault, -1);
    }
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), pickY + sz + ImGui::GetStyle().ItemSpacing.y));
    if (m_wheel)
    {
        float f[3] = { m_pick.r / 255.f, m_pick.g / 255.f, m_pick.b / 255.f };
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 170.f * s));
        if (ImGui::ColorPicker3("##wheelpick", f, ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoAlpha))
        {
            m_pick.r = (int)std::lround(f[0] * 255.f); m_pick.g = (int)std::lround(f[1] * 255.f); m_pick.b = (int)std::lround(f[2] * 255.f);
            m_wheelDirty = true;
        }
        if (m_wheelDirty && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { Save(); m_wheelDirty = false; }
    }

    // --- Actions sur les pistes sélectionnées -------------------------------------------------------
    ImGui::Dummy(ImVec2(0.f, 2.f * s));
    ImGui::Separator();
    if (iconButton("##spread", ICON_SHUFFLE, false, "Spread: cycle the palette across the selected tracks") && !pal.colors.empty())
    {
        const std::vector<void*> tr = SelTracks();
        std::vector<int> cols;
        for (size_t i = 0; i < tr.size(); ++i) cols.push_back(Native(pal.colors[i % pal.colors.size()]));
        deferred::Post([tr, cols] {
            Undo_BeginBlock2(nullptr);
            for (size_t i = 0; i < tr.size(); ++i) SetMediaTrackInfo_Value((MediaTrack*)tr[i], "I_CUSTOMCOLOR", cols[i]);
            TrackList_AdjustWindows(false); UpdateArrange();
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: spread palette on selected tracks", -1);
        });
        m_status = "Spread on " + std::to_string(tr.size()) + " tracks";
    }
    ImGui::SameLine(0.f, 2.f * s);
    if (iconButton("##random", ICON_DICES, false, "Random: palette colors at random on the selected tracks") && !pal.colors.empty())
    {
        static std::mt19937 rng{ std::random_device{}() };
        const std::vector<void*> tr = SelTracks();
        std::vector<int> cols;
        for (size_t i = 0; i < tr.size(); ++i) cols.push_back(Native(pal.colors[rng() % pal.colors.size()]));
        deferred::Post([tr, cols] {
            Undo_BeginBlock2(nullptr);
            for (size_t i = 0; i < tr.size(); ++i) SetMediaTrackInfo_Value((MediaTrack*)tr[i], "I_CUSTOMCOLOR", cols[i]);
            TrackList_AdjustWindows(false); UpdateArrange();
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: random palette colors on selected tracks", -1);
        });
        m_status = "Random on " + std::to_string(tr.size()) + " tracks";
    }
    ImGui::SameLine(0.f, 10.f * s);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", m_drag ? m_target.c_str() : m_status.c_str());

    HandleDrag();
    HandleEyedrop();
    FitHeight(ImGui::GetCursorPosY());
}

} // namespace rvf
