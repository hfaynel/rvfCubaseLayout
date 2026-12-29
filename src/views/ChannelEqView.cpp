#include "views/ChannelEqView.h"
#include "core/ChannelEq.h"
#include "core/Deferred.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "ui/EditorToolbar.h"   // DrawGlyphCentered
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

constexpr float kRowH = 20.f;   // hauteur des cases de réglage (PRE, bandes), à 100 % ; 28 avant (-30 %)

// Couleurs relevées sur la fenêtre EQ de voie de Cubase
constexpr ImU32 kGraphBg   = IM_COL32(0x0C, 0x0D, 0x0F, 255);
constexpr ImU32 kGraphBand = IM_COL32(0x1A, 0x1D, 0x21, 255);   // colonnes plus claires (décades)
constexpr ImU32 kGrid      = IM_COL32(0x4A, 0x52, 0x5A, 255);
constexpr ImU32 kGridText  = IM_COL32(0xC8, 0xCA, 0xCE, 255);
constexpr ImU32 kCurve     = IM_COL32(0x58, 0xA8, 0xE8, 255);
// Couleur de la courbe et des points des bandes 1-4 selon la position du Channel EQ, comme les sends :
// bleu = Pre (avant les inserts), orange = Post (après les inserts)
ImU32 CurveColor(MediaTrack* tr) { return ceq::IsPost(tr) ? col::SendPostBar : kCurve; }
constexpr ImU32 kHeader    = IM_COL32(0x4A, 0x4D, 0x52, 255);
constexpr ImU32 kPreHeader = IM_COL32(0x6A, 0x45, 0x46, 255);
constexpr ImU32 kField     = IM_COL32(0x2E, 0x30, 0x34, 255);
constexpr ImU32 kFieldBrd  = IM_COL32(0x16, 0x17, 0x19, 255);
constexpr ImU32 kText      = IM_COL32(0xDC, 0xDC, 0xDE, 255);
constexpr ImU32 kDim       = IM_COL32(0x80, 0x82, 0x86, 255);
constexpr ImU32 kOn        = IM_COL32(0x58, 0xA8, 0xE8, 255);
// EQ On / Off : gris clair allumé, gris foncé éteint (le bleu / orange dit Pre / Post)
constexpr ImU32 kEqOn      = IM_COL32(0xC8, 0xC8, 0xCA, 255);
constexpr ImU32 kCutFill   = IM_COL32(0xB4, 0x3A, 0x2C, 175);   // zones des HP / LP (rouge de Cubase)
constexpr ImU32 kCutBox    = IM_COL32(0x7C, 0x3B, 0x33, 255);   // cases High-Cut / Low-Cut du Pre
constexpr ImU32 kCutBar    = IM_COL32(0xD2, 0x46, 0x2E, 255);

constexpr double kLogSpan = 6.907755278982137;   // ln(20000 / 20)

// Écriture différée (hors du dessin) si la piste existe encore
bool Valid(MediaTrack* tr) { return tr && (tr == GetMasterTrack(nullptr) || ValidatePtr2(nullptr, tr, "MediaTrack*")); }
template <class F> void PostEq(MediaTrack* tr, F f) { deferred::Post([tr, f] { if (Valid(tr)) f(); }); }

// « Drag to Copy » de Cubase : poignée de la vignette EQ à glisser sur une autre piste (tranche de la
// MixConsole, liste de pistes ou timeline) pour y copier l'EQ et ses coupures (bandes 1-4, High-Cut,
// Low-Cut ; pas le Gain ni la phase). Piste cible sélectionnée : toutes les pistes sélectionnées la
// reçoivent. Un point d'annulation.
bool s_copyDrag = false;   // glisser en cours (curseur, info-bulle)

void CopyHandle(const char* id, MediaTrack* tr, ImVec2 p, float sz)
{
    const float s = ui::S();
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(sz, sz));
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const char* what = "EQ (bands, High-Cut, Low-Cut)";
    const bool dragging = act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.f * s);
    if (dragging)
    {
        s_copyDrag = true;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Copy the %s settings:\ndrop on a track (MixConsole strip or track list)", what);
    }
    else if (hov && !act)
        ImGui::SetTooltip("Drag to Copy %s Settings\nDrop on another track (MixConsole strip or track list);\nselected tracks: all of them", what);
    ImDrawList* dl = DL();
    dl->AddRectFilled(p, ImVec2(p.x + sz, p.y + sz), hov || act ? IM_COL32(0x50, 0x52, 0x56, 255) : IM_COL32(0x36, 0x38, 0x3C, 220), 3.f * s);
    ui::DrawGlyphCentered(dl, ImVec2(p.x + sz * 0.5f, p.y + sz * 0.5f), hov || act ? kText : IM_COL32(0xB0, 0xB2, 0xB6, 255), ICON_COPY, sz * 0.66f);
    if (ImGui::IsItemDeactivated() && s_copyDrag)
    {
        s_copyDrag = false;
        POINT pt{};
        GetCursorPos(&pt);
        MediaTrack* dst = trk::TrackAtScreen(pt);
        if (!dst || dst == tr) return;
        std::vector<MediaTrack*> targets;
        if (IsTrackSelected(dst))
        {
            for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i)
                if (MediaTrack* t = GetSelectedTrack(nullptr, i); t != tr) targets.push_back(t);
        }
        else targets.push_back(dst);
        PostEq(tr, [tr, targets] {
            Undo_BeginBlock2(nullptr);
            for (MediaTrack* t : targets)
            {
                if (!Valid(t)) continue;
                ceq::CopyCuts(tr, t);
                ceq::CopyEq(tr, t);
            }
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: copy EQ settings", -1);
        });
    }
}

ChannelEqView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

std::string TrackGuid(MediaTrack* tr)
{
    char buf[64] = {};
    if (tr) if (GUID* g = GetTrackGUID(tr)) guidToString(g, buf);
    return buf;
}

MediaTrack* TrackByGuid(const std::string& g)
{
    if (g.empty()) return nullptr;
    if (MediaTrack* m = GetMasterTrack(nullptr); TrackGuid(m) == g) return m;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); TrackGuid(t) == g) return t;
    return nullptr;
}

float FreqToX(double hz, float x0, float x1) { return x0 + (float)(std::log(std::clamp(hz, 20.0, 20000.0) / 20.0) / kLogSpan) * (x1 - x0); }
double XToFreq(float x, float x0, float x1) { return 20.0 * std::exp(std::clamp((x - x0) / std::max(1.f, x1 - x0), 0.f, 1.f) * kLogSpan); }
float DbToY(double db, float y0, float y1, double range) { return (y0 + y1) * 0.5f - (float)(std::clamp(db, -range, range) / range) * (y1 - y0) * 0.5f; }
double YToDb(float y, float y0, float y1, double range) { return -((y - (y0 + y1) * 0.5f) / std::max(1.f, (y1 - y0) * 0.5f)) * range; }

void FormatFreq(double hz, char* buf, size_t n)
{
    if (hz >= 10000.0) std::snprintf(buf, n, "%.0fHz", hz);
    else std::snprintf(buf, n, "%.1fHz", hz);
}

// Courbe totale dans un rectangle (vignette et grande vue)
void DrawCurve(ImDrawList* dl, const ceq::State& st, ImVec2 a, ImVec2 b, double range, float thick, ImU32 color)
{
    const int n = std::max(32, (int)(b.x - a.x) / 2);
    ImVec2 prev{};
    dl->PushClipRect(a, b, true);
    for (int i = 0; i <= n; ++i)
    {
        const float x = a.x + (b.x - a.x) * i / n;
        const ImVec2 p(x, DbToY(ceq::EqResponse(st, XToFreq(x, a.x, b.x)), a.y, b.y, range));
        if (i > 0) dl->AddLine(prev, p, color, thick);
        prev = p;
    }
    dl->PopClipRect();
}

// Zones rouges des filtres HP / LP : de 0 dB jusqu'à leur courbe (comme Cubase)
void DrawCuts(ImDrawList* dl, const ceq::State& st, ImVec2 a, ImVec2 b, double range)
{
    if (!st.exists || !st.enabled || !(st.band[ceq::Hp].on || st.band[ceq::Lp].on)) return;
    const float y0 = DbToY(0.0, a.y, b.y, range);
    const int n = std::max(32, (int)(b.x - a.x) / 2);
    dl->PushClipRect(a, b, true);
    for (int i = 0; i < n; ++i)
    {
        const float x0 = a.x + (b.x - a.x) * i / n, x1 = a.x + (b.x - a.x) * (i + 1) / n;
        const double db = ceq::CutResponse(st, XToFreq(0.5f * (x0 + x1), a.x, b.x));
        if (db > -0.05) continue;
        dl->AddRectFilled(ImVec2(std::floor(x0), y0), ImVec2(std::floor(x1), DbToY(db, a.y, b.y, range)), kCutFill);
    }
    dl->PopClipRect();
}

// Petites icônes de type de bande (dessinées : cloche, shelf, coupe-bas / coupe-haut)
void TypeIcon(ImDrawList* dl, ImVec2 c, float sz, int type, ImU32 col)
{
    const float h = sz * 0.5f, t = std::max(1.f, sz * 0.12f);
    switch (type)
    {
    case ceq::LowShelf:
        dl->AddLine(ImVec2(c.x - h, c.y - h * 0.6f), ImVec2(c.x - h * 0.1f, c.y - h * 0.6f), col, t);
        dl->AddLine(ImVec2(c.x - h * 0.1f, c.y - h * 0.6f), ImVec2(c.x + h * 0.3f, c.y + h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x + h * 0.3f, c.y + h * 0.4f), ImVec2(c.x + h, c.y + h * 0.4f), col, t);
        break;
    case ceq::HighShelf:
        dl->AddLine(ImVec2(c.x - h, c.y + h * 0.4f), ImVec2(c.x - h * 0.3f, c.y + h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x - h * 0.3f, c.y + h * 0.4f), ImVec2(c.x + h * 0.1f, c.y - h * 0.6f), col, t);
        dl->AddLine(ImVec2(c.x + h * 0.1f, c.y - h * 0.6f), ImVec2(c.x + h, c.y - h * 0.6f), col, t);
        break;
    case ceq::HighPass:
        dl->AddLine(ImVec2(c.x - h * 0.6f, c.y + h), ImVec2(c.x - h * 0.1f, c.y - h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x - h * 0.1f, c.y - h * 0.4f), ImVec2(c.x + h, c.y - h * 0.4f), col, t);
        break;
    case ceq::LowPass:
        dl->AddLine(ImVec2(c.x - h, c.y - h * 0.4f), ImVec2(c.x + h * 0.1f, c.y - h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x + h * 0.1f, c.y - h * 0.4f), ImVec2(c.x + h * 0.6f, c.y + h), col, t);
        break;
    default:
        dl->AddLine(ImVec2(c.x - h, c.y + h * 0.4f), ImVec2(c.x - h * 0.3f, c.y + h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x - h * 0.3f, c.y + h * 0.4f), ImVec2(c.x, c.y - h * 0.6f), col, t);
        dl->AddLine(ImVec2(c.x, c.y - h * 0.6f), ImVec2(c.x + h * 0.3f, c.y + h * 0.4f), col, t);
        dl->AddLine(ImVec2(c.x + h * 0.3f, c.y + h * 0.4f), ImVec2(c.x + h, c.y + h * 0.4f), col, t);
        break;
    }
}

// Champ de valeur façon Cubase : glisser vers le haut / bas (Maj : fin), molette, double-clic = défaut.
// Renvoie le déplacement (positif = augmenter) ; *reset passe à true au double-clic.
float ValueField(const char* id, const char* text, ImVec2 size, bool enabled, bool* reset, bool* active)
{
    const float s = ui::S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered();
    *active = ImGui::IsItemActive();
    float d = 0.f;
    if (*active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f)) d = -ImGui::GetIO().MouseDelta.y;
    if (hov && ImGui::GetIO().MouseWheel != 0.f) d = ImGui::GetIO().MouseWheel * 6.f;
    if (ImGui::GetIO().KeyShift) d *= 0.15f;
    *reset = hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    DL()->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), hov || *active ? IM_COL32(0x38, 0x3A, 0x3F, 255) : kField, 2.f * s);
    DL()->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), kFieldBrd, 2.f * s);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    DL()->AddText(ImVec2(p.x + size.x - ts.x - 8.f * s, std::floor(p.y + (size.y - ts.y) * 0.5f)), enabled ? kText : kDim, text);
    return d;
}

// Bouton d'allumage rond (icône power), allumé = bleu
bool PowerButton(const char* id, ImVec2 c, float r, bool on)
{
    ImGui::SetCursorScreenPos(ImVec2(c.x - r, c.y - r));
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(r * 2.f, r * 2.f));
    const bool hov = ImGui::IsItemHovered();
    ui::DrawGlyphCentered(DL(), c, on ? kEqOn : (hov ? kText : kDim), ICON_POWER, r * 1.6f);
    return clicked;
}

} // namespace

// =============================================================================================
namespace ceqview {

void Open(MediaTrack* tr, const RECT* anchor)
{
    if (!tr) return;
    if (!s_wnd)
    {
        auto v = std::make_unique<ChannelEqView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) s_wnd->Close(false);   // rouverte à la nouvelle place (autre piste)
    // Taille à 100 % (agrandie par la fenêtre selon le DPI et la taille d'interface, gardée dans l'écran)
    POINT at{};
    if (anchor) at = POINT{ anchor->left, anchor->top };
    else GetCursorPos(&at);
    constexpr int kW = 600, kH = 400;
    s_view->SetTrack(tr);
    s_view->Place(RECT{ at.x, at.y, at.x + kW, at.y + kH });
    s_wnd->Open();
    if (HWND h = s_wnd->Hwnd()) SetForegroundWindow(h);
    s_wnd->RenderNow();
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

void DrawThumb(MediaTrack* tr, float w, float h)
{
    const float s = ui::S();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    const float hs = std::floor(13.f * s);
    // Boutons de la vignette, seulement quand la souris la survole (ou pendant un « Drag to Copy ») :
    // On / Off de l'EQ en haut à gauche, poignée « Drag to Copy » en haut à droite (dessinés par-dessus)
    const ImVec2 hp(b.x - hs - 3.f * s, a.y + 3.f * s), pp(a.x + 3.f * s, a.y + 3.f * s);
    const bool inThumb = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(a, b);
    const bool showBtns = inThumb || s_copyDrag;
    ImGui::SetNextItemAllowOverlap();   // les boutons, soumis après, gardent leurs clics
    ImGui::InvisibleButton("##eqthumb", ImVec2(w, h));
    const bool onHandle = showBtns && (ImGui::IsMouseHoveringRect(hp, ImVec2(hp.x + hs, hp.y + hs)) ||
                                       ImGui::IsMouseHoveringRect(pp, ImVec2(pp.x + hs, pp.y + hs)));
    const bool hov = ImGui::IsItemHovered() && !onHandle;
    if (ImGui::IsItemClicked() && !onHandle)
    {
        // Coin haut-gauche de la vignette à l'écran : origine de la fenêtre = souris (écran) - souris (ImGui)
        POINT cp{};
        GetCursorPos(&cp);
        const ImVec2 m = ImGui::GetIO().MousePos;
        const RECT anchor{ cp.x - (LONG)(m.x - a.x), cp.y - (LONG)(m.y - a.y), cp.x - (LONG)(m.x - b.x), cp.y - (LONG)(m.y - b.y) };
        PostEq(tr, [tr, anchor] { Open(tr, &anchor); });
    }
    const ceq::State st = ceq::Read(tr);
    ImDrawList* dl = DL();
    dl->AddRectFilled(a, b, kGraphBg, 2.f * s);
    // Colonnes des décades (comme la vignette de Cubase) et repères
    const float x100 = FreqToX(100.0, a.x, b.x), x1k = FreqToX(1000.0, a.x, b.x), x10k = FreqToX(10000.0, a.x, b.x);
    dl->AddRectFilled(ImVec2(x100, a.y), ImVec2(x1k, b.y), kGraphBand);
    dl->AddRectFilled(ImVec2(x10k, a.y), b, kGraphBand);
    // Clic droit : EQ actif / bypass (le Pre reste actif, comme Cubase)
    if (hov && st.exists && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        const bool byp = st.eqBypassed;
        PostEq(tr, [tr, byp] { ceq::SetEqBypassed(tr, !byp); ceq::UndoPoint(); });
    }
    DrawCuts(dl, st, a, b, 24.0);
    const bool active = st.exists && st.enabled && !st.eqBypassed;
    // EQ en bypass : ses bandes sont coupées ; la courbe montrée est celle d'avant le bypass, en gris
    // (comme la fenêtre EQ : bleu = actif, gris = inactif). Pas de voile : le Pre (zones rouges) reste actif.
    ceq::State shown = st;
    if (st.eqBypassed)
        for (int i = 0; i < 4; ++i) shown.band[i].on = st.bypassedOn[i];
    shown.enabled = true;
    DrawCurve(dl, shown, a, b, 24.0, std::max(1.f, 1.5f * s), active || !st.exists ? CurveColor(tr) : kDim);
    if (hov) dl->AddRect(a, b, IM_COL32(0x80, 0x82, 0x86, 255), 2.f * s);
    if (hov)
    {
        const bool post = ceq::IsPost(tr);
        ImGui::SetTooltip(!st.exists ? (post ? "Channel EQ (post inserts)\nClick: edit (adds a ReaEQ after the inserts on the first change)"
                                             : "Channel EQ\nClick: edit (adds a ReaEQ at the top of the chain on the first change)")
                          : st.eqBypassed ? (post ? "Channel EQ (post inserts): bypassed\nClick: edit   Right-click: activate EQ"
                                                  : "Channel EQ: bypassed\nClick: edit   Right-click: activate EQ")
                                          : (post ? "Channel EQ (post inserts)\nClick: edit   Right-click: bypass EQ"
                                                  : "Channel EQ\nClick: edit   Right-click: bypass EQ"));
    }
    if (!showBtns) return;
    const ImVec2 after = ImGui::GetCursorScreenPos();
    {
        // On / Off de l'EQ (bandes 1-4 ; le Pre reste actif, comme Cubase) : allumé = couleur d'accent.
        // Sans Channel EQ (pas encore de ReaEQ) : grisé, rien à allumer
        ImGui::SetCursorScreenPos(pp);
        if (ImGui::InvisibleButton("##eqpower", ImVec2(hs, hs)) && st.exists)
        {
            const bool byp = st.eqBypassed;
            PostEq(tr, [tr, byp] { ceq::SetEqBypassed(tr, !byp); ceq::UndoPoint(); });
        }
        const bool phov = ImGui::IsItemHovered();
        if (phov) ImGui::SetTooltip(!st.exists ? "No Channel EQ yet: click the curve to edit it (a ReaEQ is added on the first change)"
                                   : st.eqBypassed ? "EQ off: click to switch it on" : "EQ on: click to switch it off (bypass)");
        dl->AddRectFilled(pp, ImVec2(pp.x + hs, pp.y + hs), phov ? IM_COL32(0x50, 0x52, 0x56, 255) : IM_COL32(0x36, 0x38, 0x3C, 220), 3.f * s);
        ui::DrawGlyphCentered(dl, ImVec2(pp.x + hs * 0.5f, pp.y + hs * 0.5f), active ? kEqOn : IM_COL32(0x60, 0x62, 0x66, 255), ICON_POWER, hs * 0.66f);
    }
    CopyHandle("##eqcopy", tr, hp, hs);
    ImGui::SetCursorScreenPos(after);
}

namespace {
// Case High-Cut / Low-Cut : glisser horizontalement = fréquence, clic = allumer / couper,
// double-clic = fréquence de départ. La barre rouge part du bord (Low-Cut) ou y arrive (High-Cut).
void CutBox(MediaTrack* tr, const ceq::State& st, int bnd, float w)
{
    const float s = ui::S();
    const ceq::BandState& bd = st.band[bnd];
    const bool on = bd.on && st.exists;
    const float h = std::floor(32.f * s);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::PushID(bnd);
    ImGui::InvisibleButton("##cut", ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    static float s_dragged = 0.f;
    static bool s_dblPress = false;   // appui = second clic d'un double-clic
    // Clic simple : la bascule on/off attend la fin du délai de double-clic, sinon un double-clic
    // (remise à zéro de la fréquence) basculait deux fois et laissait 3 points d'annulation
    struct PendingToggle { MediaTrack* tr = nullptr; int bnd = -1; double due = 0.0; bool on = false; };
    static PendingToggle s_pending;
    if (ImGui::IsItemActivated())
    {
        s_dragged = 0.f;
        s_dblPress = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    }
    if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.f))
    {
        const float dx = ImGui::GetIO().MouseDelta.x * (ImGui::GetIO().KeyShift ? 0.2f : 1.f);
        s_dragged += std::fabs(dx);
        if (dx != 0.f)
        {
            // Pleine largeur = 20 Hz .. 20 kHz (échelle logarithmique)
            const double f = bd.freq * std::exp(dx / std::max(1.f, w) * kLogSpan);
            PostEq(tr, [tr, bnd, f] { ceq::SetFreq(tr, bnd, f); });
        }
    }
    if (ImGui::IsItemDeactivated())
    {
        if (s_dragged >= 2.f) PostEq(tr, [] { ceq::UndoPoint(); });   // fin du glisser : un point
        else if (!s_dblPress)
        {
            // Une bascule encore en attente sur une autre case est appliquée tout de suite (pas perdue)
            if (s_pending.tr && (s_pending.tr != tr || s_pending.bnd != bnd))
            {
                const PendingToggle pt = s_pending;
                PostEq(pt.tr, [pt] { ceq::SetBandOn(pt.tr, pt.bnd, !pt.on); ceq::UndoPoint(); });
            }
            s_pending = { tr, bnd, ImGui::GetTime() + ImGui::GetIO().MouseDoubleClickTime, on };
        }
        // second clic d'un double-clic : la remise à zéro a déjà son point d'annulation
    }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        if (s_pending.tr == tr && s_pending.bnd == bnd) s_pending = {};   // le premier clic ne bascule pas
        const double f = bnd == ceq::Hp ? 20.0 : 20000.0;
        PostEq(tr, [tr, bnd, f] { ceq::SetFreq(tr, bnd, f); ceq::UndoPoint(); });
    }
    if (s_pending.tr == tr && s_pending.bnd == bnd && ImGui::GetTime() >= s_pending.due)
    {
        s_pending = {};
        PostEq(tr, [tr, bnd, on] { ceq::SetBandOn(tr, bnd, !on); ceq::UndoPoint(); });
    }
    if (hov) ImGui::SetTooltip("%s (12 dB/oct)\nClick: on / off   Drag: frequency (Shift: fine)\nDouble-click: reset",
                               bnd == ceq::Hp ? "Low-Cut (high-pass)" : "High-Cut (low-pass)");
    ImDrawList* dl = DL();
    const ImU32 box = on ? kCutBox : (hov ? IM_COL32(0x44, 0x46, 0x4A, 255) : IM_COL32(0x38, 0x3A, 0x3E, 255));
    dl->AddRectFilled(a, b, box, 3.f * s);
    if (hov) dl->AddRect(a, b, IM_COL32(0x90, 0x92, 0x96, 255), 3.f * s);
    // Barre de fréquence en bas
    const float barH = std::floor(12.f * s), by0 = b.y - barH - 2.f * s, by1 = b.y - 2.f * s;
    const float fx = FreqToX(bd.freq, a.x + 2.f * s, b.x - 2.f * s);
    const ImU32 bar = on ? kCutBar : IM_COL32(0x5A, 0x5C, 0x60, 255);
    if (bnd == ceq::Hp) dl->AddRectFilled(ImVec2(a.x + 2.f * s, by0), ImVec2(fx, by1), bar, 2.f * s);
    else dl->AddRectFilled(ImVec2(fx, by0), ImVec2(b.x - 2.f * s, by1), bar, 2.f * s);
    const ImU32 txt = on ? kText : kDim;
    dl->AddText(ImVec2(a.x + 8.f * s, a.y + 1.f * s), txt, bnd == ceq::Hp ? "Low-Cut" : "High-Cut");
    ImGui::PushFont(theme::Bold());
    const ImVec2 ts = ImGui::CalcTextSize("12");
    dl->AddText(ImVec2(b.x - ts.x - 6.f * s, a.y + 1.f * s), txt, "12");
    ImGui::PopFont();
    char fq[32];
    FormatFreq(bd.freq, fq, sizeof(fq));
    const ImVec2 fs = ImGui::CalcTextSize(fq);
    dl->AddText(ImVec2(b.x - fs.x - 6.f * s, std::floor(by0 + (barH - fs.y) * 0.5f)), txt, fq);
    ImGui::PopID();
}
} // namespace

void DrawPreSection(MediaTrack* tr)
{
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const ceq::State st = ceq::Read(tr);
    // Lignes serrées (comme Cubase) : 2 px entre les contrôles
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2.f * s));
    CutBox(tr, st, ceq::Lp, w);
    CutBox(tr, st, ceq::Hp, w);

    // Gain d'entrée (Global Gain du Channel EQ, en tête de chaîne) : -12..+12 dB, 0 au milieu
    {
        const float h = std::floor(22.f * s);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
        ImGui::InvisibleButton("##pregain", ImVec2(w, h));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        static bool s_gainMoved = false;   // point d'annulation seulement après un vrai glisser
        if (ImGui::IsItemActivated()) s_gainMoved = false;
        if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f) && ImGui::GetIO().MouseDelta.x != 0.f)
        {
            const double v = st.preGain + ImGui::GetIO().MouseDelta.x / std::max(1.f, w) * 24.0 * (ImGui::GetIO().KeyShift ? 0.2 : 1.0);
            PostEq(tr, [tr, v] { ceq::SetPreGain(tr, std::clamp(v, -12.0, 12.0)); });
            s_gainMoved = true;
        }
        if (ImGui::IsItemDeactivated() && s_gainMoved) PostEq(tr, [] { ceq::UndoPoint(); });
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) PostEq(tr, [tr] { ceq::SetPreGain(tr, 0.0); ceq::UndoPoint(); });
        if (hov || act) ImGui::SetTooltip("Pre-Gain: %+.1f dB\nDrag: change (Shift: fine)   Double-click: 0 dB", st.preGain);
        // Comme Cubase : remplissage depuis le centre (0 dB = trait fin), vers la droite en positif et
        // vers la gauche en négatif (-12..+12 dB) ; texte par-dessus, toujours lisible
        ImDrawList* dl = DL();
        dl->AddRectFilled(a, b, hov || act ? IM_COL32(0x40, 0x42, 0x46, 255) : IM_COL32(0x36, 0x38, 0x3C, 255), 3.f * s);
        const float cx = std::floor(a.x + w * 0.5f);
        const float vx = a.x + (float)((std::clamp(st.preGain, -12.0, 12.0) + 12.0) / 24.0) * w;
        const float half = std::max(1.f, std::floor(2.f * s));
        const ImU32 fillCol = hov || act ? IM_COL32(0x9C, 0xB4, 0xC6, 255) : IM_COL32(0x8C, 0xA6, 0xBA, 255);
        dl->AddRectFilled(ImVec2(std::min(cx, vx) - half, a.y + 1.f * s), ImVec2(std::max(cx, vx) + half, b.y - 1.f * s), fillCol, 2.f * s);
        dl->AddText(ImVec2(a.x + 8.f * s, std::floor(a.y + (h - ImGui::GetFontSize()) * 0.5f)), kText, "Gain");
        char gv[32];
        std::snprintf(gv, sizeof(gv), "%.1fdB", std::fabs(st.preGain) < 0.05 ? 0.0 : st.preGain);
        const ImVec2 gs = ImGui::CalcTextSize(gv);
        dl->AddText(ImVec2(b.x - gs.x - 8.f * s, std::floor(a.y + (h - gs.y) * 0.5f)), kText, gv);
    }
    const bool phase = GetMediaTrackInfo_Value(tr, "B_PHASE") != 0.0;
    if (ui::ToggleButton("phase", phase ? "Phase 180\xC2\xB0" : "Phase 0\xC2\xB0", phase, col::Accent, ImVec2(w, std::floor(22.f * s)), "Invert phase (polarity)"))
        PostEq(tr, [tr, phase] { SetMediaTrackInfo_Value(tr, "B_PHASE", phase ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: phase"); });
    ImGui::PopStyleVar();
}

} // namespace ceqview

// =============================================================================================
void ChannelEqView::SetTrack(MediaTrack* tr) { m_guid = TrackGuid(tr); m_drag = m_field = -1; }

MediaTrack* ChannelEqView::Track() const { return TrackByGuid(m_guid); }

bool ChannelEqView::IsAnimating() const
{
    // Lecture (automation de l'EQ) ou geste en cours
    return (GetPlayState() & 1) != 0 || m_drag >= 0 || m_field >= 0;
}

bool ChannelEqView::NeedsRender()
{
    // Souris à surveiller (fermeture quand elle sort) : redessin seulement quand elle bouge
    POINT p{};
    GetCursorPos(&p);
    const bool moved = p.x != m_lastCursor.x || p.y != m_lastCursor.y;
    m_lastCursor = p;
    return moved;
}

void ChannelEqView::Draw(float)
{
    const float s = ui::S();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) { RequestClose(); return; }
    // Comme Cubase : fermée quand la souris sort de la fenêtre (une fois entrée), sauf pendant un geste
    if (m_host)
    {
        RECT wr{};
        GetWindowRect(m_host, &wr);
        POINT cp{};
        GetCursorPos(&cp);
        const LONG margin = (LONG)(6.f * s);
        const bool inside = cp.x >= wr.left - margin && cp.x < wr.right + margin && cp.y >= wr.top - margin && cp.y < wr.bottom + margin;
        const bool busy = m_drag >= 0 || m_field >= 0 || (GetAsyncKeyState(VK_LBUTTON) & 0x8000) || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        if (inside) m_wasInside = true;
        else if (m_wasInside && !busy) { RequestClose(); return; }
    }
    MediaTrack* tr = Track();
    if (!tr) { ImGui::TextDisabled("No track"); return; }
    const ceq::State st = ceq::Read(tr);

    // En-tête : nom de la piste, EQ actif, remise à plat
    {
        char name[256] = {};
        if (tr == GetMasterTrack(nullptr)) std::snprintf(name, sizeof(name), "MASTER");
        else GetTrackName(tr, name, sizeof(name));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = std::floor(26.f * s);
        DL()->AddRectFilled(p, ImVec2(p.x + 6.f * s, p.y + h), trk::Color(tr), 2.f * s);
        ImGui::PushFont(theme::Bold());
        DL()->AddText(ImVec2(p.x + 14.f * s, std::floor(p.y + (h - ImGui::GetFontSize()) * 0.5f)), kText, name);
        ImGui::PopFont();
        const bool on = !st.exists || !st.eqBypassed;
        const float bw = std::floor(110.f * s);
        // Position du Channel EQ : Pre (avant les inserts) / Post (après), une seule ReaEQ
        const bool post = ceq::IsPost(tr);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - 3.f * bw - 16.f * s, p.y));
        if (ui::ToggleButton("eqpos", post ? "Post Inserts" : "Pre Inserts", true, post ? col::SendPostBar : kOn, ImVec2(bw, h),
                             post ? "Channel EQ after the inserts (Pre filters and gain too)\nClick: before the inserts"
                                  : "Channel EQ before the inserts\nClick: after the inserts (Pre filters and gain move with it)"))
            PostEq(tr, [tr, post] { ceq::SetPost(tr, !post); });
        ImGui::SameLine(0.f, 8.f * s);
        ImGui::BeginDisabled(!st.exists);
        if (ui::ToggleButton("eqon", on ? "EQ On" : "EQ Bypassed", on, kEqOn, ImVec2(bw, h), "EQ bands 1-4 on / bypassed (Pre stays active)"))
            PostEq(tr, [tr, on] { ceq::SetEqBypassed(tr, on); ceq::UndoPoint(); });
        ImGui::EndDisabled();
        ImGui::SameLine(0.f, 8.f * s);
        ImGui::BeginDisabled(!st.exists);
        if (ImGui::Button("Reset", ImVec2(bw, h)))
            PostEq(tr, [tr] { ceq::Reset(tr); });
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 6.f * s));
    }

    // Courbe : tout l'espace moins la rangée des réglages
    const float ctrlH = std::floor(6.f * kRowH * s);
    const ImVec2 ga = ImGui::GetCursorScreenPos();
    const ImVec2 gb(ga.x + ImGui::GetContentRegionAvail().x, ga.y + std::max(120.f * s, ImGui::GetContentRegionAvail().y - ctrlH - 10.f * s));
    DrawGraph(tr, ga, gb);
    ImGui::SetCursorScreenPos(ImVec2(ga.x, gb.y + 10.f * s));

    // Réglages : PRE puis les 4 bandes, en colonnes
    const float total = ImGui::GetContentRegionAvail().x, gap = 10.f * s;
    const float colW = std::floor((total - 4.f * gap) / 5.f);
    const ImVec2 row = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(row);
    ImGui::BeginGroup(); DrawPre(tr, colW); ImGui::EndGroup();
    for (int b = 0; b < 4; ++b)
    {
        ImGui::SetCursorScreenPos(ImVec2(row.x + (b + 1) * (colW + gap), row.y));
        ImGui::BeginGroup(); DrawBand(tr, b, colW); ImGui::EndGroup();
    }

    // Fin d'un geste : un seul point d'annulation
    if (m_edited && m_drag < 0 && m_field < 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        m_edited = false;
        deferred::Post([] { ceq::UndoPoint(); });
    }
}

void ChannelEqView::DrawGraph(MediaTrack* tr, ImVec2 a, ImVec2 b)
{
    const float s = ui::S();
    const ceq::State st = ceq::Read(tr);
    ImDrawList* dl = DL();
    constexpr double kRange = 24.0;
    const float labW = std::floor(34.f * s), labH = std::floor(ImGui::GetFontSize() + 6.f * s);
    const ImVec2 pa(a.x + labW, a.y + 6.f * s), pb(b.x - 12.f * s, b.y - labH);
    dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));

    // Colonnes alternées (50-100, 200-500... comme Cubase), grille et graduations
    static const double kCols[][2] = { { 50, 100 }, { 200, 500 }, { 1000, 2000 }, { 5000, 10000 } };
    for (auto& c : kCols) dl->AddRectFilled(ImVec2(FreqToX(c[0], pa.x, pb.x), pa.y), ImVec2(FreqToX(c[1], pa.x, pb.x), pb.y), kGraphBand);
    static const double kFreqs[] = { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
    static const char* const kFreqLbl[] = { "20", "50", "100", "200", "500", "1 k", "2 k", "5 k", "10 k", "20 k" };
    for (int i = 0; i < 10; ++i)
    {
        const float x = std::floor(FreqToX(kFreqs[i], pa.x, pb.x)) + 0.5f;
        dl->AddLine(ImVec2(x, pa.y), ImVec2(x, pb.y), kGrid, 1.f);
        const ImVec2 ts = ImGui::CalcTextSize(kFreqLbl[i]);
        dl->AddText(ImVec2(std::clamp(x - ts.x * 0.5f, a.x, b.x - ts.x), pb.y + 3.f * s), kGridText, kFreqLbl[i]);
    }
    for (int db = -24; db <= 24; db += 6)
    {
        const float y = std::floor(DbToY(db, pa.y, pb.y, kRange)) + 0.5f;
        dl->AddLine(ImVec2(pa.x, y), ImVec2(pb.x, y), kGrid, 1.f);
        char t[8];
        std::snprintf(t, sizeof(t), db > 0 ? "+%d" : "%d", db);
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(pa.x - ts.x - 4.f * s, y - ts.y * 0.5f), kGridText, t);
    }
    dl->AddRect(pa, pb, kGrid, 0.f, 0, 1.f);

    // Bande survolée / glissée : sa propre courbe en léger remplissage
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float r = std::floor(8.f * s);
    int hover = -1;
    ImVec2 pts[ceq::BandCount];
    for (int i = 0; i < ceq::BandCount; ++i)
    {
        const ceq::BandState& bd = st.band[i];
        const bool pass = bd.type == ceq::HighPass || bd.type == ceq::LowPass;
        const double y = pass ? ceq::CutResponse(st, bd.freq) : bd.gain;
        pts[i] = ImVec2(FreqToX(bd.freq, pa.x, pb.x), DbToY(st.exists ? y : 0.0, pa.y, pb.y, kRange));
        const float dx = mouse.x - pts[i].x, dy = mouse.y - pts[i].y;
        if (dx * dx + dy * dy <= (r + 3.f * s) * (r + 3.f * s)) hover = i;
    }
    const int focus = m_drag >= 0 ? m_drag : hover;
    if (focus >= 0 && focus < 4 && st.band[focus].on && st.exists)
    {
        const int n = (int)(pb.x - pa.x) / 3;
        const float y0 = DbToY(0.0, pa.y, pb.y, kRange);
        for (int i = 0; i < n; ++i)
        {
            const float x0 = pa.x + (pb.x - pa.x) * i / n, x1 = pa.x + (pb.x - pa.x) * (i + 1) / n;
            const float y = DbToY(ceq::BandResponse(st.band[focus], XToFreq(x0, pa.x, pb.x), st.srate), pa.y, pb.y, kRange);
            dl->AddRectFilled(ImVec2(x0, std::min(y, y0)), ImVec2(x1, std::max(y, y0)), (CurveColor(tr) & 0x00FFFFFFu) | (40u << IM_COL32_A_SHIFT));
        }
    }
    DrawCuts(dl, st, pa, pb, kRange);
    const bool live = st.exists && st.enabled && !st.eqBypassed;
    const ImU32 curve = CurveColor(tr);
    DrawCurve(dl, st, pa, pb, kRange, std::max(1.f, 2.f * s), live ? curve : kDim);

    // Points des bandes : glisser = fréquence (et gain), molette = Q, double-clic = allumer / couper
    ImGui::SetCursorScreenPos(pa);
    ImGui::InvisibleButton("##graph", ImVec2(pb.x - pa.x, pb.y - pa.y));
    const bool graphHov = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated() && hover >= 0) m_drag = hover;
    if (m_drag >= 0)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_drag = -1;
        // Seulement si la souris a bougé : un point tenu immobile ne réécrit rien (sinon de
        // l'automation en mode Touch à chaque image)
        else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.f) &&
                 (ImGui::GetIO().MouseDelta.x != 0.f || ImGui::GetIO().MouseDelta.y != 0.f))
        {
            const int bnd = m_drag;
            const bool pass = st.band[bnd].type == ceq::HighPass || st.band[bnd].type == ceq::LowPass;
            const double f = XToFreq(mouse.x, pa.x, pb.x);
            const double g = YToDb(mouse.y, pa.y, pb.y, kRange);
            PostEq(tr, [tr, bnd, pass, f, g] {
                ceq::SetFreq(tr, bnd, f);
                if (!pass) ceq::SetGain(tr, bnd, g);
            });
            m_edited = true;
        }
    }
    if (graphHov && hover >= 0)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const float wheel = ImGui::GetIO().MouseWheel;
        const ceq::BandState& bd = st.band[hover];
        if (wheel != 0.f && bd.type != ceq::HighPass && bd.type != ceq::LowPass)
        {
            const int bnd = hover;
            const double q = bd.q * std::pow(2.0, wheel * 0.15);
            PostEq(tr, [tr, bnd, q] { ceq::SetQ(tr, bnd, q); });
            m_edited = true;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            const int bnd = hover;
            const bool on = bd.on;
            PostEq(tr, [tr, bnd, on] { ceq::SetBandOn(tr, bnd, !on); ceq::UndoPoint(); });
        }
        char tip[128], fq[32];
        FormatFreq(bd.freq, fq, sizeof(fq));
        if (bd.type == ceq::HighPass || bd.type == ceq::LowPass) std::snprintf(tip, sizeof(tip), "%s  %s  12 dB/oct", ceq::BandName(hover), fq);
        else std::snprintf(tip, sizeof(tip), "%s  %s  %+.1f dB  Q %.2f", ceq::BandName(hover), fq, bd.gain, bd.q);
        ImGui::SetTooltip("%s\nDrag: frequency / gain   Wheel: Q   Double-click: on / off", tip);
    }
    static const char* const kPointLbl[ceq::BandCount] = { "1", "2", "3", "4", "H", "L" };
    for (int i = 0; i < ceq::BandCount; ++i)
    {
        const bool on = st.band[i].on && st.exists;
        const bool hot = i == focus;
        const ImU32 fill = i >= ceq::Hp ? (hot ? IM_COL32(0xEC, 0x70, 0x58, 255) : kCutBar) : (hot ? Lighten(curve, 0.3f) : curve);
        dl->AddCircleFilled(pts[i], r, on ? fill : IM_COL32(0x3A, 0x3C, 0x40, 230));
        dl->AddCircle(pts[i], r, on ? IM_COL32(255, 255, 255, 200) : kDim, 0, 1.f);
        const ImVec2 ts = ImGui::CalcTextSize(kPointLbl[i]);
        dl->AddText(ImVec2(std::floor(pts[i].x - ts.x * 0.5f), std::floor(pts[i].y - ts.y * 0.5f)), on ? IM_COL32(0x0C, 0x0D, 0x0F, 255) : kText, kPointLbl[i]);
    }
}

void ChannelEqView::DrawPre(MediaTrack* tr, float w)
{
    const float s = ui::S();
    const ceq::State st = ceq::Read(tr);
    const float rowH = std::floor(kRowH * s), gap = 4.f * s;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    DL()->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + rowH), kPreHeader, 3.f * s);
    ImGui::PushFont(theme::Bold());
    DL()->AddText(ImVec2(p0.x + 10.f * s, std::floor(p0.y + (rowH - ImGui::GetFontSize()) * 0.5f)), kText, "PRE");
    ImGui::PopFont();
    float y = p0.y + rowH + gap;

    // LP puis HP (ordre de Cubase), 12 dB/oct
    const int order[2] = { ceq::Lp, ceq::Hp };
    for (int k = 0; k < 2; ++k)
    {
        const int bnd = order[k];
        const ceq::BandState& bd = st.band[bnd];
        const bool on = bd.on && st.exists;
        ImGui::PushID(bnd);
        // Ligne rouge façon Cubase : bouton d'allumage (carré clair), fréquence, barre de position
        // (Low-Cut : depuis la gauche ; High-Cut : jusqu'à la droite), pente « 12 »
        const ImVec2 ra(p0.x, y), rb(p0.x + w, y + rowH);
        DL()->AddRectFilled(ra, rb, on ? kCutBox : IM_COL32(0x38, 0x3A, 0x3E, 255), 3.f * s);
        const float pw = rowH - 4.f * s;
        ImGui::SetCursorScreenPos(ImVec2(ra.x + 2.f * s, ra.y + 2.f * s));
        if (ImGui::InvisibleButton("##pw", ImVec2(pw, pw)))
            PostEq(tr, [tr, bnd, on] { ceq::SetBandOn(tr, bnd, !on); ceq::UndoPoint(); });
        const bool pwHov = ImGui::IsItemHovered();
        if (pwHov) ImGui::SetTooltip(bnd == ceq::Hp ? "Low-Cut (high-pass, 12 dB/oct) on / off" : "High-Cut (low-pass, 12 dB/oct) on / off");
        DL()->AddRectFilled(ImVec2(ra.x + 2.f * s, ra.y + 2.f * s), ImVec2(ra.x + 2.f * s + pw, ra.y + 2.f * s + pw),
                            pwHov ? IM_COL32(0xD8, 0xD8, 0xDA, 255) : IM_COL32(0xB8, 0xB8, 0xBA, 255), 3.f * s);
        ui::DrawGlyphCentered(DL(), ImVec2(ra.x + 2.f * s + pw * 0.5f, ra.y + 2.f * s + pw * 0.5f), IM_COL32(0x2A, 0x2B, 0x2E, 255), ICON_POWER, pw * 0.62f);

        // Zone de la fréquence : glisser (haut / droite = monter), molette, double-clic = départ
        const float fx0 = ra.x + pw + 6.f * s;
        ImGui::SetCursorScreenPos(ImVec2(fx0, ra.y));
        ImGui::InvisibleButton("##f", ImVec2(std::max(1.f, rb.x - fx0), rowH));
        const bool hov = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
        if (active) m_field = 100 + bnd; else if (m_field == 100 + bnd) m_field = -1;
        float d = 0.f;
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f)) d = ImGui::GetIO().MouseDelta.x - ImGui::GetIO().MouseDelta.y;
        if (hov && ImGui::GetIO().MouseWheel != 0.f) d = ImGui::GetIO().MouseWheel * 6.f;
        if (ImGui::GetIO().KeyShift) d *= 0.15f;
        if (hov) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); ImGui::SetTooltip("Drag: frequency (Shift: fine)   Double-click: reset"); }
        if (d != 0.f)
        {
            const double f = bd.freq * std::pow(2.0, d / 60.0);
            PostEq(tr, [tr, bnd, f] { ceq::SetFreq(tr, bnd, f); });
            m_edited = true;
        }
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            const double f = bnd == ceq::Hp ? 20.0 : 20000.0;
            PostEq(tr, [tr, bnd, f] { ceq::SetFreq(tr, bnd, f); ceq::UndoPoint(); });
        }
        const float bx = FreqToX(bd.freq, fx0, rb.x);
        const ImU32 bar = on ? kCutBar : IM_COL32(0x50, 0x52, 0x56, 255);
        if (bnd == ceq::Hp) DL()->AddRectFilled(ImVec2(fx0, ra.y), ImVec2(std::max(fx0, bx), rb.y), bar, 3.f * s, ImDrawFlags_RoundCornersNone);
        else DL()->AddRectFilled(ImVec2(std::min(bx, rb.x), ra.y), rb, bar, 3.f * s, ImDrawFlags_RoundCornersRight);
        if (hov || active) DL()->AddRect(ra, rb, IM_COL32(0xA0, 0xA2, 0xA6, 255), 3.f * s);
        char fq[32];
        FormatFreq(bd.freq, fq, sizeof(fq));
        const float ty = std::floor(ra.y + (rowH - ImGui::GetFontSize()) * 0.5f);
        DL()->AddText(ImVec2(fx0 + 2.f * s, ty), on ? kText : kDim, fq);
        ImGui::PushFont(theme::Bold());
        const ImVec2 ts = ImGui::CalcTextSize("12");
        DL()->AddText(ImVec2(rb.x - ts.x - 6.f * s, std::floor(ra.y + (rowH - ts.y) * 0.5f)), on ? kText : kDim, "12");
        ImGui::PopFont();
        ImGui::PopID();
        y += rowH + gap;
    }

    // Gain d'entrée (Global Gain de ReaEQ, en tête de chaîne)
    {
        char g[32];
        std::snprintf(g, sizeof(g), "%+.1f dB", st.preGain);
        ImGui::SetCursorScreenPos(ImVec2(p0.x, y));
        bool reset = false, active = false;
        const ImVec2 fp = ImGui::GetCursorScreenPos();
        const float d = ValueField("##pregain", g, ImVec2(w, rowH), true, &reset, &active);
        DL()->AddText(ImVec2(fp.x + 8.f * s, std::floor(fp.y + (rowH - ImGui::GetFontSize()) * 0.5f)), kDim, "Gain");
        if (active) m_field = 200; else if (m_field == 200) m_field = -1;
        if (d != 0.f)
        {
            const double v = st.preGain + d * 0.1;
            PostEq(tr, [tr, v] { ceq::SetPreGain(tr, v); });
            m_edited = true;
        }
        if (reset) PostEq(tr, [tr] { ceq::SetPreGain(tr, 0.0); ceq::UndoPoint(); });
        y += rowH + gap;
    }

    // Phase (polarité de la piste)
    ImGui::SetCursorScreenPos(ImVec2(p0.x, y));
    const bool phase = GetMediaTrackInfo_Value(tr, "B_PHASE") != 0.0;
    if (ui::ToggleButton("phase", phase ? "Phase 180\xC2\xB0" : "Phase 0\xC2\xB0", phase, col::Accent, ImVec2(w, rowH), "Invert phase (polarity)"))
        PostEq(tr, [tr, phase] { SetMediaTrackInfo_Value(tr, "B_PHASE", phase ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: phase"); });
}

void ChannelEqView::DrawBand(MediaTrack* tr, int bnd, float w)
{
    const float s = ui::S();
    const ceq::State st = ceq::Read(tr);
    const ceq::BandState& bd = st.band[bnd];
    const bool on = bd.on && st.exists;
    const float rowH = std::floor(kRowH * s), gap = 4.f * s;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::PushID(bnd);

    // En-tête : allumage, nom, type (LO / HI : shelf ou cloche)
    DL()->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + rowH), kHeader, 3.f * s);
    if (PowerButton("##pw", ImVec2(p0.x + rowH * 0.5f, p0.y + rowH * 0.5f), rowH * 0.36f, on))
        PostEq(tr, [tr, bnd, on] { ceq::SetBandOn(tr, bnd, !on); ceq::UndoPoint(); });
    DL()->AddText(ImVec2(p0.x + rowH + 4.f * s, std::floor(p0.y + (rowH - ImGui::GetFontSize()) * 0.5f)), kText, ceq::BandName(bnd));
    {
        const ImVec2 c(p0.x + w - rowH * 0.6f, p0.y + rowH * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(c.x - rowH * 0.5f, p0.y));
        const bool canType = bnd == ceq::Lo || bnd == ceq::Hi;
        if (ImGui::InvisibleButton("##type", ImVec2(rowH, rowH)) && canType)
        {
            const int nt = bd.type == ceq::Peak ? (bnd == ceq::Lo ? ceq::LowShelf : ceq::HighShelf) : ceq::Peak;
            PostEq(tr, [tr, bnd, nt] { ceq::SetBandType(tr, bnd, nt); ceq::UndoPoint(); });
        }
        if (canType && ImGui::IsItemHovered()) ImGui::SetTooltip("Click: shelf / peak");
        TypeIcon(DL(), c, rowH * 0.5f, bd.type, ImGui::IsItemHovered() && canType ? kText : IM_COL32(0xB0, 0xB2, 0xB6, 255));
    }
    float y = p0.y + rowH + gap;

    // Gain, fréquence, Q
    for (int k = 0; k < 3; ++k)
    {
        char t[32];
        if (k == 0) std::snprintf(t, sizeof(t), "%.1fdB", bd.gain);
        else if (k == 1) FormatFreq(bd.freq, t, sizeof(t));
        else std::snprintf(t, sizeof(t), "%.1f", bd.q);
        ImGui::SetCursorScreenPos(ImVec2(p0.x, y));
        ImGui::PushID(k);
        bool reset = false, active = false;
        const float d = ValueField("##v", t, ImVec2(w, rowH), on, &reset, &active);
        const int fid = 300 + bnd * 10 + k;
        if (active) m_field = fid; else if (m_field == fid) m_field = -1;
        const ceq::BandState def = ceq::Defaults().band[bnd];
        if (d != 0.f || reset)
        {
            if (k == 0) { const double v = reset ? 0.0 : bd.gain + d * 0.1; PostEq(tr, [tr, bnd, v] { ceq::SetGain(tr, bnd, v); }); }
            else if (k == 1) { const double v = reset ? def.freq : bd.freq * std::pow(2.0, d / 60.0); PostEq(tr, [tr, bnd, v] { ceq::SetFreq(tr, bnd, v); }); }
            else { const double v = reset ? 1.0 : bd.q * std::pow(2.0, d / 90.0); PostEq(tr, [tr, bnd, v] { ceq::SetQ(tr, bnd, v); }); }
            if (reset) deferred::Post([] { ceq::UndoPoint(); });
            else m_edited = true;
        }
        ImGui::PopID();
        y += rowH + gap;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(p0.x, y));
    ImGui::Dummy(ImVec2(w, 1.f));
}

} // namespace rvf
