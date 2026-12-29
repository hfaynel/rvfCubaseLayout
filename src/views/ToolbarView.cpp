#include "views/ToolbarView.h"
#include "core/Deferred.h"
#include "platform/NativeMenu.h"
#include "core/MouseTools.h"
#include "core/DelayComp.h"
#include "views/DelayCompView.h"
#include "views/PaletteView.h"
#include "views/RemoveSilenceView.h"
#include "core/RemoveSilence.h"
#include "views/ExportView.h"
#include "views/TrackUtil.h"
#include "views/AutoFadesView.h"
#include "core/ProjectBundle.h"
#include "core/ReaperApi.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"

#include <cfloat>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Actions de REAPER utilisées
constexpr int kUndo = 40029, kRedo = 40030, kSnap = 1157, kUnsoloAll = 40340;
constexpr int kAutoFollow = 40070;   // Options: Move envelope points with media items (« Automation Follows Events »)

// Nos fenêtres (actions enregistrées dans main.cpp), à droite de la barre
// newGroup : un espace de groupe avant ce bouton (fenêtres de travail | réglages)
struct WinToggle { const char* action; const char* icon; const char* fallback; const char* tip; bool newGroup = false; };
const WinToggle kWindows[] = {
    { "_RVF_STUDIO_LEFTZONE",        "#zoneLeft",  "L",  "Left Zone (Channel + Inspector)" },
    { "_RVF_STUDIO_TRANSPORT",       "#zoneBottom", "T", "Transport (bottom)" },
    { "_RVF_STUDIO_MIXCONSOLE",      "#mixer",     "Mx", "MixConsole" },
    { "_RVF_STUDIO_LOWERZONE",       "#editorWin", "E",  "rvf Editor (floating editor of the selected event)" },
    { "_RVF_STUDIO_SHAPES",          "#automation", ICON_SPLINE, "Automation Shapes (library of automation shapes)" },
    { "_RVF_STUDIO_MODULATORS",      "#modulators", "LFO", "Modulators (LFO, Envelope Follower, Step... of the selected track)" },
    { "_RVF_STUDIO_AUDIOCONNECTIONS","#audioConn", "IO", "Audio Connections (input / output buses, external effects)", true },
    { "_RVF_STUDIO_SETTINGS",        "#settings",  "S",  "Settings (UI size, heights, colors)" },
};

int Cmd(const char* named) { return NamedCommandLookup(named); }

// Actions lancées comme un raccourci : message WM_COMMAND à la fenêtre principale de REAPER, traité
// hors de tout rendu. (Pas deferred::Post : fermer une fenêtre pendant la boucle de rendu d'une autre
// fenêtre retirait une entrée de la liste des fenêtres en cours de parcours -> crash.)
void Run(int cmd) { if (cmd) PostMessage(GetMainHwnd(), WM_COMMAND, (WPARAM)cmd, 0); }

// Valeurs de grille proposées (en rondes : 0.25 = noire), droites puis triolets
struct GridVal { double div; const char* label; };
const GridVal kGrid[] = {
    { 1.0, "1/1" }, { 0.5, "1/2" }, { 0.25, "1/4" }, { 0.125, "1/8" }, { 0.0625, "1/16" }, { 0.03125, "1/32" },
    { 0.015625, "1/64" }, { 0.0078125, "1/128" },
    { 1.0 / 3.0, "1/2 Triplet" }, { 1.0 / 6.0, "1/4 Triplet" }, { 1.0 / 12.0, "1/8 Triplet" }, { 1.0 / 24.0, "1/16 Triplet" },
    { 1.0 / 48.0, "1/32 Triplet" },
};

double GridDivision()
{
    double div = 0.0;
    GetSetProjectGrid(nullptr, false, &div, nullptr, nullptr);
    return div;
}

std::string GridLabel(double div)
{
    for (const GridVal& g : kGrid)
        if (std::fabs(g.div - div) < 1e-9)
        {
            std::string s = g.label;
            if (const size_t t = s.find(" Triplet"); t != std::string::npos) s = s.substr(0, t) + "T";
            return s;
        }
    char buf[32];
    if (div > 0.0 && std::fabs(1.0 / div - std::round(1.0 / div)) < 1e-6) std::snprintf(buf, sizeof(buf), "1/%d", (int)std::lround(1.0 / div));
    else std::snprintf(buf, sizeof(buf), "%.4g", div);
    return buf;
}

// Menu Windows (une barre de 40 px ne peut pas contenir un menu ImGui) : après la frame
using ui::MenuItem;
using ui::NativeMenu;

bool AnyTrack(const char* key)
{
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (GetMediaTrackInfo_Value(GetTrack(nullptr, i), key) != 0.0) return true;
    return false;
}

} // namespace

uint64_t ToolbarView::Signature() const
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t v) { h = (h ^ (uint64_t)v) * 1099511628211ull; };
    mix(GetProjectStateChangeCount(nullptr));
    mix(GetToggleCommandState(kSnap));
    mix(GetToggleCommandState(kAutoFollow));
    mix(GetGlobalAutomationOverride());
    mix((int64_t)std::llround(GridDivision() * 1e6));
    mix(tools::Current());
    mix(dcomp::IsActive());
    mix(trk::QLink());
    mix(autofades::IsOpen());
    mix(bundle::Busy());
    if (bundle::Busy()) mix((uint64_t)(bundle::Progress() * 100.f));   // barre de progression du bouton Bundle
    for (const WinToggle& w : kWindows) if (const int c = Cmd(w.action)) mix(GetToggleCommandState(c));
    return h;
}

bool ToolbarView::NeedsRender()
{
    const uint64_t sig = Signature();
    if (m_relayout) { m_relayout = false; return true; }
    if (sig == m_lastSig) return false;
    m_lastSig = sig;
    return true;
}

void ToolbarView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float H = std::floor(24.f * s), gap = std::floor(8.f * s), pad = std::floor(2.f * s);   // serrés, comme Cubase
    const float y0 = std::floor(wp.y + std::max(2.f * s, (ws.y - H) * 0.5f));
    // Icônes 4 px plus grandes que le texte (à 100 %) : échelle des icônes Cubase, taille des icônes Lucide
    const float iconPx = ImGui::GetFontSize() + 4.f * s;
    const float iconK = 0.9f * iconPx / ImGui::GetFontSize();
    auto iconText = [&](ImVec2 c, ImU32 color, const char* t) {
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(iconPx, FLT_MAX, 0.f, t);
        DL()->AddText(ImGui::GetFont(), iconPx, ImVec2(std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)), color, t);
    };
    float x = wp.x + 8.f * s;

    // Bouton carré : fond sombre, allumé = couleur (onColor) avec icône sombre, comme Cubase
    // grouped : bouton d'un groupe collé (fond commun dessiné avant, seulement le survol ici)
    auto button = [&](const char* id, const char* icon, const char* fallback, bool on, ImU32 onColor, const char* tip, float w = 0.f,
                      bool grouped = false, ImU32 base = 0) {   // base : fond au repos (0 = gris)
        if (w <= 0.f) w = H;
        ImGui::SetCursorScreenPos(ImVec2(x, y0));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, H));
        const bool hov = ImGui::IsItemHovered();
        if (hov && tip) ImGui::SetTooltip("%s", tip);
        const ImVec2 a(x, y0), b(x + w, y0 + H);
        if (!grouped || on || hov)
            DL()->AddRectFilled(a, b, on ? onColor : base ? (hov ? Lighten(base, 0.1f) : base)
                                                          : (hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x36, 0x37, 0x3A, 255)), 3.f * s);
        const ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
        const ImU32 ic = on ? IM_COL32(0x16, 0x16, 0x18, 255) : col::Text;
        if (!ui::ExternalIcon(DL(), c, ic, icon, iconK)) iconText(c, ic, fallback);
        x += w + (grouped ? 0.f : pad);
        return clicked;
    };
    auto endGroup = [&] { x += gap - pad; };
    const ImU32 lit = IM_COL32(0xC8, 0xC8, 0xCA, 255);

    // --- Export Audio Mixdown (fenêtre d'export), tout à gauche -------------------------------------
    {
        // Fond coloré discret : le bouton ressort un peu (couleur réglable dans Settings)
        if (button("##export", "#export", ICON_SEND, exportview::IsOpen(), lit, "Export Audio Mixdown (master or tracks)",
                   0.f, false, col::ExportButton))
            deferred::Post([] { exportview::Toggle(); });
        // Project Bundle (façon Sonar) : projet et médias dans un .zip ; barre de progression pendant le travail
        const bool busy = bundle::Busy();
        char tip[96];
        if (busy) std::snprintf(tip, sizeof(tip), "Project bundle... %d%%", (int)(bundle::Progress() * 100.f));
        if (button("##bundle", "#bundle", "Zip", false, lit,
                   busy ? tip : "Create Project Bundle (project and its media in a .zip)\nRight-click: Load Project Bundle") && !busy)
            Run(Cmd("_RVF_STUDIO_BUNDLE"));
        if (!busy && ImGui::IsItemClicked(ImGuiMouseButton_Right))
            NativeMenu(GetMainHwnd(), {
                { "Create Project Bundle...", false, [] { Run(Cmd("_RVF_STUDIO_BUNDLE")); } },
                { "Load Project Bundle...", false, [] { Run(Cmd("_RVF_STUDIO_BUNDLE_LOAD")); } },
            });
        if (busy)
        {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const float bh = std::max(2.f, std::floor(3.f * s));
            DL()->AddRectFilled(ImVec2(a.x + 2.f * s, b.y - bh - 1.f * s), ImVec2(b.x - 2.f * s, b.y - 1.f * s), IM_COL32(0x16, 0x16, 0x18, 255));
            DL()->AddRectFilled(ImVec2(a.x + 2.f * s, b.y - bh - 1.f * s),
                                ImVec2(a.x + 2.f * s + (b.x - a.x - 4.f * s) * bundle::Progress(), b.y - 1.f * s), col::Accent);
        }
        endGroup();
    }

    // --- Hub (maison, comme Cubase) ----------------------------------------------------------------
    {
        if (button("##hub", "#home", "H", false, lit, "Open Hub")) Run(Cmd("_RVF_STUDIO_HUB"));
        endGroup();
    }

    // --- Annuler / rétablir : un seul cadre pour les deux (Cubase) ---------------------------------
    {
        DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + 2.f * H, y0 + H), IM_COL32(0x36, 0x37, 0x3A, 255), 3.f * s);
        char tip[300];
        const char* u = Undo_CanUndo2(nullptr);
        std::snprintf(tip, sizeof(tip), "Undo%s%s", u ? ": " : "", u ? u : "");
        if (button("##undo", "#undo", "<", false, lit, tip, 0.f, true)) Run(kUndo);
        const char* r = Undo_CanRedo2(nullptr);
        std::snprintf(tip, sizeof(tip), "Redo%s%s", r ? ": " : "", r ? r : "");
        if (button("##redo", "#redo", ">", false, lit, tip, 0.f, true)) Run(kRedo);
        x += pad;
        endGroup();
    }

    // --- Ajouter une piste instrument (dialogue façon Cubase) -------------------------------------
    {
        if (button("##addinst", ICON_PIANO, "+I", false, lit, "Add Instrument Track..."))
            Run(Cmd("_RVF_STUDIO_ADD_INSTRUMENT_TRACK"));
        endGroup();
    }

    // Fenêtres de rvfCubaseLayout, alignées à droite (comme les zones de Cubase) : leur début
    int nWin = 0, nGroups = 0;   // fenêtres présentes (action enregistrée), espaces de groupe entre elles
    for (const WinToggle& w : kWindows)
        if (Cmd(w.action)) { if (w.newGroup && nWin) ++nGroups; ++nWin; }
    const float rightX = wp.x + ws.x - (nWin * H + (nWin - 1) * pad + nGroups * (gap - pad)) - 8.f * s;

    // --- Bloc du milieu (M ... palette) : centré dans la Toolbar, sans chevaucher les côtés ----------
    const float leftEnd = x;
    if (m_centerW > 0.f)
        x = std::max(leftEnd, std::min(std::floor(wp.x + (ws.x - m_centerW) * 0.5f), rightX - gap - m_centerW));
    const float centerX = x;

    // --- Mute / Solo : allumés si une piste est mute / solo ; clic = tout désactiver ---------------
    {
        // Mute : les pistes désactivées (Disable Track) ne comptent pas et restent muettes
        const bool anyMute = trk::AnyMuted(), anySolo = AnyTrack("I_SOLO");
        if (button("##mute", "M", "M", anyMute, col::Mute, anyMute ? "Some tracks are muted\nClick: unmute all tracks" : "No muted track"))
            if (anyMute) deferred::Post([] { trk::UnmuteAll(); });
        if (button("##solo", "S", "S", anySolo, col::Solo, anySolo ? "Some tracks are soloed\nClick: unsolo all tracks" : "No soloed track"))
            if (anySolo) Run(kUnsoloAll);
        // Q-Link (Cubase) : un réglage sur une piste sélectionnée s'applique à toutes les pistes sélectionnées
        const bool ql = trk::QLink();
        if (button("##qlink", ICON_LINK, ICON_LINK, ql, lit,
                   ql ? "Q-Link: ON\nChanges on a selected track (M, S, arm, monitor, R W, phase, volume, pan)\n"
                        "apply to all selected tracks; volume and pan keep their offsets"
                      : "Q-Link: changes on a selected track apply to all selected tracks"))
            trk::SetQLink(!ql);
        endGroup();
    }

    // --- Automation de tout le projet (override global de REAPER) ---------------------------------
    {
        const int ov = GetGlobalAutomationOverride();   // -1 = aucun, 1 = read, 4 = latch...
        const bool r = ov == 1, w = ov == 2 || ov == 3 || ov == 4;
        if (button("##autoread", "R", "R", r, IM_COL32(0x4C, 0xC0, 0x5A, 255),
                   r ? "Read automation: all tracks (global override)\nClick: back to each track's own mode"
                     : "Read automation on all tracks (global override)"))
            { const int v = r ? -1 : 1; deferred::Post([v] { SetGlobalAutomationOverride(v); }); }
        if (button("##autowrite", "W", "W", w, IM_COL32(0xD9, 0x4E, 0x36, 255),
                   w ? "Write automation: all tracks (global override)\nClick: back to each track's own mode"
                     : "Write automation on all tracks (global override, Latch:\nwrites the controls you touch)"))
            { const int v = w ? -1 : 4; deferred::Post([v] { SetGlobalAutomationOverride(v); }); }
        endGroup();
    }

    // --- Constrain Delay Compensation (Cubase) : ouvre la fenêtre des latences ; orange = contrainte active
    {
        const bool cdc = dcomp::IsActive();
        if (button("##cdc", "#cdc", ICON_TIMER, cdc, IM_COL32(0xF0, 0x8A, 0x24, 255),
                   cdc ? "Constrain Delay Compensation is ON: high-latency plugins are bypassed\nClick: Delay Compensation window"
                       : "Delay Compensation: plugin latencies, Constrain Delay Compensation"))
            dcompview::Toggle();
        endGroup();
    }

    // --- Automation Follows Events (Cubase) : les points d'automation suivent les items déplacés ---
    {
        const bool follow = GetToggleCommandState(kAutoFollow) == 1;
        if (button("##autofollow", "#autoFollow", "AF", follow, lit,
                   follow ? "Automation Follows Events: ON\n(REAPER: Move envelope points with media items)"
                          : "Automation Follows Events: OFF\n(REAPER: Move envelope points with media items)"))
            Run(kAutoFollow);
        endGroup();
    }

    // --- Outils de la souris (Object, Range, Split, Glue, Erase, Zoom, Mute, Draw) ---------------
    {
        const tools::Tool cur = tools::Current();
        for (int t = 0; t < tools::Count; ++t)
        {
            const tools::ToolInfo& ti = tools::Info((tools::Tool)t);
            const std::string action = std::string("_RVF_STUDIO_TOOL_") + ti.id;
            ImGui::PushID(t);
            if (button("##tool", ti.icon, ti.fallback, t == cur, lit, ti.tip))
                Run(Cmd(action.c_str()));   // change les mouse modifiers : hors du dessin
            ImGui::PopID();
        }
        // Remove Silence, à côté des outils : clic = appliquer aux items sélectionnés (derniers réglages),
        // clic droit = réglages (boîte sous l'icône)
        {
            const float bx = x;
            const rmsil::Settings st = rmsil::Load();
            char tip[256];
            std::snprintf(tip, sizeof(tip),
                          "Remove Silence: cut the silences out of the selected audio events\n"
                          "Threshold %.1f dB, min. silence %.0f ms, min. sound %.0f ms, pre-roll %.0f ms, post-roll %.0f ms, fades %.0f ms\n"
                          "Click: apply   Right-click: settings",
                          st.thresholdDb, st.minSilenceMs, st.minSoundMs, st.preRollMs, st.postRollMs, st.fadeMs);
            const bool rsOn = rmsilview::IsOpen();
            if (button("##rmsilence", "#rmSilence", "", rsOn, lit, tip))
                deferred::Post([] { rmsil::ApplyWithSaved(); });
            // Sans la police d'icônes rvf (icône U+EF0E) : même dessin à la main, deux formes d'onde et une
            // ligne de petits points (le silence) entre elles
            if (!theme::ExternalGlyph("#rmSilence"))
            {
                const ImU32 ic = rsOn ? IM_COL32(0x16, 0x16, 0x18, 255) : col::Text;
                const float u = std::floor(H * 0.62f) / 20.f;   // grille 20 × 20 de l'icône
                const ImVec2 o(std::floor(bx + (H - 20.f * u) * 0.5f), std::floor(y0 + (H - 20.f * u) * 0.5f));
                const auto bar = [&](float x, float w, float y1, float y2) {
                    DL()->AddRectFilled(ImVec2(o.x + x * u, o.y + y1 * u), ImVec2(o.x + (x + w) * u, o.y + y2 * u), ic);
                };
                // Deux formes d'onde différentes (pas de symétrie) : 4 barres fines à gauche, 3 à droite
                bar(0.8f, 1.3f, 7.f, 13.f); bar(2.4f, 1.3f, 2.5f, 17.5f); bar(4.f, 1.3f, 5.5f, 14.5f); bar(5.6f, 1.3f, 1.f, 19.f);
                bar(13.3f, 1.5f, 4.5f, 15.5f); bar(15.4f, 1.5f, 7.5f, 12.5f); bar(17.5f, 1.5f, 2.5f, 17.5f);
                for (const float dx : { 7.05f, 9.3f, 11.55f })   // le silence : une ligne de points
                    DL()->AddRectFilled(ImVec2(o.x + dx * u, o.y + 9.3f * u), ImVec2(o.x + (dx + 1.4f) * u, o.y + 10.7f * u), ic);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                POINT o{ 0, 0 };
                ClientToScreen(m_host, &o);
                const RECT btn{ o.x + (LONG)bx, o.y + (LONG)y0, o.x + (LONG)(bx + H), o.y + (LONG)(y0 + H) };
                deferred::Post([btn] { rmsilview::Toggle(btn); });
            }
        }
        endGroup();
    }

    // --- Snap et valeur de grille (Q) --------------------------------------------------------------
    {
        const bool snap = GetToggleCommandState(kSnap) == 1;
        if (button("##snap", "#snap", "Sn", snap, IM_COL32(0x59, 0xB9, 0xFF, 255), "Snap to grid")) Run(kSnap);
        const double div = GridDivision();
        const std::string label = GridLabel(div);
        const float qw = std::floor(H + ImGui::CalcTextSize("1/128T").x + 26.f * s);
        ImGui::SetCursorScreenPos(ImVec2(x, y0));
        const bool clicked = ImGui::InvisibleButton("##grid", ImVec2(qw, H));
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Grid / quantize value of the project");
        DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + qw, y0 + H), hov ? IM_COL32(0x2A, 0x2B, 0x2E, 255) : IM_COL32(0x1E, 0x1F, 0x21, 255), 3.f * s);
        DL()->AddRect(ImVec2(x, y0), ImVec2(x + qw, y0 + H), IM_COL32(0x50, 0x52, 0x55, 255), 3.f * s);
        const float cy = y0 + H * 0.5f;
        if (!ui::ExternalIcon(DL(), ImVec2(x + H * 0.5f, cy), col::Text, "#quantize", iconK * 0.85f / 0.9f))
            DL()->AddText(ImVec2(x + 6.f * s, cy - ImGui::GetFontSize() * 0.5f), col::Text, "Q");
        DL()->AddText(ImVec2(x + H, std::floor(cy - ImGui::GetFontSize() * 0.5f)), col::Text, label.c_str());
        const float ax = x + qw - 11.f * s, k = 3.5f * s;
        DL()->AddTriangleFilled(ImVec2(ax - k, cy - k * 0.5f), ImVec2(ax + k, cy - k * 0.5f), ImVec2(ax, cy + k * 0.7f), col::Text);
        if (clicked)
        {
            std::vector<MenuItem> items;
            for (size_t i = 0; i < sizeof(kGrid) / sizeof(kGrid[0]); ++i)
            {
                if (i == 8) items.push_back({ "-", false, nullptr });
                const double d = kGrid[i].div;
                items.push_back({ kGrid[i].label, std::fabs(d - div) < 1e-9, [d] {
                    double v = d;
                    GetSetProjectGrid(nullptr, true, &v, nullptr, nullptr);
                    UpdateArrange();
                } });
            }
            NativeMenu(m_host, std::move(items));
        }
        x += qw + pad;
        endGroup();
    }

    // --- Auto Fades (fenêtre des fondus et crossfades automatiques) ---------------------------------
    {
        if (button("##autofades", "#xfade", "F", autofades::IsOpen(), lit, "Auto Fades: fades and crossfades of new events"))
            deferred::Post([] { autofades::Toggle(); });
        endGroup();
    }

    // --- Palette de couleurs : [palette ▼], la boîte s'ouvre juste en dessous ------------------------
    {
        const float pw = std::floor(H + 16.f * s);
        ImGui::SetCursorScreenPos(ImVec2(x, y0));
        const bool clicked = ImGui::InvisibleButton("##palette", ImVec2(pw, H));
        const bool hov = ImGui::IsItemHovered();
        const bool open = palette::IsOpen();
        if (hov) ImGui::SetTooltip("Color palette: drag a color onto a track or an item");
        DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + pw, y0 + H), open ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : (hov ? IM_COL32(0x2A, 0x2B, 0x2E, 255) : IM_COL32(0x1E, 0x1F, 0x21, 255)), 3.f * s);
        DL()->AddRect(ImVec2(x, y0), ImVec2(x + pw, y0 + H), IM_COL32(0x50, 0x52, 0x55, 255), 3.f * s);
        const float cy = y0 + H * 0.5f;
        const ImVec2 ic(std::floor(x + H * 0.5f + 1.f * s), std::floor(cy));
        if (!ui::ExternalIcon(DL(), ic, col::Text, "#palette", iconK)) iconText(ic, col::Text, ICON_PALETTE);
        const float ax = x + pw - 9.f * s, k = 3.5f * s;
        DL()->AddTriangleFilled(ImVec2(ax - k, cy - k * 0.5f), ImVec2(ax + k, cy - k * 0.5f), ImVec2(ax, cy + k * 0.7f), col::Text);
        if (clicked)
        {
            POINT o{ 0, 0 };
            ClientToScreen(m_host, &o);
            const RECT btn{ o.x + (LONG)x, o.y + (LONG)y0, o.x + (LONG)(x + pw), o.y + (LONG)(y0 + H) };
            deferred::Post([btn] { palette::Toggle(btn); });
        }
        x += pw + pad;
        endGroup();
    }

    // Largeur du bloc du milieu (sans le dernier écart) : recentré à l'image suivante si elle change
    const float centerW = x - (gap - pad) - pad - centerX;
    if (std::fabs(centerW - m_centerW) > 0.5f) { m_centerW = centerW; m_relayout = true; }

    // --- Fenêtres de rvfCubaseLayout, alignées à droite ---------------------------------------------
    {
        x = std::max(x, rightX);
        bool first = true;
        for (const WinToggle& w : kWindows)
        {
            const int c = Cmd(w.action);
            if (!c) continue;
            if (w.newGroup && !first) endGroup();   // même espace qu'entre Export et Hub
            first = false;
            const bool on = c && GetToggleCommandState(c) == 1;
            ImGui::PushID(w.action);
            if (button("##win", w.icon, w.fallback, on, lit, w.tip) && c)
                Run(c);   // ouvrir / fermer une fenêtre : après la frame
            ImGui::PopID();
        }
    }
}

} // namespace rvf
