#include "views/MixConsoleView.h"
#include "core/SideChain.h"
#include "views/ChannelEqView.h"
#include "views/InspectorPane.h"
#include "views/ThemeTint.h"
#include "views/TrackUtil.h"
#include "views/ExportView.h"
#include "core/AudioIO.h"
#include "core/Deferred.h"
#include "core/LinkGroups.h"
#include "core/ExtData.h"
#include "core/Prof.h"
#include "core/Settings.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/EditorToolbar.h"   // DrawGlyphCentered
#include "ui/IconsData.h"

#include "imgui.h"
#include "imgui_internal.h"   // GetActiveID
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rvf {

using namespace rvf::theme;

namespace {
constexpr int kToggleMixer = 40078;   // View: Toggle mixer visible

const char* kSectionNames[] = { "Routing", "Phase", "Inserts", "Sends", "Notepad", "EQ" };

// Écoute rapide du master (Flip, Mid, Side) : sorties matérielles recâblées (core/AudioIO)
void ToggleMasterListen(audioio::Listen mode)
{
    MediaTrack* m = GetMasterTrack(nullptr);
    audioio::SetMasterListen(m, audioio::MasterListen(m) == mode ? audioio::Listen::Normal : mode);
}

// Fond des tranches (Cubase : gris sombre ; tranche sélectionnée un peu plus claire)
const ImU32 kStripBase  = col::rgb(0x26, 0x28, 0x29);

// a -> b (t = 0..1), alpha de a
ImU32 Mix(ImU32 a, ImU32 b, float t)
{
    auto ch = [&](int sh) {
        const float x = (float)((a >> sh) & 255), y = (float)((b >> sh) & 255);
        return (ImU32)std::clamp((int)std::lround(x + (y - x) * t), 0, 255) << sh;
    };
    return ch(0) | ch(8) | ch(16) | (a & 0xFF000000u);
}

// Colorisation des tranches façon MixConsole de Cubase (l'inverse de la liste de pistes) : toute la
// colonne prend une teinte sombre de la couleur de piste, en-têtes et emplacements dérivés de la même
// couleur. Les couleurs du thème sont surchargées le temps de dessiner la tranche, puis rétablies.
// Proportions mesurées sur Cubase 15 (fond = 1/3 de la couleur sur #262829).
struct StripTint : ThemeTint
{
    ImU32 bg;
    StripTint(ImU32 color, bool selected, bool master)
    {
        if (master)   // fader du master rouge, comme Cubase : dégradé du bouchon dérivé de MasterFaderCap
        {
            const ImU32 c = col::MasterFaderCap;
            const ImU32 white = IM_COL32(255, 255, 255, 255), black = IM_COL32(0, 0, 0, 255);
            Set(col::CapTop,    Mix(c, white, 0.18f));
            Set(col::CapUpper,  c);
            Set(col::CapUpper2, Mix(c, black, 0.08f));
            Set(col::CapLower,  Mix(c, black, 0.14f));
            Set(col::CapLower2, Mix(c, black, 0.24f));
            Set(col::CapBottom, Mix(c, black, 0.40f));
            Set(col::CapLine,   Mix(c, black, 0.60f));
        }
        bg = Mix(kStripBase, color, selected ? 0.45f : 0.33f);
        Set(col::SectionOpen,   bg);
        Set(col::SectionBg,     Mix(col::SectionBg, color, 0.28f));
        Set(col::SectionHover,  Mix(col::SectionHover, color, 0.28f));
        Set(col::SectionBevel,  Mix(col::SectionBevel, color, 0.28f));
        Set(col::SlotEmpty,     Mix(col::SlotEmpty, color, 0.30f));
        Set(col::SlotLine,      Mix(col::SlotLine, color, 0.30f));
        Set(col::SlotOff,       Mix(col::SlotOff, color, 0.25f));
        Set(col::ButtonOff,     Mix(col::ButtonOff, color, 0.25f));
        Set(col::ButtonOffHover,Mix(col::ButtonOffHover, color, 0.25f));
        Set(col::Bevel,         Mix(col::Bevel, color, 0.25f));
        Set(col::FieldBg,       Mix(col::FieldBg, color, 0.22f));
        Set(col::FieldHover,    Mix(col::FieldHover, color, 0.22f));
        Set(col::FieldBorder,   Mix(col::FieldBorder, color, 0.25f));
    }
};
const ImU32 kAreaBg     = col::rgb(0x1A, 0x1B, 0x1C);

constexpr float kMinStripW = 58.f, kMaxStripW = 240.f;   // à 100 %
constexpr float kGap = 2.f, kMasterSep = 8.f;
constexpr float kDefaultMasterW = 124.f;   // largeur du master à 100 %

constexpr int kFolderLines = 3;          // niveaux de dossiers parents montrés sous le nom
float InfoRowH()   { return 22.f * ui::S(); }     // icône du type de piste + numéro
float FolderStep() { return 7.f * ui::S(); }      // hauteur d'une bande de dossier parent
float NameZoneH()  { return 26.f * ui::S() + kFolderLines * FolderStep(); }   // nom + bandes

// Tranches dessinées (écran) : cible de dépôt de la palette de couleurs
struct StripHit { RECT rc; MediaTrack* tr; };
std::vector<StripHit> g_stripHits;
int  g_stripHitsFrame = -1;
HWND g_stripHost = nullptr;

} // namespace

namespace mixconsole {
MediaTrack* TrackAtScreen(POINT pt)
{
    if (!g_stripHost || !IsWindowVisible(g_stripHost)) return nullptr;
    // La MixConsole doit être la fenêtre sous la souris (pas cachée par un autre onglet de docker)
    const HWND under = WindowFromPoint(pt);
    if (under != g_stripHost && !IsChild(g_stripHost, under)) return nullptr;
    for (const StripHit& h : g_stripHits)
        if (PtInRect(&h.rc, pt))
            return (ValidatePtr2(nullptr, h.tr, "MediaTrack*") || h.tr == GetMasterTrack(nullptr)) ? h.tr : nullptr;
    return nullptr;
}
} // namespace mixconsole

MixConsoleView::MixConsoleView() { Load(); }

float MixConsoleView::ScaleFactor() const { return settings::MixScale(); }

bool MixConsoleView::NeedsRender()
{
    bool need = FollowSelection();
    if (m_followFrames > 0) need = true;
    const int st = GetProjectStateChangeCount(nullptr);
    const int routing = sidechain::RoutingStamp();   // bouton side-chain des inserts
    if (st == m_lastState && routing == m_lastRouting) return need;
    m_lastState = st;
    m_lastRouting = routing;
    return true;
}

// Follow : compare la sélection de pistes à celle du dernier passage ; la dernière piste nouvellement
// sélectionnée devient la cible à centrer, sauf si la sélection vient d'un clic dans la MixConsole
bool MixConsoleView::FollowSelection()
{
    if (!m_follow) { m_prevSel.clear(); return false; }
    std::vector<MediaTrack*> sel;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); IsTrackSelected(t)) sel.push_back(t);
    if (sel == m_prevSel) return false;
    MediaTrack* added = nullptr;
    for (MediaTrack* t : sel)
        if (std::find(m_prevSel.begin(), m_prevSel.end(), t) == m_prevSel.end()) added = t;
    const bool self = m_selfSelectTick && GetTickCount() - m_selfSelectTick < 1000;
    m_selfSelectTick = 0;
    if (added && !self) { m_followTarget = added; m_followFrames = 3; }
    m_prevSel = std::move(sel);
    return true;
}

void MixConsoleView::Load()
{
    if (const char* v = GetExtState("rvfStudio", "mix_show"); v && *v)
    { const int m = std::atoi(v); for (int i = 0; i < SectionCount; ++i) m_show[i] = (m >> i) & 1; }
    if (const char* v = GetExtState("rvfStudio", "mix_open"); v && *v)
    { const int m = std::atoi(v); for (int i = 0; i < SectionCount; ++i) m_open[i] = (m >> i) & 1; }
    // Section EQ (ajoutée après coup) : absente des masques enregistrés avant elle -> affichée, ouverte
    if (const char* v = GetExtState("rvfStudio", "mix_eq"); !v || !*v)
    {
        m_show[Eq] = true;
        m_open[Eq] = true;
    }
    if (const char* v = GetExtState("rvfStudio", "mix_heights"); v && *v)
        std::sscanf(v, "%f,%f", &m_height[0], &m_height[1]);
    if (const char* v = GetExtState("rvfStudio", "mix_zone_strip"); v && *v)
        std::sscanf(v, "%f %f %f", &m_zoneStripW[0], &m_zoneStripW[1], &m_zoneStripW[2]);
    for (float& z : m_zoneStripW) z = std::clamp(z, kMinStripW, kMaxStripW);
    if (const char* v = GetExtState("rvfStudio", "mix_zone_w"); v && *v) std::sscanf(v, "%f %f", &m_zoneW[0], &m_zoneW[1]);
    if (const char* v = GetExtState("rvfStudio", "mix_rack_h"); v && *v) m_rackUser = std::max(0.f, (float)std::atof(v));
    if (const char* v = GetExtState("rvfStudio", "mix_panel"); v && *v)
    {
        int show = 0;
        if (std::sscanf(v, "%d %d %f", &show, &m_panelTab, &m_panelW) >= 1) m_showPanel = show != 0;
    }
    m_panelTab = std::clamp(m_panelTab, 0, 1);
    m_panelW = std::clamp(m_panelW, 150.f, 500.f);
    if (const char* v = GetExtState("rvfStudio", "mix_master_w"); v && *v) m_masterW = (float)std::atof(v);
    if (const char* v = GetExtState("rvfStudio", "mix_follow"); v && *v) m_follow = *v == '1';
}

void MixConsoleView::Save()
{
    int a = 0, b = 0;
    for (int i = 0; i < SectionCount; ++i) { if (m_show[i]) a |= 1 << i; if (m_open[i]) b |= 1 << i; }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d", a);  SetExtState("rvfStudio", "mix_show", buf, true);
    std::snprintf(buf, sizeof(buf), "%d", b);  SetExtState("rvfStudio", "mix_open", buf, true);
    SetExtState("rvfStudio", "mix_eq", "1", true);        // les masques connaissent la section EQ
    std::snprintf(buf, sizeof(buf), "%.0f,%.0f", m_height[0], m_height[1]);
    SetExtState("rvfStudio", "mix_heights", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f %.0f %.0f", m_zoneStripW[0], m_zoneStripW[1], m_zoneStripW[2]);
    SetExtState("rvfStudio", "mix_zone_strip", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f %.0f", m_zoneW[0], m_zoneW[1]);
    SetExtState("rvfStudio", "mix_zone_w", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f", m_rackUser);
    SetExtState("rvfStudio", "mix_rack_h", buf, true);
    std::snprintf(buf, sizeof(buf), "%d %d %.0f", m_showPanel ? 1 : 0, m_panelTab, m_panelW);
    SetExtState("rvfStudio", "mix_panel", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f", m_masterW);
    SetExtState("rvfStudio", "mix_master_w", buf, true);
    SetExtState("rvfStudio", "mix_follow", m_follow ? "1" : "0", true);
}

void MixConsoleView::OnOpen()
{
    // Notre MixConsole remplace le mixer de REAPER : on le masque (et on le rendra à la fermeture)
    if (GetToggleCommandState(kToggleMixer) == 1) { Main_OnCommand(kToggleMixer, 0); m_hidReaperMixer = true; }
}

void MixConsoleView::OnClose()
{
    if (m_hidReaperMixer && GetToggleCommandState(kToggleMixer) != 1) Main_OnCommand(kToggleMixer, 0);
    m_hidReaperMixer = false;
    m_strips.clear();
}

MixConsoleView::Strip& MixConsoleView::StripFor(MediaTrack* tr)
{
    Strip& st = m_strips[tr];
    // Projet changé : on vérifie que c'est toujours la même piste (une piste recréée à la même
    // adresse repart d'un état neuf : sections, notes en cours)
    if (const int psc = GetProjectStateChangeCount(nullptr); psc != st.psc)
    {
        st.psc = psc;
        char gb[64] = {};
        GetSetMediaTrackInfo_String(tr, "GUID", gb, false);
        if (std::string g = gb; g != st.guid)
        {
            if (!st.guid.empty()) { st.pane.reset(); st.notes.clear(); }
            st.guid = std::move(g);
        }
    }
    if (!st.pane) st.pane = std::make_unique<ChannelPane>();
    st.lastFrame = m_frame;
    return st;
}

// Clic sur le nom : sélection comme dans REAPER (Ctrl = ajouter/retirer, Shift = plage)
void MixConsoleView::Select(MediaTrack* tr, bool master)
{
    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift && !master;
    MediaTrack* anchor = m_anchor;
    std::vector<MediaTrack*> order = m_order;
    m_selfSelectTick = GetTickCount();   // Follow : pas de défilement pour une sélection faite ici
    deferred::Post([tr, ctrl, shift, anchor, order] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        if (ctrl) SetTrackSelected(tr, !IsTrackSelected(tr));
        else if (shift && anchor && ValidatePtr2(nullptr, anchor, "MediaTrack*"))
        {
            auto a = std::find(order.begin(), order.end(), anchor), b = std::find(order.begin(), order.end(), tr);
            if (a == order.end() || b == order.end()) { SetOnlyTrackSelected(tr); return; }
            if (a > b) std::swap(a, b);
            SetOnlyTrackSelected(*a);
            for (auto it = a; it <= b; ++it) SetTrackSelected(*it, true);
        }
        else SetOnlyTrackSelected(tr);
        UpdateArrange();
    });
    if (!shift) m_anchor = tr;
}

// =============================================================================================
void MixConsoleView::Toolbar(float w)
{
    const float s = ui::S();
    const float h = 26.f * s, bh = 20.f * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), col::PanelBg);
    dl->AddLine(ImVec2(o.x, o.y + h - 0.5f), ImVec2(o.x + w, o.y + h - 0.5f), col::Border);

    ImGui::SetCursorScreenPos(ImVec2(o.x + 6.f * s, o.y + (h - bh) * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.f * s, 0.f));

    // Panneau de gauche : visibilité des tranches et zones
    if (ui::ToggleButton("##panel", ICON_LIST, m_showPanel, col::GlobalOn, ImVec2(26.f * s, bh),
                         "Show / hide the left panel (visibility, zones)"))
    { m_showPanel = !m_showPanel; Save(); }
    ImGui::SameLine();

    // Sections affichées
    if (ui::ToggleButton("##sections", ICON_LAYERS, false, col::GlobalOn, ImVec2(26.f * s, bh), "Sections to show"))
        ImGui::OpenPopup("##sectionsmenu");
    if (ImGui::BeginPopup("##sectionsmenu"))
    {
        for (int i = 0; i < SectionCount; ++i)
        {
            if (ImGui::MenuItem(kSectionNames[i], nullptr, m_show[i])) { m_show[i] = !m_show[i]; Save(); }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Expand all"))   { for (bool& b : m_open) b = true;  Save(); }
        if (ImGui::MenuItem("Collapse all")) { for (bool& b : m_open) b = false; Save(); }
        ImGui::Separator();
        // Taille de la MixConsole seule (textes, icônes, faders), en plus de la taille de l'interface
        float ms = settings::MixScale();
        ImGui::SetNextItemWidth(140.f * s);
        if (ImGui::SliderFloat("Mixer size", &ms, 0.5f, 1.5f, "%.2fx")) settings::SetMixScale(ms);
        if (ImGui::MenuItem("Reset mixer size (0.75x)")) settings::SetMixScale(0.75f);
        ImGui::EndPopup();
    }
    ImGui::SameLine(0.f, 12.f * s);

    // Follow : la tranche de la piste sélectionnée ailleurs vient au centre de la MixConsole
    if (ui::ToggleButton("##follow", ICON_CROSSHAIR, m_follow, col::GlobalOn, ImVec2(26.f * s, bh),
                         "Follow selection: a track selected in the track list is centered in the mixer"))
    {
        m_follow = !m_follow;
        m_prevSel.clear();   // activé : la piste sélectionnée est centrée tout de suite
        Save();
    }
    ImGui::SameLine(0.f, 12.f * s);

    // États globaux (comme la barre de la MixConsole de Cubase) : allumé = au moins une piste
    const float gw = 24.f * s;
    // Relevés dans Draw, dans le passage qui répartit les tranches (m_glob)
    const bool anyMute = m_glob.mute;   // pistes désactivées exclues : elles restent muettes
    const bool anySolo = m_glob.solo;
    const bool anyRead = m_glob.read;
    const bool anyWrite = m_glob.write;
    auto forAll = [](const char* key, double v, const char* undo) {
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i) SetMediaTrackInfo_Value(GetTrack(nullptr, i), key, v);
        trk::UndoPoint(undo);
    };
    if (ui::ToggleButton("##gmute", "M", anyMute, col::Mute, ImVec2(gw, bh), "Deactivate all mutes") && anyMute)
        deferred::Post([] { trk::UnmuteAll(); });
    ImGui::SameLine();
    if (ui::ToggleButton("##gsolo", "S", anySolo, col::Solo, ImVec2(gw, bh), "Deactivate all solos") && anySolo)
        forAll("I_SOLO", 0, "rvfCubaseLayout: unsolo all");
    ImGui::SameLine();
    if (ui::ToggleButton("##gread", "R", anyRead, col::Read, ImVec2(gw, bh),
                         anyRead ? "Deactivate read automation on all tracks" : "Activate read automation on all tracks"))
        forAll("I_AUTOMODE", anyRead ? 0 : 1, "rvfCubaseLayout: read automation (all)");
    ImGui::SameLine();
    if (ui::ToggleButton("##gwrite", "W", anyWrite, col::Write, ImVec2(gw, bh),
                         anyWrite ? "Deactivate write automation on all tracks" : "Activate write automation (Touch) on all tracks"))
        forAll("I_AUTOMODE", anyWrite ? 1 : 2, "rvfCubaseLayout: write automation (all)");

    // Link / Unlink (Cubase) : pistes sélectionnées réglées ensemble
    {
        std::vector<MediaTrack*> sel;
        bool anyLinked = false;
        for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i)
        {
            MediaTrack* t = GetSelectedTrack(nullptr, i);
            sel.push_back(t);
            anyLinked |= link::GroupOf(t) != 0;
        }
        ImGui::SameLine(0.f, 12.f * s);
        ImGui::BeginDisabled(sel.size() < 2);
        if (ui::ToggleButton("##link", "Link", false, col::GlobalOn, ImVec2(44.f * s, bh),
                             "Link the selected channels: their volume, mute, solo... are set together"))
            OpenLinkDialog(0);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!anyLinked);
        if (ui::ToggleButton("##unlink", "Unlink", false, col::GlobalOn, ImVec2(52.f * s, bh),
                             "Unlink the selected channels"))
            deferred::Post([sel] {
                Undo_BeginBlock2(nullptr);
                link::Unlink(sel);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: unlink channels", -1);
            });
        ImGui::EndDisabled();
    }

    // Pistes masquées dans le mixer : les réafficher
    const int hidden = m_glob.hidden;
    if (hidden)
    {
        char label[48];
        std::snprintf(label, sizeof(label), ICON_EYE_OFF "  %d hidden", hidden);
        const float lw = ImGui::CalcTextSize(label).x + 16.f * s;
        ImGui::SameLine(0.f, 12.f * s);
        if (ui::ToggleButton("##hidden", label, false, col::GlobalOn, ImVec2(lw, bh), "Show all tracks hidden from the mixer"))
            forAll("B_SHOWINMIXER", 1, "rvfCubaseLayout: show all tracks in mixer");
    }
    ImGui::PopStyleVar();

    // À droite : largeur des tranches de chaque zone, largeur des zones épinglées
    ZoneControls(o.x + w - 6.f * s, o.y + (h - bh) * 0.5f, bh);

    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + h));
    ImGui::Dummy(ImVec2(w, 0.f));
}

// Left [▬]   Center [▬]   Right [▬]   [plein écran] — largeur des tranches de chaque zone ; x = bord droit.
// Les limites des zones se déplacent en glissant les barres qui les séparent, dans la MixConsole.
void MixConsoleView::ZoneControls(float xRight, float y, float bh)
{
    const float s = ui::S();
    const float sw = std::floor(96.f * s), gap = 4.f * s, groupGap = 12.f * s, bw = 24.f * s;
    const char* kLabel[3] = { "Left", "Center", "Right" };
    float total = bw;
    for (int z = 0; z < 3; ++z)
        if (m_zoneHas[z]) total += ImGui::CalcTextSize(kLabel[z]).x + gap + sw + groupGap;   // zone sans piste : pas de curseur
    float x = xRight - total;
    for (int z = 0; z < 3; ++z)
    {
        if (!m_zoneHas[z]) continue;
        ImGui::BeginDisabled(!m_zoneHas[z]);
        const ImVec2 ts = ImGui::CalcTextSize(kLabel[z]);
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, std::floor(y + (bh - ts.y) * 0.5f)), m_zoneHas[z] ? col::TextDim : col::Border, kLabel[z]);
        x += ts.x + gap;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::SetNextItemWidth(sw);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.f * s, std::max(0.f, (bh - ImGui::GetFontSize()) * 0.5f)));
        ImGui::PushID(z);
        ImGui::SliderFloat("##stripw", &m_zoneStripW[z], kMinStripW, kMaxStripW, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopID();
        ImGui::PopStyleVar();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(m_zoneHas[z] ? "%s zone: strip width" : "%s zone: no track assigned (Zones tab of the left panel)", kLabel[z]);
        if (ImGui::IsItemDeactivated()) Save();
        ImGui::EndDisabled();
        x += sw + groupGap;
    }

    // Plein écran (hors du docker)
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    const bool full = IsFullscreen();
    if (ui::ToggleButton("##fullscreen", " ", full, col::GlobalOn, ImVec2(bw, bh), full ? "Back to the docker" : "Fill the screen (out of the docker)"))
        RequestFullscreen(!full);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 c(x + bw * 0.5f, y + bh * 0.5f);
        const ImU32 fg = full ? col::TextDark : col::Text;
        const float e = 4.5f * s, k = 2.5f * s, t = 1.5f * s;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
            {
                const ImVec2 q(c.x + sx * e, c.y + sy * e);
                dl->AddLine(q, ImVec2(q.x - sx * k, q.y), fg, t);
                dl->AddLine(q, ImVec2(q.x, q.y - sy * k), fg, t);
            }
    }
}

// =============================================================================================
void MixConsoleView::DrawNotes(MediaTrack* tr, Strip& st)
{
    // Relu tant qu'on n'y écrit pas (mêmes notes que le Notepad de l'Inspector)
    if (ImGui::GetActiveID() != ImGui::GetID("##notes"))
    {
        st.notes = ext::Get(tr, "P_EXT:rvf_notes");
    }
    const float h = ImGui::GetTextLineHeight() * 5.f + 6.f * ui::S();
    ui::InputTextMultilineStr("##notes", &st.notes, ImVec2(-FLT_MIN, h));
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        ext::Set(tr, "P_EXT:rvf_notes", st.notes);
        trk::UndoPoint("rvfCubaseLayout: track notes");
    }
}

// Bas de tranche, comme Cubase :
//   [icône du type de piste ............ numéro]
//   [nom, sur la couleur de piste            ]
//   [bandes des dossiers parents             ]
// Le bloc du nom est d'autant plus court que la piste est profonde dans les dossiers ; sous lui, une
// bande par dossier parent (le plus proche d'abord), à la même hauteur dans toutes les tranches :
// d'une tranche à l'autre, elles dessinent les accolades parent / enfants.
void MixConsoleView::Footer(MediaTrack* tr, bool master, bool selected)
{
    const float s = ui::S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float x0 = wp.x, x1 = wp.x + ws.x, bottom = wp.y + ws.y;
    const float step = FolderStep(), nameTop = bottom - NameZoneH();

    // Ligne d'infos : icône du type de piste, numéro à droite
    {
        const float iy = nameTop - InfoRowH();
        const char* icon = master ? ICON_SLIDERS_HORIZONTAL
                         : trk::TypeIcon(tr, GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH") == 1.0,
                                         (int)GetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT"));
        const ImVec2 c(x0 + 14.f * s, iy + InfoRowH() * 0.5f);
        // Icône à +50 % (comme la liste des pistes), réduite si la ligne d'infos est trop basse
        const float iconScale = std::clamp((InfoRowH() - 4.f * s) / (15.f * s), 1.f, 1.5f);
        if (!ui::ExternalIcon(dl, c, col::Text, icon, iconScale))
        {
            icon = trk::FallbackIcon(icon);
            const ImVec2 ts = ImGui::CalcTextSize(icon);
            dl->AddText(ImVec2(std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)), col::Text, icon);
        }
        if (!master)
        {
            char nb[16];
            std::snprintf(nb, sizeof(nb), "%d", (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));
            const ImVec2 ts = ImGui::CalcTextSize(nb);
            dl->AddText(ImVec2(x1 - ts.x - 6.f * s, std::floor(c.y - ts.y * 0.5f)), col::TextDim, nb);
        }
        else if (const audioio::Listen cur = audioio::MasterListen(tr); cur != audioio::Listen::Normal || audioio::MasterOutputStereo(tr))
        {
            // Écoute rapide, à droite de la ligne d'infos : Mid, Side, L ⇄ R (Flip). Discrets au repos,
            // orange quand actifs (pour ne pas les oublier) ; un seul à la fois ; reclic = retour à la normale.
            // Sortie multicanal : pas de boutons (sauf pour revenir)
            struct Btn { audioio::Listen mode; const char* id; const char* lbl; const char* tipOn; const char* tipOff; };
            static const Btn kBtns[] = {
                { audioio::Listen::Mid, "##listenmid", "Mid", "Listening to the Mid (L + R) / 2 on both speakers\nClick: back to normal",
                  "Mid: listen to (L + R) / 2 on both speakers\n(quick mono check; the mix is not changed)" },
                { audioio::Listen::Side, "##listenside", "Side", "Listening to the Side (L - R) / 2 on both speakers\nClick: back to normal",
                  "Side: listen to (L - R) / 2 on both speakers\n(what is only in the stereo; the mix is not changed)" },
                { audioio::Listen::Flip, "##stereoflip", "L " ICON_ARROW_LEFT_RIGHT " R", "Stereo flipped: the left and right outputs are swapped\nClick: back to normal",
                  "Flip stereo: swap the left and right outputs of the master\n(quick check with the other ear; the mix is not changed)" },
            };
            const ImU32 orange = IM_COL32(0xF0, 0x8A, 0x24, 255);
            float bx = x1 - 5.f * s;
            for (int k = 2; k >= 0; --k)   // de droite à gauche : Flip, S, M
            {
                const Btn& bt = kBtns[k];
                const bool on = cur == bt.mode;
                const ImVec2 ts = ImGui::CalcTextSize(bt.lbl);
                const float bh = std::max(ts.y + 2.f * s, InfoRowH() - 6.f * s), bw = std::max(bh, ts.x + 10.f * s);
                bx -= bw;
                const ImVec2 b0(bx, std::floor(c.y - bh * 0.5f));
                bx -= 3.f * s;
                ImGui::SetCursorScreenPos(b0);
                if (ImGui::InvisibleButton(bt.id, ImVec2(bw, bh))) { const audioio::Listen md = bt.mode; deferred::Post([md] { ToggleMasterListen(md); }); }
                const bool hov = ImGui::IsItemHovered();
                if (hov) ImGui::SetTooltip("%s", on ? bt.tipOn : bt.tipOff);
                dl->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + bh), on ? orange : hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x30, 0x31, 0x34, 255), 3.f * s);
                dl->AddText(ImVec2(std::floor(b0.x + (bw - ts.x) * 0.5f), std::floor(b0.y + (bh - ts.y) * 0.5f)),
                            on ? IM_COL32(0x16, 0x16, 0x18, 255) : hov ? col::Text : col::TextDim, bt.lbl);
            }
        }
    }

    // Dossiers parents (le plus proche d'abord), limités à kFolderLines niveaux
    MediaTrack* parents[kFolderLines] = {};
    int depth = 0;
    for (MediaTrack* p = master ? nullptr : GetParentTrack(tr); p && depth < kFolderLines; p = GetParentTrack(p))
        parents[depth++] = p;

    ImGui::PushClipRect(ImVec2(x0, wp.y), ImVec2(x1, bottom), false);   // jusqu'aux bords de la tranche
    const float nameBottom = bottom - depth * step;
    const ImU32 color = trk::Color(tr);
    dl->AddRectFilled(ImVec2(x0, nameTop), ImVec2(x1, nameBottom), color);
    for (int i = 0; i < depth; ++i)
    {
        const float y = nameBottom + i * step;
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + step), trk::Color(parents[i]));
        dl->AddLine(ImVec2(x0, y + 0.5f), ImVec2(x1, y + 0.5f), IM_COL32(0, 0, 0, 150), 1.f * s);
    }
    // Séparation verticale entre tranches dans tout le bloc
    dl->AddLine(ImVec2(x1 - 0.5f, nameTop), ImVec2(x1 - 0.5f, bottom), IM_COL32(0, 0, 0, 110), 1.f);
    if (selected) dl->AddRect(ImVec2(x0 + 1.f, nameTop + 1.f), ImVec2(x1 - 1.f, nameBottom - 1.f), col::Text, 0.f, 0, 1.5f * s);

    // Nom en haut du bloc
    char name[512] = {};
    if (master) std::snprintf(name, sizeof(name), "Stereo Out");
    else GetTrackName(tr, name, sizeof(name));
    const float fs = ImGui::GetFontSize() * 1.1f;
    ImGui::PushClipRect(ImVec2(x0, nameTop), ImVec2(x1 - 4.f * s, nameBottom), true);
    dl->AddText(Regular(), fs, ImVec2(x0 + 6.f * s, nameTop + 4.f * s), ContrastText(color), name);
    ImGui::PopClipRect();
    ImGui::PopClipRect();

    // Zone cliquable : sélection (tooltip = nom complet)
    ImGui::SetCursorScreenPos(ImVec2(x0, nameTop - InfoRowH()));
    ImGui::InvisibleButton("##footer", ImVec2(std::max(1.f, x1 - x0), InfoRowH() + NameZoneH() - 1.f));
    if (ImGui::IsItemClicked()) Select(tr, master);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", name);
}

void MixConsoleView::DrawStrip(MediaTrack* tr, bool master, float w, float h)
{
    const float s = ui::S();
    Strip& st = StripFor(tr);
    ChannelPane& cp = *st.pane;
    const bool selected = IsTrackSelected(tr);

    const StripTint tint(trk::Color(tr), selected, master);   // rétablie à la sortie de la fonction
    ImGui::PushID(tr);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(tint.bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3.f * s, 3.f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 2.f * s);
    ImGui::BeginChild("##strip", ImVec2(w, h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    {
        // Rectangle de la tranche à l'écran (liste refaite à chaque image)
        if (ImGui::GetFrameCount() != g_stripHitsFrame) { g_stripHits.clear(); g_stripHitsFrame = ImGui::GetFrameCount(); }
        g_stripHost = m_host;
        POINT o{ 0, 0 };
        ClientToScreen(m_host, &o);
        // partie visible seulement (zone des tranches qui défile, zones épinglées)
        const ImVec2 a = ImGui::GetWindowDrawList()->GetClipRectMin(), b = ImGui::GetWindowDrawList()->GetClipRectMax();
        if (b.x > a.x && b.y > a.y)
            g_stripHits.push_back({ RECT{ o.x + (LONG)a.x, o.y + (LONG)a.y, o.x + (LONG)b.x, o.y + (LONG)b.y }, tr });
    }

    // Nom en haut (couleur de piste) : clic = sélection, double-clic = renommer, clic droit = menu
    cp.DrawTitle(tr);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) Select(tr, master);
    if (!master && ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##stripmenu");
    if (!master) LinkBadge(tr);
    if (ImGui::BeginPopup("##stripmenu"))
    {
        // Link (Cubase) : pistes sélectionnées, réglages du Link de la piste, la retirer de son Link
        const int linkId = link::GroupOf(tr);
        if (ImGui::MenuItem("Link Selected Channels...", nullptr, false, CountSelectedTracks(nullptr) >= 2)) OpenLinkDialog(0);
        if (linkId)
        {
            if (ImGui::MenuItem("Link Settings...")) OpenLinkDialog(linkId);
            if (ImGui::MenuItem(selected ? "Unlink Selected Channels" : "Unlink Channel"))
            {
                std::vector<MediaTrack*> v;
                for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
                {
                    MediaTrack* t = GetTrack(nullptr, i);
                    if (t == tr || (selected && IsTrackSelected(t))) v.push_back(t);
                }
                deferred::Post([v] {
                    Undo_BeginBlock2(nullptr);
                    link::Unlink(v);
                    Undo_EndBlock2(nullptr, "rvfCubaseLayout: unlink channels", -1);
                });
            }
        }
        ImGui::Separator();
        // Comme REAPER : la piste, ou toutes les pistes sélectionnées si elle en fait partie
        if (ImGui::MenuItem(selected ? "Hide selected tracks in MixConsole" : "Hide in MixConsole"))
        {
            for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            {
                MediaTrack* t = GetTrack(nullptr, i);
                if (t == tr || (selected && IsTrackSelected(t))) SetMediaTrackInfo_Value(t, "B_SHOWINMIXER", 0);
            }
            trk::UndoPoint("rvfCubaseLayout: hide tracks in mixer");
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trk::IsDisabled(tr) ? "Enable Track" : "Disable Track"))
            deferred::Post([tr] { trk::ToggleDisabled(tr); });
        if (ImGui::MenuItem(selected ? "Export selected tracks..." : "Export track..."))
            deferred::Post([tr] { if (ValidatePtr2(nullptr, tr, "MediaTrack*")) exportview::OpenForTrack(tr); });
        ImGui::EndPopup();
    }
    ImGui::Dummy(ImVec2(0, 1.f * s));
    // Piste désactivée : la tranche est bloquée et voilée sous le nom (le menu du nom la réactive)
    const bool disabledTrack = !master && trk::IsDisabled(tr);
    const ImVec2 veil0(ImGui::GetWindowPos().x, ImGui::GetCursorScreenPos().y);
    ImGui::BeginDisabled(disabledTrack);

    // Rack (sections) : zone qui défile, au même décalage pour toutes les tranches (comme Cubase),
    // au-dessus de la zone fader, fixe en bas
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::BeginChild("##rack", ImVec2(0.f, std::max(1.f, m_rackH)), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::SetScrollY(m_rackScroll);

    bool open[SectionCount];
    std::memcpy(open, m_open, sizeof(open));
    const float heights[2] = { m_height[0], m_height[1] };

    if (m_show[Routing] && ui::SectionHeader(ICON_ROUTE "  Routing", &m_open[Routing]))
    {
        RVF_PROF("mix.routing");
        ui::BeginSectionBody("routing");
        if (master)
        {
            // Master : nombre de canaux (comme « Track channels » de REAPER), à la place de l'entrée
            const int nch = (int)GetMediaTrackInfo_Value(tr, "I_NCHAN");
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%d channels", nch);
            if (ui::ValueRow("nch", ICON_SPLIT, buf)) ImGui::OpenPopup("##masternch");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master channels\nClick: choose the number of channels");
            if (ImGui::BeginPopup("##masternch"))
            {
                for (int n = 2; n <= 64; n += 2)
                {
                    char label[16];
                    std::snprintf(label, sizeof(label), "%d", n);
                    if (ImGui::MenuItem(label, nullptr, n == nch))
                    {
                        SetMediaTrackInfo_Value(tr, "I_NCHAN", n);
                        trk::UndoPoint("rvfCubaseLayout: master channels");
                    }
                }
                ImGui::EndPopup();
            }
            // alignée sur les tranches : ligne MIDI (collée, bord partagé) + écart entrée / sortie
            ImGui::Dummy(ImVec2(0.f, metric::RowHeight * s - 1.f - ImGui::GetStyle().ItemSpacing.y));
            ImGui::Dummy(ImVec2(0.f, 3.f * s));
            // Sortie du Master : un bus de sortie (Audio Connections), comme le Main Mix de Cubase
            char outLabel[256];
            audioio::MasterOutputLabel(tr, outLabel, sizeof(outLabel));
            if (ui::ValueRow("out", ICON_LOG_OUT, outLabel)) ImGui::OpenPopup("##masterout");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master output\nClick: choose an output bus (Audio Connections)");
            if (ImGui::BeginPopup("##masterout"))
            {
                const std::vector<audioio::Bus>& buses = audioio::Buses(audioio::Out);
                const audioio::Bus* cur = audioio::OutputBusOf(tr);
                for (size_t k = 0; k < buses.size(); ++k)
                {
                    const audioio::Bus& b = buses[k];
                    char label[200];
                    std::snprintf(label, sizeof(label), "%s##mbus%d", b.name.c_str(), (int)k);
                    if (ImGui::MenuItem(label, audioio::SpeakerName(b.channels), cur == &b, audioio::Connected(audioio::Out, b)) && cur != &b)
                    {
                        Undo_BeginBlock2(nullptr);
                        audioio::SetMasterOutputBus(tr, b);
                        Undo_EndBlock2(nullptr, "rvfCubaseLayout: master output bus", -1);
                    }
                }
                if (buses.empty()) ImGui::TextDisabled("No output bus yet");
                ImGui::Separator();
                if (ImGui::MenuItem("Audio Connections...")) audioio::OpenWindow();
                ImGui::EndPopup();
            }
        }
        else InspectorPane::DrawRouting(tr, true);
        ui::EndSectionBody();
    }
    if (m_show[Phase])   // bouton seul, sans section
    {
        cp.DrawPhase(tr);
        ImGui::Dummy(ImVec2(0, 1.f * s));
    }

    if (m_show[Inserts])
    {
        if (m_height[0] <= 0.f) m_height[0] = 6.5f * 21.f;   // hauteur fixe : sinon les tranches se décalent
        RVF_PROF("mix.inserts");
        cp.Fx().DrawInsertsSection(tr, &m_open[Inserts], &m_height[0]);
    }
    // EQ (comme le rack de Cubase) : vignette du Channel EQ ; clic = fenêtre EQ, survol = On / Off et
    // « Drag to Copy »
    if (m_show[Eq] && ui::SectionHeader(ICON_AUDIO_LINES "  EQ", &m_open[Eq]))
    {
        RVF_PROF("mix.eq");
        ceqview::DrawThumb(tr, ImGui::GetContentRegionAvail().x, std::floor(48.f * s));
        ImGui::Dummy(ImVec2(0, 1.f * s));
    }
    if (m_show[Sends])
    {
        if (m_height[1] <= 0.f) m_height[1] = 4.5f * 21.f;
        if (master)   // le master n'a pas de sends : place gardée pour l'alignement
        {
            if (ui::SectionHeader("Sends", &m_open[Sends]))
            {
                ui::BeginSectionBody("sends", &m_height[1]);
                ui::HintText("No sends on master");
                ui::EndSectionBody(&m_height[1]);
            }
        }
        else { RVF_PROF("mix.sends"); cp.Fx().DrawSendsSection(tr, &m_open[Sends], &m_height[1]); }
    }
    {
        // Calcul anticipatif des FX : allumé (orange) = temps réel seulement (insertion matérielle)
        const bool rt = trk::PreventsAnticipative(tr);
        if (ui::ToggleButton("antic", rt ? "Real-time FX" : "Anticipative FX", rt, IM_COL32(0xF0, 0x8A, 0x24, 255),
                             ImVec2(ImGui::GetContentRegionAvail().x, 20.f * s),
                             rt ? "Prevent Anticipative FX: ON (FX processed in real time only)\nClick: allow anticipative FX again"
                                : "Anticipative FX processing (REAPER renders this track ahead)\nClick: real time only - needed for hardware inserts (ReaInsert)"))
            deferred::Post([tr] { trk::TogglePreventAnticipative(tr); });
        ImGui::Dummy(ImVec2(0, 1.f * s));
    }
    if (m_show[Notepad] && ui::SectionHeader(ICON_NOTEBOOK_PEN "  Notepad", &m_open[Notepad]))
    { RVF_PROF("mix.notes"); ui::BeginSectionBody("notepad"); DrawNotes(tr, st); ui::EndSectionBody(); }
    cp.Fx().DrawPopups(tr);
    m_rackContentNext = std::max(m_rackContentNext, ImGui::GetCursorPosY());
    if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered())
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (m_rackContentH > m_rackH + 1.f && !io.KeyShift) m_rackWheel += io.MouseWheel;   // rack trop haut : défilement vertical
        else m_wheel += io.MouseWheel + io.MouseWheelH;
    }
    ImGui::EndChild();

    if (std::memcmp(open, m_open, sizeof(open)) != 0 || heights[0] != m_height[0] || heights[1] != m_height[1])
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) Save();

    // Partie fader : [M S] [● spk], pan, fader + vu-mètre, lectures, [R W], nom, dossiers
    // Séparateur rack / zone fader, au-dessus de M S : glisser = hauteur du rack (toutes les
    // tranches), double-clic = automatique. Il porte aussi la barre de défilement du rack.
    {
        const ImVec2 q = ImGui::GetCursorScreenPos();
        const float ww = ImGui::GetContentRegionAvail().x, hh = 7.f * s;
        ImGui::InvisibleButton("##rackdiv", ImVec2(ww, hh));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (hov && !act) ImGui::SetTooltip("Drag: inserts / sends vs. fader area | double-click: automatic");
        if (ImGui::IsItemActivated() && m_rackUser <= 0.f) m_rackUser = m_rackH / s;
        if (act && ImGui::GetIO().MouseDelta.y != 0.f)
            m_rackUser = std::clamp(m_rackUser + ImGui::GetIO().MouseDelta.y / s, 0.f, m_rackMax / s);
        if (ImGui::IsItemDeactivated()) Save();
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { m_rackUser = 0.f; Save(); }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float cy = q.y + hh * 0.5f;
        dl->AddLine(ImVec2(q.x, cy), ImVec2(q.x + ww, cy), act ? col::Accent : (hov ? col::TextDim : col::Border), 1.f * s);
        // poignée
        const ImU32 grip = act || hov ? col::Text : col::TextDim;
        for (int i = -1; i <= 1; ++i)
            dl->AddCircleFilled(ImVec2(q.x + ww * 0.5f + i * 4.f * s, cy), 1.2f * s, grip);
        if (m_rackContentH > m_rackH + 1.f)
        {
            const float frac = m_rackH / m_rackContentH;
            const float pos = m_rackScroll / std::max(1.f, m_rackContentH - m_rackH);
            const float tw = std::max(12.f * s, ww * frac);
            const float tx = q.x + (ww - tw) * pos;
            dl->AddRectFilled(ImVec2(tx, q.y), ImVec2(tx + tw, q.y + 2.f * s), col::ScrollThumb, 1.f * s);
        }
    }
    { RVF_PROF("mix.buttons+pan"); cp.DrawStateButtons(tr, false); ImGui::Dummy(ImVec2(0, 2.f * s)); cp.DrawPan(tr); }
    const float reserve = 20.f * s + ImGui::GetStyle().ItemSpacing.y * 2.f + InfoRowH() + NameZoneH();
    { RVF_PROF("mix.fader"); cp.DrawFaderArea(tr, reserve); }
    { RVF_PROF("mix.autobtn"); cp.DrawAutomationButtons(tr); }
    { RVF_PROF("mix.footer"); Footer(tr, master, selected); }
    if (cp.IsAnimating()) m_animating = true;

    ImGui::EndDisabled();
    if (disabledTrack)
        ui::DisabledVeil(veil0, ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetWindowPos().y + ImGui::GetWindowSize().y));

    // Molette sur le fond de la tranche (pas sur un réglage) : défilement des tranches
    if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered()) m_wheel += ImGui::GetIO().MouseWheel + ImGui::GetIO().MouseWheelH;

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopID();
}

// =============================================================================================
// Panneau de gauche : onglets Visibility (coche = tranche affichée dans la MixConsole, sans
// toucher la liste de pistes) et Zones (gauche / centre / droite), poignée de largeur à droite
void MixConsoleView::Panel(float w, float h)
{
    const float s = ui::S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(col::WindowBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.f * s, 4.f * s));
    ImGui::BeginChild("##mixpanel", ImVec2(w - 5.f * s, h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    static const char* kTabs[2] = { "Visibility", "Zones" };
    if (ui::Tabs("##mixtabs", kTabs, 2, &m_panelTab)) Save();
    ImGui::BeginChild("##mixpanelbody", ImVec2(0.f, 0.f));
    if (m_panelTab == 1) m_visZones.Draw(); else m_visMixer.Draw();
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Poignée de largeur
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - 5.f * s, p.y));
    ImGui::InvisibleButton("##panelsplit", ImVec2(5.f * s, h));
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (act && ImGui::GetIO().MouseDelta.x != 0.f) m_panelW = std::clamp(m_panelW + ImGui::GetIO().MouseDelta.x / s, 150.f, 500.f);
    if (ImGui::IsItemDeactivated()) Save();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + w - 2.5f * s, p.y), ImVec2(p.x + w - 2.5f * s, p.y + h),
                                        act ? col::Accent : (hov ? col::TextDim : col::Border), 1.5f * s);
}

void MixConsoleView::Draw(float)
{
    const float s = ui::S();
    ++m_frame;
    if (m_followFrames > 0) --m_followFrames;
    m_animating = (GetPlayState() & 1) != 0;
    const ImVec2 avail = ImGui::GetContentRegionAvail();

    // Tranches : pistes affichées dans la MixConsole, réparties dans leurs zones (comme Cubase) :
    // gauche et droite épinglées, centre qui défile
    // Le même passage relève les états globaux de la barre d'outils (un seul parcours des pistes au
    // lieu de six : mêmes lectures et mêmes règles que trk::AnyMuted et les anciens AnyTrack)
    m_order.clear();
    std::vector<MediaTrack*> zone[3];
    m_glob = Globals{};
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        if (!m_glob.mute && GetMediaTrackInfo_Value(t, "B_MUTE") != 0.0 && !trk::IsDisabled(t)) m_glob.mute = true;
        if (!m_glob.solo && GetMediaTrackInfo_Value(t, "I_SOLO") != 0.0) m_glob.solo = true;
        if (!m_glob.write)   // W implique R : plus rien à lire pour l'automation une fois W trouvé
        {
            const double am = GetMediaTrackInfo_Value(t, "I_AUTOMODE");
            if (am >= 1.0) m_glob.read = true;
            if (am >= 2.0) m_glob.write = true;
        }
        if (GetMediaTrackInfo_Value(t, "B_SHOWINMIXER") == 0.0) { ++m_glob.hidden; continue; }
        m_order.push_back(t);
        zone[trk::MixZone(t)].push_back(t);
    }
    for (int z = 0; z < 3; ++z) m_zoneHas[z] = !zone[z].empty();

    Toolbar(avail.x);
    const float areaH = ImGui::GetContentRegionAvail().y;
    const ImVec2 top = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(top, ImVec2(top.x + avail.x, top.y + areaH), kAreaBg);

    // Panneau de gauche
    float x0 = top.x, W = avail.x;
    if (m_showPanel)
    {
        const float pw = std::min(m_panelW * s, avail.x * 0.6f);
        ImGui::SetCursorScreenPos(top);
        Panel(pw, areaH);
        x0 += pw;
        W -= pw;
    }

    // Master : largeur propre, réglable en glissant le trait qui le sépare des tranches
    m_masterW = std::clamp(m_masterW, kMinStripW, kMaxStripW);
    const float masterStripW = std::min(m_masterW * s, std::max(kMinStripW * s, W * 0.5f));

    // Largeur des tranches : une par zone (curseurs de la barre d'outils)
    for (float& z : m_zoneStripW) z = std::clamp(z, kMinStripW, kMaxStripW);
    const float stripWz[3] = { std::floor(m_zoneStripW[0] * s), std::floor(m_zoneStripW[1] * s), std::floor(m_zoneStripW[2] * s) };
    const float gap = kGap * s;
    const float masterW = masterStripW + kMasterSep * s;
    const float pad = 4.f * s, sb = 10.f * s, zoneSep = 6.f * s;
    const float h = std::max(10.f, areaH - 2.f * pad - sb);   // même hauteur partout (barre de défilement réservée)

    // Rack : sa hauteur de contenu s'il tient, sinon ce qui reste au-dessus de la zone fader
    {
        const float titleH = metric::TitleHeight * s + 1.f * s + ImGui::GetStyle().ItemSpacing.y * 2.f;
        // Zone fader : au moins 220 px (300 en automatique) ; le rack prend ce que l'utilisateur a
        // réglé avec le séparateur, sinon son contenu s'il tient
        m_rackMax = std::max(0.f, h - 6.f * s - titleH - 220.f * s);
        if (m_rackUser > 0.f) m_rackH = std::min(m_rackUser * s, m_rackMax);
        else m_rackH = std::min(m_rackContentH, std::max(0.f, h - 6.f * s - titleH - 300.f * s));
    }

    // Zones épinglées : largeur réglée (curseurs), ou automatique (toutes leurs tranches) ; le centre
    // garde au moins une tranche
    const float room = std::max(0.f, W - masterW - 2.f * zoneSep);
    const float minCenter = stripWz[1] + 2.f * pad;
    auto autoW = [&](int z) { return zone[z].empty() ? 0.f : (float)zone[z].size() * (stripWz[z] + gap) - gap + 2.f * pad; };
    float leftW  = zone[0].empty() ? 0.f : (m_zoneW[0] < 0.f ? autoW(0) : m_zoneW[0] * s);
    float rightW = zone[2].empty() ? 0.f : (m_zoneW[1] < 0.f ? autoW(2) : m_zoneW[1] * s);
    leftW = std::clamp(leftW, 0.f, std::max(0.f, room - minCenter));
    rightW = std::clamp(rightW, 0.f, std::max(0.f, room - minCenter - leftW));

    // Une zone : ses tranches côte à côte, défilement horizontal (molette sur le fond)
    auto drawZone = [&](const char* id, const std::vector<MediaTrack*>& list, float x, float zw, float stripW, bool hint) {
        const float pitch = stripW + gap;
        ImGui::SetCursorScreenPos(ImVec2(x, top.y));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(kAreaBg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, sb);
        ImGui::BeginChild(id, ImVec2(zw, areaH), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
        const float scrollX = ImGui::GetScrollX();
        const float viewW = ImGui::GetWindowWidth();
        // Follow : tranche de la piste cible au milieu de la zone (appliqué à l'image suivante)
        if (hint && m_followTarget)
        {
            if (auto it = std::find(list.begin(), list.end(), m_followTarget); it != list.end())
            {
                const float want = pad + (float)(it - list.begin()) * pitch + stripW * 0.5f - viewW * 0.5f;
                ImGui::SetScrollX(std::clamp(want, 0.f, std::max(0.f, ImGui::GetScrollMaxX())));
            }
            m_followTarget = nullptr;
        }
        const ImVec2 origin = ImGui::GetCursorScreenPos();   // (SetCursorPos : macro SWELL ailleurs)
        const int n = (int)list.size();
        // Seules les tranches visibles sont dessinées
        const int first = std::clamp((int)std::floor(scrollX / pitch) - 1, 0, n);
        const int last  = std::clamp((int)std::ceil((scrollX + viewW) / pitch) + 1, 0, n);
        for (int i = first; i < last; ++i)
        {
            ImGui::SetCursorScreenPos(ImVec2(origin.x + i * pitch, origin.y));
            DrawStrip(list[i], false, stripW, h);
        }
        if (hint && m_order.empty())
        {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + 30.f * s));
            ui::HintText("No tracks in the mixer");
        }
        // Largeur totale (barre de défilement)
        ImGui::SetCursorScreenPos(ImVec2(origin.x + n * pitch, origin.y));
        ImGui::Dummy(ImVec2(0.f, 1.f));
        float wheel = 0.f;
        if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered()) wheel = ImGui::GetIO().MouseWheel + ImGui::GetIO().MouseWheelH;
        if (hint) { wheel += m_wheel; m_wheel = 0.f; }   // molette sur le fond des tranches (centre)
        if (wheel != 0.f) ImGui::SetScrollX(std::clamp(scrollX - wheel * pitch, 0.f, ImGui::GetScrollMaxX()));
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    };
    // Barre entre deux zones (comme celle du master) : glisser = limite de la zone épinglée,
    // double-clic = automatique (toutes ses tranches)
    auto split = [&](const char* id, float x, int side, float curW) {
        ImGui::SetCursorScreenPos(ImVec2(x, top.y));
        ImGui::InvisibleButton(id, ImVec2(zoneSep, areaH));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (hov && !act) ImGui::SetTooltip("Drag: %s zone width | double-click: automatic (all its strips)", side == 0 ? "left" : "right");
        if (ImGui::IsItemActivated() && m_zoneW[side] < 0.f) m_zoneW[side] = curW / s;   // part de la largeur affichée
        if (act && ImGui::GetIO().MouseDelta.x != 0.f)
        {
            const float d = ImGui::GetIO().MouseDelta.x / s * (side == 0 ? 1.f : -1.f);
            const float minW = (stripWz[side == 0 ? 0 : 2] + 2.f * pad) / s;   // au moins une tranche
            m_zoneW[side] = std::clamp(m_zoneW[side] + d, minW, std::max(minW, (room - minCenter) / s));
        }
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { m_zoneW[side] = -1.f; Save(); }
        if (ImGui::IsItemDeactivated()) Save();
        const float lx = x + zoneSep * 0.5f;
        dl->AddLine(ImVec2(lx, top.y), ImVec2(lx, top.y + areaH), act ? col::Accent : (hov ? col::TextDim : col::Border), 2.f * s);
    };

    float x = x0;
    if (leftW > 0.f) { drawZone("##zoneL", zone[0], x, leftW, stripWz[0], false); x += leftW; split("##splitL", x, 0, leftW); x += zoneSep; }
    const float centerW = std::max(stripWz[1], x0 + W - masterW - (rightW > 0.f ? rightW + zoneSep : 0.f) - x);
    drawZone("##strips", zone[1], x, centerW, stripWz[1], true);
    x += centerW;
    if (rightW > 0.f) { split("##splitR", x, 1, rightW); x += zoneSep; drawZone("##zoneR", zone[2], x, rightW, stripWz[2], false); x += rightW; }

    // Master épinglé à droite, séparé par un trait
    const ImVec2 mp(x, top.y);
    {
        // Poignée : glisser à gauche = master plus large ; double-clic = largeur par défaut
        ImGui::SetCursorScreenPos(ImVec2(mp.x - 2.f * s, mp.y));
        ImGui::InvisibleButton("##mastersplit", ImVec2(kMasterSep * s, areaH));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (hov) ImGui::SetTooltip("Drag: master strip width | double-click: default");
        if (act && ImGui::GetIO().MouseDelta.x != 0.f)
            m_masterW = std::clamp(m_masterW - ImGui::GetIO().MouseDelta.x / s, kMinStripW, kMaxStripW);
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { m_masterW = kDefaultMasterW; Save(); }
        if (ImGui::IsItemDeactivated()) Save();
        dl->AddLine(ImVec2(mp.x + 1.f * s, mp.y), ImVec2(mp.x + 1.f * s, mp.y + areaH),
                    act ? col::Accent : (hov ? col::TextDim : col::Border), 2.f * s);
    }
    ImGui::SetCursorScreenPos(ImVec2(mp.x + 5.f * s, mp.y + pad));
    DrawStrip(GetMasterTrack(nullptr), true, masterStripW, h);   // même hauteur que les tranches
    m_wheel = 0.f;

    // Rack : contenu mesuré cette frame, défilement commun borné
    m_rackContentH = m_rackContentNext;
    m_rackContentNext = 0.f;
    m_rackScroll = std::clamp(m_rackScroll - m_rackWheel * 40.f * s, 0.f, std::max(0.f, m_rackContentH - m_rackH));
    m_rackWheel = 0.f;

    // Tranches des pistes disparues (supprimées, masquées) : on libère leur état
    for (auto it = m_strips.begin(); it != m_strips.end();)
        if (m_frame - it->second.lastFrame > 120) it = m_strips.erase(it); else ++it;

    LinkDialog();
}

// =============================================================================================
// Link (Cubase « Link Channels ») : pistes réglées ensemble, groupe de pistes de REAPER
void MixConsoleView::OpenLinkDialog(int editId)
{
    link::Group g;
    if (editId && link::Get(editId, &g))
    {
        m_linkEdit = editId;
        std::snprintf(m_linkName, sizeof(m_linkName), "%s", g.name.c_str());
        m_linkParams = g.params;
    }
    else
    {
        m_linkEdit = 0;
        std::snprintf(m_linkName, sizeof(m_linkName), "%s", link::NextName().c_str());
        m_linkParams = link::kDefaultParams;
    }
    m_linkOpen = true;
}

void MixConsoleView::LinkDialog()
{
    const float s = ui::S();
    if (m_linkOpen) { ImGui::OpenPopup("Link Channels"); m_linkOpen = false; }
    ImGui::SetNextWindowSize(ImVec2(300.f * s, 0.f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Link Channels", nullptr, ImGuiWindowFlags_NoResize)) return;
    int count = 0;
    if (m_linkEdit)
    {
        link::Group g;
        if (link::Get(m_linkEdit, &g)) count = (int)g.members.size();
    }
    else count = CountSelectedTracks(nullptr);
    ImGui::TextDisabled(m_linkEdit ? "Link settings (%d channels)" : "Link the %d selected channels", count);
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Name");
    ImGui::SameLine(70.f * s);
    ImGui::SetNextItemWidth(-1.f);
    ImGui::InputText("##linkname", m_linkName, sizeof(m_linkName));
    ImGui::Spacing();
    ImGui::TextUnformatted("Linked settings");
    struct P { unsigned bit; const char* label; const char* tip; };
    static const P kParams[] = {
        { link::Volume,    "Volume",    "Faders move together, keeping their differences (relative)" },
        { link::Pan,       "Pan",       "Pan and width move together" },
        { link::Mute,      "Mute",      nullptr },
        { link::Solo,      "Solo",      nullptr },
        { link::Record,    "Record",    "Record enable" },
        { link::Monitor,   "Monitor",   "Input monitoring" },
        { link::Selection, "Selection", "Selecting one channel selects the others" },
    };
    for (int i = 0; i < (int)(sizeof(kParams) / sizeof(kParams[0])); ++i)
    {
        if (i % 2) ImGui::SameLine(150.f * s);
        bool on = (m_linkParams & kParams[i].bit) != 0;
        if (ImGui::Checkbox(kParams[i].label, &on)) m_linkParams = on ? (m_linkParams | kParams[i].bit) : (m_linkParams & ~kParams[i].bit);
        if (kParams[i].tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kParams[i].tip);
    }
    ImGui::Spacing();
    ImGui::Separator();
    const float bw = 90.f * s;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 2.f * bw - 14.f * s);
    ImGui::BeginDisabled(!m_linkEdit && count < 2);
    if (ImGui::Button("OK", ImVec2(bw, 0)) || (ImGui::IsKeyPressed(ImGuiKey_Enter) && (m_linkEdit || count >= 2)))
    {
        const std::string name = m_linkName;
        const unsigned params = m_linkParams;
        const int edit = m_linkEdit;
        deferred::Post([name, params, edit] {
            if (edit) { link::Edit(edit, name, params); return; }
            std::vector<MediaTrack*> sel;
            for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i) sel.push_back(GetSelectedTrack(nullptr, i));
            if (!link::Create(sel, name, params))
                ShowMessageBox("All 32 REAPER track groups are in use: free one to create a new link.", "Link Channels", 0);
        });
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void MixConsoleView::LinkBadge(MediaTrack* tr)
{
    const int id = link::GroupOf(tr);
    if (!id) return;
    const float s = ui::S();
    // Pastille à droite du nom (dernier item : le bandeau du nom) : icône de chaîne à la couleur du Link
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const float sz = std::floor(std::min(16.f * s, b.y - a.y - 4.f * s));
    const ImVec2 p0(b.x - sz - 3.f * s, std::floor((a.y + b.y - sz) * 0.5f));
    // Le bandeau du nom (dessous) garde ses clics : la pastille teste la souris elle-même
    const bool hov = ImGui::IsMouseHoveringRect(p0, ImVec2(p0.x + sz, p0.y + sz)) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) OpenLinkDialog(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 c = link::Color(id);
    dl->AddRectFilled(p0, ImVec2(p0.x + sz, p0.y + sz), hov ? theme::Lighten(c, 0.15f) : c, 3.f * s);
    ui::DrawGlyphCentered(dl, ImVec2(p0.x + sz * 0.5f, p0.y + sz * 0.5f), IM_COL32(0x16, 0x16, 0x18, 255), ICON_LINK, sz * 0.8f);
    if (hov)
    {
        link::Group g;
        if (link::Get(id, &g))
        {
            std::string what;
            static const std::pair<unsigned, const char*> kNames[] = {
                { link::Volume, "Volume" }, { link::Pan, "Pan" }, { link::Mute, "Mute" }, { link::Solo, "Solo" },
                { link::Record, "Record" }, { link::Monitor, "Monitor" }, { link::Selection, "Selection" },
            };
            for (const auto& n : kNames)
                if (g.params & n.first) what += (what.empty() ? "" : ", ") + std::string(n.second);
            ui::Tooltip("%s (%d channels)\nLinked: %s\nClick: link settings", g.name.c_str(), (int)g.members.size(),
                        what.empty() ? "nothing" : what.c_str());
        }
    }
}

} // namespace rvf
