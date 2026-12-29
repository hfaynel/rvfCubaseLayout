#include "views/AutoFadesView.h"
#include "core/CrashLog.h"
#include "core/Deferred.h"
#include "core/ReaperApi.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace rvf {

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

constexpr ImU32 kBg     = IM_COL32(0x2B, 0x2C, 0x2E, 255);
constexpr ImU32 kBox    = IM_COL32(0x1E, 0x1F, 0x21, 255);
constexpr ImU32 kFrame  = IM_COL32(0x5A, 0x5C, 0x60, 255);
constexpr ImU32 kCurve  = IM_COL32(0xE6, 0xE6, 0xE8, 255);
constexpr ImU32 kCurve2 = IM_COL32(0xE6, 0xE6, 0xE8, 120);
constexpr ImU32 kHint   = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kOn     = IM_COL32(0xD0, 0xD0, 0xD2, 255);   // forme choisie (bouton clair, icône sombre)

// --- Réglages de REAPER (variables de configuration, lues et écrites en mémoire) ---------------
double* CfgDouble(const char* name)
{
    int sz = 0;
    void* p = get_config_var(name, &sz);
    return p && sz == (int)sizeof(double) ? (double*)p : nullptr;
}
int* CfgInt(const char* name)
{
    int sz = 0;
    void* p = get_config_var(name, &sz);
    return p && sz == (int)sizeof(int) ? (int*)p : nullptr;
}
double GetD(const char* name, double def) { const double* p = CfgDouble(name); return p ? *p : def; }
int    GetI(const char* name, int def)    { const int* p = CfgInt(name); return p ? *p : def; }
void   SetD(const char* name, double v)   { if (double* p = CfgDouble(name)) *p = v; }
void   SetI(const char* name, int v)      { if (int* p = CfgInt(name)) *p = v; }

// --- Actions natives retrouvées par leur nom (pas par numéro, comme ailleurs) --------------------
int Native(const char* name)
{
    static std::vector<std::pair<std::string, int>> cache;
    for (const auto& [n, c] : cache) if (n == name) return c;
    int found = 0;
    KbdSectionInfo* sec = SectionFromUniqueID(0);
    for (int idx = 0;; ++idx)
    {
        const char* nm = nullptr;
        const int cmd = kbd_enumerateActions(sec, idx, &nm);
        if (cmd <= 0) break;
        if (nm && !std::strcmp(nm, name)) { found = cmd; break; }
    }
    cache.emplace_back(name, found);
    if (!found) crash::Note("AutoFades: action not found: %s", name);
    return found;
}
bool State(const char* name) { const int c = Native(name); return c && GetToggleCommandState(c) == 1; }
void Run(const char* name) { if (const int c = Native(name)) deferred::Post([c] { Main_OnCommand(c, 0); }); }

constexpr const char* kFadeEdit   = "Item: Toggle default fade-in/fade-out when editing media items";
constexpr const char* kFadeImport = "Item: Toggle default fade-in/fade-out when importing media items";
constexpr const char* kFadeRec    = "Item: Toggle default fade-in/fade-out when recording media items";
constexpr const char* kAutoXfade  = "Options: Auto-crossfade media items when editing";
constexpr const char* kSplitRespect = "Options: Respect toolbar auto-crossfade button on split";
constexpr const char* kSplitOn    = "Options: Enable crossfade on split (disregard toolbar auto-crossfade button)";
constexpr const char* kSplitOff   = "Options: Disable crossfade on split (disregard toolbar auto-crossfade button)";
constexpr const char* kSplitToggle= "Options: Toggle crossfade on split (disregard toolbar auto-crossfade button)";
constexpr const char* kSplitLeft  = "Options: Crossfade left when splitting";
constexpr const char* kSplitCenter= "Options: Crossfade center when splitting";
constexpr const char* kSplitRight = "Options: Crossfade right when splitting";
constexpr const char* kXfadeOverlapping = "Item: Crossfade any overlapping items";

// Formes de REAPER (C_FADEINSHAPE / deffadeshape / defxfadeshape, 0..6), libellés des crossfades de REAPER
const char* const kShapeTip[7] = {
    "Linear (crossfade: equal gain)", "Slight convex (crossfade: equal power)", "Slight concave", "Sharp convex",
    "Sharp concave", "Slight S-curve", "Sharp S-curve" };

// Courbe d'un fondu dans un cadre (in : montant ; sinon descendant)
void Curve(ImVec2 a, ImVec2 b, int shape, bool in, ImU32 color, float thick)
{
    ImVec2 prev{};
    const int steps = std::max(8, (int)(b.x - a.x));
    for (int i = 0; i <= steps; ++i)
    {
        const float u = (float)i / (float)steps;
        const float g = trk::FadeGain(shape, 0.0, in ? u : 1.f - u);
        const ImVec2 p(a.x + u * (b.x - a.x), b.y - g * (b.y - a.y));
        if (i) DL()->AddLine(prev, p, color, thick);
        prev = p;
    }
}

// Cadre d'aperçu (fond sombre, bord) avec une ou deux courbes
void Preview(const char* id, float w, float h, int shape, int mode /* 0 in, 1 out, 2 crossfade */)
{
    const float s = ui::S();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::Dummy(ImVec2(w, h));
    (void)id;
    DL()->AddRectFilled(a, b, kBox);
    DL()->AddRect(a, b, kFrame);
    const ImVec2 ia(a.x + 1.f, a.y + 2.f * s), ib(b.x - 1.f, b.y - 1.f);
    if (mode == 0 || mode == 2) Curve(ia, ib, shape, true, kCurve, 1.5f * s);
    if (mode == 1 || mode == 2) Curve(ia, ib, shape, false, mode == 2 ? kCurve2 : kCurve, 1.5f * s);
}

// Rangée des 7 formes (petites icônes de courbe) ; rend la forme cliquée, sinon -1
int ShapeRow(const char* id, int cur, bool in, float bw, float bh)
{
    const float s = ui::S();
    int clicked = -1;
    ImGui::PushID(id);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    DL()->AddRectFilled(o, ImVec2(o.x + bw * 7.f, o.y + bh), IM_COL32(0x3A, 0x3B, 0x3E, 255), 4.f * s);
    for (int k = 0; k < 7; ++k)
    {
        const ImVec2 a(o.x + k * bw, o.y), b(a.x + bw, a.y + bh);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(k);
        if (ImGui::InvisibleButton("##shape", ImVec2(bw, bh))) clicked = k;
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("%s", kShapeTip[k]);
        ImGui::PopID();
        if (k == cur) DL()->AddRectFilled(a, b, kOn, 4.f * s);
        else if (hov) DL()->AddRectFilled(a, b, IM_COL32(0x4A, 0x4B, 0x4E, 255), 4.f * s);
        const float m = std::floor(bh * 0.25f);
        Curve(ImVec2(a.x + m, a.y + m), ImVec2(b.x - m, b.y - m), k, in, k == cur ? IM_COL32(0x16, 0x16, 0x18, 255) : kCurve, 1.3f * s);
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + bh));
    ImGui::Dummy(ImVec2(bw * 7.f, 0.f));
    ImGui::PopID();
    return clicked;
}

// Titre de section façon Cubase : texte gras puis une ligne jusqu'au bord
void Section(const char* label)
{
    const float s = ui::S();
    ImGui::Dummy(ImVec2(0, 6.f * s));
    ImGui::PushFont(theme::Bold());
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    const ImVec2 r = ImGui::GetItemRectMax(), l = ImGui::GetItemRectMin();
    const float y = std::floor((l.y + r.y) * 0.5f) + 0.5f;
    DL()->AddLine(ImVec2(r.x + 8.f * s, y), ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 16.f * s, y), kFrame, 1.f);
    ImGui::Dummy(ImVec2(0, 2.f * s));
}

// Fondus par défaut posés sur les items sélectionnés (longueur et forme réglées ici)
void ApplyToSelected()
{
    const double len = GetD("deffadelen", 0.01);
    const int shape = GetI("deffadeshape", 0);
    const int n = CountSelectedMediaItems(nullptr);
    if (!n) return;
    Undo_BeginBlock2(nullptr);
    for (int i = 0; i < n; ++i)
    {
        MediaItem* it = GetSelectedMediaItem(nullptr, i);
        const double ilen = GetMediaItemInfo_Value(it, "D_LENGTH");
        const double l = std::min(len, ilen * 0.5);
        SetMediaItemInfo_Value(it, "D_FADEINLEN", l);
        SetMediaItemInfo_Value(it, "D_FADEOUTLEN", l);
        SetMediaItemInfo_Value(it, "C_FADEINSHAPE", shape);
        SetMediaItemInfo_Value(it, "C_FADEOUTSHAPE", shape);
    }
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: default fades on selected events", 4);
}

AutoFadesView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

} // namespace

namespace autofades {

void Toggle()
{
    if (!s_wnd)
    {
        auto v = std::make_unique<AutoFadesView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) { s_wnd->Close(); return; }
    s_wnd->Open();
    if (HWND h = s_wnd->Hwnd()) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
    s_wnd->RenderNow();
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

} // namespace autofades

bool AutoFadesView::NeedsRender()
{
    // Réglages changés ailleurs (préférences, actions, toolbar de REAPER) : la fenêtre suit
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix((uint64_t)(GetD("deffadelen", 0.0) * 1e6));
    mix((uint64_t)(GetD("defsplitxfadelen", 0.0) * 1e6));
    mix((uint64_t)GetI("deffadeshape", 0));
    mix((uint64_t)GetI("defxfadeshape", 0));
    for (const char* a : { kFadeEdit, kFadeImport, kFadeRec, kAutoXfade, kSplitRespect, kSplitToggle, kSplitLeft, kSplitCenter, kSplitRight })
        mix((uint64_t)State(a));
    const bool changed = h != m_lastSig;
    m_lastSig = h;
    return changed;
}

void AutoFadesView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { RequestClose(); return; }

    const float m = std::floor(16.f * s);
    const float W = ws.x - 2.f * m;
    ImGui::SetCursorScreenPos(ImVec2(wp.x + m, wp.y + 8.f * s));
    ImGui::BeginGroup();

    // Champ de durée en ms (glisser, Ctrl+clic pour taper) écrit dans une variable de REAPER
    auto msField = [&](const char* id, const char* cfg, float* shown, bool* editing, float maxMs, const char* tip) {
        if (!*editing) *shown = (float)(GetD(cfg, 0.0) * 1000.0);
        ImGui::SetNextItemWidth(110.f * s);
        ImGui::DragFloat(id, shown, 0.5f, 0.f, maxMs, *shown < 10.f ? "%.1f ms" : "%.0f ms", ImGuiSliderFlags_AlwaysClamp);
        *editing = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) SetD(cfg, *shown / 1000.0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nDrag, or Ctrl+click to type", tip);
    };
    auto check = [&](const char* label, const char* action, const char* tip) {
        bool on = State(action);
        if (!Native(action)) ImGui::BeginDisabled();
        if (ImGui::Checkbox(label, &on)) Run(action);
        if (!Native(action)) ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
    };

    // --- Auto Fades ------------------------------------------------------------------------------
    Section("Auto Fades");
    const float col2 = W * 0.55f;
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        check("Auto Fade In / Out when editing", kFadeEdit, "Default fade-in and fade-out on items created by editing\n(split, glue, paste...)");
        check("Auto Fade In / Out when importing", kFadeImport, "Default fade-in and fade-out on imported media");
        check("Auto Fade In / Out when recording", kFadeRec, "Default fade-in and fade-out on recorded items");
        const ImVec2 after = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(p.x + col2, p.y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Length");
        ImGui::SameLine(p.x + col2 + 70.f * s - ImGui::GetWindowPos().x);
        msField("##fadelen", "deffadelen", &m_fadeMs, &m_editFade, 2000.f, "Length of the automatic fade-in / fade-out");
        ImGui::SetCursorScreenPos(ImVec2(p.x + col2, ImGui::GetCursorScreenPos().y + 4.f * s));
        if (ImGui::Button("Apply to Selected Events", ImVec2(W - col2, 0)))
            deferred::Post([] { ApplyToSelected(); });
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Set this fade-in / fade-out (length and shape) on the selected items");
        ImGui::SetCursorScreenPos(ImVec2(p.x, std::max(after.y, ImGui::GetCursorScreenPos().y)));
    }

    // --- Fades (forme commune aux fondus entrants et sortants dans REAPER) -------------------------
    Section("Fades");
    {
        const int shape = std::clamp(GetI("deffadeshape", 0), 0, 6);
        const float gapX = 24.f * s, pw = std::floor((W - gapX) * 0.5f), ph = std::floor(110.f * s);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::TextDisabled("Fade In");
        Preview("in", pw, ph, shape, 0);
        ImGui::SetCursorScreenPos(ImVec2(p.x + pw + gapX, p.y));
        ImGui::BeginGroup();
        ImGui::TextDisabled("Fade Out");
        Preview("out", pw, ph, shape, 1);
        ImGui::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(p.x, ImGui::GetCursorScreenPos().y + 4.f * s));
        const float bw = std::floor(std::min(34.f * s, pw / 7.f)), bh = std::floor(26.f * s);
        if (const int k = ShapeRow("fadein", shape, true, bw, bh); k >= 0) SetI("deffadeshape", k);
        ImGui::SameLine(0.f, 0.f);
        ImGui::SetCursorScreenPos(ImVec2(p.x + pw + gapX, ImGui::GetCursorScreenPos().y));
        if (const int k = ShapeRow("fadeout", shape, false, bw, bh); k >= 0) SetI("deffadeshape", k);
        ImGui::PushStyleColor(ImGuiCol_Text, kHint);
        ImGui::TextUnformatted("REAPER uses one shape for both fade-in and fade-out.");
        ImGui::PopStyleColor();
    }

    // --- Crossfades ------------------------------------------------------------------------------
    Section("Crossfades");
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        check("Auto Crossfades", kAutoXfade, "Overlapping items crossfade automatically when editing\n(REAPER: Options > Auto-crossfade media items when editing)");
        // Crossfade à la découpe : suit l'auto-crossfade, toujours, ou jamais
        const bool respect = State(kSplitRespect), always = State(kSplitToggle);
        int mode = respect ? 0 : (always ? 1 : 2);
        static const char* kModes[] = { "Like Auto Crossfades", "Always", "Never" };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Crossfade on split");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180.f * s);
        if (ImGui::Combo("##splitmode", &mode, kModes, 3))
            Run(mode == 0 ? kSplitRespect : (mode == 1 ? kSplitOn : kSplitOff));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("When an item is split, the two parts overlap and crossfade");
        int where = State(kSplitLeft) ? 0 : (State(kSplitRight) ? 2 : 1);
        static const char* kWhere[] = { "Left of the cut", "Centered on the cut", "Right of the cut" };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Position");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180.f * s);
        if (ImGui::Combo("##splitpos", &where, kWhere, 3))
            Run(where == 0 ? kSplitLeft : (where == 1 ? kSplitCenter : kSplitRight));
        const ImVec2 after = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(p.x + col2, p.y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Length");
        ImGui::SameLine(p.x + col2 + 70.f * s - ImGui::GetWindowPos().x);
        msField("##splitlen", "defsplitxfadelen", &m_splitMs, &m_editSplit, 5000.f, "Length of the crossfade created by a split");
        ImGui::SetCursorScreenPos(ImVec2(p.x + col2, ImGui::GetCursorScreenPos().y + 4.f * s));
        if (ImGui::Button("Crossfade Overlapping Events", ImVec2(W - col2, 0))) Run(kXfadeOverlapping);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Crossfade the selected items that overlap\n(REAPER: Item > Crossfade any overlapping items)");
        ImGui::SetCursorScreenPos(ImVec2(p.x, std::max(after.y, ImGui::GetCursorScreenPos().y) + 6.f * s));

        const int xs = std::clamp(GetI("defxfadeshape", 0), 0, 6);
        const float pw = std::floor(W * 0.5f), ph = std::floor(110.f * s);
        const ImVec2 q = ImGui::GetCursorScreenPos();
        Preview("xfade", pw, ph, xs, 2);
        const float bw = std::floor(std::min(34.f * s, pw / 7.f)), bh = std::floor(26.f * s);
        ImGui::SetCursorScreenPos(ImVec2(q.x, ImGui::GetCursorScreenPos().y + 4.f * s));
        if (const int k = ShapeRow("xfade", xs, true, bw, bh); k >= 0) SetI("defxfadeshape", k);
        // Raccourcis Cubase : Equal Gain = linéaire, Equal Power = convexe légère
        ImGui::SetCursorScreenPos(ImVec2(q.x + pw + 24.f * s, q.y));
        ImGui::BeginGroup();
        bool eg = xs == 0, ep = xs == 1;
        if (ImGui::Checkbox("Equal Gain", &eg) && eg) SetI("defxfadeshape", 0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Linear crossfade: the gains add up to 1");
        if (ImGui::Checkbox("Equal Power", &ep) && ep) SetI("defxfadeshape", 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Slight convex crossfade: constant power (no dip in level)");
        ImGui::EndGroup();
    }

    ImGui::Dummy(ImVec2(0, 8.f * s));
    ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    ImGui::TextWrapped("These are REAPER's global settings (Preferences > Project > Media Item Defaults, Options): "
                       "they apply to new items in every project.");
    ImGui::PopStyleColor();
    ImGui::EndGroup();
}

} // namespace rvf
