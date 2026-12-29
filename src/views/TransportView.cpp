#include "views/TransportView.h"
#include "core/AudioPerf.h"
#include "core/AutoQuantize.h"
#include "core/ActionLookup.h"
#include "views/TempoMap.h"
#include "views/TrackUtil.h"
#include "core/ReaperApi.h"
#include "core/Deferred.h"
#include "platform/NativeMenu.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui_internal.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {
// Couleurs mesurées sur la barre de transport de Cubase 15
const ImU32 kBg          = col::rgb(0x26, 0x28, 0x29);
const ImU32 kField       = col::rgb(0x1D, 0x1E, 0x1F);
const ImU32 kFieldBorder = col::rgb(0x3A, 0x3B, 0x3C);
const ImU32 kBtn         = col::rgb(0x46, 0x48, 0x49);
const ImU32 kBtnHover    = col::rgb(0x55, 0x57, 0x58);
const ImU32 kBtnOn       = col::rgb(0xA4, 0xA9, 0xAD);
const ImU32 kGlyph       = col::rgb(0xD2, 0xD2, 0xD2);
const ImU32 kGlyphOn     = col::rgb(0x15, 0x16, 0x17);
const ImU32 kDim         = col::rgb(0x6A, 0x6B, 0x6C);
const ImU32 kText        = col::rgb(0xE6, 0xE6, 0xE6);

// Commandes de transport (identifiants fixes de REAPER)
constexpr int kPlay = 1007, kStop = 1016, kRecord = 1013;

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// --- Actions REAPER retrouvées par leur nom (plus sûr que des numéros) ------------------------
constexpr int kMaxCmd = 44000;   // actions natives seulement
// Première action dont le nom contient tous les fragments (minuscules)
int FindCmd(std::initializer_list<const char*> parts) { return actions::FirstContaining(parts, 1, kMaxCmd); }
struct Cmds
{
    int recNormal, recTimeSel, recItems, loopLinked, transportVisible, metronome, metroSettings, preroll;
    std::vector<int> overlap;   // « nouvel enregistrement qui chevauche des items... »
};
const Cmds& C()
{
    static Cmds c = [] {
        Cmds k{};
        k.recNormal        = FindCmd({ "record mode to normal" });
        k.recTimeSel       = FindCmd({ "record mode to time selection auto-punch" });
        k.recItems         = FindCmd({ "record mode to selected item auto-punch" });
        k.loopLinked       = FindCmd({ "loop points linked to time selection" });
        k.transportVisible = FindCmd({ "toggle transport visible" });
        if (!k.transportVisible) k.transportVisible = FindCmd({ "view:", "transport" });
        k.metronome        = FindCmd({ "toggle metronome" });
        k.metroSettings    = FindCmd({ "metronome", "settings" });
        k.preroll          = FindCmd({ "pre-roll before recording" });
        if (!k.preroll)    k.preroll = FindCmd({ "preroll before recording" });
        for (const actions::Entry& n : actions::Table())
            if (n.id < kMaxCmd && n.lower.find("new recording") != std::string::npos && n.lower.find("options:") == 0) k.overlap.push_back(n.id);
        return k;
    }();
    return c;
}
bool On(int cmd) { return cmd && GetToggleCommandState(cmd) == 1; }
void Run(int cmd) { if (cmd) Main_OnCommand(cmd, 0); }

void Icon(ImVec2 c, ImU32 col, const char* icon, float scale = 1.f)
{
    if (ui::ExternalIcon(DL(), c, col, icon, scale)) return;   // police d'icônes externe
    ImFont* f = Regular();
    const float fs = ImGui::GetFontSize() * scale;
    unsigned int ch = 0;
    ImTextCharFromUtf8(&ch, icon, nullptr);
    const ImFontGlyph* g = f->FindGlyph((ImWchar)ch);
    if (!g) return;
    const float k = fs / f->FontSize;
    DL()->AddText(f, fs, ImVec2(std::floor(c.x - (g->X1 - g->X0) * k * 0.5f - g->X0 * k + 0.5f),
                                std::floor(c.y - (g->Y1 - g->Y0) * k * 0.5f - g->Y0 * k + 0.5f)), col, icon);
}
void Caret(ImVec2 c, ImU32 col, float s)
{
    const float a = 3.5f * s;
    DL()->AddTriangleFilled(ImVec2(c.x - a, c.y - 2.f * s), ImVec2(c.x + a, c.y - 2.f * s), ImVec2(c.x, c.y + 2.5f * s), col);
}

// Tempo au curseur : modifie le marqueur de tempo en vigueur, ou le tempo du projet
// undo = false : pas de point d'annulation (glisser en cours ; TempoUndoPoint au relâchement)
void SetTempoAt(double t, double bpm, bool undo = true)
{
    bpm = std::clamp(bpm, 1.0, 960.0);
    if (undo) Undo_BeginBlock2(nullptr);
    const int idx = CountTempoTimeSigMarkers(nullptr) > 0 ? FindTempoTimeSigMarker(nullptr, t) : -1;
    if (idx >= 0)
    {
        double tp = 0.0, old = 0.0;
        int num = 0, den = 0;
        bool lin = false;
        GetTempoTimeSigMarker(nullptr, idx, &tp, nullptr, nullptr, &old, &num, &den, &lin);
        SetTempoTimeSigMarker(nullptr, idx, tp, -1, -1.0, bpm, num, den, lin);
        UpdateTimeline();
    }
    else SetCurrentBPM(nullptr, bpm, false);
    if (undo) Undo_EndBlock2(nullptr, "rvfCubaseLayout: tempo", -1);
}

// Un seul point d'annulation pour tout un glisser du tempo : annuler revient au tempo d'avant le glisser
void TempoUndoPoint()
{
    Undo_BeginBlock2(nullptr);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: tempo", -1);
}
bool g_tempoDragged = false;   // le glisser en cours a changé le tempo (point d'annulation au relâchement)

// Menus natifs : notre barre est basse (docker), une popup ImGui y serait coupée.
// Affichés après la frame (boucle modale de Windows), au-dessus de la souris ; le choix est appliqué ensuite.
using MenuEntry = ui::MenuItem;
void MenuAbove(HWND owner, std::vector<MenuEntry> items) { ui::NativeMenu(owner, std::move(items), TPM_BOTTOMALIGN); }

const int kModes[] = { 2, 0, 5, 3, 4 };   // mesures, temps, h:m:s:f, secondes, échantillons
int NextMode(int m)
{
    for (size_t i = 0; i < sizeof(kModes) / sizeof(kModes[0]); ++i)
        if (kModes[i] == m) return kModes[(i + 1) % (sizeof(kModes) / sizeof(kModes[0]))];
    return 2;
}
} // namespace

// =============================================================================================
TransportView::TransportView()
{
    if (const char* v = GetExtState("rvfStudio", "transport_modes"); v && *v) std::sscanf(v, "%d,%d", &m_primaryMode, &m_secondaryMode);
}

void TransportView::OnOpen()
{
    // Notre barre remplace celle de REAPER : on masque la sienne (et on la rendra à la fermeture)
    const int tv = C().transportVisible;
    if (tv && GetToggleCommandState(tv) == 1) { Run(tv); m_hidReaperTransport = true; }
}

void TransportView::OnClose()
{
    const int tv = C().transportVisible;
    if (m_hidReaperTransport && tv && GetToggleCommandState(tv) != 1) Run(tv);
    m_hidReaperTransport = false;
}

bool TransportView::IsAnimating() const
{
    return (GetPlayState() & 1) != 0 || m_meterLive || m_edit != Edit::None;
}

bool TransportView::NeedsRender()
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](double v) { h = (h ^ (uint64_t)(int64_t)(v * 1000.0)) * 1099511628211ull; };
    double a = 0, b = 0;
    GetSet_LoopTimeRange2(nullptr, false, true, &a, &b, false);  mix(a); mix(b);
    GetSet_LoopTimeRange2(nullptr, false, false, &a, &b, false); mix(a); mix(b);
    mix(GetCursorPosition());
    mix(GetPlayState());
    mix(GetSetRepeat(-1));
    mix(tempo::BpmAt(GetCursorPosition()));
    mix(Master_GetPlayRate(nullptr));
    mix(GetProjectStateChangeCount(nullptr));
    mix(aq::IsOn() ? 1.0 : 0.0);
    for (int c : { C().recNormal, C().recTimeSel, C().recItems, C().loopLinked, C().metronome, C().preroll }) mix(On(c));
    const bool perfChanged = perf::Poll();   // indicateur de performance : redessiné quand il bouge
    const bool changed = h != m_lastSig || perfChanged;
    m_lastSig = h;
    return changed;
}

// --- Champ [icône | valeur] -----------------------------------------------------------------
bool TransportView::Field(Edit id, float w, const char* text, bool active, int iconKind, bool iconOn, const char* tip,
                          bool* iconClicked)
{
    const float s = ui::S();
    const float iw = 26.f * s, x = m_x, y0 = m_y0, H = m_h, cy = y0 + H * 0.5f;
    DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + iw + w, y0 + H), kField, 3.f * s);
    DL()->AddRect(ImVec2(x, y0), ImVec2(x + iw + w, y0 + H), kFieldBorder, 3.f * s);

    // Icône (bouton à part si iconClicked est demandé)
    ImGui::PushID((int)id);
    bool iconHov = false;
    if (iconClicked)
    {
        ImGui::SetCursorScreenPos(ImVec2(x, y0));
        *iconClicked = ImGui::InvisibleButton("##icon", ImVec2(iw, H));
        iconHov = ImGui::IsItemHovered();
    }
    DL()->AddRectFilled(ImVec2(x + 1.f, y0 + 1.f), ImVec2(x + iw, y0 + H - 1.f), iconOn ? kBtnOn : (iconHov ? kBtnHover : kBtn),
                        3.f * s, ImDrawFlags_RoundCornersLeft);
    const ImU32 ic = iconOn ? kGlyphOn : (active ? kGlyph : kDim);
    const float ix = x + iw * 0.5f, a = s;
    static const char* kExt[] = { "#locatorL", "#locatorR", "#punchIn", "#punchOut" };
    if (iconKind >= 0 && iconKind < 4 && ui::ExternalIcon(DL(), ImVec2(ix, cy), ic, kExt[iconKind])) iconKind = -1;
    // Vitesse de lecture : compteur de la police rvf (U+EF06), sinon la double flèche Lucide
    if (iconKind == 6 && theme::ExternalGlyph("#playRate") && ui::ExternalIcon(DL(), ImVec2(ix, cy), ic, "#playRate")) iconKind = -1;
    switch (iconKind)
    {
    case 0: DL()->AddTriangleFilled(ImVec2(ix - 6 * a, cy - 7 * a), ImVec2(ix + 5 * a, cy - 7 * a), ImVec2(ix - 6 * a, cy + 4 * a), ic);
            DL()->AddLine(ImVec2(ix - 6 * a, cy - 7 * a), ImVec2(ix - 6 * a, cy + 8 * a), ic, 1.5f * s); break;   // locator gauche
    case 1: DL()->AddTriangleFilled(ImVec2(ix + 6 * a, cy - 7 * a), ImVec2(ix - 5 * a, cy - 7 * a), ImVec2(ix + 6 * a, cy + 4 * a), ic);
            DL()->AddLine(ImVec2(ix + 6 * a, cy - 7 * a), ImVec2(ix + 6 * a, cy + 8 * a), ic, 1.5f * s); break;   // locator droit
    case 2: DL()->AddTriangleFilled(ImVec2(ix - 6 * a, cy - 7 * a), ImVec2(ix + 6 * a, cy - 7 * a), ImVec2(ix, cy), ic);
            DL()->AddRectFilled(ImVec2(ix - 6 * a, cy + 3 * a), ImVec2(ix + 6 * a, cy + 6 * a), ic); break;        // punch in
    case 3: DL()->AddTriangleFilled(ImVec2(ix - 6 * a, cy + 7 * a), ImVec2(ix + 6 * a, cy + 7 * a), ImVec2(ix, cy), ic);
            DL()->AddRectFilled(ImVec2(ix - 6 * a, cy - 6 * a), ImVec2(ix + 6 * a, cy - 3 * a), ic); break;        // punch out
    case 4: Icon(ImVec2(ix, cy), ic, ICON_MUSIC); break;
    case 5: Icon(ImVec2(ix, cy), ic, ICON_TIMER); break;
    case 6: Icon(ImVec2(ix, cy), ic, ICON_MOVE_HORIZONTAL); break;
    }

    // Valeur : clic = action du champ, double-clic = saisie
    bool clicked = false;
    const ImVec2 v0(x + iw, y0), v1(x + iw + w, y0 + H);
    if (m_edit == id)
    {
        ImGui::SetCursorScreenPos(ImVec2(v0.x + 3.f * s, cy - ImGui::GetFrameHeight() * 0.5f));
        ImGui::SetNextItemWidth(w - 6.f * s);
        if (m_editFrames++ < 3) ImGui::SetKeyboardFocusHere();
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(kField));
        const bool enter = ImGui::InputText("##edit", m_editBuf, sizeof(m_editBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleColor();
        if (enter) { CommitEdit(id, m_editBuf); m_edit = Edit::None; }
        else if (ImGui::IsKeyPressed(ImGuiKey_Escape) || (m_editFrames > 3 && !ImGui::IsItemActive())) m_edit = Edit::None;
    }
    else
    {
        ImGui::SetCursorScreenPos(v0);
        clicked = ImGui::InvisibleButton("##value", ImVec2(w, H));
        const bool hov = ImGui::IsItemHovered();
        if (hov && tip) ImGui::SetTooltip("%s", tip);
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            m_edit = id;
            m_editFrames = 0;
            std::snprintf(m_editBuf, sizeof(m_editBuf), "%s", text);
            clicked = false;
        }
        if (hov) DL()->AddRectFilled(ImVec2(v0.x, v0.y + 1.f), ImVec2(v1.x - 1.f, v1.y - 1.f), IM_COL32(255, 255, 255, 10));
        const ImVec2 ts = ImGui::CalcTextSize(text);
        DL()->AddText(ImVec2(v1.x - ts.x - 8.f * s, cy - ts.y * 0.5f), active ? kText : kDim, text);
    }
    ImGui::PopID();
    m_x += iw + w + 4.f * s;
    return clicked;
}

void TransportView::CommitEdit(Edit id, const char* text)
{
    const double t = parse_timestr_pos(text, id == Edit::Secondary ? m_secondaryMode : (id == Edit::Primary ? m_primaryMode : 2));
    double a = 0.0, b = 0.0;
    switch (id)
    {
    case Edit::LoopStart: case Edit::LoopEnd:
        GetSet_LoopTimeRange2(nullptr, false, true, &a, &b, false);
        (id == Edit::LoopStart ? a : b) = t;
        if (b > a) GetSet_LoopTimeRange2(nullptr, true, true, &a, &b, false);
        break;
    case Edit::PunchIn: case Edit::PunchOut:
        GetSet_LoopTimeRange2(nullptr, false, false, &a, &b, false);
        (id == Edit::PunchIn ? a : b) = t;
        if (b > a) GetSet_LoopTimeRange2(nullptr, true, false, &a, &b, false);
        break;
    case Edit::Primary: case Edit::Secondary:
        SetEditCurPos(t, true, true);
        break;
    case Edit::Tempo:
        if (const double bpm = std::atof(text); bpm > 0.0) { const double cur = GetCursorPosition(); deferred::Post([cur, bpm] { SetTempoAt(cur, bpm); }); }
        break;
    case Edit::Rate:
        if (const double r = std::atof(text); r > 0.0) CSurf_OnPlayRateChange(std::clamp(r, 0.25, 4.0));
        break;
    default: break;
    }
}

// --- Cycle | Stop | Play | Rec ---------------------------------------------------------------
void TransportView::TransportBlock()
{
    const float s = ui::S();
    const float bw = 44.f * s, gx = m_x, y0 = m_y0, H = m_h, cy = y0 + H * 0.5f;
    const int ps = GetPlayState();
    const bool playing = (ps & 1) != 0, recording = (ps & 4) != 0, cycle = GetSetRepeat(-1) == 1;
    DL()->AddRectFilled(ImVec2(gx - 2.f * s, y0 - 2.f * s), ImVec2(gx + 4 * bw + 2.f * s, y0 + H + 2.f * s), col::rgb(0xC8, 0xC9, 0xCA), 4.f * s);
    const char* tips[4] = { "Cycle (repeat)", "Stop", "Play", "Record" };
    for (int i = 0; i < 4; ++i)
    {
        const bool on = i == 0 ? cycle : i == 1 ? !playing && !recording : i == 2 ? playing && !recording : recording;
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(gx + i * bw, y0));
        const bool clicked = ImGui::InvisibleButton("##t", ImVec2(bw - 1.f, H));
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("%s", tips[i]);
        ImGui::PopID();
        if (clicked)
        {
            if (i == 0) GetSetRepeat(2);
            else Run(i == 1 ? kStop : i == 2 ? kPlay : kRecord);
        }
        ImU32 b = on ? kBtnOn : (hov ? col::rgb(0x76, 0x77, 0x78) : col::rgb(0x67, 0x68, 0x69));
        if (i == 2 && on) b = col::rgb(0x3D, 0xC2, 0x4C);   // lecture : vert
        if (i == 3 && on) b = col::rgb(0xE0, 0x46, 0x46);   // enregistrement : rouge
        const ImDrawFlags fl = i == 0 ? ImDrawFlags_RoundCornersLeft : (i == 3 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone);
        DL()->AddRectFilled(ImVec2(gx + i * bw, y0), ImVec2(gx + (i + 1) * bw - (i < 3 ? 1.f : 0.f), y0 + H), b, 3.f * s, fl);
        const float cx = gx + i * bw + bw * 0.5f;
        const ImU32 g = on ? kGlyphOn : col::rgb(0xEC, 0xEC, 0xEC);
        static const char* kExt[] = { "#cycle", "#stop", "#play", "#record" };
        if (ui::ExternalIcon(DL(), ImVec2(cx, cy), g, kExt[i], 1.15f)) continue;
        if (i == 0)
        {
            DL()->PathArcTo(ImVec2(cx + 1.f * s, cy - 1.f * s), 6.f * s, IM_PI * 0.5f, IM_PI * 2.f);
            DL()->PathStroke(g, 0, 1.8f * s);
            DL()->AddLine(ImVec2(cx - 8.f * s, cy + 5.f * s), ImVec2(cx + 1.f * s, cy + 5.f * s), g, 1.8f * s);
            DL()->AddTriangleFilled(ImVec2(cx - 10.f * s, cy + 5.f * s), ImVec2(cx - 5.f * s, cy + 1.f * s), ImVec2(cx - 5.f * s, cy + 9.f * s), g);
        }
        if (i == 1) DL()->AddRect(ImVec2(cx - 6.f * s, cy - 6.f * s), ImVec2(cx + 6.f * s, cy + 6.f * s), g, 0.f, 0, 2.f * s);
        if (i == 2) DL()->AddTriangle(ImVec2(cx - 5.f * s, cy - 7.f * s), ImVec2(cx - 5.f * s, cy + 7.f * s), ImVec2(cx + 7.f * s, cy), g, 2.f * s);
        if (i == 3) DL()->AddCircle(ImVec2(cx, cy), 7.f * s, g, 0, 2.f * s);
    }
    m_x = gx + 4 * bw + 8.f * s;
}

// --- Vu-mètre du master ----------------------------------------------------------------------
void TransportView::MasterMeter(float w)
{
    const float s = ui::S();
    const float x = m_x, y0 = m_y0, H = m_h, cy = y0 + H * 0.5f;
    DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + w, y0 + H), kField, 3.f * s);
    DL()->AddRect(ImVec2(x, y0), ImVec2(x + w, y0 + H), kFieldBorder, 3.f * s);
    MediaTrack* master = GetMasterTrack(nullptr);
    const float valueW = 46.f * s, mx0 = x + 6.f * s, mx1 = x + w - valueW;
    bool live = false;
    // Une barre par canal du master, empilées dans la hauteur du champ (multicanal compris)
    const int n = trk::MeterChannels(master);
    const float areaT = y0 + 4.f * s, areaB = y0 + H - 4.f * s;
    float gapH = 2.f * s;
    if ((areaB - areaT - gapH * (n - 1)) / n < 2.f) gapH = 0.f;
    const float barH = std::max(1.f, std::min(5.f * s, (areaB - areaT - gapH * (n - 1)) / n));
    const float stackH = n * barH + (n - 1) * gapH;
    for (int c = 0; c < n; ++c)
    {
        const float amp = (float)Track_GetPeakInfo(master, c);
        m_hold[c] = std::max(m_hold[c], amp);
        if (amp > 1e-6f) live = true;
        const float db = amp > 1e-8f ? 20.f * std::log10(amp) : -150.f;
        const float pos = std::clamp((db + 60.f) / 66.f, 0.f, 1.f);
        const float yy = std::floor(cy - stackH * 0.5f + c * (barH + gapH));
        DL()->AddRectFilled(ImVec2(mx0, yy), ImVec2(mx1, yy + barH), col::rgb(0x12, 0x13, 0x14));
        // Mêmes couleurs que les autres vu-mètres : on échantillonne les zones le long de la barre
        const int steps = 24;
        for (int k = 0; k < steps; ++k)
        {
            const float p0 = (float)k / steps, p1 = (float)(k + 1) / steps;
            if (p0 >= pos) break;
            const float e = std::min(p1, pos);
            const ImU32 c0 = MeterColorAt(p0 * 66.f - 60.f), c1 = MeterColorAt(e * 66.f - 60.f);
            DL()->AddRectFilledMultiColor(ImVec2(mx0 + p0 * (mx1 - mx0), yy), ImVec2(mx0 + e * (mx1 - mx0), yy + barH), c0, c1, c1, c0);
        }
    }
    // Crête maintenue (clic = remise à zéro)
    float hold = 0.f;
    for (int c = 0; c < n; ++c) hold = std::max(hold, m_hold[c]);
    char t[16];
    if (hold < 1e-8f) std::snprintf(t, sizeof(t), "-oo");
    else std::snprintf(t, sizeof(t), "%.1f", 20.f * std::log10(hold));
    const ImVec2 ts = ImGui::CalcTextSize(t);
    DL()->AddText(ImVec2(x + w - ts.x - 8.f * s, cy - ts.y * 0.5f), hold > 1.f ? col::MeterClip : kText, t);
    ImGui::SetCursorScreenPos(ImVec2(x, y0));
    if (ImGui::InvisibleButton("##master", ImVec2(w, H))) for (float& h : m_hold) h = 0.f;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master peak - click: reset (colors: Settings > Meters)");
    m_meterLive = live;
    m_x += w + 4.f * s;
}

// =============================================================================================
void TransportView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    m_h = std::min(28.f * s, std::max(16.f * s, ws.y - 8.f * s));
    const float H = m_h, rowGap = 6.f * s;
    const float startX = wp.x + 8.f * s, right = wp.x + ws.x - 8.f * s;
    const Cmds& k = C();

    // Retour à la ligne : un groupe qui ne tient plus sur la ligne passe en dessous (agrandir le
    // docker pour voir les lignes suivantes). Largeurs des groupes, dans l'ordre d'affichage :
    const float groupW[] = {
        3 * 44.f * s + 12.f * s,                                                   // modes d'enregistrement
        2 * 126.f * s + (k.loopLinked ? 32.f * s : 0.f) + 12.f * s,               // boucle
        2 * 126.f * s + 12.f * s,                                                 // punch
        4 * 44.f * s + 8.f * s + 12.f * s,                                        // transport
        (k.preroll ? 32.f * s : 0.f) + 2 * 140.f * s,                             // pre-roll + positions
        116.f * s + (k.metronome ? 32.f * s : 0.f) + (k.metroSettings ? 32.f * s : 0.f) + 12.f * s,   // tempo, métronome
        78.f * s,                                                                 // vitesse
        154.f * s,                                                                // vu-mètre master
        104.f * s,                                        // performance audio
    };
    int rows = 1;
    {
        float x = startX;
        for (float w : groupW)
        {
            if (x + w > right && x > startX + 1.f) { ++rows; x = startX; }
            x += w;
        }
    }
    const float totalH = rows * H + (rows - 1) * rowGap;
    m_y0 = std::floor(wp.y + std::max(2.f * s, (ws.y - totalH) * 0.5f));
    m_x = startX;
    float cy = m_y0 + H * 0.5f;
    int group = 0;
    auto wrap = [&] {
        const float w = groupW[std::min(group, (int)(sizeof(groupW) / sizeof(groupW[0])) - 1)];
        ++group;
        if (m_x + w > right && m_x > startX + 1.f) { m_x = startX; m_y0 += H + rowGap; cy = m_y0 + H * 0.5f; }
    };
    char buf[64];

    // Bouton simple [icône] ou [icône ▼] ; renvoie true au clic
    auto button = [&](const char* id, float w, bool on, const char* tip, auto&& drawGlyph) -> bool
    {
        ImGui::SetCursorScreenPos(ImVec2(m_x, m_y0));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, H));
        const bool hov = ImGui::IsItemHovered();
        if (hov && tip) ImGui::SetTooltip("%s", tip);
        DL()->AddRectFilled(ImVec2(m_x, m_y0), ImVec2(m_x + w, m_y0 + H), on ? kBtnOn : (hov ? kBtnHover : kBtn), 3.f * s);
        drawGlyph(ImVec2(m_x, m_y0), w, on ? kGlyphOn : kGlyph);
        m_x += w + 4.f * s;
        return clicked;
    };
    auto sep = [&] {
        for (int i = 0; i < 3; ++i)
            DL()->AddRectFilled(ImVec2(m_x + 2.f * s, cy - 8.f * s + i * 6.f * s), ImVec2(m_x + 4.f * s, cy - 5.f * s + i * 6.f * s), kDim);
        m_x += 12.f * s;
    };

    // --- Modes d'enregistrement ---------------------------------------------------------------
    wrap();
    const bool punchTime = On(k.recTimeSel), punchItems = On(k.recItems);
    if (button("##recmode", 40.f * s, false, "Record mode", [&](ImVec2 p, float, ImU32 g) {
            DL()->AddCircleFilled(ImVec2(p.x + 13.f * s, cy), 5.f * s, punchTime || punchItems ? col::Arm : g);
            Caret(ImVec2(p.x + 31.f * s, cy), g, s); }))
    {
        const int rn = k.recNormal, rt = k.recTimeSel, ri = k.recItems;
        MenuAbove(m_host, {
            { "Normal", On(rn), [rn] { Run(rn); }, rn != 0 },
            { "Auto-punch: time selection", punchTime, [rt] { Run(rt); }, rt != 0 },
            { "Auto-punch: selected items", punchItems, [ri] { Run(ri); }, ri != 0 } });
    }
    if (button("##overlap", 40.f * s, false, "Recording over existing items", [&](ImVec2 p, float, ImU32 g) {
            Icon(ImVec2(p.x + 14.f * s, cy), g, ICON_AUDIO_WAVEFORM); Caret(ImVec2(p.x + 31.f * s, cy), g, s); }))
    {
        std::vector<MenuEntry> items;
        for (int id : k.overlap)
        {
            std::string n = kbd_getTextFromCmd(id, nullptr);
            if (n.rfind("Options: ", 0) == 0) n = n.substr(9);
            items.push_back({ n, On(id), [id] { Run(id); }, true });
        }
        if (items.empty()) items.push_back({ "No matching REAPER option found", false, nullptr, false });
        MenuAbove(m_host, std::move(items));
    }
    if (button("##midimode", 40.f * s, false, "MIDI record mode (armed tracks)", [&](ImVec2 p, float, ImU32 g) {
            Icon(ImVec2(p.x + 14.f * s, cy), g, ICON_KEYBOARD_MUSIC); Caret(ImVec2(p.x + 31.f * s, cy), g, s); }))
    {
        // Pistes armées (sinon les pistes sélectionnées)
        std::vector<MediaTrack*> tracks;
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            if (GetMediaTrackInfo_Value(GetTrack(nullptr, i), "I_RECARM") != 0.0) tracks.push_back(GetTrack(nullptr, i));
        if (tracks.empty())
            for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
                if (IsTrackSelected(GetTrack(nullptr, i))) tracks.push_back(GetTrack(nullptr, i));
        const int cur = tracks.empty() ? -1 : (int)GetMediaTrackInfo_Value(tracks[0], "I_RECMODE");
        std::vector<MenuEntry> items;
        char head[64];
        std::snprintf(head, sizeof(head), tracks.empty() ? "No armed or selected track" : "%d track(s)", (int)tracks.size());
        items.push_back({ head, false, nullptr, false });
        items.push_back({ "-", false, nullptr, false });
        const struct { const char* name; int mode; } modes[] = { { "Input (new items)", 0 }, { "MIDI overdub", 7 }, { "MIDI replace", 8 } };
        for (const auto& m : modes)
        {
            const int mode = m.mode;
            items.push_back({ m.name, cur == mode, [tracks, mode] {
                for (MediaTrack* t : tracks)
                    if (ValidatePtr2(nullptr, t, "MediaTrack*")) SetMediaTrackInfo_Value(t, "I_RECMODE", mode);
                trk::UndoPoint("rvfCubaseLayout: record mode");
            }, !tracks.empty() });
        }
        MenuAbove(m_host, std::move(items));
    }
    sep();

    // --- Boucle (locators) ----------------------------------------------------------------------
    wrap();
    double ls = 0.0, le = 0.0, ts0 = 0.0, ts1 = 0.0;
    GetSet_LoopTimeRange2(nullptr, false, true, &ls, &le, false);
    GetSet_LoopTimeRange2(nullptr, false, false, &ts0, &ts1, false);
    const bool hasLoop = le > ls, hasSel = ts1 > ts0;
    const float fw = 96.f * s;
    format_timestr_pos(ls, buf, sizeof(buf), 2);
    if (Field(Edit::LoopStart, fw, buf, hasLoop, 0, false, "Loop start - click: go there, double-click: type")) SetEditCurPos(ls, true, true);
    format_timestr_pos(le, buf, sizeof(buf), 2);
    if (Field(Edit::LoopEnd, fw, buf, hasLoop, 1, false, "Loop end - click: go there, double-click: type")) SetEditCurPos(le, true, true);
    if (k.loopLinked)
    {
        const bool linked = On(k.loopLinked);
        if (button("##loopLinked", 28.f * s, linked, "Loop points linked to time selection", [&](ImVec2 p, float w, ImU32 g) {
                Icon(ImVec2(p.x + w * 0.5f, cy), g, linked ? ICON_LOCK : ICON_LOCK_OPEN); }))
            Run(k.loopLinked);
    }
    sep();

    // --- Punch (sélection de temps + auto-punch) --------------------------------------------------
    wrap();
    bool punchIcon = false;
    format_timestr_pos(ts0, buf, sizeof(buf), 2);
    if (Field(Edit::PunchIn, fw, buf, hasSel && punchTime, 2, punchTime, "Punch in (time selection start) - icon: auto-punch on/off", &punchIcon))
        SetEditCurPos(ts0, true, true);
    if (punchIcon) Run(punchTime ? k.recNormal : k.recTimeSel);
    punchIcon = false;
    format_timestr_pos(ts1, buf, sizeof(buf), 2);
    if (Field(Edit::PunchOut, fw, buf, hasSel && punchTime, 3, punchTime, "Punch out (time selection end) - icon: auto-punch on/off", &punchIcon))
        SetEditCurPos(ts1, true, true);
    if (punchIcon) Run(punchTime ? k.recNormal : k.recTimeSel);
    sep();

    // --- Transport ---------------------------------------------------------------------------------
    wrap();
    TransportBlock();
    sep();
    wrap();
    if (k.preroll)
    {
        const bool pr = On(k.preroll);
        if (button("##preroll", 28.f * s, pr, "Pre-roll before recording", [&](ImVec2 p, float w, ImU32 g) {
                const float cx = p.x + w * 0.5f;
                if (ui::ExternalIcon(DL(), ImVec2(cx, cy), g, "#preroll")) return;
                DL()->AddCircleFilled(ImVec2(cx, cy), 7.f * s, g);
                DL()->AddCircleFilled(ImVec2(cx - 3.f * s, cy), 6.f * s, pr ? kBtnOn : kBtn); }))
            Run(k.preroll);
    }

    // --- Positions ----------------------------------------------------------------------------------
    // Position entendue (corrigée de la latence), comme l'affichage de REAPER
    const double pos = (GetPlayState() & 1) ? GetPlayPosition() : GetCursorPosition();
    format_timestr_pos(pos, buf, sizeof(buf), m_primaryMode);
    if (Field(Edit::Primary, 110.f * s, buf, true, 4, false, "Position - click: change format, double-click: type"))
    {
        m_primaryMode = NextMode(m_primaryMode);
        char v[16];
        std::snprintf(v, sizeof(v), "%d,%d", m_primaryMode, m_secondaryMode);
        SetExtState("rvfStudio", "transport_modes", v, true);
    }
    format_timestr_pos(pos, buf, sizeof(buf), m_secondaryMode);
    if (Field(Edit::Secondary, 110.f * s, buf, true, 5, false, "Position - click: change format, double-click: type"))
    {
        m_secondaryMode = NextMode(m_secondaryMode);
        char v[16];
        std::snprintf(v, sizeof(v), "%d,%d", m_primaryMode, m_secondaryMode);
        SetExtState("rvfStudio", "transport_modes", v, true);
    }

    wrap();
    // --- Tempo : [♩ = lane de tempo | 120.000 ▲▼] -------------------------------------------------------
    {
        const double cur = GetCursorPosition();
        const double bpm = tempo::BpmAt(cur);
        std::snprintf(buf, sizeof(buf), "%.3f    ", bpm);   // espaces : place des flèches
        bool laneClick = false;
        const float tx = m_x, tw = 86.f * s;
        Field(Edit::Tempo, tw, buf, true, 4, tempo::TempoLaneShown(),
              "Tempo - drag / wheel: change, double-click: type, icon: tempo lane", &laneClick);
        if (laneClick) tempo::ToggleTempoLane();
        // Glisser / molette sur la valeur
        ImGui::SetCursorScreenPos(ImVec2(tx + 26.f * s, m_y0));
        if (m_edit != Edit::Tempo)
        {
            const ImGuiIO& io = ImGui::GetIO();
            const bool hov = ImGui::IsMouseHoveringRect(ImVec2(tx + 26.f * s, m_y0), ImVec2(tx + 26.f * s + tw, m_y0 + H));
            float d = 0.f;
            bool drag = false;
            if (hov && io.MouseWheel != 0.f) d = io.MouseWheel;   // molette : un cran, un point d'annulation
            if (hov && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.f) && io.MouseDelta.y != 0.f) { d = -io.MouseDelta.y * 0.25f; drag = true; }
            if (d != 0.f)
            {
                const double nb = std::round((bpm + d * (io.KeyShift ? 0.1 : 1.0)) * 1000.0) / 1000.0;
                if (drag) g_tempoDragged = true;
                deferred::Post([cur, nb, drag] { SetTempoAt(cur, nb, !drag); });
            }
        }
        // Fin du glisser : son unique point d'annulation (après le dernier changement posté)
        if (g_tempoDragged && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            g_tempoDragged = false;
            deferred::Post([] { TempoUndoPoint(); });
        }
        const float ax = tx + 26.f * s + tw - 9.f * s;
        DL()->AddTriangleFilled(ImVec2(ax - 3.5f * s, cy - 2.f * s), ImVec2(ax + 3.5f * s, cy - 2.f * s), ImVec2(ax, cy - 7.f * s), kGlyph);
        DL()->AddTriangleFilled(ImVec2(ax - 3.5f * s, cy + 2.f * s), ImVec2(ax + 3.5f * s, cy + 2.f * s), ImVec2(ax, cy + 7.f * s), kGlyph);
    }

    // --- Métronome ------------------------------------------------------------------------------------
    if (k.metronome)
    {
        const bool met = On(k.metronome);
        if (button("##metro", 28.f * s, met, "Metronome", [&](ImVec2 p, float w, ImU32 g) {
                const float cx = p.x + w * 0.5f;
                if (ui::ExternalIcon(DL(), ImVec2(cx, cy), g, "#metronome")) return;
                DL()->AddTriangle(ImVec2(cx - 6.f * s, cy + 7.f * s), ImVec2(cx + 6.f * s, cy + 7.f * s), ImVec2(cx, cy - 7.f * s), g, 1.5f * s);
                DL()->AddLine(ImVec2(cx, cy + 4.f * s), ImVec2(cx + 6.f * s, cy - 6.f * s), g, 1.5f * s); }))
            Run(k.metronome);
    }
    if (k.metroSettings)
        if (button("##metroset", 28.f * s, false, "Metronome settings", [&](ImVec2 p, float w, ImU32 g) {
                Icon(ImVec2(p.x + w * 0.5f, cy), g, ICON_SETTINGS); }))
            Run(k.metroSettings);
    // --- AQ (Auto-Quantize) : le MIDI enregistré arrive quantifié sur la grille du projet ------------------
    {
        const bool on = aq::IsOn();
        if (button("##aq", 30.f * s, on, "Auto-Quantize (AQ): recorded MIDI is quantized to the project grid\n"
                                         "(REAPER's Input quantize of the record-armed tracks)",
                   [&](ImVec2 p, float w, ImU32 g) {
                       const char* t = "AQ";
                       const ImVec2 ts = ImGui::CalcTextSize(t);
                       DL()->AddText(theme::Bold(), ImGui::GetFontSize(), ImVec2(p.x + (w - ts.x) * 0.5f, cy - ts.y * 0.5f), g, t); }))
            aq::Toggle();
    }
    sep();

    // --- Vitesse de lecture (REAPER) ----------------------------------------------------------------------
    wrap();
    {
        const double rate = Master_GetPlayRate(nullptr);
        std::snprintf(buf, sizeof(buf), "%.2fx", rate);
        const float rx = m_x, rw = 48.f * s;
        Field(Edit::Rate, rw, buf, true, 6, false,
              "Playback rate - wheel / drag: change, double-click: type");
        const ImGuiIO& io = ImGui::GetIO();
        const bool hov = ImGui::IsMouseHoveringRect(ImVec2(rx + 26.f * s, m_y0), ImVec2(rx + 26.f * s + rw, m_y0 + H));
        if (m_edit != Edit::Rate && hov)
        {
            double d = 0.0;
            if (io.MouseWheel != 0.f) d = io.MouseWheel * 0.05;
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.f) && io.MouseDelta.y != 0.f) d = -io.MouseDelta.y * 0.01;
            if (d != 0.0) CSurf_OnPlayRateChange(std::clamp(rate + d * (io.KeyShift ? 0.2 : 1.0), 0.25, 4.0));
        }
    }

    // --- Vu-mètre du master (à droite) -----------------------------------------------------------------------
    wrap();
    MasterMeter(150.f * s);   // crête maintenue jusqu'au clic, comme Cubase

    // --- Performance audio ------------------------------------------------------------------------------------
    {
        wrap();
        PerfMeter(100.f * s);
    }
}

// --- Performance audio, comme Cubase : deux barres (temps réel en haut, moyenne en bas) et voyant de
// surcharge (dropouts). Clic : remise à zéro du compteur ; clic droit : Performance Meter de REAPER.
void TransportView::PerfMeter(float w)
{
    const float s = ui::S();
    const float x = m_x, y0 = m_y0, H = m_h, cy = y0 + H * 0.5f;
    perf::Poll();   // pendant la lecture, NeedsRender n'est plus appelé : mise à jour ici aussi
    const perf::State& st = perf::Get();
    DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + w, y0 + H), kField, 3.f * s);
    DL()->AddRect(ImVec2(x, y0), ImVec2(x + w, y0 + H), kFieldBorder, 3.f * s);

    const float led = std::floor(H * 0.32f);
    const float bx0 = x + 6.f * s, bx1 = x + w - led * 2.f - 12.f * s;
    const float barH = std::max(2.f, std::floor(std::min(5.f * s, (H - 12.f * s) * 0.5f)));
    auto bar = [&](float yy, float v) {
        DL()->AddRectFilled(ImVec2(bx0, yy), ImVec2(bx1, yy + barH), col::rgb(0x12, 0x13, 0x14));
        const float f = std::clamp(v, 0.f, 1.f);
        const ImU32 c = v >= 0.9f ? col::rgb(0xE0, 0x3C, 0x31) : v >= 0.7f ? col::rgb(0xE8, 0xB3, 0x2E) : col::rgb(0x5C, 0xB8, 0x5C);
        if (f > 0.f) DL()->AddRectFilled(ImVec2(bx0, yy), ImVec2(bx0 + std::max(1.f, f * (bx1 - bx0)), yy + barH), c);
    };
    bar(std::floor(cy - barH - 1.f * s), st.realtime);
    bar(std::floor(cy + 1.f * s), st.average);

    // Voyant : rouge vif juste après un dropout, rouge sombre s'il y en a eu depuis la remise à zéro
    const int drops = st.audioDropouts + st.mediaDropouts;
    const ImVec2 lc(std::floor(x + w - led - 7.f * s), std::floor(cy));
    const ImU32 ledCol = st.recentDropout ? col::rgb(0xFF, 0x3B, 0x30) : drops ? col::rgb(0x7A, 0x22, 0x1E) : col::rgb(0x3A, 0x3B, 0x3C);
    DL()->AddCircleFilled(lc, led, ledCol, 16);
    if (drops > 0)
    {
        char n[8];
        std::snprintf(n, sizeof(n), "%d", std::min(drops, 99));
        ImGui::PushFont(theme::Bold());
        const float fs = std::floor(led * 1.3f);
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.f, n);
        DL()->AddText(ImGui::GetFont(), fs, ImVec2(std::floor(lc.x - ts.x * 0.5f), std::floor(lc.y - ts.y * 0.5f)), col::rgb(0xFF, 0xFF, 0xFF), n);
        ImGui::PopFont();
    }

    ImGui::SetCursorScreenPos(ImVec2(x, y0));
    if (ImGui::InvisibleButton("##perf", ImVec2(w, H), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight))
    {
        if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        {
            // Performance Meter de REAPER (identifiant cherché par son nom, une fois)
            static int cmd = -1;
            if (cmd < 0)
            {
                cmd = 0;
                for (const actions::Entry& e : actions::Table())
                    if (e.id >= 40000 && e.id < 43000 && e.name.find("performance meter") != std::string::npos) { cmd = e.id; break; }
            }
            if (cmd) Main_OnCommand(cmd, 0);
        }
        else perf::ResetDropouts();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Audio performance\n"
                          "Real-time peak: %d%% of a %.1f ms audio block (over 100%%: dropout)\n"
                          "Average: %d%% (REAPER processing threads, all CPU cores)\n"
                          "Dropouts: %d audio, %d disk\n"
                          "Click: reset - right-click: REAPER Performance Meter",
                          (int)std::lround(st.realtime * 100.f), st.blockMs, (int)std::lround(st.average * 100.f),
                          st.audioDropouts, st.mediaDropouts);
    m_x += w + 4.f * s;
}

} // namespace rvf
