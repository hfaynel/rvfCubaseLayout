#include "views/LowerZone.h"
#include "core/ReaperApi.h"
#include "core/Settings.h"
#include "platform/DockWindow.h"
#include "core/Deferred.h"
#include "core/Hitpoints.h"
#include "core/VariAudio.h"
#include "views/MidiEditor.h"
#include "views/MidiPreview.h"
#include "views/PeaksCache.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "ui/EditorToolbar.h"

#include "imgui_internal.h"   // ImLerp

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace rvf::lowerzone {

using namespace rvf::theme;

namespace {

// --- État ------------------------------------------------------------------------------------
MediaItem* g_item = nullptr;
MediaItem* g_lastSel = nullptr;   // dernier item sélectionné vu (l'éditeur suit la sélection)
bool       g_winOpen = false;     // fenêtre rvf Editor ouverte
// Section ouverte de l'Inspector, par type d'item (mémorisée : insp_item_section, insp_midi_section)
Module     g_open[(int)ItemKind::Count] = { Module::Hitpoints, Module::None };
bool       g_openLoaded = false;
bool       g_inspFocus = false;
unsigned   g_inspGen = 1;         // change à chaque bascule item <-> piste
HWND       g_host = nullptr;      // fenêtre de l'éditeur   // l'inspecteur montre l'item (et non la piste)
MediaItem* g_inspItem = nullptr;   // item montré par l'Inspector (mode événement)

// Vue de l'éditeur : x = x0 + (t - start) * pps
double g_start = 0.0, g_pps = 100.0;
float  g_vzoom = 1.f;             // zoom vertical de la forme d'onde (Alt + molette)
bool   g_fit = true;              // cadrer l'item à la prochaine frame
bool   g_midDrag = false;          // glisser au bouton du milieu (défilement), commencé dans l'éditeur
// Barre d'outils hitpoints : lane de vélocité, vélocité fixe, note (options MIDI de hp)
bool   g_velLane = false;
bool   g_toolLoaded = false;
hp::MidiOptions g_mo;
bool   g_velDrag = false;          // réglage de la vélocité d'un hitpoint à la souris
double g_velDragT = 0.0;
int    g_velDragV = 100;
int    g_hpDrag = -1;              // hitpoint déplacé à la souris (index du take marker), -1 = aucun
double g_hpDragT = 0.0;            // sa position pendant le glisser (temps relatif à l'item)
float  g_dragOff = 0.f;
PeaksCache g_peaks;

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

ImU32 Mix(ImU32 a, ImU32 b, float t)
{
    return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t));
}

ImU32 NativeToU32(int native)
{
    int r = 0, g = 0, b = 0;
    ColorFromNative(native & 0xFFFFFF, &r, &g, &b);
    return IM_COL32(r, g, b, 255);
}

// Couleur d'un item : item > prise > piste (comme REAPER et la vue projet)
ImU32 ItemColor(MediaItem* item, MediaItem_Take* take)
{
    const int ic = (int)GetMediaItemInfo_Value(item, "I_CUSTOMCOLOR");
    if (ic & 0x1000000) return NativeToU32(ic);
    if (take)
    {
        const int tc = (int)GetMediaItemTakeInfo_Value(take, "I_CUSTOMCOLOR");
        if (tc & 0x1000000) return NativeToU32(tc);
    }
    if (MediaTrack* tr = GetMediaItem_Track(item))
    {
        const int trc = GetTrackColor(tr);
        if (trc & 0x1000000) return NativeToU32(trc);
    }
    return IM_COL32(0x5A, 0x8F, 0xB5, 255);
}

bool HasTake(MediaItem* item)
{
    return item && ValidatePtr2(nullptr, item, "MediaItem*") && GetActiveTake(item) != nullptr;
}

// --- VariAudio ------------------------------------------------------------------------------------
// Forme d'onde en filigrane, clavier à gauche (rangées des touches noires plus sombres, do numérotés
// en notation Cubase), segments à leur hauteur (corrigée), courbe de hauteur (corrigée) par-dessus.
// Gestes (outil Pitch & Warp de Cubase) : clic = sélectionner (Ctrl = basculer, Maj = ajouter),
// glisser un segment = changer sa hauteur (accrochée au demi-ton ou à la gamme ; Maj = libre),
// glisser dans le vide = cadre de sélection, flèches haut / bas = un demi-ton, Ctrl+A = tout,
// Échap = rien, Suppr = remettre les segments sélectionnés à leur hauteur d'origine.
struct VariDrag
{
    bool  active = false, moved = false, box = false;
    float startX = 0.f, startY = 0.f;
    float lo = 0.f, hi = 0.f;                      // plage gelée pendant le glisser
    std::vector<std::pair<int, vari::Edit>> orig;  // segments déplacés et leurs réglages de départ
    MediaItem_Take* take = nullptr;
};
VariDrag g_vd;
// Étape 3 : outils de l'éditeur PitchLab (comme Cubase) et mode d'accrochage des hauteurs
enum VaTool { VaPitchWarp = 0, VaSegments = 1 };
enum VaSnap { VaSnapAbsolute = 0, VaSnapRelative = 1, VaSnapOff = 2 };
int g_vaTool = -1, g_vaSnap = -1;   // -1 : pas encore lus (ExtState va_tool / va_snap)
void LoadVaPrefs()
{
    if (g_vaTool >= 0) return;
    const char* t = GetExtState("rvfStudio", "va_tool");
    const char* n = GetExtState("rvfStudio", "va_snap");
    g_vaTool = (t && *t) ? std::clamp(std::atoi(t), 0, 1) : VaPitchWarp;
    g_vaSnap = (n && *n) ? std::clamp(std::atoi(n), 0, 2) : VaSnapAbsolute;
}
void SaveVaPrefs()
{
    SetExtState("rvfStudio", "va_tool", std::to_string(g_vaTool).c_str(), true);
    SetExtState("rvfStudio", "va_snap", std::to_string(g_vaSnap).c_str(), true);
}
// Warp : bord d'un segment glissé dans le temps (stretch marker au relâchement)
struct VaWarp { bool active = false, moved = false; MediaItem_Take* take = nullptr; int note = -1, side = 0; float startX = 0.f; };
VaWarp g_vw;
// Outil Segments : coupe manuelle saisie (glisser = déplacer, clic = recoller)
struct VaCutDrag { bool active = false, moved = false; MediaItem_Take* take = nullptr; double from = 0.0; float startX = 0.f; };
VaCutDrag g_vc;
// Échelle verticale des notes : hauteur d'un demi-ton en pixels, la même pour tous les items
// (0 = cadrage automatique sur les notes de l'item, bouton Fit), et centre de la vue (demi-tons)
float g_vaRowH = 0.f, g_vaCenter = -1.f;
MediaItem_Take* g_vaTake = nullptr;

template <class FX>
void DrawVariAudio(MediaItem* item, MediaItem_Take* take, float left, float x0, float x1, float y0, float y1,
                   double ipos, double ilen, FX&& X)
{
    (void)item;
    const float s = ui::S(), fs = ImGui::GetFontSize();
    const ImGuiIO& io = ImGui::GetIO();
    DL()->AddRectFilled(ImVec2(left, y0), ImVec2(x1, y1), IM_COL32(0x22, 0x23, 0x25, 215));   // forme d'onde en filigrane
    const vari::State st = vari::Request(take);
    const std::shared_ptr<const vari::Analysis> vaHold = vari::Get(take);   // gardée pendant le dessin
    const vari::Analysis* va = vaHold.get();
    if (!va)
    {
        char msg[96];
        if (st == vari::State::Failed) std::snprintf(msg, sizeof(msg), "Pitch analysis failed");
        else std::snprintf(msg, sizeof(msg), "Analyzing pitch...  %d %%", (int)(vari::Progress(take) * 100.f));
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        DL()->AddText(ImVec2(std::floor((x0 + x1 - ts.x) * 0.5f), std::floor((y0 + y1 - ts.y) * 0.5f)), col::Text, msg);
        return;
    }
    const vari::Scale sc = vari::GetScale(take);
    std::vector<char>& sel = vari::Selection(take);
    const int nn = (int)va->notes.size();
    std::vector<vari::Edit> edits((size_t)nn);
    std::vector<float> offs((size_t)nn);
    for (int k = 0; k < nn; ++k)
    {
        edits[(size_t)k] = vari::GetEdit(take, va->notes[(size_t)k]);
        offs[(size_t)k] = vari::NoteOffset(take, va->notes[(size_t)k], edits[(size_t)k], sc);
    }

    // Plage de hauteurs : les notes (corrigées), avec de la marge (au moins deux octaves) ; gelée
    // pendant un glisser (sinon la grille bougerait sous la souris)
    float lo = 1e9f, hi = -1e9f;
    if (g_vd.active && g_vd.take == take) { lo = g_vd.lo; hi = g_vd.hi; }
    else
    {
        for (int k = 0; k < nn; ++k)
        {
            const vari::Note& n = va->notes[(size_t)k];
            lo = std::min(lo, n.minP + std::min(0.f, offs[(size_t)k]));
            hi = std::max(hi, n.maxP + std::max(0.f, offs[(size_t)k]));
        }
        if (lo > hi) { lo = 48.f; hi = 72.f; }
        lo = std::floor(lo) - 3.f; hi = std::ceil(hi) + 3.f;
        if (hi - lo < 24.f) { const float m = std::floor((lo + hi) * 0.5f); lo = m - 12.f; hi = m + 12.f; }
        // Échelle verticale en pixels par demi-ton (bornes fixes, indépendantes de l'item) :
        // Alt + molette = zoom autour de la note sous la souris ; Maj + molette et bouton du milieu =
        // défilement dans la tessiture MIDI (0..127)
        const bool overNotes = io.MousePos.x >= left && io.MousePos.x < x1 && io.MousePos.y >= y0 && io.MousePos.y < y1 &&
                               ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const float H = std::max(1.f, y1 - y0), midY = (y0 + y1) * 0.5f;
        const float minRow = 3.f * s, maxRow = 40.f * s;
        if (take != g_vaTake || g_vaRowH <= 0.f) { g_vaTake = take; g_vaCenter = (lo + hi) * 0.5f; }
        float row = g_vaRowH > 0.f ? g_vaRowH : std::clamp(H / (hi - lo + 1.f), minRow, maxRow);
        if (overNotes && io.MouseWheel != 0.f && io.KeyAlt && !io.KeyCtrl)
        {
            const float mp = g_vaCenter + (midY - io.MousePos.y) / row;   // note sous la souris
            row = std::clamp(row * std::pow(1.25f, io.MouseWheel), minRow, maxRow);
            g_vaRowH = row;
            g_vaCenter = mp - (midY - io.MousePos.y) / row;
        }
        else if (overNotes && io.MouseWheel != 0.f && io.KeyShift && !io.KeyCtrl && !io.KeyAlt)
        {
            g_vaRowH = row;
            g_vaCenter += io.MouseWheel * (H / row) * 0.15f;
        }
        if (g_midDrag && io.MouseDelta.y != 0.f)
        {
            g_vaRowH = row;
            g_vaCenter += io.MouseDelta.y / row;
        }
        const float sp = H / row - 1.f;   // demi-tons visibles (rowH = H / (sp + 1))
        g_vaCenter = sp >= 127.f ? 63.5f : std::clamp(g_vaCenter, sp * 0.5f, 127.f - sp * 0.5f);
        lo = g_vaCenter - sp * 0.5f;
        hi = g_vaCenter + sp * 0.5f;
    }
    const float rowH = (y1 - y0) / (hi - lo + 1.f);
    auto Yp = [&](float p) { return y1 - (p - lo + 0.5f) * rowH; };   // centre de la rangée de la note p

    // Rangées et clavier
    char lbl[24];
    DL()->PushClipRect(ImVec2(left, y0), ImVec2(x1, y1), true);   // rangées partielles en haut / en bas
    for (int n = (int)std::floor(lo); n <= (int)std::ceil(hi); ++n)
    {
        const float ry0 = std::floor(Yp((float)n) - rowH * 0.5f), ry1 = std::floor(Yp((float)n) + rowH * 0.5f);
        const int pc = ((n % 12) + 12) % 12;
        const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
        if (black) DL()->AddRectFilled(ImVec2(x0, ry0), ImVec2(x1, ry1), IM_COL32(0, 0, 0, 40));
        // Show Scale Note Guides (gamme autre que Chromatic) : rangées de la gamme teintées, tonique
        // plus marquée, et repère vert sur la touche du clavier
        const bool guide = sc.guides && sc.type != 0 && vari::InScale(n, sc);
        if (guide)
            DL()->AddRectFilled(ImVec2(x0, ry0), ImVec2(x1, ry1), pc == sc.root ? IM_COL32(0x5C, 0xC0, 0x3C, 48) : IM_COL32(0x5C, 0xC0, 0x3C, 30));
        if (pc == 0) DL()->AddLine(ImVec2(x0, ry1 - 0.5f), ImVec2(x1, ry1 - 0.5f), IM_COL32(255, 255, 255, 34), 1.f);
        DL()->AddRectFilled(ImVec2(left, ry0), ImVec2(x0 - 1.f, ry1), black ? IM_COL32(0x22, 0x22, 0x24, 255) : IM_COL32(0xD8, 0xD8, 0xDA, 255));
        DL()->AddLine(ImVec2(left, ry1 - 0.5f), ImVec2(x0 - 1.f, ry1 - 0.5f), IM_COL32(0x60, 0x60, 0x64, 255), 1.f);
        if (guide) DL()->AddRectFilled(ImVec2(x0 - 1.f - 4.f * s, ry0 + 1.f), ImVec2(x0 - 1.f, ry1 - 1.f), IM_COL32(0x5C, 0xC0, 0x3C, 255));
        if (pc == 0 && rowH * 12.f > fs * 1.2f)
        {
            vari::NoteLabel((float)n, lbl, sizeof(lbl), false);
            const float sfs = std::min(fs * 0.85f, std::max(8.f * s, rowH * 1.4f));
            DL()->AddText(theme::Regular(), sfs, ImVec2(left + 3.f * s, std::floor((ry0 + ry1 - sfs) * 0.5f)), IM_COL32(0x30, 0x30, 0x34, 255), lbl);
        }
    }

    DL()->PopClipRect();

    // Rectangles des segments
    const float ix0 = X(ipos), ix1 = X(ipos + ilen);
    std::vector<ImVec4> rects((size_t)nn, ImVec4(0, 0, 0, 0));   // x0, y0, x1, y1 (vide = hors vue)
    int hover = -1;
    const bool inArea = io.MousePos.x >= x0 && io.MousePos.x < x1 && io.MousePos.y >= y0 && io.MousePos.y < y1 &&
                        // la zone de la forme d'onde (##lzarea) devient active au clic : sans
                        // AllowWhenBlockedByActiveItem, le clic sur un segment était ignoré
                        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    for (int k = 0; k < nn; ++k)
    {
        const vari::Note& n = va->notes[(size_t)k];
        const float nx0 = std::max(ix0, X(ipos + vari::SourceToItem(take, n.t0)));
        const float nx1 = std::min(ix1, X(ipos + vari::SourceToItem(take, n.t1)));
        if (nx1 < x0 || nx0 > x1 || nx1 - nx0 < 1.f) continue;
        const float yc = Yp(n.pitch + offs[(size_t)k]), hh = std::max(4.f * s, rowH * 0.5f);
        rects[(size_t)k] = ImVec4(nx0, yc - hh, nx1, yc + hh);
        if (inArea && io.MousePos.x >= nx0 && io.MousePos.x < nx1 && io.MousePos.y >= yc - hh && io.MousePos.y < yc + hh) hover = k;
    }

    // Comparaison (Bypass) : boutons dans la barre d'outils de l'éditeur (DrawPitchLabTools)
    const bool bypassAll = vari::Bypassed(take);
    int nsel = 0;
    for (int k = 0; k < nn; ++k) if (sel[(size_t)k]) ++nsel;
    bool consumed = false;

    LoadVaPrefs();
    const bool segTool = g_vaTool == VaSegments;
    auto itemTimeAt = [&](float x) { return ix1 > ix0 ? (double)(x - ix0) / (ix1 - ix0) * ilen : 0.0; };

    // --- Outil Segments : une coupe manuelle saisie se déplace ; relâchée sans bouger, elle est recollée
    if (g_vc.active && g_vc.take == take)
    {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (std::fabs(io.MousePos.x - g_vc.startX) > 3.f * s) g_vc.moved = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            DL()->AddLine(ImVec2(io.MousePos.x, y0), ImVec2(io.MousePos.x, y1), IM_COL32(0xFF, 0xA0, 0x30, 230), 1.5f * s);
        }
        else
        {
            const double from = g_vc.from, to = vari::ItemToSource(take, itemTimeAt(io.MousePos.x));
            if (g_vc.moved)
                deferred::Post([take, from, to] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    if (vari::MoveCut(take, from, to)) vari::Commit(take, "rvfCubaseLayout: PitchLab move segment border");
                });
            else
                deferred::Post([take, from] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    if (vari::RemoveCut(take, from, 1e-4)) vari::Commit(take, "rvfCubaseLayout: PitchLab glue segments");
                });
            g_vc = VaCutDrag{};
        }
    }

    // --- Warp (outil Pitch & Warp) : le bord d'un segment se glisse dans le temps -----------------------
    int edgeNote = -1, edgeSide = 0;
    if (!segTool && !io.KeyAlt && hover >= 0 && !g_vd.active && !g_vw.active)
    {
        const ImVec4& r = rects[(size_t)hover];
        const float grab = 4.f * s;
        if (r.z - r.x > 4.f * grab)
        {
            if (std::fabs(io.MousePos.x - r.x) <= grab) { edgeNote = hover; edgeSide = -1; }
            else if (std::fabs(io.MousePos.x - r.z) <= grab) { edgeNote = hover; edgeSide = 1; }
        }
        if (edgeNote >= 0)
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ui::Tooltip("Warp: drag to move the %s of the segment in time\n(a stretch marker; Reset Warp in the Inspector)", edgeSide < 0 ? "start" : "end");
            if (inArea && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                g_vw = VaWarp{ true, false, take, edgeNote, edgeSide, io.MousePos.x };
                consumed = true;
            }
        }
    }
    if (g_vw.active && g_vw.take == take)
    {
        consumed = true;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (std::fabs(io.MousePos.x - g_vw.startX) > 2.f * s) g_vw.moved = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            DL()->AddLine(ImVec2(io.MousePos.x, y0), ImVec2(io.MousePos.x, y1), IM_COL32(0x59, 0xB9, 0xFF, 230), 1.5f * s);
            const double dt = itemTimeAt(io.MousePos.x) - itemTimeAt(g_vw.startX);
            ui::Tooltip("Warp %+.0f ms", dt * 1000.0);
        }
        else
        {
            if (g_vw.moved && g_vw.note >= 0 && g_vw.note < nn)
            {
                const int k = g_vw.note;
                const vari::Note& n = va->notes[(size_t)k];
                const double srcT = g_vw.side < 0 ? n.t0 : n.t1;
                const double itemStartSrc = vari::ItemToSource(take, 0.0), itemEndSrc = vari::ItemToSource(take, ilen);
                double leftSrc = g_vw.side < 0 ? (k > 0 ? va->notes[(size_t)k - 1].t0 : itemStartSrc) : n.t0;
                double rightSrc = g_vw.side < 0 ? n.t1 : (k + 1 < nn ? va->notes[(size_t)k + 1].t1 : itemEndSrc);
                if (!(leftSrc < srcT)) leftSrc = itemStartSrc;
                if (!(rightSrc > srcT)) rightSrc = itemEndSrc;
                const double newT = itemTimeAt(io.MousePos.x);
                deferred::Post([take, srcT, newT, leftSrc, rightSrc] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    Undo_BeginBlock2(nullptr);
                    if (vari::WarpEdge(take, srcT, newT, leftSrc, rightSrc)) vari::Commit(take, "rvfCubaseLayout: PitchLab warp");
                    Undo_EndBlock2(nullptr, "rvfCubaseLayout: PitchLab warp", -1);
                });
            }
            g_vw = VaWarp{};
        }
    }

    // --- Alt (ou outil Segments) : couper le segment sous la souris, ou recoller une coupe manuelle ----
    bool cutMode = false, glue = false;
    double cutSrc = 0.0;
    float cutX = 0.f;
    if ((io.KeyAlt || segTool) && hover >= 0 && !g_vd.active && !g_vc.active && !g_vw.active && ix1 > ix0)
    {
        const double tItem = (io.MousePos.x - ix0) / (ix1 - ix0) * ilen;
        cutSrc = vari::ItemToSource(take, tItem);
        cutX = io.MousePos.x;
        cutMode = true;
        for (double c : vari::Cuts(take))
        {
            const float px = X(ipos + vari::SourceToItem(take, c));
            if (std::fabs(px - io.MousePos.x) <= 5.f * s && (!glue || std::fabs(px - io.MousePos.x) < std::fabs(cutX - io.MousePos.x)))
            {
                glue = true;
                cutSrc = c;
                cutX = px;
            }
        }
        if (inArea && !consumed && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && glue && segTool)
        {
            // Outil Segments : une coupe saisie se déplace (ou se recolle si on ne bouge pas)
            consumed = true;
            g_vc = VaCutDrag{ true, false, take, cutSrc, io.MousePos.x };
        }
        if (inArea && !consumed && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            consumed = true;
            const double t = cutSrc;
            if (glue)
                deferred::Post([take, t] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    if (vari::RemoveCut(take, t, 1e-4)) vari::Commit(take, "rvfCubaseLayout: PitchLab glue segments");
                });
            else
                deferred::Post([take, t] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    if (vari::AddCut(take, t)) vari::Commit(take, "rvfCubaseLayout: PitchLab cut segment");
                });
        }
    }

    // --- Souris -----------------------------------------------------------------------------------
    auto beginMove = [&] {
        if (bypassAll) vari::SetBypassed(take, false);   // éditer = réentendre les corrections
        g_vd.orig.clear();
        for (int k = 0; k < nn; ++k) if (sel[(size_t)k]) g_vd.orig.emplace_back(k, edits[(size_t)k]);
    };
    if (inArea && !consumed && !io.KeyAlt && !(segTool && hover >= 0) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        g_vd = VariDrag{};
        g_vd.active = true;
        g_vd.take = take;
        g_vd.startX = io.MousePos.x; g_vd.startY = io.MousePos.y;
        g_vd.lo = lo; g_vd.hi = hi;
        if (hover >= 0)
        {
            if (io.KeyCtrl) sel[(size_t)hover] = !sel[(size_t)hover];
            else if (io.KeyShift) sel[(size_t)hover] = 1;
            else if (!sel[(size_t)hover]) { std::fill(sel.begin(), sel.end(), 0); sel[(size_t)hover] = 1; }
            beginMove();
        }
        else
        {
            g_vd.box = true;
            if (!io.KeyCtrl && !io.KeyShift) std::fill(sel.begin(), sel.end(), 0);
        }
    }
    if (g_vd.active && g_vd.take == take)
    {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (std::fabs(io.MousePos.x - g_vd.startX) > 3.f * s || std::fabs(io.MousePos.y - g_vd.startY) > 3.f * s) g_vd.moved = true;
            if (g_vd.moved && !g_vd.box)
            {
                // Hauteur : décalage vertical en demi-tons, accroché (demi-ton ou gamme) sauf avec Maj
                const float delta = (g_vd.startY - io.MousePos.y) / std::max(1.f, rowH);
                for (const auto& [k, e0] : g_vd.orig)
                {
                    if (k >= nn) continue;   // analyse refaite pendant le geste
                    const vari::Note& n = va->notes[(size_t)k];
                    vari::Edit e = e0;
                    const float start = n.pitch + vari::NoteOffset(take, n, e0, sc);   // hauteur affichée au départ
                    float target = start + delta;
                    // Pitch Snap Mode : Absolute = sur le demi-ton (ou la gamme), Relative = par demi-tons
                    // entiers en gardant l'écart en cents, Off = libre (Maj : libre aussi)
                    if (!io.KeyShift)
                    {
                        if (g_vaSnap == VaSnapAbsolute) target = vari::SnapPitch(target, sc, sc.snap);
                        else if (g_vaSnap == VaSnapRelative) target = start + std::round(delta);
                    }
                    e.quant = 0.f;                     // la position choisie à la main remplace la correction
                    e.off = false;                     // et réactive le segment
                    e.amount = 1.f;                    // position entendue = position choisie
                    e.shift = target - n.pitch;
                    vari::SetEdit(take, n, e);
                }
            }
            if (g_vd.box && g_vd.moved)
            {
                const ImVec2 a(std::min(g_vd.startX, io.MousePos.x), std::min(g_vd.startY, io.MousePos.y));
                const ImVec2 b(std::max(g_vd.startX, io.MousePos.x), std::max(g_vd.startY, io.MousePos.y));
                DL()->AddRectFilled(a, b, IM_COL32(0x80, 0xB0, 0xFF, 30));
                DL()->AddRect(a, b, IM_COL32(0xA0, 0xC8, 0xFF, 200));
            }
        }
        else
        {
            if (g_vd.box && g_vd.moved)   // cadre : segments touchés sélectionnés
            {
                const float ax = std::min(g_vd.startX, io.MousePos.x), bx = std::max(g_vd.startX, io.MousePos.x);
                const float ay = std::min(g_vd.startY, io.MousePos.y), by = std::max(g_vd.startY, io.MousePos.y);
                for (int k = 0; k < nn; ++k)
                {
                    const ImVec4& r = rects[(size_t)k];
                    if (r.z > r.x && r.z >= ax && r.x <= bx && r.w >= ay && r.y <= by) sel[(size_t)k] = 1;
                }
            }
            else if (!g_vd.box && !g_vd.moved && hover >= 0 && !io.KeyCtrl && !io.KeyShift)
            {   // simple clic sur un segment déjà sélectionné : lui seul reste sélectionné
                std::fill(sel.begin(), sel.end(), 0);
                sel[(size_t)hover] = 1;
            }
            if (!g_vd.box && g_vd.moved)
                deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab pitch"); });
            g_vd = VariDrag{};
        }
    }

    // --- Clavier (touches gardées par la fenêtre quand VariAudio est ouvert, voir WantsKey) ---------
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput)
    {
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        if (up || down)
        {
            if (bypassAll && nsel > 0) vari::SetBypassed(take, false);
            bool any = false;
            for (int k = 0; k < nn; ++k)
                if (sel[(size_t)k])
                {
                    vari::Edit e = edits[(size_t)k];
                    const vari::Note& n = va->notes[(size_t)k];
                    const float cur = n.pitch + offs[(size_t)k];
                    float target = cur + (up ? 1.f : -1.f) * (io.KeyShift ? 0.1f : 1.f);
                    if (!io.KeyShift && g_vaSnap == VaSnapAbsolute) target = vari::SnapPitch(target, sc, sc.snap);
                    e.quant = 0.f;
                    e.off = false;
                    e.amount = 1.f;
                    e.shift = target - n.pitch;
                    vari::SetEdit(take, n, e);
                    any = true;
                }
            if (any) deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab pitch"); });
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) std::fill(sel.begin(), sel.end(), 1);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) std::fill(sel.begin(), sel.end(), 0);
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace))
        {
            vari::ResetEdits(take, true);
            deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab reset"); });
        }
    }

    // --- Dessin des segments et de la courbe ---------------------------------------------------------
    DL()->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
    for (int k = 0; k < nn; ++k)
    {
        const ImVec4& r = rects[(size_t)k];
        if (r.z <= r.x) continue;
        const vari::Note& n = va->notes[(size_t)k];
        // Couleur selon l'écart au demi-ton le plus proche (vert = juste, jaune, rouge)
        const float p = n.pitch + offs[(size_t)k];
        const float cents = std::fabs(p - std::round(p)) * 100.f;
        // Correction désactivée (segment ou toute la prise) : gris
        const bool segOff = bypassAll || (edits[(size_t)k].off && !edits[(size_t)k].Empty());
        const ImU32 seg = segOff ? IM_COL32(0x84, 0x86, 0x8A, 255) : cents < 15.f ? IM_COL32(0x5C, 0xC0, 0x3C, 255) : cents < 30.f ? IM_COL32(0xC8, 0xA0, 0x38, 255)
                                                                         : IM_COL32(0xD0, 0x48, 0x48, 255);
        const bool hov = k == hover, on = sel[(size_t)k] != 0;
        // Hauteur d'origine (segment déplacé) : contour discret
        if (std::fabs(offs[(size_t)k]) > 0.05f)
        {
            const float oy = Yp(n.pitch);
            const float hh = (r.w - r.y) * 0.5f;
            DL()->AddRect(ImVec2(r.x, oy - hh), ImVec2(r.z, oy + hh), IM_COL32(255, 255, 255, 50), 2.f * s, 0, 1.f);
        }
        DL()->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.z, r.w), hov ? Mix(seg, IM_COL32(255, 255, 255, 255), 0.2f) : seg, 2.f * s);
        // Hauteur réglée à la main (glisser, flèches) : petit coin blanc en haut à gauche
        if (std::fabs(edits[(size_t)k].shift) > 0.005f)
        {
            const float c = std::min(std::min(7.f * s, r.z - r.x), r.w - r.y);
            DL()->AddTriangleFilled(ImVec2(r.x, r.y), ImVec2(r.x + c, r.y), ImVec2(r.x, r.y + c), IM_COL32(255, 255, 255, 235));
        }
        // Volume du segment (étape 3) : écrit dans le segment s'il y tient
        if (edits[(size_t)k].HasGain())
        {
            char gt[24];
            std::snprintf(gt, sizeof(gt), "%+.1f dB", edits[(size_t)k].gain);
            const float gfs = std::min(fs * 0.8f, r.w - r.y);
            const ImVec2 gs = theme::Regular()->CalcTextSizeA(gfs, FLT_MAX, 0.f, gt);
            if (gs.x + 6.f * s < r.z - r.x && gfs >= 7.f * s)
                DL()->AddText(theme::Regular(), gfs, ImVec2(r.z - gs.x - 3.f * s, std::floor((r.y + r.w - gs.y) * 0.5f)), IM_COL32(0x10, 0x10, 0x12, 230), gt);
        }
        if (on) DL()->AddRect(ImVec2(r.x, r.y), ImVec2(r.z, r.w), IM_COL32(255, 255, 255, 255), 2.f * s, 0, 2.f * s);
        else if (hov) DL()->AddRect(ImVec2(r.x, r.y), ImVec2(r.z, r.w), IM_COL32(255, 255, 255, 160), 2.f * s, 0, 1.f);
    }
    // Courbe de hauteur corrigée (trames voisées)
    {
        const int nf = (int)va->pitch.size();
        ImVec2 prev{};
        float prevP = -1.f;
        for (int f = 0; f < nf; ++f)
        {
            float pch = va->pitch[(size_t)f];
            if (pch >= 0.f)
                if (const int k = vari::NoteAtFrame(*va, f); k >= 0)
                    pch += vari::FrameCorrection(pch, take, va->notes[(size_t)k], edits[(size_t)k], sc);
            const double t = vari::SourceToItem(take, va->start + f * va->hop);
            if (t < 0.0 || t > ilen) { prevP = -1.f; continue; }
            const float x = X(ipos + t);
            const ImVec2 pt(x, pch >= 0.f ? Yp(pch) : 0.f);
            if (x < x0 - 4.f) { prevP = pch; prev = pt; continue; }
            if (x > x1 + 4.f) break;
            if (pch >= 0.f && prevP >= 0.f && std::fabs(pch - prevP) < 1.5f)
                DL()->AddLine(prev, pt, IM_COL32(0xFF, 0xFF, 0xFF, 210), 1.3f * s);
            prev = pt;
            prevP = pch;
        }
    }
    // Alt : trait de coupe (blanc) ou de recollage (orange) sur le segment
    if (cutMode && hover >= 0)
    {
        const ImVec4& r = rects[(size_t)hover];
        const ImU32 ink = glue ? IM_COL32(0xF0, 0x8A, 0x24, 255) : IM_COL32(255, 255, 255, 255);
        DL()->AddLine(ImVec2(std::floor(cutX) + 0.5f, r.y - 6.f * s), ImVec2(std::floor(cutX) + 0.5f, r.w + 6.f * s), ink, 2.f * s);
    }
    DL()->PopClipRect();
    if (cutMode && hover >= 0)
        ImGui::SetTooltip(glue ? "Click: glue the two segments" : "Click: cut the segment here");
    else if (hover >= 0 && !(g_vd.active && g_vd.moved))
    {
        const vari::Note& n = va->notes[(size_t)hover];
        vari::NoteLabel(n.pitch + offs[(size_t)hover], lbl, sizeof(lbl), true);
        char orig[24];
        vari::NoteLabel(n.pitch, orig, sizeof(orig), true);
        ImGui::SetTooltip("%s cents%s%s\nLength %.0f ms\nDrag: pitch (Shift: free)   Up / Down: semitone\nAlt+click: cut (on a cut: glue)   Delete: back to the original pitch",
                          lbl, std::fabs(offs[(size_t)hover]) > 0.005f ? "   (was " : "", std::fabs(offs[(size_t)hover]) > 0.005f ? (std::string(orig) + ")").c_str() : "",
                          (n.t1 - n.t0) * 1000.0);
    }
    // nn peut tomber à 0 si l'analyse est refaite pendant le glisser (plus aucune note) : pas d'étiquette
    if (g_vd.active && g_vd.moved && !g_vd.box && !g_vd.orig.empty() && nn > 0 && g_vd.orig.front().first >= 0)
    {
        const int k = std::min(g_vd.orig.front().first, nn - 1);
        vari::NoteLabel(va->notes[(size_t)k].pitch + offs[(size_t)k], lbl, sizeof(lbl), true);
        ui::ValueBox(ImVec2(rects[(size_t)k].z, rects[(size_t)k].y), lbl);
    }
}

} // namespace

// --- Barres d'outils (ui::EditorToolbar) ----------------------------------------------------------
// Hitpoints : [lane de vélocité] [Fixed] [Vel] [Note]
void DrawHitpointTools(ui::EditorToolbar& tb)
{
    const float s = ui::S(), fs = ImGui::GetFontSize(), bw = tb.H();
    if (!g_toolLoaded)
    {
        g_mo = hp::GetMidiOptions();
        const char* v = GetExtState("rvfStudio", "hp_vel_lane");
        g_velLane = v && v[0] == '1';
        g_toolLoaded = true;
    }
    bool persist = false;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.f * s, std::max(0.f, (bw - fs) * 0.5f)));
    // Note
    char nn[16], fmt[48];
    hp::NoteName(g_mo.pitch, nn, sizeof(nn));
    std::snprintf(fmt, sizeof(fmt), "Note  %s (%%d)", nn);
    const float noteW = std::floor(ImGui::CalcTextSize("Note  C#-1 (127)").x + 14.f * s);
    tb.Place(noteW);
    ImGui::SetNextItemWidth(noteW);
    ImGui::DragInt("##lznote", &g_mo.pitch, 0.2f, 0, 127, fmt, ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) persist = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("MIDI note of the converted hitpoints (MIDI Notes, Groove)");
    tb.Group();
    // Vélocité fixe
    const float velW = std::floor(ImGui::CalcTextSize("Vel 127").x + 14.f * s);
    tb.Place(velW);
    ImGui::SetNextItemWidth(velW);
    ImGui::BeginDisabled(g_mo.velocityMode == 0);
    ImGui::DragInt("##lzvel", &g_mo.velocity, 0.3f, 1, 127, "Vel %d", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) persist = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Velocity of every note (Fixed on)");
    const float fixW = std::floor(ImGui::CalcTextSize("Fixed").x + 14.f * s);
    tb.Place(fixW);
    if (ui::ToggleButton("##lzfixed", "Fixed", g_mo.velocityMode == 1, col::VolumeBlue, ImVec2(fixW, bw),
                         "Same velocity for every note\n(off: velocity of each hitpoint, set in the velocity lane)"))
    { g_mo.velocityMode = g_mo.velocityMode == 1 ? 0 : 1; persist = true; }
    ImGui::PopStyleVar();
    // Lane de vélocité (tiers bas de la fenêtre)
    if (tb.ToolCustom("##lzvellane", g_velLane, "Velocity lane: velocity of each hitpoint (drag a bar to change it)",
                      IM_COL32(0x2E, 0x4E, 0x66, 255), false, [&](ImDrawList* dl, ImVec2 c, ImU32) {
                          const ImU32 ic = g_velLane ? col::VolumeBlue : col::Text;
                          if (!ui::ExternalIcon(dl, c, ic, "#velocity", ui::EditorToolbar::IconScale()))
                              for (int i = 0; i < 3; ++i)   // trois barres
                              {
                                  const float x = c.x - 4.f * s + i * 4.f * s, hgt = (4.f + 3.f * i) * s;
                                  dl->AddRectFilled(ImVec2(x - 1.f * s, c.y + 5.f * s - hgt), ImVec2(x + 1.f * s, c.y + 5.f * s), ic);
                              }
                      }))
    {
        g_velLane = !g_velLane;
        SetExtState("rvfStudio", "hp_vel_lane", g_velLane ? "1" : "0", true);
    }
    tb.Group();
    if (persist) hp::SetMidiOptions(g_mo);
}

// PitchLab : [Bypass Selected] [Bypass All] (comparer avec / sans corrections)
void DrawPitchLabTools(ui::EditorToolbar& tb, MediaItem_Take* take)
{
    const std::shared_ptr<const vari::Analysis> vaHold = vari::Get(take);
    const vari::Analysis* va = vaHold.get();
    if (!va) return;
    const float s = ui::S();
    const bool all = vari::Bypassed(take);
    const std::vector<char>& sel = vari::Selection(take);
    int nsel = 0, noff = 0;
    for (size_t k = 0; k < va->notes.size() && k < sel.size(); ++k)
        if (sel[k]) { ++nsel; if (vari::GetEdit(take, va->notes[k]).off) ++noff; }
    LoadVaPrefs();
    // Pitch Snap Mode (Cubase) : Absolute / Relative / Off
    {
        static const char* kSnap[] = { "Absolute", "Relative", "Off" };
        const float cw = std::floor(ImGui::CalcTextSize("Relative").x + 34.f * s);
        tb.Place(cw);
        ImGui::SetNextItemWidth(cw);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.f * s, std::max(0.f, (tb.H() - ImGui::GetFontSize()) * 0.5f)));
        if (ImGui::Combo("##vasnap", &g_vaSnap, kSnap, 3)) SaveVaPrefs();
        ImGui::PopStyleVar();
        if (ImGui::IsItemHovered())
            ui::Tooltip("Pitch Snap Mode\nAbsolute: segments land on the semitone (or the scale)\n"
                        "Relative: they move by whole semitones, keeping their deviation\nOff: free");
        tb.Group();
    }
    // Outils : Pitch & Warp (hauteur, et timing au bord des segments), Segments (couper, recoller, déplacer)
    if (tb.Tool("##vasegs", "#toolSplit", g_vaTool == VaSegments,
                "Segments: click a segment to cut it, click a cut to glue it, drag a cut to move it", "Sg"))
    { g_vaTool = VaSegments; SaveVaPrefs(); }
    if (tb.Tool("##vapitch", "#toolSelect", g_vaTool == VaPitchWarp,
                "Pitch & Warp: drag a segment up / down to change its pitch,\ndrag its start or end to move it in time (warp)", "P"))
    { g_vaTool = VaPitchWarp; SaveVaPrefs(); }
    tb.Group();
    const ImU32 bypassBg = IM_COL32(0xE8, 0xB0, 0x30, 255);   // allumé : jaune (bypass)
    if (tb.Tool("##vabypall", ICON_POWER, all, "Bypass All: turn every pitch correction of this item off / on (compare)", "B", bypassBg))
        deferred::Post([take, all] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            vari::SetBypassed(take, !all);
            vari::Commit(take, !all ? "rvfCubaseLayout: PitchLab bypass all" : "rvfCubaseLayout: PitchLab corrections on");
        });
    // Bypass Selected : la même icône dans un cadre pointillé (la sélection)
    if (tb.ToolCustom("##vabypsel", nsel > 0 && noff == nsel,
                      nsel > 0 ? "Bypass Selected: turn the correction of the selected segments off / on"
                               : "Bypass Selected: select segments first",
                      bypassBg, nsel == 0, [&](ImDrawList* dl, ImVec2 c, ImU32 ink) {
                          const float k = std::floor(tb.H() * 0.5f - 2.5f * s), d = 2.f * s;   // cadre au bord du bouton
                          for (float t = -k; t < k; t += 2.f * d)   // cadre pointillé
                          {
                              const float e = std::min(t + d, k);
                              dl->AddLine(ImVec2(c.x + t, c.y - k), ImVec2(c.x + e, c.y - k), ink, 1.f);
                              dl->AddLine(ImVec2(c.x + t, c.y + k), ImVec2(c.x + e, c.y + k), ink, 1.f);
                              dl->AddLine(ImVec2(c.x - k, c.y + t), ImVec2(c.x - k, c.y + e), ink, 1.f);
                              dl->AddLine(ImVec2(c.x + k, c.y + t), ImVec2(c.x + k, c.y + e), ink, 1.f);
                          }
                          ui::DrawGlyphCentered(dl, c, ink, ICON_POWER, ui::EditorToolbar::IconSize());   // même taille que Bypass All
                      }))
        deferred::Post([take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            vari::ToggleSelectedOff(take);
            vari::Commit(take, "rvfCubaseLayout: PitchLab bypass selected");
        });
    tb.Group();
}

// =============================================================================================
void SetItem(MediaItem* item)
{
    if (!HasTake(item)) return;
    if (item != g_item) { g_item = item; g_fit = true; }
    g_lastSel = item;
    FocusInspector();
}

// L'Inspector ne dépend plus de l'éditeur : il garde l'événement même éditeur fermé
void SetWindowOpen(bool open) { g_winOpen = open; }
void SetHost(HWND host) { g_host = host; }

// La fenêtre peut être fermée ou masquée par REAPER (croix du docker, onglet caché) sans que la vue
// en soit prévenue : on vérifie qu'elle existe encore et qu'elle est visible
bool EditorVisible() { return g_winOpen && g_host && IsWindow(g_host) && IsWindowVisible(g_host); }

void FocusItem(MediaItem* item)
{
    if (!HasTake(item)) return;
    if (!g_inspFocus || item != g_inspItem) ++g_inspGen;
    g_inspFocus = true;
    g_inspItem = item;
}

void FocusInspector() { if (MediaItem* it = Item()) FocusItem(it); }

void ReleaseInspector() { if (g_inspFocus) ++g_inspGen; g_inspFocus = false; }

unsigned InspectorGeneration() { return g_inspGen; }

// --- Modules (sections de l'Inspector) ---------------------------------------------------------
namespace {
// Noms mémorisés (stables, indépendants de l'ordre de l'énumération)
constexpr const char* kModuleNames[] = { "none", "definition", "audiowarp", "hitpoints", "ranges", "process", "variaudio" };
constexpr const char* kKindKeys[(int)ItemKind::Count] = { "insp_item_section", "insp_midi_section" };

void LoadModules()
{
    if (g_openLoaded) return;
    g_openLoaded = true;
    for (int k = 0; k < (int)ItemKind::Count; ++k)
    {
        const char* v = GetExtState("rvfStudio", kKindKeys[k]);
        if (!v || !*v) continue;
        bool found = false;
        for (int m = 0; m < (int)std::size(kModuleNames); ++m)
            if (std::strcmp(v, kModuleNames[m]) == 0) { g_open[k] = (Module)m; found = true; }
        // Ancien format (audio) : index de section (0 Hitpoints, 1 Definition, 2 AudioWarp, 3 Ranges, 4 Process)
        if (!found && k == (int)ItemKind::Audio)
        {
            constexpr Module kOld[] = { Module::Hitpoints, Module::Definition, Module::AudioWarp, Module::Ranges, Module::Process };
            const int i = std::atoi(v);
            g_open[k] = i >= 0 && i < (int)std::size(kOld) ? kOld[i] : Module::None;
        }
    }
}
} // namespace

ItemKind KindOf(MediaItem_Take* take) { return take && TakeIsMIDI(take) ? ItemKind::Midi : ItemKind::Audio; }

Module OpenModule(ItemKind kind)
{
    LoadModules();
    return g_open[(int)kind];
}

void SetOpenModule(ItemKind kind, Module m)
{
    LoadModules();
    if (g_open[(int)kind] == m) return;
    g_open[(int)kind] = m;
    SetExtState("rvfStudio", kKindKeys[(int)kind], kModuleNames[(int)m], true);
}

bool ModuleActive(Module m)
{
    if (m == Module::None || !EditorVisible()) return false;
    MediaItem* it = Item();
    MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
    return tk && OpenModule(KindOf(tk)) == m;
}

bool ShowsMidi()
{
    MediaItem* it = Item();
    MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
    return tk && TakeIsMIDI(tk);
}

MediaItem* OpenItem() { return EditorVisible() ? Item() : nullptr; }

MediaItem* InspectorItem()
{
    // Item supprimé entre-temps : retour à la piste
    if (g_inspFocus && !HasTake(g_inspItem)) ReleaseInspector();
    return g_inspFocus ? g_inspItem : nullptr;
}

// Contexte de l'Inspector piloté par la sélection : sélectionner (ou cliquer) un item audio / MIDI
// dans la vue projet = Inspector de l'événement ; changer la sélection de pistes, ou désélectionner
// tous les items = Inspector de piste. Appelé par le timer de REAPER (~30 Hz).
void PollInspectorContext()
{
    if (GetCurrentProjectInLoadSave()) return;
    const int ni = CountSelectedMediaItems(nullptr);
    MediaItem* first = ni > 0 ? GetSelectedMediaItem(nullptr, 0) : nullptr;
    const uint64_t is = (uint64_t)(uintptr_t)first * 1000003ull + (uint64_t)ni;
    uint64_t ts = 1469598103934665603ull;
    const int nt = CountSelectedTracks(nullptr);
    for (int i = 0; i < nt; ++i) ts = (ts ^ (uint64_t)(uintptr_t)GetSelectedTrack(nullptr, i)) * 1099511628211ull;
    // Clic sur un item déjà sélectionné (la sélection ne change pas) : retour à l'événement
    static bool s_down = false;
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    MediaItem* clicked = nullptr;
    if (down && !s_down)
    {
        POINT pt{};
        GetCursorPos(&pt);
        clicked = GetItemFromPoint(pt.x, pt.y, true, nullptr);
    }
    s_down = down;
    static bool s_init = false;
    static uint64_t s_is = 0, s_ts = 0;
    if (!s_init) { s_init = true; s_is = is; s_ts = ts; return; }
    // Item et pistes changés ensemble (clic sur un item qui sélectionne aussi sa piste) : l'item gagne
    if (clicked && HasTake(clicked)) FocusItem(clicked);
    else if (is != s_is) { if (HasTake(first)) FocusItem(first); else ReleaseInspector(); }
    else if (ts != s_ts) ReleaseInspector();
    s_is = is;
    s_ts = ts;
}

MediaItem* Item()
{
    if (g_item && !ValidatePtr2(nullptr, g_item, "MediaItem*")) g_item = nullptr;
    return g_item;
}

MediaItem* ItemForAction()
{
    POINT pt{};
    GetCursorPos(&pt);
    MediaItem_Take* take = nullptr;
    if (MediaItem* it = GetItemFromPoint(pt.x, pt.y, true, &take)) return it;
    return CountSelectedMediaItems(nullptr) > 0 ? GetSelectedMediaItem(nullptr, 0) : nullptr;
}

uint64_t Signature()
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](double v) { h = (h ^ (uint64_t)(int64_t)(v * 1000.0)) * 1099511628211ull; };
    mix((double)(uintptr_t)Item());
    if (MediaItem* it = Item())
    {
        MediaItem_Take* tk = GetActiveTake(it);
        mix((double)OpenModule(KindOf(tk)));   // section ouverte dans l'Inspector : ce que l'éditeur montre
        if (OpenModule(KindOf(tk)) == Module::Hitpoints) h ^= hp::Signature(tk);   // réglages des hitpoints (aperçu en direct)
        if (OpenModule(KindOf(tk)) == Module::VariAudio) h ^= vari::Signature(tk) * 0x9E3779B97F4A7C15ull;   // analyse en cours / prête
    }
    mix(GetCursorPosition());
    mix(GetPlayState());
    mix(GetProjectStateChangeCount(nullptr));
    mix(CountSelectedMediaItems(nullptr));
    mix(CountSelectedMediaItems(nullptr) > 0 ? (double)(uintptr_t)GetSelectedMediaItem(nullptr, 0) : 0.0);
    return h;
}

// =============================================================================================
// Éditeur d'échantillon (comme le Sample Editor de Cubase dans la zone basse)
bool Draw(ImVec2 pos, ImVec2 size)
{
    if (size.x < 40.f || size.y < 40.f) return false;
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    const ImGuiIO& io = ImGui::GetIO();

    // L'éditeur montre toujours l'item sélectionné dans la vue projet (audio ou MIDI) ; sans
    // sélection, il garde le dernier
    if (CountSelectedMediaItems(nullptr) >= 1)
    {
        MediaItem* sel = GetSelectedMediaItem(nullptr, 0);
        if (sel != g_lastSel)
        {
            g_lastSel = sel;
            if (sel != g_item && HasTake(sel)) { g_item = sel; g_fit = true; }
        }
    }

    ImGui::SetCursorScreenPos(pos);
    ImGui::BeginChild("##lowerzone", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    const ImVec2 p0 = pos, p1(pos.x + size.x, pos.y + size.y);
    DL()->AddRectFilled(p0, p1, IM_COL32(0x1B, 0x1C, 0x1E, 255));

    // --- Barre du haut : titre, Fit, fermeture ---------------------------------------------
    // Hauteur de la barre : boutons de la taille de ceux de la Toolbar du projet, 4 px de marge
    const float hdrH = ui::EditorToolbar::ButtonSize() + 8.f * s;
    DL()->AddRectFilled(p0, ImVec2(p1.x, p0.y + hdrH), IM_COL32(0x26, 0x27, 0x29, 255));
    DL()->AddRectFilled(ImVec2(p0.x, p0.y + hdrH - 1.f), ImVec2(p1.x, p0.y + hdrH), IM_COL32(0x10, 0x10, 0x11, 255));
    MediaItem* item = Item();
    MediaItem_Take* anyTake = item ? GetActiveTake(item) : nullptr;
    const bool isMidi = anyTake && TakeIsMIDI(anyTake);
    MediaItem_Take* take = isMidi ? nullptr : anyTake;   // prise audio (forme d'onde, hitpoints)

    const float bw = hdrH - 8.f * s;
    float bx = p1.x - 4.f * s - bw;
    ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 4.f * s));
    if (ImGui::InvisibleButton("##lzclose", ImVec2(bw, bw))) { ImGui::EndChild(); return true; }
    {
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Close the Editor");
        if (hov) DL()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(255, 255, 255, 30), 3.f * s);
        const ImVec2 c((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        const float k = bw * 0.22f;
        DL()->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), col::TextDim, 1.5f * s);
        DL()->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), col::TextDim, 1.5f * s);
    }
    // Fit : icône de la police rvf (U+EF00) dans un bouton carré comme les autres ; sinon le texte « Fit »
    const char* fitLabel = "Fit";
    const bool fitIcon = theme::ExternalGlyph("#fit") != 0;
    const float fitW = fitIcon ? bw : ImGui::CalcTextSize(fitLabel).x + 14.f * s;
    bx -= fitW + 4.f * s;
    ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 4.f * s));
    if (ImGui::InvisibleButton("##lzfit", ImVec2(fitW, bw))) { g_fit = true; g_vzoom = 1.f; g_vaRowH = 0.f; midied::RequestFit(); }
    {
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Zoom to the whole event");
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        DL()->AddRectFilled(a, b, hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x3A, 0x3B, 0x3E, 255), 3.f * s);
        if (!fitIcon || !ui::ExternalIcon(DL(), ImVec2(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f)), col::Text, "#fit", ui::EditorToolbar::IconScale()))
            DL()->AddText(ImVec2(bx + 7.f * s, p0.y + 4.f * s + (bw - fs) * 0.5f), col::Text, fitLabel);
    }

    // Barre d'outils de l'éditeur ouvert (barre générique, catégories encadrées, de droite à gauche)
    {
        ui::EditorToolbar tb(bx - 6.f * s, p0.y + 4.f * s, bw);
        if (isMidi) midied::DrawToolbar(tb);   // outils, grille, transposition
        if (take && ModuleActive(Module::Hitpoints)) DrawHitpointTools(tb);
        if (take && ModuleActive(Module::VariAudio)) DrawPitchLabTools(tb, take);
        bx = tb.End();
    }

    const float titleRight = bx - 8.f * s;
    char title[512];
    if (anyTake)
    {
        char trName[128] = {};
        if (MediaTrack* tr = GetMediaItem_Track(item)) GetTrackName(tr, trName, sizeof(trName));
        std::snprintf(title, sizeof(title), "Editor  -  %s   (%s)", GetTakeName(anyTake), trName);
    }
    else std::snprintf(title, sizeof(title), "Editor");
    {
        const ImVec4 clip(p0.x + 8.f * s, p0.y, titleRight, p0.y + hdrH);
        DL()->AddText(theme::Bold(), fs, ImVec2(p0.x + 8.f * s, p0.y + (hdrH - fs) * 0.5f), col::Text, title, nullptr, 0.f, &clip);
    }

    // Item MIDI : éditeur MIDI (clavier, grille, lane Velocity), comme le Key Editor de Cubase
    if (isMidi)
    {
        midied::Draw(item, anyTake, ImVec2(p0.x, p0.y + hdrH), p1);
        ImGui::EndChild();
        return false;
    }

    if (!take)
    {
        const char* msg = "Select an event in the project to edit it here";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        DL()->AddText(ImVec2(std::floor((p0.x + p1.x - ts.x) * 0.5f), std::floor((p0.y + hdrH + p1.y - ts.y) * 0.5f)), col::TextDim, msg);
        ImGui::EndChild();
        return false;
    }

    // --- Disposition ------------------------------------------------------------------------
    const float scaleW = std::floor(46.f * s), rulerH = std::floor(fs + 9.f * s), sbH = std::floor(10.f * s);
    const float x0 = p0.x + scaleW, x1 = p1.x - 4.f * s;
    const float rulerY0 = p0.y + hdrH, waveY0 = rulerY0 + rulerH, waveY1 = p1.y - sbH - 4.f * s;
    if (x1 - x0 < 60.f * s || waveY1 - waveY0 < 30.f * s) { ImGui::EndChild(); return false; }

    const double ipos = GetMediaItemInfo_Value(item, "D_POSITION");
    const double ilen = std::max(1e-6, GetMediaItemInfo_Value(item, "D_LENGTH"));
    if (g_fit)
    {
        g_pps = (x1 - x0) / (ilen * 1.04);
        g_start = ipos - ilen * 0.02;
        g_fit = false;
    }
    // Plage défilable : l'item avec une marge de chaque côté
    const double rangeT0 = ipos - ilen * 0.25, rangeT1 = ipos + ilen * 1.25;
    // Dézoom (Ctrl + molette) borné en pixels par seconde, le même pour tous les items (le cadrage
    // d'un très long item reste possible) ; au-delà de la plage, l'item reste centré
    auto clampView = [&] {
        constexpr double kMinPps = 2.0;
        g_pps = std::clamp(g_pps, std::min(kMinPps, (double)(x1 - x0) / (rangeT1 - rangeT0)), 400000.0);
        const double viewLen = (x1 - x0) / g_pps;
        if (viewLen >= rangeT1 - rangeT0) g_start = (rangeT0 + rangeT1 - viewLen) * 0.5;
        else g_start = std::clamp(g_start, rangeT0, rangeT1 - viewLen);
    };
    clampView();
    auto X = [&](double t) { return x0 + (float)((t - g_start) * g_pps); };
    auto T = [&](float x) { return g_start + (x - x0) / g_pps; };

    // --- Hitpoints (take markers « HP ») ------------------------------------------------------
    const hp::Params hpp = hp::Get(take);
    const bool hpEdit = ModuleActive(Module::Hitpoints);   // section Hitpoints ouverte : hitpoints affichés et éditables
    // Lane de vélocité : tiers bas de la zone de forme d'onde
    const bool laneOn = hpEdit && g_velLane;
    const float velTop = std::floor(waveY1 - (waveY1 - waveY0) / 3.f), velBot = waveY1 - 3.f * s;
    const bool inLane = laneOn && io.MousePos.y >= velTop && io.MousePos.y < waveY1;
    auto velY = [&](int v) { return velBot - (float)v / 127.f * (velBot - velTop - 6.f * s); };
    auto velFromY = [&](float y) { return std::clamp((int)std::lround((velBot - y) / std::max(1.f, velBot - velTop - 6.f * s) * 127.f), 1, 127); };
    // Section Hitpoints fermée : aucun hitpoint dans l'éditeur (ils restent sur l'item, dans l'arrange)
    std::vector<hp::Marker> hpMarks;
    if (hpEdit) hpMarks = hp::Markers(take);
    // Réglage en cours (glisser du Threshold...) : aperçu des hitpoints, non éditables
    if (hpEdit && hp::IsLive(take))
    {
        // Les manuels restent tels quels ; les détectés suivent les réglages en direct
        std::vector<hp::Marker> manual;
        for (const hp::Marker& m : hpMarks) if (m.manual) manual.push_back(m);
        hpMarks = manual;
        for (const double t : hp::Preview(take)) hpMarks.push_back({ -1, t, false });
    }
    int hpHover = -1;   // hitpoint sous la souris (mode Edit Hitpoints)
    if (hpEdit && !inLane && g_hpDrag < 0 && io.MousePos.y >= rulerY0 && io.MousePos.y < waveY1)
    {
        float best = 5.f * s;
        for (const hp::Marker& m : hpMarks)
            if (const float d = std::fabs(X(ipos + m.t) - io.MousePos.x); d <= best) { best = d; hpHover = m.index; }
    }

    // --- Souris : règle + forme d'onde ------------------------------------------------------
    ImGui::SetCursorScreenPos(ImVec2(x0, rulerY0));
    ImGui::InvisibleButton("##lzarea", ImVec2(x1 - x0, waveY1 - rulerY0), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    // Bouton du milieu : faire glisser la vue (comme dans les pistes)
    // Test sur le rectangle (et pas IsItemHovered) : après un Ctrl / Alt + molette, ImGui garde un
    // moment la fenêtre « qui défile » comme survolée, et le clic du milieu était ignoré
    {
        const bool inZone = io.MousePos.x >= x0 && io.MousePos.x < x1 && io.MousePos.y >= rulerY0 && io.MousePos.y < waveY1;
        if (inZone && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
            g_midDrag = true;
    }
    if (g_midDrag)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) g_midDrag = false;
        else if (io.MouseDelta.x != 0.f) { g_start -= io.MouseDelta.x / g_pps; clampView(); }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    // Alt : outil gomme (curseur de Cubase), sinon flèches gauche / droite sur un hitpoint
    const bool eraser = hpEdit && !inLane && io.KeyAlt && g_hpDrag < 0 && ImGui::IsItemHovered();
    if (eraser)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const float k = 9.f * s;   // pointe de la gomme sur la souris
        const ImVec2 c(io.MousePos.x + k * 0.7f, io.MousePos.y - k * 0.7f);
        const ImU32 ink = hpHover >= 0 ? IM_COL32(0xFF, 0x60, 0x50, 255) : IM_COL32(0xF0, 0xF0, 0xF0, 255);
        fg->AddCircleFilled(c, k * 0.95f, IM_COL32(0, 0, 0, 120), 16);
        if (!ui::ExternalIcon(fg, c, ink, "#erase", 1.1f))
        {
            fg->AddLine(ImVec2(c.x - k * 0.5f, c.y - k * 0.5f), ImVec2(c.x + k * 0.5f, c.y + k * 0.5f), ink, 2.f * s);
            fg->AddLine(ImVec2(c.x - k * 0.5f, c.y + k * 0.5f), ImVec2(c.x + k * 0.5f, c.y - k * 0.5f), ink, 2.f * s);
        }
        fg->AddCircleFilled(io.MousePos, 1.5f * s, ink, 8);   // point de clic
    }
    else if (hpEdit && (hpHover >= 0 || g_hpDrag >= 0) && (ImGui::IsItemHovered() || ImGui::IsItemActive()))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemHovered())
    {
        const float mx = io.MousePos.x;
        if (io.MouseWheel != 0.f)
        {
            if (io.KeyCtrl)        // zoom horizontal autour de la souris
            {
                const double tm = T(mx);
                g_pps *= std::pow(1.25, (double)io.MouseWheel);
                clampView();
                g_start = tm - (mx - x0) / g_pps;
            }
            else if (io.KeyAlt && ModuleActive(Module::VariAudio) && io.MousePos.y >= waveY0) {}   // PitchLab : échelle des notes (DrawVariAudio)
            else if (io.KeyAlt)    // zoom vertical de la forme d'onde
                g_vzoom = std::clamp(g_vzoom * std::pow(1.25f, io.MouseWheel), 1.f, 64.f);
            else if (io.KeyShift && ModuleActive(Module::VariAudio) && io.MousePos.y >= waveY0) {}   // PitchLab : défilement des notes
            else                   // défilement horizontal
                g_start -= io.MouseWheel * (x1 - x0) * 0.1 / g_pps;
            clampView();
        }
        if (io.MouseWheelH != 0.f) { g_start += io.MouseWheelH * (x1 - x0) * 0.1 / g_pps; clampView(); }
    }
    const double mouseT = std::clamp(T(io.MousePos.x) - ipos, 0.0, ilen);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
    {
        FocusInspector();
        if (inLane)
        {
            // Lane de vélocité : saisir la barre la plus proche (vélocité par hitpoint, pas en mode Fixed)
            if (g_mo.velocityMode == 0)
            {
                float best = 6.f * s;
                for (const hp::Marker& m : hpMarks)
                    if (const float d = std::fabs(X(ipos + m.t) - io.MousePos.x); d <= best)
                    { best = d; g_velDrag = true; g_velDragT = m.t; }
                if (g_velDrag) g_velDragV = velFromY(io.MousePos.y);
            }
        }
        else if (hpEdit && hpHover >= 0)
        {
            if (io.KeyAlt)   // Alt+clic : supprimer le hitpoint
            {
                const int idx = hpHover;
                deferred::Post([take, idx] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    hp::Remove(take, idx);
                    trk::UndoPoint("rvfCubaseLayout: remove hitpoint", 4);
                });
            }
            else { g_hpDrag = hpHover; g_hpDragT = mouseT; }   // glisser : déplacer
        }
        else if (hpEdit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && io.MousePos.y >= waveY0)
        {
            const double t = mouseT;   // double-clic : ajouter un hitpoint
            deferred::Post([take, t] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                hp::Add(take, t);
                trk::UndoPoint("rvfCubaseLayout: add hitpoint", 4);
            });
        }
        // VariAudio : la zone des segments est à l'éditeur de hauteur (la règle place toujours le curseur)
        else if (!(ModuleActive(Module::VariAudio) && io.MousePos.y >= waveY0)) SetEditCurPos(std::max(0.0, T(io.MousePos.x)), false, false);
    }
    if (g_velDrag)
    {
        if (ImGui::IsItemActive()) g_velDragV = velFromY(io.MousePos.y);
        else
        {
            const double t = g_velDragT;
            const int v = g_velDragV;
            g_velDrag = false;
            deferred::Post([take, t, v] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                hp::SetVelocity(take, t, v);
                trk::UndoPoint("rvfCubaseLayout: hitpoint velocity", 4);
            });
        }
    }
    if (inLane && !g_velDrag && g_mo.velocityMode == 0 && ImGui::IsItemHovered())
        for (const hp::Marker& m : hpMarks)
            if (std::fabs(X(ipos + m.t) - io.MousePos.x) <= 6.f * s) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS); break; }
    if (g_hpDrag >= 0)
    {
        if (ImGui::IsItemActive()) g_hpDragT = mouseT;
        else
        {
            const int idx = g_hpDrag;
            const double t = g_hpDragT;
            g_hpDrag = -1;
            deferred::Post([take, idx, t] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                hp::Move(take, idx, t);
                trk::UndoPoint("rvfCubaseLayout: move hitpoint", 4);
            });
        }
    }

    // --- Fond : hors de l'item plus sombre ---------------------------------------------------
    const float ix0 = X(ipos), ix1 = X(ipos + ilen);
    DL()->AddRectFilled(ImVec2(x0, waveY0), ImVec2(x1, waveY1), IM_COL32(0x1E, 0x1F, 0x21, 255));
    DL()->AddRectFilled(ImVec2(std::max(x0, ix0), waveY0), ImVec2(std::min(x1, ix1), waveY1), IM_COL32(0x2A, 0x2B, 0x2D, 255));

    // --- Règle (mesures) + grille ------------------------------------------------------------
    DL()->AddRectFilled(ImVec2(p0.x, rulerY0), ImVec2(p1.x, waveY0), col::RulerBg);
    DL()->PushClipRect(ImVec2(x0, rulerY0), ImVec2(x1, waveY1), true);
    {
        int measure = 0;
        TimeMap2_timeToBeats(nullptr, g_start, &measure, nullptr, nullptr, nullptr);
        // Pas des numéros : 1, 2, 4, 8... mesures pour garder ~56 px entre deux numéros
        double q0 = 0.0, q1 = 0.0;
        int n = 4, d = 4;
        const double tm0 = TimeMap_GetMeasureInfo(nullptr, std::max(0, measure), &q0, &q1, &n, &d, nullptr);
        const double tm1 = TimeMap_GetMeasureInfo(nullptr, std::max(0, measure) + 1, nullptr, nullptr, nullptr, nullptr, nullptr);
        const float barW = std::max(1.f, (float)((tm1 - tm0) * g_pps));
        int step = 1;
        while (barW * step < 56.f * s && step < 4096) step *= 2;
        for (int m = std::max(0, measure); m < measure + 20000; ++m)
        {
            double mq0 = 0.0, mq1 = 0.0;
            int mn = 4, md = 4;
            const double t = TimeMap_GetMeasureInfo(nullptr, m, &mq0, &mq1, &mn, &md, nullptr);
            const float x = std::floor(X(t));
            if (x > x1) break;
            const double beatQN = 4.0 / std::max(1, md);
            const float beatW = (float)((TimeMap2_QNToTime(nullptr, mq0 + beatQN) - t) * g_pps);
            if (beatW >= 10.f * s)
                for (int b = 1; b < mn; ++b)
                {
                    const float bx2 = std::floor(X(TimeMap2_QNToTime(nullptr, mq0 + b * beatQN)));
                    DL()->AddRectFilled(ImVec2(bx2, waveY0), ImVec2(bx2 + 1.f, waveY1), IM_COL32(255, 255, 255, 10));
                    DL()->AddRectFilled(ImVec2(bx2, waveY0 - 4.f * s), ImVec2(bx2 + 1.f, waveY0), col::RulerText & 0x80FFFFFF);
                }
            if (m % step == 0)
            {
                DL()->AddRectFilled(ImVec2(x, rulerY0 + 2.f * s), ImVec2(x + 1.f, waveY0), col::RulerText);
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d", m + 1);
                DL()->AddText(ImVec2(x + 4.f * s, rulerY0 + (rulerH - fs) * 0.5f), col::RulerText, lbl);
            }
            else DL()->AddRectFilled(ImVec2(x, waveY0 - 6.f * s), ImVec2(x + 1.f, waveY0), col::RulerText & 0x80FFFFFF);
            DL()->AddRectFilled(ImVec2(x, waveY0), ImVec2(x + 1.f, waveY1), IM_COL32(255, 255, 255, 22));
        }
    }
    DL()->PopClipRect();

    // --- Forme d'onde, une lane par canal ----------------------------------------------------
    g_peaks.BeginFrame(ImGui::GetTime());
    const double vol = GetMediaItemInfo_Value(item, "D_VOL") * std::fabs(GetMediaItemTakeInfo_Value(take, "D_VOL"));
    const double vt0 = std::max(ipos, T(x0)), vt1 = std::min(ipos + ilen, T(x1));
    const PeaksCache::Peaks* pk = vt1 > vt0 ? g_peaks.Get(take, vt0, vt1, g_pps, vol, ImGui::GetTime()) : nullptr;
    int nch = pk ? pk->channels : std::clamp(GetMediaSourceNumChannels(GetMediaItemTake_Source(take)), 1, 64);
    if (const int cm = (int)GetMediaItemTakeInfo_Value(take, "I_CHANMODE"); !pk && cm >= 2) nch = cm >= 67 ? 2 : 1;
    const float laneH = (waveY1 - waveY0) / nch;
    const ImU32 color = ItemColor(item, take);
    const ImU32 lineC = (col::Text & 0x00FFFFFF) | (28u << 24), centerC = (col::Text & 0x00FFFFFF) | (70u << 24);
    const double gain = (pk && pk->vol > 1e-9) ? vol / pk->vol : 1.0;

    for (int c = 0; c < nch; ++c)
    {
        const float ly0 = waveY0 + laneH * c, ly1 = ly0 + laneH, mid = (ly0 + ly1) * 0.5f;
        const float amp = laneH * 0.5f - 2.f * s;
        // Échelle en dB à gauche (comme Cubase : 0 en haut et en bas, -oo au centre), traits fins
        const float smallFs = fs * 0.85f;
        int stepK = 1;
        while (amp / 8.f * stepK < smallFs + 2.f * s && stepK < 8) stepK *= 2;
        for (int k = 8; k >= 0; k -= stepK)
        {
            const float a = k / 8.f / g_vzoom;   // amplitude au bord de la lane = 1 / zoom
            const float off = amp * k / 8.f;
            char lbl[16];
            if (k == 0) std::snprintf(lbl, sizeof(lbl), "-oo");
            else        std::snprintf(lbl, sizeof(lbl), "%.1f", 20.f * std::log10(a));
            for (int sgn = (k == 0 ? 1 : -1); sgn <= 1; sgn += 2)
            {
                const float y = std::floor(mid + sgn * off) + 0.5f;
                DL()->AddLine(ImVec2(x0, y), ImVec2(x1, y), k == 0 ? centerC : lineC, 1.f);
                const ImVec2 ts = theme::Regular()->CalcTextSizeA(smallFs, FLT_MAX, 0.f, lbl);
                const float ty = std::clamp(y - ts.y * 0.5f, ly0, ly1 - ts.y);
                DL()->AddText(theme::Regular(), smallFs, ImVec2(x0 - 6.f * s - ts.x, ty), col::TextDim, lbl);
            }
        }
        if (c > 0) DL()->AddRectFilled(ImVec2(p0.x, ly0 - 1.f), ImVec2(x1, ly0), IM_COL32(0x10, 0x10, 0x11, 255));

        if (!pk) continue;
        DL()->PushClipRect(ImVec2(x0, ly0), ImVec2(x1, ly1), true);
        const float px0 = std::floor(std::max(x0, ix0)), px1 = std::min(x1, ix1);
        if (PeaksCache::SampleLevel(take, g_pps))
        {
            // Niveau de l'échantillon : courbe passant par les points
            ImVec2 prev{};
            bool hp = false;
            for (float x = px0; x < px1; x += 1.f)
            {
                const int idx = (int)std::floor((T(x) - pk->start) * pk->pps);
                if (idx < 0 || idx >= pk->count) { hp = false; continue; }
                const float v = (float)std::clamp(PeaksCache::PointValue(*pk, idx, c) * gain * g_vzoom, -1.0, 1.0);
                const ImVec2 pt(x + 0.5f, mid - v * amp);
                if (hp) DL()->AddLine(prev, pt, color, 1.5f * s);
                prev = pt;
                hp = true;
            }
            DL()->PopClipRect();
            continue;
        }
        float prevHiV = 0.f, prevLoV = 0.f;
        bool haveCol = false;
        for (float x = px0; x < px1; x += 1.f)
        {
            const int idx = (int)std::floor((T(x) - pk->start) * pk->pps);
            if (idx < 0 || idx >= pk->count) { haveCol = false; continue; }
            float hiV = (float)std::clamp(pk->Max(idx, c) * gain * g_vzoom, -1.0, 1.0);
            float loV = (float)std::clamp(pk->Min(idx, c) * gain * g_vzoom, -1.0, 1.0);
            // Fort zoom : une colonne ne couvre plus qu'un point ; on la relie à la précédente
            // pour que l'onde reste un trait continu (sinon des pointillés)
            if (haveCol) { const float h0 = hiV, l0 = loV; hiV = std::max(hiV, prevLoV); loV = std::min(loV, prevHiV); prevHiV = h0; prevLoV = l0; }
            else { prevHiV = hiV; prevLoV = loV; }
            haveCol = true;
            const float yHi = mid - hiV * amp, yLo = mid - loV * amp + 1.f;
            DL()->AddRectFilled(ImVec2(x, yHi), ImVec2(x + 1.f, yLo), color);
        }
        DL()->PopClipRect();
    }
    DL()->AddRectFilled(ImVec2(x0 - 1.f, waveY0), ImVec2(x0, waveY1), IM_COL32(0x10, 0x10, 0x11, 255));

    // --- VariAudio : clavier, segments (notes) et courbe de hauteur, comme Cubase ------------------
    if (ModuleActive(Module::VariAudio)) DrawVariAudio(item, take, p0.x, x0, x1, waveY0, waveY1, ipos, ilen, X);

    // --- Hitpoints et lignes de threshold (comme Cubase) ------------------------------------
    DL()->PushClipRect(ImVec2(x0, rulerY0), ImVec2(x1, waveY1), true);
    if (hpp.active && hpEdit && hpp.threshold > 0.f)   // 0 % = Off : pas de lignes
    {
        // Crête minimale : lignes orange symétriques dans chaque canal (suit le volume et le zoom)
        const float thrA = (float)(std::pow(10.0, hp::ThresholdDb(hpp) / 20.0) * vol) * g_vzoom;
        if (thrA < 1.f)
            for (int c = 0; c < nch; ++c)
            {
                const float mid = waveY0 + laneH * (c + 0.5f), amp = laneH * 0.5f - 2.f * s;
                for (const float sgn : { -1.f, 1.f })
                {
                    const float y = std::floor(mid + sgn * thrA * amp) + 0.5f;
                    DL()->AddLine(ImVec2(std::max(x0, ix0), y), ImVec2(std::min(x1, ix1), y), (col::HitThreshold & 0x00FFFFFF) | (200u << 24), 1.f);
                }
            }
    }
    for (const hp::Marker& m : hpMarks)
    {
        const bool drag = g_hpDrag >= 0 && m.index == g_hpDrag, hov = hpHover >= 0 && m.index == hpHover;   // aperçu : index -1
        const float hx = std::floor(X(ipos + (drag ? g_hpDragT : m.t))) + 0.5f;
        if (hx < x0 - 6.f * s || hx > x1 + 6.f * s) continue;
        // Détectés : bleu clair ; manuels (jamais touchés par la détection) : orange clair
        const ImU32 c = (drag || hov) ? IM_COL32(0xFF, 0xFF, 0xFF, 230)
                      : m.manual ? (col::HitpointManual | 0xFF000000u)
                                 : (col::Hitpoint | 0xFF000000u);   // trait et triangle : même couleur, pleine
        DL()->AddLine(ImVec2(hx, waveY0), ImVec2(hx, waveY1), c, (drag || hov) ? 1.5f * s : 1.f);
        const float k = 5.f * s;   // triangle sous la règle, comme Cubase
        DL()->AddTriangleFilled(ImVec2(hx - k, waveY0), ImVec2(hx + k, waveY0), ImVec2(hx, waveY0 + k * 1.3f), c);
    }

    // --- Lane de vélocité (tiers bas) : une barre par hitpoint -------------------------------
    if (laneOn)
    {
        DL()->AddRectFilled(ImVec2(x0, velTop), ImVec2(x1, waveY1), IM_COL32(0x12, 0x13, 0x15, 220));
        DL()->AddLine(ImVec2(x0, velTop + 0.5f), ImVec2(x1, velTop + 0.5f), IM_COL32(0x50, 0x52, 0x55, 255), 1.f);
        for (const int g : { 32, 64, 96, 127 })
        {
            const float gy = std::floor(velY(g)) + 0.5f;
            DL()->AddLine(ImVec2(x0, gy), ImVec2(x1, gy), IM_COL32(255, 255, 255, g == 64 ? 26 : 14), 1.f);
        }
        DL()->AddText(theme::Regular(), fs * 0.85f, ImVec2(x0 + 4.f * s, velTop + 2.f * s), col::TextDim,
                      g_mo.velocityMode == 1 ? "Velocity (fixed)" : "Velocity");
        const std::vector<hp::VelOverride> ov = hp::VelocityOverrides(take);
        const bool fixed = g_mo.velocityMode == 1;
        for (const hp::Marker& m : hpMarks)
        {
            const float hx = std::floor(X(ipos + m.t)) + 0.5f;
            if (hx < x0 - 4.f * s || hx > x1 + 4.f * s) continue;
            const bool drag = g_velDrag && std::fabs(m.t - g_velDragT) < 0.002;
            const int v = drag ? g_velDragV : hp::HitVelocity(take, m.t, g_mo, ov);
            const float vy = std::floor(velY(v));
            ImU32 c = (m.manual ? col::HitpointManual : col::Hitpoint) | 0xFF000000u;
            if (fixed) c = (c & 0x00FFFFFF) | (110u << 24);
            if (drag) c = IM_COL32(0xFF, 0xFF, 0xFF, 255);
            DL()->AddLine(ImVec2(hx, vy), ImVec2(hx, velBot), c, 1.f);   // tige fine, comme les hitpoints
            DL()->AddCircleFilled(ImVec2(hx, vy), 2.5f * s, c, 16);   // tête ronde
            if (drag || (inLane && !g_velDrag && std::fabs(hx - io.MousePos.x) <= 6.f * s))
            {
                char vt[8];
                std::snprintf(vt, sizeof(vt), "%d", v);
                ui::ValueBox(ImVec2(hx, vy), vt);
            }
        }
    }

    // --- Début / fin de l'événement, curseurs ------------------------------------------------
    for (const float ex : { ix0, ix1 })
        if (ex >= x0 - 1.f && ex <= x1 + 1.f)
            DL()->AddRectFilled(ImVec2(std::floor(ex), waveY0), ImVec2(std::floor(ex) + 1.f, waveY1), IM_COL32(0xE0, 0xE0, 0xE0, 160));
    const float ec = std::floor(X(GetCursorPosition()));
    DL()->AddRectFilled(ImVec2(ec, rulerY0), ImVec2(ec + 1.f, waveY1), col::EditCursor);
    if (GetPlayState() & 1)
    {
        const float pc = std::floor(X(GetPlayPosition()));
        DL()->AddRectFilled(ImVec2(pc, rulerY0), ImVec2(pc + 1.5f * s, waveY1), col::PlayCursor);
    }
    DL()->PopClipRect();

    // --- Barre de défilement horizontale -----------------------------------------------------
    {
        const float sy0 = waveY1 + 3.f * s, sy1 = sy0 + sbH;
        const double total = rangeT1 - rangeT0, viewLen = (x1 - x0) / g_pps;
        const float tw = x1 - x0;
        float th0 = x0 + (float)((g_start - rangeT0) / total) * tw;
        float th1 = th0 + std::max(20.f * s, (float)(viewLen / total) * tw);
        th0 = std::max(th0, x0); th1 = std::min(th1, x1);   // dézoom au-delà de la plage : curseur plein
        DL()->AddRectFilled(ImVec2(x0, sy0), ImVec2(x1, sy1), IM_COL32(0x14, 0x14, 0x15, 255), sbH * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(x0, sy0));
        ImGui::InvisibleButton("##lzscroll", ImVec2(tw, sbH));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (ImGui::IsItemActivated())
        {
            const float mx = io.MousePos.x;
            g_dragOff = (mx >= th0 && mx <= th1) ? mx - th0 : (th1 - th0) * 0.5f;   // clic hors du curseur : il saute
        }
        if (act)
        {
            g_start = rangeT0 + (io.MousePos.x - g_dragOff - x0) / tw * total;
            clampView();
        }
        DL()->AddRectFilled(ImVec2(th0, sy0 + 1.f * s), ImVec2(th1, sy1 - 1.f * s),
                            (hov || act) ? IM_COL32(0xB0, 0xB2, 0xB5, 255) : IM_COL32(0x80, 0x82, 0x85, 255), sbH * 0.5f);
    }

    ImGui::EndChild();
    return false;
}

} // namespace rvf::lowerzone

// =============================================================================================
namespace rvf {

void LowerZoneView::OnOpen()  { lowerzone::SetWindowOpen(true); lowerzone::SetHost(m_host); }
void LowerZoneView::OnClose() { lowerzone::SetWindowOpen(false); }

bool LowerZoneView::WantsKey(int vk) const
{
    // Sinon REAPER reçoit Suppr et supprime l'item MIDI sélectionné dans la vue projet
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    // VariAudio : flèches haut / bas (hauteur), Suppr (hauteur d'origine), Échap, Ctrl+A
    if (lowerzone::ModuleActive(lowerzone::Module::VariAudio))
        return vk == VK_UP || vk == VK_DOWN || vk == VK_DELETE || vk == VK_BACK || vk == VK_ESCAPE || (ctrl && vk == 'A');
    if (!lowerzone::ShowsMidi()) return false;
    if (vk == VK_DELETE || vk == VK_BACK) return true;
    return ctrl && (vk == 'C' || vk == 'X' || vk == 'V' || vk == 'D' || vk == 'A');   // presse-papiers, tout sélectionner
}

bool LowerZoneView::IsAnimating() const { return (GetPlayState() & 1) != 0 || midied::WantsFrames(); }

bool LowerZoneView::NeedsRender()
{
    midiprev::Poll();   // aperçu MIDI terminé : arrêté même sans redessin
    // Clic dans l'éditeur : l'Inspector montre son événement (le reste : PollInspectorContext)
    {
        const bool down = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
        if (down && !m_mouseWasDown && m_host)
        {
            POINT pt{};
            GetCursorPos(&pt);
            HWND h = WindowFromPoint(pt);
            if (h && (h == m_host || IsChild(m_host, h))) lowerzone::FocusInspector();
        }
        m_mouseWasDown = down;
    }
    // Alt (gomme) : les touches vont à REAPER, on redessine quand son état change
    const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const uint64_t sig = lowerzone::Signature() ^ (alt ? 0x9E3779B97F4A7C15ull : 0ull);
    const bool changed = sig != m_lastSig;
    m_lastSig = sig;
    return changed;
}

void LowerZoneView::Draw(float)
{
    lowerzone::SetHost(m_host);
    // L'éditeur devient le contexte actif (Inspector en mode événement) dès qu'on l'utilise
    {
        HWND f = GetFocus();
        const bool focused = m_host && f && (f == m_host || IsChild(m_host, f));
        const bool click = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
                           (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                            ImGui::IsMouseClicked(ImGuiMouseButton_Middle));
        if ((focused && !m_focused) || click) lowerzone::FocusInspector();
        m_focused = focused;
    }
    // Première ouverture dans un docker flottant : il peut garder une taille démesurée (docker
    // flottant réutilisé). On le met une fois à une taille raisonnable, en bas de REAPER ; ensuite
    // REAPER mémorise la taille donnée par l'utilisateur.
    if (!m_sized && m_host)
    {
        m_sized = true;
        const char* done = GetExtState("rvfStudio", "editor_sized");
        HWND root = GetAncestor(m_host, GA_ROOT), main = GetMainHwnd();
        if ((!done || done[0] != '1') && root && root != main)
            deferred::Post([root, main] {
                if (!IsWindow(root)) return;
                RECT mr{};
                GetWindowRect(main, &mr);
                const int w = (int)((mr.right - mr.left) * 0.6), h = (int)((mr.bottom - mr.top) * 0.4);
                const int x = mr.left + ((mr.right - mr.left) - w) / 2, y = mr.bottom - h - 80;
                SetWindowPos(root, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                SetExtState("rvfStudio", "editor_sized", "1", true);
            });
    }
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    if (lowerzone::Draw(wp, ws)) RequestClose();
}

} // namespace rvf
