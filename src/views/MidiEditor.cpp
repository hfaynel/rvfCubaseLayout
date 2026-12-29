#include "views/MidiEditor.h"
#include "core/ExtData.h"
#include "core/ReaperApi.h"
#include "core/Deferred.h"
#include "core/Hitpoints.h"     // NoteName (notation Cubase)
#include "views/TrackUtil.h"
#include "views/MidiPreview.h"
#include "views/DrumMap.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include "imgui_internal.h"     // ImLerp

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace rvf::midied {

using namespace rvf::theme;

namespace {

// --- État de la vue ---------------------------------------------------------------------------
MediaItem*      g_item = nullptr;
MediaItem_Take* g_take = nullptr;  // prise affichée (barre d'outils : transposition)
bool   g_fit = true;               // cadrer l'item (temps et hauteurs) à la prochaine frame
double g_start = 0.0, g_pps = 100.0;   // x = x0 + (t - start) * pps
float  g_topRow = 44.f;            // rangée au bord haut de la grille (Key Editor : rangée r = hauteur 127 - r)
bool   g_wasDrum = false;          // mode de la frame précédente (changement : recadrer)
int    g_drumSel = -1;             // éditeur Drum : son sélectionné dans la liste (hauteur)
int    g_drumQPitch = -1;          // éditeur Drum : son dont le menu Snap est ouvert
int    g_renamePitch = -1;         // MIDI Map : son renommé (double-clic sur son nom), -1 = aucun
bool   g_renameFocus = false;      // donner le clavier à la saisie à la prochaine frame
char   g_renameBuf[128] = {};
int    g_hearPending = -1;         // MIDI Map : son cliqué, écouté après le délai du double-clic (-1 = aucun)
double g_hearPendingAt = 0.0;      //   (un double-clic, pour renommer ou sélectionner, ne joue pas la note)
std::vector<double> g_drumPaint;   // éditeur Drum : notes posées par le crayon (temps), écrites au relâchement
double g_qnByPitch[128] = {};      // éditeur Drum : Q de chaque son (bouton Quantize), 0 = Q de l'éditeur
float  g_rowH = 10.f;              // hauteur d'une rangée (px, échelle comprise)
float  g_laneFrac = -1.f;          // part de la lane Velocity dans la hauteur (mémorisée)
bool   g_midDrag = false;          // glisser au bouton du milieu (défilement 2D)
float  g_dragOff = 0.f;
// Lane Velocity : « peinture » des vélocités au glisser, appliquée au relâchement
bool   g_velPaint = false;
float  g_velPrevX = 0.f;
ImVec2 g_lineA{};                  // outil Line : point de départ de la ligne dans la lane

// --- Lane du bas : type affiché (comme le menu de lane de Cubase) ------------------------------
// -1 = Velocity, 0..127 = CC n, 128 = Pitchbend, 129 = Aftertouch (pression de canal), 130 = Program Change
constexpr int kLaneVelocity = -1, kLanePitch = 128, kLanePressure = 129, kLaneProgram = 130;
int  g_laneType = kLaneVelocity;   // lane en cours de dessin (boucle sur g_lanes)
std::vector<int> g_lanes;          // lanes empilées (types), mémorisées (midi_lanes)
int  g_activeLane = -1;            // lane où un geste est en cours (les autres l'ignorent)
constexpr int kMaxLanes = 4;

void SaveLanes()
{
    std::string v;
    for (const int t : g_lanes) { if (!v.empty()) v += ' '; v += std::to_string(t); }
    SetExtState("rvfStudio", "midi_lanes", v.c_str(), true);
}
bool g_laneLoaded = false;

const char* CcName(int cc)
{
    switch (cc)
    {
    case 1: return "Modulation"; case 2: return "Breath"; case 4: return "Foot"; case 7: return "Channel Volume";
    case 8: return "Balance"; case 10: return "Pan"; case 11: return "Expression"; case 64: return "Sustain";
    case 65: return "Portamento"; case 66: return "Sostenuto"; case 67: return "Soft Pedal"; case 71: return "Resonance";
    case 74: return "Cutoff"; default: return nullptr;
    }
}

void LaneName(int type, char* buf, int size)
{
    if (type == kLaneVelocity) std::snprintf(buf, (size_t)size, "Velocity");
    else if (type == kLanePitch) std::snprintf(buf, (size_t)size, "Pitchbend");
    else if (type == kLanePressure) std::snprintf(buf, (size_t)size, "Aftertouch");
    else if (type == kLaneProgram) std::snprintf(buf, (size_t)size, "Program Change");
    else if (const char* n = CcName(type)) std::snprintf(buf, (size_t)size, "CC %d (%s)", type, n);
    else std::snprintf(buf, (size_t)size, "CC %d", type);
}

// Événements de contrôleur du type de la lane : temps, valeur (0..127, pitchbend 0..16383)
struct Cc { int idx; double t; int v; bool sel; };

bool CcMatches(int type, int chanmsg, int msg2, int msg3, int* v)
{
    switch (chanmsg)
    {
    case 0xB0: if (type == msg2) { *v = msg3; return true; } return false;
    case 0xE0: if (type == kLanePitch) { *v = msg2 | (msg3 << 7); return true; } return false;
    case 0xD0: if (type == kLanePressure) { *v = msg2; return true; } return false;
    case 0xC0: if (type == kLaneProgram) { *v = msg2; return true; } return false;
    default: return false;
    }
}

// Canal MIDI des nouvelles notes : celui de la première note sélectionnée, sinon de la première note
// de la prise, sinon canal 1 (0). L'éditeur n'a pas de filtre de canal : on suit le contenu de la prise.
int DefaultNoteChan(MediaItem_Take* take)
{
    int n = 0;
    MIDI_CountEvts(take, &n, nullptr, nullptr);
    int first = -1;
    for (int k = 0; k < n; ++k)
    {
        bool sel = false;
        int chan = 0;
        if (!MIDI_GetNote(take, k, &sel, nullptr, nullptr, nullptr, &chan, nullptr, nullptr)) continue;
        if (sel) return chan & 15;
        if (first < 0) first = chan & 15;
    }
    return first < 0 ? 0 : first;
}

// Canal d'une lane de contrôleur : celui du premier événement de ce type dans la prise, sinon celui
// des notes. La lane n'affiche et ne remplace que les événements de ce canal (ceux des autres canaux
// ne sont plus effacés par la peinture).
int LaneChan(MediaItem_Take* take, int type)
{
    int n = 0;
    MIDI_CountEvts(take, nullptr, &n, nullptr);
    for (int k = 0; k < n; ++k)
    {
        int chanmsg = 0, chan = 0, m2 = 0, m3 = 0, v = 0;
        if (MIDI_GetCC(take, k, nullptr, nullptr, nullptr, &chanmsg, &chan, &m2, &m3) && CcMatches(type, chanmsg, m2, m3, &v))
            return chan & 15;
    }
    return DefaultNoteChan(take);
}

std::vector<Cc> ReadCCs(MediaItem_Take* take, int type, int laneChan)
{
    std::vector<Cc> out;
    int n = 0;
    MIDI_CountEvts(take, nullptr, &n, nullptr);
    for (int k = 0; k < n; ++k)
    {
        bool sel = false;
        double ppq = 0.0;
        int chanmsg = 0, chan = 0, m2 = 0, m3 = 0, v = 0;
        if (!MIDI_GetCC(take, k, &sel, nullptr, &ppq, &chanmsg, &chan, &m2, &m3)) continue;
        if ((chan & 15) != laneChan) continue;
        if (CcMatches(type, chanmsg, m2, m3, &v)) out.push_back({ k, MIDI_GetProjTimeFromPPQPos(take, ppq), v, sel });
    }
    std::sort(out.begin(), out.end(), [](const Cc& a, const Cc& b) { return a.t < b.t; });
    return out;
}

// Types présents dans la prise (menu : marqués d'un point, comme Cubase)
std::vector<int> UsedLaneTypes(MediaItem_Take* take)
{
    std::vector<int> out;
    int n = 0;
    MIDI_CountEvts(take, nullptr, &n, nullptr);
    for (int k = 0; k < n; ++k)
    {
        int chanmsg = 0, m2 = 0, m3 = 0;
        if (!MIDI_GetCC(take, k, nullptr, nullptr, nullptr, &chanmsg, nullptr, &m2, &m3)) continue;
        const int t = chanmsg == 0xB0 ? m2 : chanmsg == 0xE0 ? kLanePitch : chanmsg == 0xD0 ? kLanePressure : chanmsg == 0xC0 ? kLaneProgram : -2;
        if (t >= 0 && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    }
    return out;
}

void InsertCcEvent(MediaItem_Take* take, int type, int chan, double ppq, int v)
{
    if (type == kLanePitch)        MIDI_InsertCC(take, false, false, ppq, 0xE0, chan, v & 127, (v >> 7) & 127);
    else if (type == kLanePressure) MIDI_InsertCC(take, false, false, ppq, 0xD0, chan, v & 127, 0);
    else if (type == kLaneProgram)  MIDI_InsertCC(take, false, false, ppq, 0xC0, chan, v & 127, 0);
    else                            MIDI_InsertCC(take, false, false, ppq, 0xB0, chan, type, v & 127);
}

// Suppression des points de CC sélectionnés : toutes les lanes d'une même image (deux lanes du même CC,
// ou de CC différents) sont réunies en une seule suppression, indices dédoublonnés et pris du plus
// grand au plus petit (sinon la 2e suppression visait des indices déjà décalés).
std::vector<int> g_ccDelPending;
int g_ccDelFrame = -1;
void QueueCcDelete(MediaItem_Take* take, const std::vector<int>& idx)
{
    if (idx.empty()) return;
    const int frame = ImGui::GetFrameCount();
    const bool first = g_ccDelFrame != frame;
    if (first) { g_ccDelFrame = frame; g_ccDelPending.clear(); }
    g_ccDelPending.insert(g_ccDelPending.end(), idx.begin(), idx.end());
    if (!first) return;   // déjà programmée pour cette image : elle prendra aussi ces indices
    deferred::Post([take] {
        std::vector<int> del;
        del.swap(g_ccDelPending);
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        std::sort(del.begin(), del.end(), std::greater<int>());
        del.erase(std::unique(del.begin(), del.end()), del.end());
        for (const int i : del) MIDI_DeleteCC(take, i);
        MIDI_Sort(take);
        trk::UndoPoint("rvfCubaseLayout: delete MIDI controllers", 4);
    });
}

// Édition de la lane de contrôleur : peinture (crayon), ligne (Line), gomme, point saisi (flèche)
enum CcDrag { CcNone, CcPaint, CcLine, CcErase, CcMove, CcMarquee };
CcDrag g_ccDrag = CcNone;
CcDrag g_ccLast = CcNone;          // geste terminé à la frame g_ccLastFrame : son aperçu reste affiché
int    g_ccLastFrame = -1;
std::vector<std::pair<double, int>> g_ccEdits;   // (temps, valeur) écrits au relâchement
double g_ccT0 = 0.0, g_ccT1 = 0.0;               // plage touchée (peinture : étendue balayée min / max ; gomme)
double g_ccPrevT = 0.0;                          // peinture : position de la frame précédente
std::vector<int> g_ccMoveSet;                   // points déplacés (index MIDI)
double g_ccRefT = 0.0, g_ccStartT = 0.0;         // point saisi / temps sous la souris à l'appui
float  g_ccStartY = 0.f;
double g_ccDT = 0.0;                             // décalage en cours (temps, valeur)
int    g_ccDV = 0;
ImVec2 g_ccMarq0{};
bool   g_ccMarqAdd = false;
ImVec2 g_ccLineA{};
struct VelEdit { int idx; int vel; };
std::vector<VelEdit> g_velEdits;
// Outil de sélection : saisir le haut d'une barre et régler sa hauteur (notes sélectionnées :
// toutes, proportionnellement)
bool   g_velScale = false;
int    g_scaleOrig = 100;          // vélocité d'origine de la barre saisie
std::vector<VelEdit> g_scaleSet;   // notes concernées et leur vélocité d'origine

// --- Outils ------------------------------------------------------------------------------------
enum Tool { ToolSelect, ToolDraw, ToolErase, ToolMute, ToolTrim, ToolSplit, ToolGlue, ToolLine, ToolZoom };
int  g_tool = ToolSelect;
bool g_snap = true;
bool g_feedback = true;            // écoute des notes (Acoustic Feedback de Cubase)
bool g_diamonds = false;           // notes en losanges sans durée (Show Note Length Off de Cubase), sinon avec leur longueur
int  g_qIdx = 4;                   // 1/16
bool g_toolLoaded = false;
struct QDef { const char* label; double qn; };
const QDef kQ[] = { { "1/1", 4.0 }, { "1/2", 2.0 }, { "1/4", 1.0 }, { "1/8", 0.5 }, { "1/16", 0.25 }, { "1/32", 0.125 },
                    { "1/64", 0.0625 }, { "1/4 T", 2.0 / 3.0 }, { "1/8 T", 1.0 / 3.0 }, { "1/16 T", 1.0 / 6.0 } };
constexpr int kQCount = (int)(sizeof(kQ) / sizeof(kQ[0]));

enum Drag { DragNone, DragMove, DragResizeL, DragResizeR, DragMarquee, DragDraw, DragErase, DragTrim };
Drag   g_drag = DragNone;
int    g_hearPitch = 60, g_hearVel = 100;   // note saisie (écoute pendant le déplacement)
Drag   g_lastDrag = DragNone;      // geste terminé à la frame g_lastDragFrame : aperçu gardé (pas de retour
int    g_lastDragFrame = -1;       // visible à l'état d'origine avant que REAPER ait reçu le changement)
double g_dragStartT = 0.0;         // temps sous la souris à l'appui
int    g_dragStartP = 60;          // hauteur sous la souris à l'appui
double g_dragNoteT0 = 0.0, g_dragNoteT1 = 0.0;   // note saisie (référence de l'aimantation)
std::vector<int> g_moveSet;        // notes déplacées / redimensionnées (index MIDI)
bool   g_dragCopy = false;         // Ctrl+glisser : copie des notes au lieu du déplacement
int    g_ctrlIdx = -1;             // Ctrl+clic sans glisser : note à ajouter / retirer de la sélection
bool   g_ctrlSel = false;
double g_dt = 0.0;                 // décalage en cours (temps)
int    g_dp = 0;                   // décalage en cours (demi-tons)
ImVec2 g_marq0{};                  // coin de départ du cadre de sélection
bool   g_marqAdd = false;          // Ctrl / Maj : le cadre ajoute à la sélection
double g_newT0 = 0.0, g_newT1 = 0.0;   // note dessinée au crayon
int    g_newPitch = 60;
std::vector<int> g_eraseSet;       // notes balayées par la gomme
struct TrimEdit { int idx; double t0, t1; };
std::vector<TrimEdit> g_trimEdits; // notes coupées par le Trim (aperçu, écrites au relâchement)
bool g_trimStart = false;          // Alt : couper le début au lieu de la fin

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

ImU32 Mix(ImU32 a, ImU32 b, float t)
{
    return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t));
}

bool IsBlack(int p) { const int k = ((p % 12) + 12) % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

// Couleur d'une note selon sa vélocité (comme Cubase : rouge sombre -> rouge vif)
ImU32 VelColor(int vel)
{
    return Mix(IM_COL32(0x7A, 0x34, 0x44, 255), IM_COL32(0xF0, 0x2A, 0x2A, 255), std::clamp(vel, 0, 127) / 127.f);
}

struct Note { int idx; double t0, t1; int pitch, vel; bool sel, muted; int chan = 0; };

std::vector<Note> ReadNotes(MediaItem_Take* take)
{
    std::vector<Note> out;
    int n = 0;
    MIDI_CountEvts(take, &n, nullptr, nullptr);
    out.reserve((size_t)std::max(0, n));
    for (int k = 0; k < n; ++k)
    {
        double sp = 0.0, ep = 0.0;
        int pitch = 0, vel = 0;
        bool sel = false, muted = false;
        int chan = 0;
        if (!MIDI_GetNote(take, k, &sel, &muted, &sp, &ep, &chan, &pitch, &vel)) continue;
        out.push_back({ k, MIDI_GetProjTimeFromPPQPos(take, sp), MIDI_GetProjTimeFromPPQPos(take, ep), pitch, vel, sel, muted, chan });
    }
    return out;
}

int EditedVel(const Note& n)
{
    for (const VelEdit& e : g_velEdits) if (e.idx == n.idx) return e.vel;
    return n.vel;
}

bool Contains(const std::vector<int>& v, int x) { return std::find(v.begin(), v.end(), x) != v.end(); }

void LoadTools()
{
    if (g_toolLoaded) return;
    g_toolLoaded = true;
    if (const char* v = GetExtState("rvfStudio", "midi_tools"); v && *v)
    {
        int tool = 0, snap = 1, q = 4, fb = 1, old5 = 0, old6 = 0, dia = 0;   // 5e et 6e champs : anciens réglages
        std::sscanf(v, "%d %d %d %d %d %d %d", &tool, &snap, &q, &fb, &old5, &old6, &dia);
        g_diamonds = dia != 0;
        g_feedback = fb != 0;
        g_tool = std::clamp(tool, 0, (int)ToolZoom);
        g_snap = snap != 0;
        g_qIdx = std::clamp(q, 0, kQCount - 1);
    }
}

void SaveTools()
{
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%d %d %d %d 0 0 %d", g_tool, g_snap ? 1 : 0, g_qIdx, g_feedback ? 1 : 0, g_diamonds ? 1 : 0);
    SetExtState("rvfStudio", "midi_tools", buf, true);
}

// Écritures (après la frame) ------------------------------------------------------------------
struct NoteWrite { int idx; double t0, t1; int pitch; };

void PostWrites(MediaItem_Take* take, std::vector<NoteWrite> w, const char* undo)
{
    deferred::Post([take, w, undo] {
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        const bool noSort = true;
        for (const NoteWrite& n : w)
        {
            // Arrondi au tick le plus proche (la conversion temps -> ticks tronquait : décalage à gauche)
            double sp = std::round(MIDI_GetPPQPosFromProjTime(take, n.t0)), ep = std::round(MIDI_GetPPQPosFromProjTime(take, n.t1));
            if (ep <= sp) ep = sp + 1.0;
            int pitch = std::clamp(n.pitch, 0, 127);
            MIDI_SetNote(take, n.idx, nullptr, nullptr, &sp, &ep, nullptr, &pitch, nullptr, &noSort);
        }
        MIDI_Sort(take);
        trk::UndoPoint(undo, 4);
    });
}

// Sélection : liste complète (index, sélectionné)
void PostSelection(MediaItem_Take* take, std::vector<std::pair<int, bool>> sel)
{
    deferred::Post([take, sel] {
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        const bool noSort = true;
        for (const auto& [idx, on] : sel) { bool v = on; MIDI_SetNote(take, idx, &v, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &noSort); }
        MIDI_Sort(take);
        UpdateArrange();
    });
}

void PostDelete(MediaItem_Take* take, std::vector<int> idx)
{
    if (idx.empty()) return;
    std::sort(idx.begin(), idx.end(), std::greater<int>());   // de la fin : les index restent valables
    deferred::Post([take, idx] {
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        for (const int i : idx) MIDI_DeleteNote(take, i);
        MIDI_Sort(take);
        trk::UndoPoint("rvfCubaseLayout: delete MIDI notes", 4);
    });
}

// Curseur crayon (outil Draw) : le curseur système est masqué, l'icône est dessinée la pointe sur la souris
void PencilCursor(ImVec2 m, bool drumstick = false)
{
    const float s = ui::S();
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    // Crayon : pointe en bas à gauche ; baguette (éditeur Drum, comme Cubase) : tête en haut à gauche
    const ImVec2 c = drumstick ? ImVec2(m.x + 7.f * s, m.y + 7.f * s) : ImVec2(m.x + 7.f * s, m.y - 7.f * s);
    const char* icon = drumstick ? "#toolDrumstick" : "#toolDraw";
    if (ui::ExternalIcon(fg, ImVec2(c.x + 1.f, c.y + 1.f), IM_COL32(0, 0, 0, 200), icon, 1.05f))
        ui::ExternalIcon(fg, c, IM_COL32(0xF4, 0xF4, 0xF6, 255), icon, 1.05f);
    else
    {
        fg->AddLine(m, ImVec2(m.x + 11.f * s, m.y - 11.f * s), IM_COL32(0, 0, 0, 200), 4.f * s);
        fg->AddLine(m, ImVec2(m.x + 11.f * s, m.y - 11.f * s), IM_COL32(0xF4, 0xF4, 0xF6, 255), 2.f * s);
    }
}

// Quantize (bouton Q) : début des notes sélectionnées (toutes si aucune) sur la grille Q, durée gardée
void PostQuantize(double gridQN)
{
    MediaItem_Take* take = g_take;
    std::vector<double> qnByPitch(g_qnByPitch, g_qnByPitch + 128);
    deferred::Post([take, gridQN, qnByPitch] {
        if (!take || !ValidatePtr2(nullptr, take, "MediaItem_Take*") || gridQN <= 0.0) return;
        int n = 0;
        MIDI_CountEvts(take, &n, nullptr, nullptr);
        bool anySel = false;
        for (int k = 0; k < n; ++k)
        {
            bool sel = false;
            if (MIDI_GetNote(take, k, &sel, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) && sel) { anySel = true; break; }
        }
        const bool noSort = true;
        bool changed = false;
        for (int k = 0; k < n; ++k)
        {
            bool sel = false;
            double sp = 0.0, ep = 0.0;
            if (!MIDI_GetNote(take, k, &sel, nullptr, &sp, &ep, nullptr, nullptr, nullptr) || (anySel && !sel)) continue;
            int pitch = 0;
            MIDI_GetNote(take, k, nullptr, nullptr, nullptr, nullptr, nullptr, &pitch, nullptr);
            const double g = (pitch >= 0 && pitch < 128 && qnByPitch[pitch] > 0.0) ? qnByPitch[pitch] : gridQN;   // éditeur Drum : Q du son
            const double qn = MIDI_GetProjQNFromPPQPos(take, sp);
            const double target = MIDI_GetPPQPosFromProjQN(take, std::round(qn / g) * g);
            const double d = target - sp;
            if (std::fabs(d) < 0.5) continue;
            double ns = sp + d, ne = ep + d;
            MIDI_SetNote(take, k, nullptr, nullptr, &ns, &ne, nullptr, nullptr, nullptr, &noSort);
            changed = true;
        }
        if (!changed) return;
        MIDI_Sort(take);
        trk::UndoPoint("rvfCubaseLayout: quantize MIDI notes", 4);
    });
}

// Presse-papiers des notes (Ctrl+C / X / V / D) : temps relatifs à la première note copiée
struct ClipNote { double dt, len; int pitch, vel, chan; bool muted; };
std::vector<ClipNote> g_clip;

// Insère des notes (sélectionnées) à partir de start ; les autres notes sont désélectionnées
void PostInsertNotes(MediaItem_Take* take, std::vector<ClipNote> notes, double start, const char* undo)
{
    if (notes.empty()) return;
    deferred::Post([take, notes, start, undo] {
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        const bool noSort = true;
        int n = 0;
        MIDI_CountEvts(take, &n, nullptr, nullptr);
        for (int k = 0; k < n; ++k) { bool off = false; MIDI_SetNote(take, k, &off, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &noSort); }
        for (const ClipNote& c : notes)
        {
            const double sp = std::round(MIDI_GetPPQPosFromProjTime(take, start + c.dt));
            double ep = std::round(MIDI_GetPPQPosFromProjTime(take, start + c.dt + c.len));
            if (ep <= sp) ep = sp + 1.0;
            MIDI_InsertNote(take, true, c.muted, sp, ep, c.chan, c.pitch, c.vel, &noSort);
        }
        MIDI_Sort(take);
        trk::UndoPoint(undo, 4);
    });
}

void PostTranspose(int semis)
{
    MediaItem_Take* take = g_take;
    deferred::Post([take, semis] {
        if (!take || !ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        int n = 0;
        MIDI_CountEvts(take, &n, nullptr, nullptr);
        const bool noSort = true;
        bool any = false;
        for (int k = 0; k < n; ++k)
        {
            bool sel = false;
            int pitch = 0;
            if (!MIDI_GetNote(take, k, &sel, nullptr, nullptr, nullptr, nullptr, &pitch, nullptr) || !sel) continue;
            int np = std::clamp(pitch + semis, 0, 127);
            MIDI_SetNote(take, k, nullptr, nullptr, nullptr, nullptr, nullptr, &np, nullptr, &noSort);
            any = true;
        }
        if (!any) return;
        MIDI_Sort(take);
        trk::UndoPoint("rvfCubaseLayout: transpose MIDI notes", 4);
    });
}

} // namespace

void RequestFit() { g_fit = true; }
bool WantsFrames() { return g_hearPending >= 0; }

// Outils au clavier, numérotés comme ceux de la vue projet (Cubase) : 1 Object, 2 Trim (à la place de
// Range, absent d'un éditeur), 3 Split, 4 Glue, 5 Erase, 6 Zoom, 7 Mute, 8 Draw, 9 Line
bool ToolKey(int digit)
{
    static const int kTool[10] = { -1, ToolSelect, ToolTrim, ToolSplit, ToolGlue, ToolErase, ToolZoom, ToolMute, ToolDraw, ToolLine };
    if (digit < 0 || digit > 9 || kTool[digit] < 0) return false;
    LoadTools();
    if (g_drag == DragNone && g_tool != kTool[digit])
    {
        g_tool = kTool[digit];
        SaveTools();
    }
    return true;
}

// =============================================================================================
// Barre d'outils, en catégories encadrées comme Cubase (de gauche à droite) :
// [outils] [Move Up / Down (More)] [Snap] [Q]. Posée de droite à gauche (ui::EditorToolbar).

void DrawToolbar(ui::EditorToolbar& tb)
{
    LoadTools();
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    const float h = tb.H();
    auto place = [&](float w) { tb.Place(w); };
    auto endGroup = [&] { tb.Group(); };

    // Q (valeur de grille)
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.f * s, std::max(0.f, (h - fs) * 0.5f)));
    const float qW = std::floor(ImGui::CalcTextSize("1/16 T").x + h + 12.f * s);
    place(qW);
    ImGui::SetNextItemWidth(qW);
    if (ImGui::BeginCombo("##midiq", kQ[g_qIdx].label))
    {
        for (int i = 0; i < kQCount; ++i)
            if (ImGui::Selectable(kQ[i].label, i == g_qIdx)) { g_qIdx = i; SaveTools(); }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quantize value (Q): also the grid for snap and the length drawn with the pencil");
    ImGui::PopStyleVar();
    if (tb.Tool("##midiquant", "#quantize", false, "Quantize: the start of the selected notes (all notes if none\nis selected) moves to the nearest Q value; lengths are kept\n(with a MIDI Map: each sound uses its own Snap)", "Q"))
        PostQuantize(kQ[g_qIdx].qn);
    endGroup();

    // Snap
    if (tb.Tool("##midisnap", "#snap", g_snap, "Snap to the grid", "S")) { g_snap = !g_snap; SaveTools(); }
    endGroup();

    // Show Note Length On/Off (comme Cubase) : notes avec leur longueur, ou losanges (pour la batterie)
    if (tb.Tool("##notelen", g_diamonds ? "#noteLength" : "#noteLengthOn", !g_diamonds,
                "Show Note Length On/Off: notes with their length (can be resized),\nor diamonds (the Draw tool becomes the Drumstick)", "L"))
    { g_diamonds = !g_diamonds; SaveTools(); }
    endGroup();

    // Transposition des notes sélectionnées : Move Up / Down (demi-ton), Move Up / Down More (octave)
    struct M { int semis; const char* id; const char* icon; const char* tip; const char* fb; };
    static const M kMoves[] = {
        { -12, "##mvdm", "#moveDownMore", "Move Down More (one octave)", "v" },
        { +12, "##mvum", "#moveUpMore",   "Move Up More (one octave)",   "^" },
        {  -1, "##mvd",  "#moveDown",     "Move Down (one semitone)",    "v" },
        {  +1, "##mvu",  "#moveUp",       "Move Up (one semitone)",      "^" },
    };
    for (const M& m : kMoves)
    {
        if (tb.Tool(m.id, m.icon, false, m.tip, m.fb)) PostTranspose(m.semis);
    }
    endGroup();

    // Outils
    struct T { int tool; const char* id; const char* icon; const char* tip; const char* fb; };
    // Même ordre que les outils de la Toolbar du projet (1 Object, 3 Split, 4 Glue, 5 Erase, 6 Zoom, 7 Mute,
    // 8 Draw), Trim à la place de Range (2 : pas de Range dans un éditeur, comme le Key Editor de Cubase),
    // puis 9 Line. La barre se pose de droite à gauche : la liste est à l'envers.
    static const T kTools[] = {
        { ToolLine,   "##tline",  "#toolLine",   "Line (9): in the velocity lane, drag a line; the velocities of the notes\nbetween its ends follow it (in the note grid: like Object Selection)", "/" },
        { ToolDraw,   "##tdraw",  "#toolDraw",   "Draw (8): click to add a note (grid length, drag to lengthen);\non a note: move it, or drag its edge to resize it", "D" },
        { ToolMute,   "##tmute",  "#toolMute",   "Mute (7): click a note to mute / unmute it", "M" },
        { ToolZoom,   "##tzoom",  "#toolZoom",   "Zoom (6): click to zoom in on that point, Alt+click to zoom out", "Z" },
        { ToolErase,  "##terase", "#erase",      "Erase (5): click or drag over notes to delete them", "E" },
        { ToolGlue,   "##tglue",  "#toolGlue",   "Glue (4): click a note to join it to the next note of the same pitch\n(a selected note: joins the selected notes, pitch by pitch)", "G" },
        { ToolSplit,  "##tsplit", "#toolSplit",  "Split (3): click a note to cut it in two at the mouse\n(a selected note: every selected note at that position)", "X" },
        { ToolTrim,   "##ttrim",  "#toolTrim",   "Trim (2): click or drag over notes to cut their end at the mouse\n(Alt: cut their start)", "T" },
        { ToolSelect, "##tsel",   "#toolSelect", "Object Selection (1): click, Ctrl/Shift+click, drag a frame;\ndrag a note to move it, its edge to resize it, Ctrl+drag to copy", "S" },
    };
    for (const T& t : kTools)
    {
        // Losanges : l'outil Draw devient la baguette de Cubase (Drumstick)
        const bool stick = t.tool == ToolDraw && g_diamonds;
        const char* icon = stick ? "#toolDrumstick" : t.icon;
        const char* tip = stick ? "Drumstick: click to add a note (length: Snap of the sound),\ndrag to add one note per Snap step; on a note: move it" : t.tip;
        if (tb.Tool(t.id, icon, g_tool == t.tool, tip, t.fb)) { g_tool = t.tool; SaveTools(); }
    }
    endGroup();

    // Écoute des notes (Acoustic Feedback)
    if (tb.Tool("##midifb", "#feedback", g_feedback, "Acoustic Feedback: hear the notes you click, draw or move\n(through the track's instrument)", "F"))
    { g_feedback = !g_feedback; SaveTools(); }
    endGroup();
}

// =============================================================================================
void Draw(MediaItem* item, MediaItem_Take* take, ImVec2 a, ImVec2 b)
{
    LoadTools();
    midiprev::Poll();
    // Son cliqué dans la liste : écouté une fois le délai du double-clic passé sans second clic
    if (g_hearPending >= 0 && ImGui::GetTime() - g_hearPendingAt > ImGui::GetIO().MouseDoubleClickTime)
    {
        midiprev::PlayNote(GetMediaItem_Track(item), g_hearPending, 100);
        g_hearPending = -1;
    }
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    const ImGuiIO& io = ImGui::GetIO();
    MediaTrack* track = GetMediaItem_Track(item);
    auto hear = [&](int pitch, int vel) { if (g_feedback) midiprev::PlayNote(track, pitch, vel); };
    if (item != g_item)
    {
        g_item = item; g_fit = true; g_velEdits.clear(); g_velPaint = false; g_drag = DragNone; g_dragCopy = false;
    }
    g_take = take;
    // MIDI Map de la piste (Inspector) : liste des sons (noms, Snap, mute) à la place du clavier
    const drum::Settings dst = drum::Get(track);
    const bool listMode = dst.drum;
    if (listMode != g_wasDrum) { g_wasDrum = listMode; g_fit = true; g_drag = DragNone; g_drumPaint.clear(); }
    for (int p = 0; p < 128; ++p) g_qnByPitch[p] = (listMode && dst.q[p] >= 0 && dst.q[p] < kQCount) ? kQ[dst.q[p]].qn : 0.0;
    if (g_laneFrac < 0.f)
    {
        const char* v = GetExtState("rvfStudio", "midi_vel_h");
        g_laneFrac = (v && *v) ? std::clamp((float)std::atof(v), 0.1f, 0.7f) : 0.28f;
    }

    // --- Disposition --------------------------------------------------------------------------
    // Colonne de gauche : liste des sons (MIDI Map) ou clavier ; 120 px pour le clavier, la place du champ
    // Map en bas à gauche (comme Cubase)
    const float kbW = std::floor((listMode ? 236.f : 120.f) * s), rulerH = std::floor(fs + 9.f * s), sbH = std::floor(10.f * s), splitH = std::floor(5.f * s);
    const float x0 = a.x + kbW, x1 = b.x - 4.f * s;
    const float rulerY0 = a.y, rulerY1 = rulerY0 + rulerH;
    const float noteY0 = rulerY1, bottomY = b.y - sbH - 4.f * s;
    const float avail = bottomY - noteY0;
    if (x1 - x0 < 60.f * s || avail < 90.f * s) return;
    const float laneH = std::floor(std::clamp(g_laneFrac * avail, 36.f * s, avail - 50.f * s));
    const float noteY1 = bottomY - laneH - splitH, laneY0 = noteY1 + splitH, laneY1 = bottomY;
    const float gridH = noteY1 - noteY0;

    const double ipos = GetMediaItemInfo_Value(item, "D_POSITION");
    const double ilen = std::max(1e-6, GetMediaItemInfo_Value(item, "D_LENGTH"));
    std::vector<Note> notes = ReadNotes(take);

    // --- Rangées ------------------------------------------------------------------------------------
    // Aigu en haut. Sans MIDI Map : 128 rangées (clavier). Avec une MIDI Map : liste des sons, toutes les
    // notes ou seulement les sons nommés (une note présente garde toujours sa rangée).
    bool pitchUsed[128] = {};
    for (const Note& n : notes) if (n.pitch >= 0 && n.pitch < 128) pitchUsed[n.pitch] = true;
    std::vector<std::string> drumNames;
    std::vector<int> rows;
    int rowOf[128];
    std::fill(std::begin(rowOf), std::end(rowOf), -1);
    if (listMode)
    {
        drumNames.resize(128);
        for (int p = 0; p < 128; ++p) drumNames[(size_t)p] = drum::Name(track, p, dst.gm);
        for (int p = 127; p >= 0; --p) if (!dst.namedOnly || pitchUsed[p] || !drumNames[(size_t)p].empty()) rows.push_back(p);
        if (rows.empty()) for (int p = 127; p >= 0; --p) rows.push_back(p);
    }
    else for (int p = 127; p >= 0; --p) rows.push_back(p);
    const int nRows = (int)rows.size();
    for (int r = 0; r < nRows; ++r) rowOf[rows[(size_t)r]] = r;

    // --- Cadrage (nouvel item) ------------------------------------------------------------------
    if (g_fit)
    {
        g_pps = (x1 - x0) / (ilen * 1.04);
        g_start = ipos - ilen * 0.02;
        int lo = 127, hi = 0;
        for (const Note& n : notes) { lo = std::min(lo, n.pitch); hi = std::max(hi, n.pitch); }
        if (listMode)
        {
            // Rangées de Cubase : hautes, la note la plus aiguë en haut (sans note : les sons GM courants)
            g_rowH = std::floor(19.f * s);
            const int topP = notes.empty() ? 51 : hi;
            int first = nRows - 1;
            for (int r = 0; r < nRows; ++r) if (rows[(size_t)r] <= topP) { first = r; break; }
            g_topRow = (float)std::max(0, first - 1);
        }
        else
        {
            if (notes.empty()) { lo = 55; hi = 77; }
            const int span = std::max(24, hi - lo + 7);
            g_rowH = std::clamp(gridH / span, 6.f * s, 18.f * s);
            g_topRow = (rowOf[hi] + rowOf[lo] + 1) * 0.5f - gridH / g_rowH * 0.5f;
        }
        g_fit = false;
    }
    const double rangeT0 = ipos - ilen * 0.25, rangeT1 = ipos + ilen * 1.25;
    auto clampView = [&] {
        g_pps = std::clamp(g_pps, (double)(x1 - x0) / (rangeT1 - rangeT0), 400000.0);
        const double viewLen = (x1 - x0) / g_pps;
        g_start = std::clamp(g_start, rangeT0, std::max(rangeT0, rangeT1 - viewLen));
        g_rowH = std::clamp(g_rowH, 3.f * s, 40.f * s);
        const float visRows = gridH / g_rowH;
        g_topRow = std::clamp(g_topRow, 0.f, std::max(0.f, (float)nRows - visRows));
    };
    clampView();
    auto X = [&](double t) { return x0 + (float)((t - g_start) * g_pps); };
    auto T = [&](float x) { return g_start + (x - x0) / g_pps; };
    auto RowTop = [&](int p) { return (p < 0 || p > 127 || rowOf[p] < 0) ? -1e6f : noteY0 + ((float)rowOf[p] - g_topRow) * g_rowH; };
    auto RowAt = [&](float y) { return g_topRow + (y - noteY0) / g_rowH; };   // rangée (fractionnaire) sous y
    auto PitchAt = [&](float y) { return rows[(size_t)std::clamp((int)std::floor(RowAt(y)), 0, nRows - 1)]; };
    // Décalage vertical d'un glisser : demi-tons (Key Editor) ou rangées (Drum)
    auto shiftPitch = [&](int p, int d) {
        if (!listMode) return std::clamp(p + d, 0, 127);
        return rowOf[p] < 0 ? p : rows[(size_t)std::clamp(rowOf[p] + d, 0, nRows - 1)];
    };

    // Molette : verticale (comme Cubase), Maj = horizontale, Ctrl = zoom horizontal, Alt = zoom vertical
    auto wheel = [&] {
        const float mx = io.MousePos.x, my = io.MousePos.y;
        if (io.MouseWheel != 0.f)
        {
            if (io.KeyCtrl)
            {
                const double tm = T(mx);
                g_pps *= std::pow(1.25, (double)io.MouseWheel);
                clampView();
                g_start = tm - (mx - x0) / g_pps;
            }
            else if (io.KeyAlt)
            {
                const float rm = RowAt(my);
                g_rowH *= std::pow(1.15f, io.MouseWheel);
                clampView();
                g_topRow = rm - (my - noteY0) / g_rowH;
            }
            else if (io.KeyShift) g_start -= io.MouseWheel * (x1 - x0) * 0.1 / g_pps;
            else g_topRow -= io.MouseWheel * 3.f;
            clampView();
        }
        if (io.MouseWheelH != 0.f) { g_start += io.MouseWheelH * (x1 - x0) * 0.1 / g_pps; clampView(); }
    };

    // --- Grille d'aimantation -------------------------------------------------------------------
    const double gridQN = kQ[g_qIdx].qn;
    // Éditeur Drum : chaque son a son Q (colonne Snap de la liste), sinon le Q de l'éditeur
    auto qnOf = [&](int p) { return (p >= 0 && p < 128 && g_qnByPitch[p] > 0.0) ? g_qnByPitch[p] : gridQN; };
    auto snapQ = [&](double t, int mode, double qnStep) {   // mode : 0 = au plus près, -1 = vers le bas, +1 = vers le haut
        if (!g_snap) return t;
        const double q = TimeMap2_timeToQN(nullptr, t) / qnStep;
        const double r = mode < 0 ? std::floor(q + 1e-9) : mode > 0 ? std::ceil(q - 1e-9) : std::round(q);
        return TimeMap2_QNToTime(nullptr, r * qnStep);
    };
    auto snapWith = [&](double t, int mode) { return snapQ(t, mode, gridQN); };
    auto gridLenQ = [&](double t, double qnStep) { return TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, t) + qnStep) - t; };

    // Rectangle d'une note (pour le dessin et la souris). Show Note Length Off : losange sans durée, centré
    // sur le début de la note (comme le Drum Editor de Cubase) ; le rectangle est alors celui qui l'entoure.
    const bool diamonds = g_diamonds;
    auto noteRect = [&](double t0, double t1, int p, ImVec2& r0, ImVec2& r1) {
        if (diamonds)
        {
            const float cy = RowTop(p) + g_rowH * 0.5f, hw = std::max(3.f * s, std::min(g_rowH * 0.5f - 1.f, 9.f * s));
            const float cx = std::floor(X(t0)) + 0.5f;
            r0 = ImVec2(cx - hw, cy - hw);
            r1 = ImVec2(cx + hw, cy + hw);
            return;
        }
        r0 = ImVec2(X(t0), std::floor(RowTop(p)) + 1.f);
        r1 = ImVec2(std::max(r0.x + 3.f * s, X(t1)), std::max(r0.y + 1.f, std::floor(RowTop(p) + g_rowH) - 1.f));
    };
    // Dessin d'une note : rectangle arrondi, ou losange (éditeur Drum)
    auto drawNote = [&](ImDrawList* dl, ImVec2 r0, ImVec2 r1, ImU32 fill, ImU32 border) {
        if (diamonds)
        {
            const ImVec2 c((r0.x + r1.x) * 0.5f, (r0.y + r1.y) * 0.5f);
            const ImVec2 t(c.x, r0.y), r(r1.x, c.y), bt(c.x, r1.y), l(r0.x, c.y);
            if (fill) dl->AddQuadFilled(t, r, bt, l, fill);
            if (border) dl->AddQuad(t, r, bt, l, border, 1.2f * s);
            return;
        }
        if (fill) dl->AddRectFilled(r0, r1, fill, 1.5f * s);
        if (border) dl->AddRect(r0, r1, border, 1.5f * s);
    };

    // --- Règle : clic = curseur -------------------------------------------------------------------
    ImGui::SetCursorScreenPos(ImVec2(x0, rulerY0));
    ImGui::InvisibleButton("##midiruler", ImVec2(x1 - x0, rulerH));
    if (ImGui::IsItemHovered()) wheel();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) SetEditCurPos(std::max(0.0, snapWith(T(io.MousePos.x), 0)), false, false);   // aimanté si Snap

    // --- Grille : outils ----------------------------------------------------------------------------
    ImGui::SetCursorScreenPos(ImVec2(x0, noteY0));
    ImGui::InvisibleButton("##midigrid", ImVec2(x1 - x0, gridH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool gridHov = ImGui::IsItemHovered(), gridAct = ImGui::IsItemActive();
    if (gridHov) wheel();
    if (gridHov && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) g_midDrag = true;
    if (g_midDrag)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) g_midDrag = false;
        else
        {
            if (io.MouseDelta.x != 0.f) g_start -= io.MouseDelta.x / g_pps;
            if (io.MouseDelta.y != 0.f) g_topRow -= io.MouseDelta.y / g_rowH;
            clampView();
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    const double mT = T(io.MousePos.x);
    const int mP = PitchAt(io.MousePos.y);

    // Note sous la souris (la plus haute dans l'ordre de dessin) et bord saisi
    int hit = -1;
    int hitEdge = 0;   // 0 = corps, -1 = bord gauche, +1 = bord droit
    if (gridHov || gridAct)
        for (int i = (int)notes.size() - 1; i >= 0; --i)
        {
            ImVec2 r0, r1;
            noteRect(notes[(size_t)i].t0, notes[(size_t)i].t1, notes[(size_t)i].pitch, r0, r1);
            if (io.MousePos.x < r0.x - 1.f || io.MousePos.x > r1.x + 1.f || io.MousePos.y < r0.y - 1.f || io.MousePos.y > r1.y + 1.f) continue;
            if (diamonds)   // losange : |dx| + |dy| <= demi-largeur (pas le carré qui l'entoure)
            {
                const float hw = (r1.x - r0.x) * 0.5f + 1.f;
                if (std::fabs(io.MousePos.x - (r0.x + r1.x) * 0.5f) + std::fabs(io.MousePos.y - (r0.y + r1.y) * 0.5f) > hw) continue;
            }
            hit = i;
            if (!diamonds && r1.x - r0.x > 10.f * s)
            {
                if (r1.x - io.MousePos.x <= 5.f * s) hitEdge = 1;
                else if (io.MousePos.x - r0.x <= 3.f * s) hitEdge = -1;
            }
            break;
        }

    // Curseur de la souris selon l'outil
    if (gridHov && g_drag == DragNone && !g_midDrag)
    {
        // Flèche, ou crayon sur une note existante : déplacer / redimensionner
        if ((g_tool == ToolSelect || g_tool == ToolDraw || g_tool == ToolLine) && hit >= 0) ImGui::SetMouseCursor(hitEdge != 0 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        const char* icon = g_tool == ToolErase ? "#erase" : g_tool == ToolTrim ? "#toolTrim" : g_tool == ToolSplit ? "#toolSplit" : g_tool == ToolGlue ? "#toolGlue" : g_tool == ToolZoom ? "#toolZoom" : nullptr;
        if (g_tool == ToolDraw && hit < 0) PencilCursor(io.MousePos, diamonds);
        if (icon) ui::ExternalIcon(ImGui::GetForegroundDrawList(), ImVec2(io.MousePos.x + 12.f * s, io.MousePos.y - 10.f * s), col::Text, icon, 0.8f);
    }
    if (g_drag == DragMove) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (g_drag == DragDraw) PencilCursor(io.MousePos, diamonds);
    if (g_drag == DragResizeL || g_drag == DragResizeR) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

    // Appui
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
    {
        g_dragCopy = false;   // remis à chaque appui (l'aperçu du geste fini le garde une frame)
        g_ctrlIdx = -1;
        g_dragStartT = mT;
        g_dragStartP = mP;
        g_dt = 0.0;
        g_dp = 0;
        // Crayon sur une note, ou outil Line (fait pour la lane) : comme la flèche
        switch (((g_tool == ToolDraw && hit >= 0) || g_tool == ToolLine) ? (int)ToolSelect : g_tool)
        {
        case ToolSelect:
            if (hit >= 0)
            {
                const Note& n = notes[(size_t)hit];
                // Ctrl+glisser : copie de la sélection (et de la note saisie), comme dans REAPER ; Ctrl+clic
                // sans bouger : ajouter / retirer la note de la sélection (au relâchement)
                if (io.KeyCtrl && hitEdge == 0)
                {
                    g_moveSet.clear();
                    for (const Note& o : notes) if (o.sel) g_moveSet.push_back(o.idx);
                    if (!n.sel) g_moveSet.push_back(n.idx);
                    g_dragCopy = true;
                    g_ctrlIdx = n.idx;
                    g_ctrlSel = !n.sel;
                    if (listMode) g_drumSel = n.pitch;
                    g_dragNoteT0 = n.t0;
                    g_dragNoteT1 = n.t1;
                    g_drag = DragMove;
                    g_hearPitch = n.pitch;
                    g_hearVel = n.vel;
                    break;
                }
                if (io.KeyCtrl)   // Ctrl+clic sur un bord : ajouter / retirer de la sélection
                {
                    PostSelection(take, { { n.idx, !n.sel } });
                    break;
                }
                g_moveSet.clear();
                if (n.sel) { for (const Note& o : notes) if (o.sel) g_moveSet.push_back(o.idx); }
                else
                {
                    std::vector<std::pair<int, bool>> sel;
                    if (io.KeyShift) { for (const Note& o : notes) if (o.sel) g_moveSet.push_back(o.idx); }
                    else for (const Note& o : notes) if (o.sel) sel.push_back({ o.idx, false });
                    sel.push_back({ n.idx, true });
                    g_moveSet.push_back(n.idx);
                    PostSelection(take, sel);
                }
                if (listMode) g_drumSel = n.pitch;   // Drum : la rangée du son suit la note cliquée
                g_dragNoteT0 = n.t0;
                g_dragNoteT1 = n.t1;
                g_drag = hitEdge > 0 ? DragResizeR : hitEdge < 0 ? DragResizeL : DragMove;
                g_hearPitch = n.pitch;
                g_hearVel = n.vel;
                hear(n.pitch, n.vel);
            }
            else
            {
                g_drag = DragMarquee;
                g_marq0 = io.MousePos;
                g_marqAdd = io.KeyCtrl || io.KeyShift;
            }
            break;
        case ToolDraw:   // dans le vide (sur une note : traité comme la flèche, jamais d'effacement)
            if (diamonds)
            {
                // Baguette de Cubase : dans le vide = poser des notes sur la rangée, au Q du son, en
                // glissant (sur une note : traité comme la flèche, l'effacement reste à la gomme)
                g_drag = DragDraw;
                g_newPitch = mP;
                g_drumPaint.assign(1, snapQ(mT, 0, qnOf(mP)));
                g_drumSel = mP;
                hear(mP, 100);
                break;
            }
            g_drag = DragDraw;
            g_newT0 = snapQ(mT, -1, qnOf(mP));   // MIDI Map : Q du son
            g_newT1 = g_newT0 + gridLenQ(g_newT0, qnOf(mP));
            g_newPitch = mP;
            if (listMode) g_drumSel = mP;
            hear(mP, 100);
            break;
        case ToolSplit:
            if (hit >= 0)
            {
                // Note cliquée (si elle est sélectionnée : toutes les notes sélectionnées qui passent là)
                const Note& hn = notes[(size_t)hit];
                const double t = g_snap ? snapWith(mT, 0) : mT, minLen = 0.005;
                std::vector<int> idx;
                for (const Note& n : notes)
                    if ((n.idx == hn.idx || (hn.sel && n.sel)) && t > n.t0 + minLen && t < n.t1 - minLen) idx.push_back(n.idx);
                if (!idx.empty())
                    deferred::Post([take, idx, t] {
                        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                        const double sp = MIDI_GetPPQPosFromProjTime(take, t);
                        const bool noSort = true;
                        for (const int i : idx)
                        {
                            bool sel = false, muted = false;
                            double s0 = 0.0, e0 = 0.0;
                            int chan = 0, pitch = 0, vel = 0;
                            if (!MIDI_GetNote(take, i, &sel, &muted, &s0, &e0, &chan, &pitch, &vel)) continue;
                            double ne = sp;
                            MIDI_SetNote(take, i, nullptr, nullptr, nullptr, &ne, nullptr, nullptr, nullptr, &noSort);   // 1re moitié
                            MIDI_InsertNote(take, sel, muted, sp, e0, chan, pitch, vel, &noSort);                      // 2e moitié
                        }
                        MIDI_Sort(take);
                        trk::UndoPoint("rvfCubaseLayout: split MIDI notes", 4);
                    });
            }
            break;
        case ToolGlue:
            if (hit >= 0)
            {
                // Groupes de notes à coller, par hauteur : la note cliquée + la suivante de même hauteur,
                // ou (note sélectionnée) toutes les notes sélectionnées
                const Note& hn = notes[(size_t)hit];
                std::vector<Note> pick;
                if (hn.sel) { for (const Note& n : notes) if (n.sel) pick.push_back(n); }
                else
                {
                    pick.push_back(hn);
                    const Note* next = nullptr;
                    for (const Note& n : notes)
                        if (n.idx != hn.idx && n.pitch == hn.pitch && n.t0 >= hn.t0 && (!next || n.t0 < next->t0)) next = &n;
                    if (next) pick.push_back(*next);
                }
                struct Glue { int keep; double end; std::vector<int> drop; };
                std::vector<Glue> glues;
                for (int p = 0; p < 128; ++p)
                {
                    std::vector<Note> g;
                    for (const Note& n : pick) if (n.pitch == p) g.push_back(n);
                    if (g.size() < 2) continue;
                    std::sort(g.begin(), g.end(), [](const Note& x, const Note& y) { return x.t0 < y.t0; });
                    Glue gl{ g[0].idx, g[0].t1, {} };
                    for (size_t i = 1; i < g.size(); ++i) { gl.end = std::max(gl.end, g[i].t1); gl.drop.push_back(g[i].idx); }
                    glues.push_back(gl);
                }
                if (!glues.empty())
                    deferred::Post([take, glues] {
                        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                        const bool noSort = true;
                        std::vector<int> drop;
                        for (const Glue& g : glues)
                        {
                            double ep = MIDI_GetPPQPosFromProjTime(take, g.end);
                            MIDI_SetNote(take, g.keep, nullptr, nullptr, nullptr, &ep, nullptr, nullptr, nullptr, &noSort);
                            drop.insert(drop.end(), g.drop.begin(), g.drop.end());
                        }
                        std::sort(drop.begin(), drop.end(), std::greater<int>());   // de la fin : index valables
                        for (const int i : drop) MIDI_DeleteNote(take, i);
                        MIDI_Sort(take);
                        trk::UndoPoint("rvfCubaseLayout: glue MIDI notes", 4);
                    });
            }
            break;
        case ToolTrim:
            g_drag = DragTrim;
            g_trimEdits.clear();
            g_trimStart = io.KeyAlt;
            break;
        case ToolErase:
            g_drag = DragErase;
            g_eraseSet.clear();
            if (hit >= 0) g_eraseSet.push_back(notes[(size_t)hit].idx);
            break;
        case ToolZoom:
        {
            // Zoom horizontal autour du point cliqué (Alt : dézoom), comme l'outil Zoom de Cubase
            const double k = io.KeyAlt ? 0.5 : 2.0;
            const double tm = T(io.MousePos.x);
            g_pps *= k;
            g_start = tm - (io.MousePos.x - x0) / g_pps;
            clampView();
            break;
        }
        case ToolMute:
            if (hit >= 0)
            {
                const int idx = notes[(size_t)hit].idx;
                const bool m = !notes[(size_t)hit].muted;
                deferred::Post([take, idx, m] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    bool v = m;
                    const bool noSort = true;
                    MIDI_SetNote(take, idx, nullptr, &v, nullptr, nullptr, nullptr, nullptr, nullptr, &noSort);
                    MIDI_Sort(take);
                    trk::UndoPoint("rvfCubaseLayout: mute MIDI note", 4);
                });
            }
            break;
        }
    }

    // Glisser
    if (g_drag != DragNone && gridAct)
    {
        switch (g_drag)
        {
        case DragMove:
        {
            const double raw = g_dragNoteT0 + (mT - g_dragStartT);
            g_dt = (g_snap ? snapQ(raw, 0, qnOf(g_hearPitch)) : raw) - g_dragNoteT0;   // Drum : Q du son saisi
            // Key Editor : demi-tons ; Drum : rangées
            const int d = listMode ? rowOf[mP] - rowOf[g_dragStartP] : mP - g_dragStartP;
            if (d != g_dp) hear(shiftPitch(g_hearPitch, d), g_hearVel);
            g_dp = d;
            break;
        }
        case DragResizeR:
        {
            const double raw = g_dragNoteT1 + (mT - g_dragStartT);
            g_dt = (g_snap ? snapWith(raw, 0) : raw) - g_dragNoteT1;
            break;
        }
        case DragResizeL:
        {
            const double raw = g_dragNoteT0 + (mT - g_dragStartT);
            g_dt = (g_snap ? snapWith(raw, 0) : raw) - g_dragNoteT0;
            break;
        }
        case DragDraw:
            if (diamonds)   // baguette : une note par pas de Q sur la rangée, pas sur une note existante
            {
                const double t = snapQ(mT, 0, qnOf(g_newPitch));
                const double tol = std::max(1e-4, 3.0 * s / g_pps);
                bool taken = false;
                for (const double o : g_drumPaint) if (std::fabs(o - t) < tol) taken = true;
                for (const Note& n : notes) if (n.pitch == g_newPitch && std::fabs(n.t0 - t) < tol) taken = true;
                if (!taken) g_drumPaint.push_back(t);
                break;
            }
            g_newT1 = std::max(g_newT0 + gridLenQ(g_newT0, qnOf(g_newPitch)) * (g_snap ? 1.0 : 0.25), snapQ(mT, +1, qnOf(g_newPitch)));
            break;
        case DragErase:
            if (hit >= 0 && !Contains(g_eraseSet, notes[(size_t)hit].idx)) g_eraseSet.push_back(notes[(size_t)hit].idx);
            break;
        default: break;
        }
    }
    // Trim : chaque note sous la souris est coupée à la position de la souris (dès l'appui)
    if (g_drag == DragTrim && gridAct && hit >= 0)
    {
        const Note& n = notes[(size_t)hit];
        const double t = g_snap ? snapWith(mT, 0) : mT, minLen = 0.005;
        TrimEdit e{ n.idx, n.t0, n.t1 };
        if (g_trimStart) e.t0 = std::clamp(t, n.t0, n.t1 - minLen);
        else             e.t1 = std::clamp(t, n.t0 + minLen, n.t1);
        bool found = false;
        for (TrimEdit& o : g_trimEdits) if (o.idx == e.idx) { o = e; found = true; }
        if (!found) g_trimEdits.push_back(e);
    }

    // Relâchement : écriture dans REAPER (après la frame, avec annulation)
    if (g_drag != DragNone && !gridAct)
    {
        const double minLen = 0.005;
        switch (g_drag)
        {
        case DragMove:
        case DragResizeL:
        case DragResizeR:
            if (g_drag == DragMove && g_dragCopy)
            {
                if (g_dt != 0.0 || g_dp != 0)
                {
                    // Copies à la nouvelle place (sélectionnées), les originaux restent
                    double start = 1e300;
                    for (const Note& n : notes) if (Contains(g_moveSet, n.idx)) start = std::min(start, n.t0 + g_dt);
                    std::vector<ClipNote> clip;
                    for (const Note& n : notes)
                        if (Contains(g_moveSet, n.idx))
                            clip.push_back({ n.t0 + g_dt - start, n.t1 - n.t0, shiftPitch(n.pitch, g_dp), n.vel, n.chan, n.muted });
                    PostInsertNotes(take, clip, start, "rvfCubaseLayout: copy MIDI notes");
                }
                else if (g_ctrlIdx >= 0) PostSelection(take, { { g_ctrlIdx, g_ctrlSel } });
            }
            else if (g_dt != 0.0 || g_dp != 0)
            {
                std::vector<NoteWrite> w;
                for (const Note& n : notes)
                {
                    if (!Contains(g_moveSet, n.idx)) continue;
                    double t0 = n.t0, t1 = n.t1;
                    int p = n.pitch;
                    if (g_drag == DragMove) { t0 += g_dt; t1 += g_dt; p = shiftPitch(p, g_dp); }
                    else if (g_drag == DragResizeR) t1 = std::max(t0 + minLen, t1 + g_dt);
                    else t0 = std::min(t1 - minLen, t0 + g_dt);
                    w.push_back({ n.idx, t0, t1, p });
                }
                PostWrites(take, w, g_drag == DragMove ? "rvfCubaseLayout: move MIDI notes" : "rvfCubaseLayout: resize MIDI notes");
            }
            break;
        case DragMarquee:
        {
            const ImVec2 m0(std::min(g_marq0.x, io.MousePos.x), std::min(g_marq0.y, io.MousePos.y));
            const ImVec2 m1(std::max(g_marq0.x, io.MousePos.x), std::max(g_marq0.y, io.MousePos.y));
            const bool click = m1.x - m0.x < 3.f && m1.y - m0.y < 3.f;
            std::vector<std::pair<int, bool>> sel;
            for (const Note& n : notes)
            {
                ImVec2 r0, r1;
                noteRect(n.t0, n.t1, n.pitch, r0, r1);
                const bool in = !click && r1.x >= m0.x && r0.x <= m1.x && r1.y >= m0.y && r0.y <= m1.y;
                const bool want = in || (g_marqAdd && n.sel);
                if (want != n.sel) sel.push_back({ n.idx, want });
            }
            if (!sel.empty()) PostSelection(take, sel);
            if (click) SetEditCurPos(std::max(0.0, snapWith(g_dragStartT, 0)), false, false);   // clic dans le vide : curseur (aimanté si Snap)
            break;
        }
        case DragDraw:
            if (diamonds)
            {
                // Baguette : notes de la longueur du Q du son, à l'intérieur de l'item
                std::vector<std::pair<double, double>> add;
                const double qn = qnOf(g_newPitch);
                for (const double t : g_drumPaint)
                    if (t >= ipos - 1e-9 && t < ipos + ilen) add.push_back({ t, t + gridLenQ(t, qn) });
                const int pitch = g_newPitch;
                if (!add.empty())
                    deferred::Post([take, add, pitch] {
                        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                        const int chan = DefaultNoteChan(take);   // canal des notes de la prise, pas toujours 1
                        const bool noSort = true;
                        for (const auto& [t0, t1] : add)
                        {
                            const double sp = std::round(MIDI_GetPPQPosFromProjTime(take, t0));
                            double ep = std::round(MIDI_GetPPQPosFromProjTime(take, t1));
                            if (ep <= sp) ep = sp + 1.0;
                            MIDI_InsertNote(take, false, false, sp, ep, chan, pitch, 100, &noSort);
                        }
                        MIDI_Sort(take);
                        trk::UndoPoint("rvfCubaseLayout: draw drum notes", 4);
                    });
                break;
            }
        {
            const double t0 = g_newT0, t1 = g_newT1;
            const int pitch = g_newPitch;
            deferred::Post([take, t0, t1, pitch] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                const double sp = std::round(MIDI_GetPPQPosFromProjTime(take, t0));
                double ep = std::round(MIDI_GetPPQPosFromProjTime(take, t1));
                if (ep <= sp) ep = sp + 1.0;
                const bool noSort = false;
                const int chan = DefaultNoteChan(take);   // canal des notes de la prise, pas toujours 1
                MIDI_InsertNote(take, true, false, sp, ep, chan, pitch, 100, &noSort);
                trk::UndoPoint("rvfCubaseLayout: draw MIDI note", 4);
            });
            break;
        }
        case DragErase: PostDelete(take, g_eraseSet); break;   // liste gardée pour l'aperçu de cette frame
        case DragTrim:
        {
            std::vector<NoteWrite> w;
            for (const TrimEdit& e : g_trimEdits)
                for (const Note& n : notes)
                    if (n.idx == e.idx && (e.t0 != n.t0 || e.t1 != n.t1)) w.push_back({ n.idx, e.t0, e.t1, n.pitch });
            if (!w.empty()) PostWrites(take, w, "rvfCubaseLayout: trim MIDI notes");
            break;
        }
        default: break;
        }
        g_lastDrag = g_drag;
        g_lastDragFrame = ImGui::GetFrameCount();
        g_drag = DragNone;
    }
    // Geste affiché : en cours, ou terminé à cette frame (les données relues ne l'ont pas encore)
    const Drag shownDrag = g_drag != DragNone ? g_drag : (g_lastDragFrame == ImGui::GetFrameCount() ? g_lastDrag : DragNone);

    // Presse-papiers (Ctrl+C / X / V / D) et Ctrl+A (touches gardées par la fenêtre : LowerZoneView::WantsKey)
    if (io.KeyCtrl && !io.WantTextInput)
    {
        std::vector<const Note*> selN;
        for (const Note& n : notes) if (n.sel) selN.push_back(&n);
        double first = 1e300, last = -1e300;
        for (const Note* n : selN) { first = std::min(first, n->t0); last = std::max(last, n->t1); }
        auto copySel = [&] {
            g_clip.clear();
            for (const Note* n : selN) g_clip.push_back({ n->t0 - first, n->t1 - n->t0, n->pitch, n->vel, n->chan, n->muted });
        };
        if (ImGui::IsKeyPressed(ImGuiKey_C, false) && !selN.empty()) copySel();
        if (ImGui::IsKeyPressed(ImGuiKey_X, false) && !selN.empty())
        {
            copySel();
            std::vector<int> del;
            for (const Note* n : selN) del.push_back(n->idx);
            PostDelete(take, del);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_V, false) && !g_clip.empty())   // au curseur d'édition
            PostInsertNotes(take, g_clip, g_snap ? snapWith(GetCursorPosition(), 0) : GetCursorPosition(), "rvfCubaseLayout: paste MIDI notes");
        if (ImGui::IsKeyPressed(ImGuiKey_D, false) && !selN.empty())     // juste après la sélection
        {
            std::vector<ClipNote> dup;
            for (const Note* n : selN) dup.push_back({ n->t0 - first, n->t1 - n->t0, n->pitch, n->vel, n->chan, n->muted });
            const double start = g_snap ? std::max(last, snapWith(last, +1)) : last;
            PostInsertNotes(take, dup, start, "rvfCubaseLayout: duplicate MIDI notes");
        }
        if (ImGui::IsKeyPressed(ImGuiKey_A, false))
        {
            std::vector<std::pair<int, bool>> sel;
            for (const Note& n : notes) if (!n.sel) sel.push_back({ n.idx, true });
            PostSelection(take, sel);
        }
    }

    // Suppr / Retour arrière (gardées par la fenêtre, voir LowerZoneView::WantsKey) : notes sélectionnées
    if (!io.WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
    {
        std::vector<int> del;
        for (const Note& n : notes) if (n.sel) del.push_back(n.idx);
        PostDelete(take, del);
    }

    // Clavier : molette aussi (défilement vertical) ; survol = nom + numéro de la note
    ImGui::SetCursorScreenPos(ImVec2(a.x, noteY0));
    ImGui::InvisibleButton("##midikeys", ImVec2(kbW, gridH));
    const bool keysHov = ImGui::IsItemHovered();
    if (keysHov) wheel();
    const int hoverPitch = keysHov ? PitchAt(io.MousePos.y) : -1;
    if (!listMode && keysHov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) midiprev::PlayNote(track, hoverPitch, 100);   // toujours (clavier)

    const float ix0 = X(ipos), ix1 = X(ipos + ilen);
    const int rFirst = std::max(0, (int)std::floor(g_topRow));                      // rangées visibles
    const int rLast = std::min(nRows - 1, (int)std::floor(RowAt(noteY1)));

    // --- Grille : rangées (touches noires plus sombres), lignes d'octave ------------------------
    DL()->PushClipRect(ImVec2(x0, noteY0), ImVec2(x1, noteY1), true);
    for (int r = rFirst; r <= rLast; ++r)
    {
        const int p = rows[(size_t)r];
        const float y0r = RowTop(p), y1r = y0r + g_rowH;
        if (listMode)   // Drum : rangées unies, son sélectionné plus clair (comme Cubase)
        {
            ImU32 rc = p == g_drumSel ? IM_COL32(0x4E, 0x4F, 0x52, 255) : IM_COL32(0x33, 0x34, 0x36, 255);
            if (p == hoverPitch || (gridHov && p == mP && g_tool == ToolDraw)) rc = Mix(rc, IM_COL32(0x59, 0xB9, 0xFF, 255), 0.10f);
            DL()->AddRectFilled(ImVec2(x0, y0r), ImVec2(x1, y1r), rc);
            DL()->AddLine(ImVec2(x0, std::floor(y1r) - 0.5f), ImVec2(x1, std::floor(y1r) - 0.5f), IM_COL32(0x26, 0x27, 0x29, 255), 1.f);
            continue;
        }
        ImU32 rc = IsBlack(p) ? IM_COL32(0x37, 0x38, 0x3A, 255) : IM_COL32(0x41, 0x42, 0x44, 255);
        if (p == hoverPitch || (gridHov && p == mP && g_tool == ToolDraw)) rc = Mix(rc, IM_COL32(0x59, 0xB9, 0xFF, 255), 0.10f);
        DL()->AddRectFilled(ImVec2(x0, y0r), ImVec2(x1, y1r), rc);
        const bool octave = p % 12 == 0;   // bas de chaque do : ligne plus marquée
        DL()->AddLine(ImVec2(x0, std::floor(y1r) - 0.5f), ImVec2(x1, std::floor(y1r) - 0.5f),
                      octave ? IM_COL32(0x60, 0x62, 0x65, 255) : IM_COL32(0x33, 0x34, 0x36, 255), 1.f);
    }
    if (ix0 > x0) DL()->AddRectFilled(ImVec2(x0, noteY0), ImVec2(std::min(x1, ix0), noteY1), IM_COL32(0, 0, 0, 80));
    if (ix1 < x1) DL()->AddRectFilled(ImVec2(std::max(x0, ix1), noteY0), ImVec2(x1, noteY1), IM_COL32(0, 0, 0, 80));
    DL()->PopClipRect();

    // --- Règle (mesures) + lignes de mesure / temps (grille et lane) -----------------------------
    DL()->AddRectFilled(ImVec2(a.x, rulerY0), ImVec2(b.x, rulerY1), col::RulerBg);
    DL()->PushClipRect(ImVec2(x0, rulerY0), ImVec2(x1, laneY1), true);
    {
        int measure = 0;
        TimeMap2_timeToBeats(nullptr, g_start, &measure, nullptr, nullptr, nullptr);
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
            for (int b2 = 0; b2 < mn; ++b2)
            {
                const double qb = mq0 + b2 * beatQN;
                if (b2 > 0 && beatW >= 10.f * s)
                {
                    const float bx = std::floor(X(TimeMap2_QNToTime(nullptr, qb)));
                    DL()->AddRectFilled(ImVec2(bx, noteY0), ImVec2(bx + 1.f, noteY1), IM_COL32(0x2C, 0x2D, 0x2F, 255));
                    DL()->AddRectFilled(ImVec2(bx, laneY0), ImVec2(bx + 1.f, laneY1), IM_COL32(255, 255, 255, 14));
                    DL()->AddRectFilled(ImVec2(bx, rulerY1 - 4.f * s), ImVec2(bx + 1.f, rulerY1), col::RulerText & 0x80FFFFFF);
                }
                if (beatW >= 48.f * s && !listMode)
                    for (int k = 1; k < 4; ++k)
                    {
                        const float sx = std::floor(X(TimeMap2_QNToTime(nullptr, qb + beatQN * k / 4.0)));
                        DL()->AddRectFilled(ImVec2(sx, noteY0), ImVec2(sx + 1.f, noteY1), IM_COL32(0x3A, 0x3B, 0x3D, 255));
                    }
            }
            // Éditeur Drum : la grille suit le Snap du son sélectionné (comme Cubase), sinon le Q de l'éditeur ;
            // lignes aux multiples du pas (ceux de l'aimantation), sauf sur les temps
            if (listMode)
            {
                const double qs = qnOf(g_drumSel);
                const double mEnd = mq0 + mn * beatQN;
                const float stepW = (float)((TimeMap2_QNToTime(nullptr, mq0 + qs) - t) * g_pps);
                if (qs > 0.0 && stepW >= 6.f * s)
                    for (double q = std::ceil(mq0 / qs - 1e-9) * qs; q < mEnd - 1e-9; q += qs)
                    {
                        const double inBeat = std::fmod(q - mq0, beatQN);
                        if (inBeat < 1e-6 || beatQN - inBeat < 1e-6) continue;   // temps / mesure : déjà tracés
                        const float sx = std::floor(X(TimeMap2_QNToTime(nullptr, q)));
                        DL()->AddRectFilled(ImVec2(sx, noteY0), ImVec2(sx + 1.f, noteY1), IM_COL32(0x3A, 0x3B, 0x3D, 255));
                    }
            }
            if (m % step == 0)
            {
                DL()->AddRectFilled(ImVec2(x, rulerY0 + 2.f * s), ImVec2(x + 1.f, rulerY1), col::RulerText);
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d", m + 1);
                DL()->AddText(ImVec2(x + 4.f * s, rulerY0 + (rulerH - fs) * 0.5f), col::RulerText, lbl);
            }
            else DL()->AddRectFilled(ImVec2(x, rulerY1 - 6.f * s), ImVec2(x + 1.f, rulerY1), col::RulerText & 0x80FFFFFF);
            DL()->AddRectFilled(ImVec2(x, noteY0), ImVec2(x + 1.f, noteY1), IM_COL32(0x22, 0x23, 0x25, 255));
            DL()->AddRectFilled(ImVec2(x, laneY0), ImVec2(x + 1.f, laneY1), IM_COL32(255, 255, 255, 26));
        }
    }
    DL()->PopClipRect();

    // --- Notes (avec l'aperçu du glisser en cours) -------------------------------------------------
    DL()->PushClipRect(ImVec2(x0, noteY0), ImVec2(x1, noteY1), true);
    const bool moving = shownDrag == DragMove || shownDrag == DragResizeL || shownDrag == DragResizeR;
    const float nameFs = std::floor(fs * 0.78f);   // nom des notes (discret)
    for (const Note& n : notes)
    {
        if (shownDrag == DragErase && Contains(g_eraseSet, n.idx)) continue;   // gomme : déjà retirée
        double t0 = n.t0, t1 = n.t1;
        if (shownDrag == DragTrim)   // aperçu du Trim
            for (const TrimEdit& e : g_trimEdits) if (e.idx == n.idx) { t0 = e.t0; t1 = e.t1; }
        int p = n.pitch;
        const bool mv = moving && Contains(g_moveSet, n.idx);
        if (mv)
        {
            ImVec2 g0, g1;   // fantôme à la position d'origine (copie : l'original reste entier)
            noteRect(n.t0, n.t1, n.pitch, g0, g1);
            if (g_dragCopy && shownDrag == DragMove)
                drawNote(DL(), g0, g1, n.muted ? IM_COL32(0x70, 0x70, 0x72, 255) : VelColor(EditedVel(n)), IM_COL32(0x18, 0x10, 0x12, 200));
            else drawNote(DL(), g0, g1, 0, IM_COL32(0xFF, 0xFF, 0xFF, 70));
            if (shownDrag == DragMove) { t0 += g_dt; t1 += g_dt; p = shiftPitch(p, g_dp); }
            else if (shownDrag == DragResizeR) t1 = std::max(t0 + 0.005, t1 + g_dt);
            else t0 = std::min(t1 - 0.005, t0 + g_dt);
        }
        if (rowOf[p] < rFirst || rowOf[p] > rLast) continue;
        ImVec2 r0, r1;
        noteRect(t0, t1, p, r0, r1);
        if (r1.x < x0 || r0.x > x1) continue;
        ImU32 c = n.muted ? IM_COL32(0x70, 0x70, 0x72, 255) : VelColor(EditedVel(n));
        drawNote(DL(), r0, r1, c, (n.sel || mv) ? IM_COL32(0xFF, 0xFF, 0xFF, 230) : IM_COL32(0x18, 0x10, 0x12, 200));
        // Nom de la note, discret, quand il tient dans la note (pas les losanges du Drum)
        if (!diamonds && r1.y - r0.y >= nameFs - 1.f)
        {
            char nn[8];
            hp::NoteName(p, nn, sizeof(nn));
            const ImVec2 ts = theme::Regular()->CalcTextSizeA(nameFs, FLT_MAX, 0.f, nn);
            if (r1.x - r0.x >= ts.x + 6.f * s)
            {
                const ImVec4 clip(r0.x, r0.y, r1.x - 1.f, r1.y);
                DL()->AddText(theme::Regular(), nameFs, ImVec2(r0.x + 3.f * s, std::floor((r0.y + r1.y - ts.y) * 0.5f)),
                              IM_COL32(255, 255, 255, 150), nn, nullptr, 0.f, &clip);
            }
        }
    }
    if (shownDrag == DragDraw && diamonds)   // baguette : notes en cours de pose
    {
        for (const double t : g_drumPaint)
        {
            ImVec2 r0, r1;
            noteRect(t, t + gridLenQ(t, qnOf(g_newPitch)), g_newPitch, r0, r1);
            drawNote(DL(), r0, r1, VelColor(100), IM_COL32(0xFF, 0xFF, 0xFF, 230));
        }
    }
    else if (shownDrag == DragDraw)   // note en cours de dessin
    {
        ImVec2 r0, r1;
        noteRect(g_newT0, g_newT1, g_newPitch, r0, r1);
        DL()->AddRectFilled(r0, r1, VelColor(100), 1.5f * s);
        DL()->AddRect(r0, r1, IM_COL32(0xFF, 0xFF, 0xFF, 230), 1.5f * s);
    }
    if (g_drag == DragMarquee)   // cadre de sélection
    {
        const ImVec2 m0(std::min(g_marq0.x, io.MousePos.x), std::min(g_marq0.y, io.MousePos.y));
        const ImVec2 m1(std::max(g_marq0.x, io.MousePos.x), std::max(g_marq0.y, io.MousePos.y));
        DL()->AddRectFilled(m0, m1, IM_COL32(0x59, 0xB9, 0xFF, 40));
        DL()->AddRect(m0, m1, IM_COL32(0x59, 0xB9, 0xFF, 200), 0.f, 0, 1.f);
    }
    DL()->PopClipRect();

    // --- Liste des sons (éditeur Drum, comme Cubase) : [M] Pitch | Instrument | Snap ---------------
    if (listMode)
    {
        const float mW = std::floor(20.f * s), pitchW = std::floor(44.f * s), snapW = std::floor(52.f * s);
        const float cM = a.x, cPitch = cM + mW, cName = cPitch + pitchW, cSnap = x0 - snapW;
        const ImU32 sepCol = IM_COL32(0x3A, 0x3B, 0x3E, 255);
        // En-tête, à la hauteur de la règle
        DL()->AddRectFilled(ImVec2(a.x, rulerY0), ImVec2(x0, rulerY1), IM_COL32(0x3C, 0x3D, 0x40, 255));
        const float hy = std::floor(rulerY0 + (rulerH - fs) * 0.5f);
        DL()->AddText(ImVec2(cM + 5.f * s, hy), col::TextDim, "M");
        DL()->AddText(ImVec2(cPitch + 5.f * s, hy), col::Text, "Pitch");
        DL()->AddText(ImVec2(cName + 5.f * s, hy), col::Text, "Instrument");
        DL()->AddText(ImVec2(cSnap + 5.f * s, hy), col::Text, "Snap");
        for (const float cx : { cPitch, cName, cSnap })
            DL()->AddLine(ImVec2(cx - 0.5f, rulerY0), ImVec2(cx - 0.5f, rulerY1), IM_COL32(0x26, 0x27, 0x29, 255), 1.f);

        // Son coupé : toutes ses notes de la prise sont muettes
        bool hasNote[128] = {}, allMuted[128];
        std::fill(std::begin(allMuted), std::end(allMuted), true);
        for (const Note& n : notes) { hasNote[n.pitch] = true; if (!n.muted) allMuted[n.pitch] = false; }

        DL()->PushClipRect(ImVec2(a.x, noteY0), ImVec2(x0, noteY1), true);
        DL()->AddRectFilled(ImVec2(a.x, noteY0), ImVec2(x0, noteY1), IM_COL32(0x24, 0x25, 0x27, 255));
        for (int r = rFirst; r <= rLast; ++r)
        {
            const int p = rows[(size_t)r];
            const float y0r = RowTop(p), y1r = y0r + g_rowH;
            const bool sel = p == g_drumSel, hov = p == hoverPitch;
            if (sel) DL()->AddRectFilled(ImVec2(a.x, y0r), ImVec2(x0, y1r), IM_COL32(0xD8, 0xD8, 0xDA, 255));
            else if (hov) DL()->AddRectFilled(ImVec2(a.x, y0r), ImVec2(x0, y1r), IM_COL32(0x32, 0x34, 0x38, 255));
            DL()->AddLine(ImVec2(a.x, std::floor(y1r) - 0.5f), ImVec2(x0, std::floor(y1r) - 0.5f), sepCol, 1.f);
            if (g_rowH < fs * 0.8f) continue;   // trop serré pour le texte
            const ImU32 tc = sel ? IM_COL32(0x1D, 0x1D, 0x1D, 255) : col::Text;
            const ImU32 dc = sel ? IM_COL32(0x50, 0x50, 0x52, 255) : col::TextDim;
            const float ty = std::floor((y0r + y1r - fs) * 0.5f);
            const bool muted = hasNote[p] && allMuted[p];
            if (muted)
            {
                const float k = std::min(g_rowH - 4.f * s, 14.f * s);
                const ImVec2 m0(cM + (mW - k) * 0.5f, (y0r + y1r - k) * 0.5f);
                DL()->AddRectFilled(m0, ImVec2(m0.x + k, m0.y + k), col::Mute, 2.f * s);
                const ImVec2 ts = ImGui::CalcTextSize("M");
                DL()->AddText(ImVec2(std::floor(m0.x + (k - ts.x) * 0.5f), ty), IM_COL32(0x10, 0x10, 0x10, 255), "M");
            }
            char nn[8];
            hp::NoteName(p, nn, sizeof(nn));
            DL()->AddText(ImVec2(cPitch + 5.f * s, ty), tc, nn);
            const ImVec4 clipName(cName, y0r, cSnap - 4.f * s, y1r);
            const std::string& name = drumNames[(size_t)p];
            if (p != g_renamePitch) DL()->AddText(theme::Regular(), fs, ImVec2(cName + 5.f * s, ty), muted ? dc : tc, name.c_str(), nullptr, 0.f, &clipName);
            // Snap : valeur Q de la barre par défaut (suit ses changements) ; valeur propre au son en orange
            const bool ownQ = dst.q[p] >= 0 && dst.q[p] < kQCount;
            const ImU32 qc = !ownQ ? tc : sel ? IM_COL32(0xA8, 0x58, 0x00, 255) : IM_COL32(0xF0, 0xA0, 0x30, 255);
            DL()->AddText(ImVec2(cSnap + 5.f * s, ty), qc, kQ[ownQ ? dst.q[p] : g_qIdx].label);
        }
        DL()->AddRectFilled(ImVec2(x0 - 1.f, noteY0), ImVec2(x0, noteY1), IM_COL32(0x10, 0x10, 0x11, 255));
        DL()->PopClipRect();

        // Souris : colonne M = couper / rétablir le son (notes de la prise) ; Snap = Q du son ;
        // ailleurs = sélectionner le son et l'écouter (double-clic : sélectionner toutes ses notes)
        if (keysHov && hoverPitch >= 0)
        {
            const float mx = io.MousePos.x;
            const int p = hoverPitch;
            if (mx < cPitch) ImGui::SetTooltip("%s", hasNote[p] ? (allMuted[p] ? "Unmute this sound (its notes in this item)" : "Mute this sound (its notes in this item)") : "Mute: no note of this sound in this item");
            else if (mx >= cSnap)
            {
                if (dst.q[p] >= 0) ImGui::SetTooltip("Snap of this sound: %s (own value, in orange)\nGrid of the pencil, of moves and of Quantize", kQ[dst.q[p]].label);
                else ImGui::SetTooltip("Snap of this sound: %s (default: the Q of the toolbar, follows it)\nClick to give this sound its own value", kQ[g_qIdx].label);
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                if (mx < cPitch)
                {
                    if (hasNote[p])
                    {
                        const bool m = !allMuted[p];
                        deferred::Post([take, p, m] {
                            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                            int n = 0;
                            MIDI_CountEvts(take, &n, nullptr, nullptr);
                            const bool noSort = true;
                            for (int k = 0; k < n; ++k)
                            {
                                int pitch = 0;
                                if (!MIDI_GetNote(take, k, nullptr, nullptr, nullptr, nullptr, nullptr, &pitch, nullptr) || pitch != p) continue;
                                bool v = m;
                                MIDI_SetNote(take, k, nullptr, &v, nullptr, nullptr, nullptr, nullptr, nullptr, &noSort);
                            }
                            MIDI_Sort(take);
                            trk::UndoPoint(m ? "rvfCubaseLayout: mute drum sound" : "rvfCubaseLayout: unmute drum sound", 4);
                        });
                    }
                }
                else if (mx >= cSnap) { g_drumQPitch = p; ImGui::OpenPopup("##drumq"); }
                else
                {
                    g_drumSel = p;                 // sélection tout de suite, écoute différée
                    g_hearPending = p;
                    g_hearPendingAt = ImGui::GetTime();
                }
            }
            if (mx >= cPitch && mx < cSnap && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) g_hearPending = -1;   // double-clic : pas d'écoute
            if (mx >= cPitch && mx < cName && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))   // Pitch : ses notes
            {
                std::vector<std::pair<int, bool>> sel;
                for (const Note& n : notes) if (n.sel != (n.pitch == p)) sel.push_back({ n.idx, n.pitch == p });
                PostSelection(take, sel);
            }
            if (mx >= cName && mx < cSnap && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))     // nom : le renommer
            {
                g_renamePitch = p;
                g_renameFocus = true;
                std::snprintf(g_renameBuf, sizeof(g_renameBuf), "%s", drumNames[(size_t)p].c_str());
            }
            if (mx >= cPitch && mx < cName) ImGui::SetTooltip("Double-click: select all the notes of this sound");
            else if (mx >= cName && mx < cSnap) ImGui::SetTooltip("Click: select and hear this sound\nDouble-click: rename it (note name of the track)");
        }

        // Renommer un son : saisie sur place ; Entrée / clic ailleurs = nom de note de la piste, Échap = annuler,
        // nom vide = plus de nom (GM Map : le nom GM revient)
        if (g_renamePitch >= 0)
        {
            const int rp = g_renamePitch;
            const int rr = rp < 128 ? rowOf[rp] : -1;
            if (rr < rFirst || rr > rLast) g_renamePitch = -1;   // rangée sortie de la vue : abandon
            else
            {
                const float fh = ImGui::GetFrameHeight();
                const float y0r = RowTop(rp);
                ImGui::SetCursorScreenPos(ImVec2(cName + 1.f * s, std::floor(y0r + std::max(0.f, (g_rowH - fh) * 0.5f))));
                ImGui::SetNextItemWidth(std::max(40.f * s, cSnap - cName - 4.f * s));
                if (g_renameFocus) { ImGui::SetKeyboardFocusHere(); g_renameFocus = false; }
                const bool enter = ImGui::InputText("##soundname", g_renameBuf, sizeof(g_renameBuf),
                                                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
                if (escape) g_renamePitch = -1;
                else if (enter || ImGui::IsItemDeactivatedAfterEdit())
                {
                    std::string name = g_renameBuf;
                    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
                    if (name != drumNames[(size_t)rp]) drum::SetName(track, rp, name);   // inchangé : rien (pas d'écriture du nom GM)
                    g_renamePitch = -1;
                }
                else if (ImGui::IsItemDeactivated()) g_renamePitch = -1;
            }
        }
        if (ImGui::BeginPopup("##drumq"))
        {
            const int p = g_drumQPitch;
            if (p >= 0 && p < 128)
            {
                char lbl[48];
                std::snprintf(lbl, sizeof(lbl), "Default: toolbar Q (%s)", kQ[g_qIdx].label);
                drum::Settings st = dst;
                if (ImGui::MenuItem(lbl, nullptr, st.q[p] < 0) && st.q[p] >= 0) { st.q[p] = -1; drum::Set(track, st, "rvfCubaseLayout: drum snap"); }
                ImGui::Separator();
                for (int i = 0; i < kQCount; ++i)
                    if (ImGui::MenuItem(kQ[i].label, nullptr, st.q[p] == i) && st.q[p] != i) { st.q[p] = (signed char)i; drum::Set(track, st, "rvfCubaseLayout: drum snap"); }
                ImGui::Separator();
                if (ImGui::MenuItem("Apply to all sounds"))
                {
                    const signed char v = st.q[p];
                    for (signed char& q : st.q) q = v;
                    drum::Set(track, st, "rvfCubaseLayout: drum snap");
                }
                if (ImGui::MenuItem("Reset all sounds to default"))
                {
                    for (signed char& q : st.q) q = -1;
                    drum::Set(track, st, "rvfCubaseLayout: drum snap");
                }
            }
            ImGui::EndPopup();
        }
    }
    else
    {
    // --- Clavier (comme Cubase) -----------------------------------------------------------------
    DL()->PushClipRect(ImVec2(a.x, noteY0), ImVec2(x0, noteY1), true);
    DL()->AddRectFilled(ImVec2(a.x, noteY0), ImVec2(x0, noteY1), IM_COL32(0xC8, 0xC8, 0xCA, 255));
    for (int r = rFirst; r <= rLast; ++r)
    {
        const int p = rows[(size_t)r];
        const float y0r = RowTop(p), y1r = y0r + g_rowH;
        const int k = p % 12;
        const bool hov = p == hoverPitch;
        if (hov && !IsBlack(p)) DL()->AddRectFilled(ImVec2(a.x, y0r), ImVec2(x0, y1r), IM_COL32(0xB4, 0xC8, 0xD6, 255));
        // Séparations des touches blanches : entre si / do et mi / fa (pas de touche noire entre elles)
        if (k == 0 || k == 5) DL()->AddLine(ImVec2(a.x, std::floor(y1r) - 0.5f), ImVec2(x0, std::floor(y1r) - 0.5f), IM_COL32(0x80, 0x80, 0x82, 255), 1.f);
        if (IsBlack(p))
        {
            DL()->AddRectFilled(ImVec2(a.x, y0r), ImVec2(a.x + kbW * 0.62f, y1r), hov ? IM_COL32(0x34, 0x48, 0x58, 255) : IM_COL32(0x1A, 0x1A, 0x1B, 255), 1.f * s);
            const float ym = std::floor((y0r + y1r) * 0.5f) + 0.5f;   // milieu : séparation des blanches voisines
            DL()->AddLine(ImVec2(a.x + kbW * 0.62f, ym), ImVec2(x0, ym), IM_COL32(0x80, 0x80, 0x82, 255), 1.f);
        }
        if (k == 0 && g_rowH >= fs * 0.55f && !hov)
        {
            char nn[8];
            hp::NoteName(p, nn, sizeof(nn));
            const ImVec2 ts = ImGui::CalcTextSize(nn);
            DL()->AddText(ImVec2(x0 - ts.x - 5.f * s, std::floor(y1r - ts.y - 1.f)), IM_COL32(0x30, 0x30, 0x32, 255), nn);
        }
    }
    DL()->AddRectFilled(ImVec2(x0 - 1.f, noteY0), ImVec2(x0, noteY1), IM_COL32(0x10, 0x10, 0x11, 255));
    DL()->PopClipRect();
    // Survol du clavier : nom (notation Cubase) et numéro MIDI 0..127, sur une étiquette
    if (hoverPitch >= 0)
    {
        char nn[8], lbl[24];
        hp::NoteName(hoverPitch, nn, sizeof(nn));
        std::snprintf(lbl, sizeof(lbl), "%s  %d", nn, hoverPitch);
        // Discret : petite police, fond sombre translucide, texte atténué, sans contour
        const float lfs = fs * 0.85f;
        const ImVec2 ts = theme::Regular()->CalcTextSizeA(lfs, FLT_MAX, 0.f, lbl);
        const float cy = RowTop(hoverPitch) + g_rowH * 0.5f;
        const ImVec2 l0(x0 + 3.f * s, std::floor(cy - ts.y * 0.5f - 1.f * s)), l1(l0.x + ts.x + 8.f * s, l0.y + ts.y + 2.f * s);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(l0, l1, IM_COL32(0x16, 0x16, 0x18, 150), 2.f * s);
        fg->AddText(theme::Regular(), lfs, ImVec2(l0.x + 4.f * s, l0.y + 1.f * s), col::TextDim, lbl);
    }
    }   // clavier

    // --- Séparation grille / lane (réglable) ------------------------------------------------------
    ImGui::SetCursorScreenPos(ImVec2(a.x, noteY1));
    ImGui::InvisibleButton("##midisplit", ImVec2(b.x - a.x, splitH));
    const bool splitHov = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (splitHov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActive() && io.MouseDelta.y != 0.f)
        g_laneFrac = std::clamp(g_laneFrac - io.MouseDelta.y / std::max(1.f, avail), 0.1f, 0.7f);
    if (ImGui::IsItemDeactivated())
    {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.3f", g_laneFrac);
        SetExtState("rvfStudio", "midi_vel_h", buf, true);
    }
    DL()->AddRectFilled(ImVec2(a.x, noteY1), ImVec2(b.x, laneY0), splitHov ? IM_COL32(0x5A, 0x5C, 0x60, 255) : IM_COL32(0x1C, 0x1D, 0x1F, 255));
    {
        const float cx = std::floor((x0 + x1) * 0.5f), cy = std::floor((noteY1 + laneY0) * 0.5f);
        for (int i = -2; i <= 2; ++i) DL()->AddRectFilled(ImVec2(cx + i * 4.f * s, cy), ImVec2(cx + i * 4.f * s + 2.f * s, cy + 1.f * s), IM_COL32(0x90, 0x92, 0x95, 255));
    }

    // --- Lanes du bas, empilées (Velocity, contrôleurs) ---------------------------------------------
    if (!g_laneLoaded)
    {
        g_laneLoaded = true;
        if (const char* v = GetExtState("rvfStudio", "midi_lanes"); v && *v)
        {
            const char* p = v;
            char* end = nullptr;
            for (long t = std::strtol(p, &end, 10); end != p && (int)g_lanes.size() < kMaxLanes; t = std::strtol(p, &end, 10))
            { g_lanes.push_back(std::clamp((int)t, -1, (int)kLaneProgram)); p = end; }
        }
        else if (const char* v1 = GetExtState("rvfStudio", "midi_lane"); v1 && *v1)   // ancienne clé : une lane
            g_lanes.push_back(std::clamp(std::atoi(v1), -1, (int)kLaneProgram));
        if (g_lanes.empty()) g_lanes.push_back(kLaneVelocity);
    }
    const int nLanes = (int)g_lanes.size();
    // Liste des sons (MIDI Map) : panneau Map / Rows en bas à gauche, comme le Drum Editor de Cubase ;
    // les libellés des lanes passent à sa droite
    const float mapW = listMode ? std::floor(120.f * s) : 0.f;
    const float lax = a.x + mapW;
    const float laneGap = std::floor(3.f * s);
    const float eachH = std::floor((laneY1 - laneY0 - laneGap * (nLanes - 1)) / nLanes);
    int removeLane = -1;
    bool addLane = false;
    for (int li = 0; li < nLanes; ++li)
    {
    ImGui::PushID(li);
    g_laneType = g_lanes[(size_t)li];
    const float lY0 = laneY0 + li * (eachH + laneGap), lY1 = li == nLanes - 1 ? laneY1 : lY0 + eachH;
    if (li > 0) DL()->AddRectFilled(ImVec2(a.x, lY0 - laneGap), ImVec2(b.x, lY0), IM_COL32(0x1C, 0x1D, 0x1F, 255));
    // --- Lane Velocity ----------------------------------------------------------------------------
    const float velTop = lY0 + 4.f * s, velBot = lY1 - 1.f;
    auto velY = [&](int v) { return velBot - (float)v / 127.f * (velBot - velTop); };
    auto velFromY = [&](float y) { return std::clamp((int)std::lround((velBot - y) / std::max(1.f, velBot - velTop) * 127.f), 1, 127); };
    const float barW = std::floor(5.f * s);
    DL()->AddRectFilled(ImVec2(x0, lY0), ImVec2(x1, lY1), IM_COL32(0x3A, 0x3B, 0x3D, 255));
    DL()->AddRectFilled(ImVec2(lax, lY0), ImVec2(x0 - 1.f, lY1), IM_COL32(0x2A, 0x2B, 0x2D, 255));
    // Libellé de la lane = menu du type de lane (comme Cubase)
    {
        char ln[48];
        LaneName(g_laneType, ln, sizeof(ln));
        const float lw = x0 - 1.f - lax, lh = std::floor(fs * 0.9f + 8.f * s);
        ImGui::SetCursorScreenPos(ImVec2(lax, lY0));
        if (ImGui::InvisibleButton("##lanemenu", ImVec2(std::max(1.f, lw), lh))) ImGui::OpenPopup("##lanetypes");
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Lane: %s (click to choose)", ln);
        if (hov) DL()->AddRectFilled(ImVec2(lax, lY0), ImVec2(lax + lw, lY0 + lh), IM_COL32(255, 255, 255, 18));
        const ImVec4 clip(lax + 2.f * s, lY0, lax + lw - 10.f * s, lY0 + lh);
        DL()->AddText(theme::Bold(), fs * 0.9f, ImVec2(lax + 4.f * s, lY0 + 3.f * s), col::Text, ln, nullptr, 0.f, &clip);
        const float tx = lax + lw - 7.f * s, ty = lY0 + lh * 0.5f;
        DL()->AddTriangleFilled(ImVec2(tx - 3.f * s, ty - 1.5f * s), ImVec2(tx + 3.f * s, ty - 1.5f * s), ImVec2(tx, ty + 2.f * s), col::TextDim);
        // − retire cette lane, + (dernière lane) en ajoute une, comme Cubase
        {
            const float bsz = std::floor(fs * 0.9f + 4.f * s);
            if (lY1 - lY0 >= 2.f * bsz + 6.f * s)
            {
                float bx = lax + 4.f * s;
                const float by = lY1 - bsz - 3.f * s;
                auto laneBtn = [&](const char* id, bool plusSign, const char* tip) {
                    ImGui::SetCursorScreenPos(ImVec2(bx, by));
                    const bool clicked = ImGui::InvisibleButton(id, ImVec2(bsz, bsz));
                    const bool hov = ImGui::IsItemHovered();
                    if (hov) ImGui::SetTooltip("%s", tip);
                    DL()->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bsz, by + bsz), hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x36, 0x37, 0x3A, 255), 2.f * s);
                    const float cx = bx + bsz * 0.5f, cy = by + bsz * 0.5f, k = bsz * 0.28f;
                    DL()->AddLine(ImVec2(cx - k, cy), ImVec2(cx + k, cy), col::Text, 1.5f * s);
                    if (plusSign) DL()->AddLine(ImVec2(cx, cy - k), ImVec2(cx, cy + k), col::Text, 1.5f * s);
                    bx += bsz + 3.f * s;
                    return clicked;
                };
                if (nLanes > 1 && laneBtn("##lanerm", false, "Remove this lane")) removeLane = li;
                if (li == nLanes - 1 && nLanes < kMaxLanes && laneBtn("##laneadd", true, "Add a controller lane")) addLane = true;
            }
        }
        if (ImGui::BeginPopup("##lanetypes"))
        {
            const std::vector<int> used = UsedLaneTypes(take);
            auto laneItem = [&](int type) {
                char nm[48];
                LaneName(type, nm, sizeof(nm));
                const bool has = type == kLaneVelocity ? !notes.empty() : std::find(used.begin(), used.end(), type) != used.end();
                char lbl[64];
                std::snprintf(lbl, sizeof(lbl), "%s%s", nm, has ? "   *" : "");   // * : la lane contient des données
                if (ImGui::MenuItem(lbl, nullptr, g_laneType == type))
                {
                    g_lanes[(size_t)li] = type;
                    SaveLanes();
                }
            };
            laneItem(kLaneVelocity);
            ImGui::Separator();
            laneItem(kLanePitch);
            laneItem(kLanePressure);
            ImGui::Separator();
            for (const int cc : { 1, 2, 4, 7, 8, 10, 11, 64 }) laneItem(cc);
            if (ImGui::BeginMenu("Other CC"))
            {
                for (int cc = 0; cc < 128; ++cc) laneItem(cc);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            laneItem(kLaneProgram);
            ImGui::EndPopup();
        }
    }

    if (g_laneType == kLaneVelocity)
    {
    ImGui::SetCursorScreenPos(ImVec2(x0, lY0));
    ImGui::InvisibleButton("##midivel", ImVec2(x1 - x0, lY1 - lY0), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool laneHov = ImGui::IsItemHovered();
    if (laneHov) wheel();
    // Bouton du milieu : faire glisser la vue, comme dans la grille (traité avec g_midDrag)
    if (laneHov && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) g_midDrag = true;
    const bool laneLeft = ImGui::IsMouseDown(ImGuiMouseButton_Left);   // les outils : bouton gauche seulement
    // Outil de sélection : haut de barre sous la souris (5 px), la barre sélectionnée d'abord
    int topHit = -1;
    if (g_tool == ToolSelect && (laneHov || ImGui::IsItemActive()) && !g_velPaint)
        for (int pass = 0; pass < 2 && topHit < 0; ++pass)
            for (int i = (int)notes.size() - 1; i >= 0; --i)
            {
                const Note& n = notes[(size_t)i];
                if (pass == 0 && !n.sel) continue;
                const float nx = std::floor(X(n.t0)), vy = std::floor(velY(n.vel));
                if (io.MousePos.x >= nx - 2.f * s && io.MousePos.x <= nx + barW + 2.f * s && std::fabs(io.MousePos.y - vy) <= 5.f * s)
                { topHit = i; break; }
            }
    if (ImGui::IsItemActivated() && laneLeft)
    {
        g_activeLane = li;
        g_velEdits.clear();
        g_velPrevX = io.MousePos.x;
        g_lineA = io.MousePos;
        if (g_tool == ToolSelect)
        {
            // Sélection : seulement en saisissant le haut d'une barre (pas de peinture par accident)
            if (topHit >= 0)
            {
                const Note& hn = notes[(size_t)topHit];
                g_scaleSet.clear();
                if (hn.sel) { for (const Note& n : notes) if (n.sel) g_scaleSet.push_back({ n.idx, n.vel }); }
                else g_scaleSet.push_back({ hn.idx, hn.vel });
                g_scaleOrig = std::max(1, hn.vel);
                g_velScale = g_velPaint = true;
            }
        }
        else if (g_tool != ToolZoom) g_velPaint = true;
    }
    if (g_velPaint && g_activeLane == li)
    {
        if (ImGui::IsItemActive() && g_velScale)
        {
            // Facteur pris sur la hauteur de la souris SANS borne : au-delà de 127 pour la barre saisie, les
            // autres notes sélectionnées continuent de monter (jusqu'à 127) ; vers le bas, jusqu'au minimum
            const double raw = std::max(0.0, (double)(velBot - io.MousePos.y) / std::max(1.f, velBot - velTop) * 127.0);
            const double f = raw / g_scaleOrig;
            g_velEdits.clear();
            for (const VelEdit& e : g_scaleSet)
                g_velEdits.push_back({ e.idx, std::clamp((int)std::lround(e.vel * f), 1, 127) });
        }
        else if (ImGui::IsItemActive() && g_tool == ToolLine)
        {
            // Line : vélocités des notes entre les deux bouts, sur la ligne (interpolation)
            g_velEdits.clear();
            const float xa = std::min(g_lineA.x, io.MousePos.x), xb = std::max(g_lineA.x, io.MousePos.x);
            for (const Note& n : notes)
            {
                const float nx = X(n.t0);
                if (nx < xa || nx > xb) continue;
                const float f = std::fabs(io.MousePos.x - g_lineA.x) < 1.f ? 1.f : (nx - g_lineA.x) / (io.MousePos.x - g_lineA.x);
                g_velEdits.push_back({ n.idx, velFromY(g_lineA.y + f * (io.MousePos.y - g_lineA.y)) });
            }
        }
        else if (ImGui::IsItemActive())
        {
            // Peinture : toutes les barres balayées depuis la frame précédente prennent la valeur sous la souris
            const float xa = std::min(g_velPrevX, io.MousePos.x) - barW * 0.5f, xb = std::max(g_velPrevX, io.MousePos.x) + barW * 0.5f;
            const int v = velFromY(io.MousePos.y);
            for (const Note& n : notes)
            {
                const float nx = X(n.t0);
                if (nx < xa || nx > xb) continue;
                bool found = false;
                for (VelEdit& e : g_velEdits) if (e.idx == n.idx) { e.vel = v; found = true; }
                if (!found) g_velEdits.push_back({ n.idx, v });
            }
            g_velPrevX = io.MousePos.x;
        }
        else
        {
            g_velPaint = false;
            g_velScale = false;
            if (!g_velEdits.empty())
            {
                std::vector<VelEdit> edits = g_velEdits;
                deferred::Post([take, edits] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    const bool noSort = true;
                    for (const VelEdit& e : edits) { int v = e.vel; MIDI_SetNote(take, e.idx, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &v, &noSort); }
                    MIDI_Sort(take);
                    trk::UndoPoint("rvfCubaseLayout: MIDI velocity", 4);
                });
            }
        }
    }
    else if (!g_velPaint && !g_velEdits.empty()) g_velEdits.clear();
    if (g_midDrag) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);   // défilement au bouton du milieu
    else if (laneHov || (g_velPaint && g_activeLane == li))
    {
        if (g_tool == ToolDraw) PencilCursor(io.MousePos);   // crayon : sculpter les valeurs
        else if (g_tool == ToolSelect) ImGui::SetMouseCursor((topHit >= 0 || g_velScale) ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_Arrow);
        else ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    DL()->PushClipRect(ImVec2(x0, lY0), ImVec2(x1, lY1), true);
    for (const int g : { 32, 64, 96 })
    {
        const float gy = std::floor(velY(g)) + 0.5f;
        DL()->AddLine(ImVec2(x0, gy), ImVec2(x1, gy), IM_COL32(255, 255, 255, g == 64 ? 30 : 16), 1.f);
    }
    for (const Note& n : notes)
    {
        const float nx = std::floor(X(n.t0));
        if (nx < x0 - barW || nx > x1 + barW) continue;
        const int v = EditedVel(n);
        const float vy = std::floor(velY(v));
        const ImU32 c = n.muted ? IM_COL32(0x70, 0x70, 0x72, 255) : VelColor(v);
        DL()->AddRectFilled(ImVec2(nx, vy), ImVec2(nx + barW, velBot), c);
        DL()->AddRect(ImVec2(nx, vy), ImVec2(nx + barW, velBot), n.sel ? IM_COL32(0xFF, 0xFF, 0xFF, 230) : IM_COL32(0x18, 0x10, 0x12, 200), 0.f);
    }
    if (g_velPaint && g_activeLane == li && g_tool == ToolLine)   // la ligne en cours
        DL()->AddLine(g_lineA, io.MousePos, IM_COL32(0xFF, 0xFF, 0xFF, 220), 1.5f * s);
    if (g_velScale && g_activeLane == li)   // valeur de la barre saisie (+ facteur appliqué au groupe)
    {
        const double raw = std::max(0.0, (double)(velBot - io.MousePos.y) / std::max(1.f, velBot - velTop) * 127.0);
        char vt[32];
        if (g_scaleSet.size() > 1)
            std::snprintf(vt, sizeof(vt), "%d  (%d %%)", std::clamp((int)std::lround(raw), 1, 127), (int)std::lround(raw / g_scaleOrig * 100.0));
        else
            std::snprintf(vt, sizeof(vt), "%d", std::clamp((int)std::lround(raw), 1, 127));
        ui::ValueBox(io.MousePos, vt);
    }
    else if ((laneHov || (g_velPaint && g_activeLane == li)) && (g_tool != ToolSelect || topHit >= 0))
    {
        char vt[16];
        std::snprintf(vt, sizeof(vt), "%d", topHit >= 0 ? notes[(size_t)topHit].vel : velFromY(io.MousePos.y));
        ui::ValueBox(io.MousePos, vt);
    }
    DL()->PopClipRect();

    }
    else
    {
        // --- Lane de contrôleur (CC, Pitchbend, Aftertouch, Program Change) ------------------------
        const bool pitch = g_laneType == kLanePitch;
        const int maxV = pitch ? 16383 : 127;
        auto ccY = [&](int v) { return velBot - (float)v / maxV * (velBot - velTop); };
        auto ccFromY = [&](float y) { return std::clamp((int)std::lround((velBot - y) / std::max(1.f, velBot - velTop) * maxV), 0, maxV); };
        const double stepQN = g_snap ? gridQN : 0.125;   // densité des points dessinés (grille, sinon 1/32)
        auto stepT = [&](double t) { return TimeMap2_QNToTime(nullptr, std::round(TimeMap2_timeToQN(nullptr, t) / stepQN) * stepQN); };
        const int laneChan = LaneChan(take, g_laneType);   // canal affiché et écrit par la lane
        const std::vector<Cc> ccs = ReadCCs(take, g_laneType, laneChan);

        ImGui::SetCursorScreenPos(ImVec2(x0, lY0));
        ImGui::InvisibleButton("##midicc", ImVec2(x1 - x0, lY1 - lY0), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
        const bool ccHov = ImGui::IsItemHovered(), ccAct = ImGui::IsItemActive();
        if (ccHov) wheel();
        if (ccHov && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) g_midDrag = true;
        // Point sous la souris (outil de sélection)
        int ptHit = -1;
        if (g_tool == ToolSelect && (ccHov || ccAct) && g_ccDrag == CcNone)
            for (int i = (int)ccs.size() - 1; i >= 0; --i)
                if (std::fabs(X(ccs[(size_t)i].t) - io.MousePos.x) <= 5.f * s && std::fabs(ccY(ccs[(size_t)i].v) - io.MousePos.y) <= 6.f * s)
                { ptHit = i; break; }
        auto setEdit = [&](double t, int v) {
            for (auto& e : g_ccEdits) if (std::fabs(e.first - t) < 1e-6) { e.second = v; return; }
            g_ccEdits.push_back({ t, v });
        };
        // Sélection des points (liste complète : index, sélectionné), écrite après la frame
        auto postSel = [&](std::vector<std::pair<int, bool>> sel) {
            if (sel.empty()) return;
            deferred::Post([take, sel] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                const bool noSort = true;
                for (const auto& [idx, on] : sel) { bool v = on; MIDI_SetCC(take, idx, &v, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &noSort); }
                MIDI_Sort(take);
            });
        };
        if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            g_activeLane = li;
            g_ccEdits.clear();
            g_ccT0 = g_ccT1 = g_ccPrevT = mT;
            switch (g_tool)
            {
            case ToolSelect:
                if (ptHit >= 0)
                {
                    const Cc& c = ccs[(size_t)ptHit];
                    if (io.KeyCtrl) { postSel({ { c.idx, !c.sel } }); break; }   // Ctrl+clic : basculer
                    g_ccMoveSet.clear();
                    if (c.sel) { for (const Cc& o : ccs) if (o.sel) g_ccMoveSet.push_back(o.idx); }
                    else
                    {
                        std::vector<std::pair<int, bool>> sel;
                        if (io.KeyShift) { for (const Cc& o : ccs) if (o.sel) g_ccMoveSet.push_back(o.idx); }
                        else for (const Cc& o : ccs) if (o.sel) sel.push_back({ o.idx, false });
                        sel.push_back({ c.idx, true });
                        g_ccMoveSet.push_back(c.idx);
                        postSel(sel);
                    }
                    g_ccDrag = CcMove;
                    g_ccRefT = c.t;
                    g_ccStartT = mT;
                    g_ccStartY = io.MousePos.y;
                    g_ccDT = 0.0;
                    g_ccDV = 0;
                }
                else
                {
                    g_ccDrag = CcMarquee;
                    g_ccMarq0 = io.MousePos;
                    g_ccMarqAdd = io.KeyCtrl || io.KeyShift;
                }
                break;
            case ToolLine:   g_ccDrag = CcLine; g_ccLineA = io.MousePos; break;
            case ToolErase:  g_ccDrag = CcErase; break;
            case ToolZoom:   break;   // pas d'édition des CC avec la loupe
            default:         g_ccDrag = CcPaint; setEdit(stepT(mT), ccFromY(io.MousePos.y)); break;   // crayon (et autres outils)
            }
        }
        if (g_ccDrag != CcNone && ccAct)
        {
            switch (g_ccDrag)
            {
            case CcPaint:
            {
                // Tous les pas balayés depuis la frame précédente prennent la valeur sous la souris
                const double t = stepT(mT), lo = std::min(t, g_ccPrevT), hi = std::max(t, g_ccPrevT);
                const int v = ccFromY(io.MousePos.y);
                for (double q = TimeMap2_timeToQN(nullptr, lo); ; q += stepQN)
                {
                    const double tt = TimeMap2_QNToTime(nullptr, std::round(q / stepQN) * stepQN);
                    if (tt > hi + 1e-6) break;
                    setEdit(tt, v);
                }
                // Plage remplacée = toute l'étendue balayée (aller-retour compris), pas la dernière position
                g_ccT0 = std::min(g_ccT0, lo); g_ccT1 = std::max(g_ccT1, hi); g_ccPrevT = t;
                break;
            }
            case CcLine:
            {
                // Rampe : un point par pas entre les deux bouts, valeurs interpolées
                g_ccEdits.clear();
                const double ta = stepT(T(g_ccLineA.x)), tb = stepT(mT);
                const double lo = std::min(ta, tb), hi = std::max(ta, tb);
                const int va = ccFromY(g_ccLineA.y), vb = ccFromY(io.MousePos.y);
                for (double q = TimeMap2_timeToQN(nullptr, lo); ; q += stepQN)
                {
                    const double tt = TimeMap2_QNToTime(nullptr, std::round(q / stepQN) * stepQN);
                    if (tt > hi + 1e-6) break;
                    const double f = hi > lo ? (tt - ta) / (tb - ta) : 1.0;
                    g_ccEdits.push_back({ tt, (int)std::lround(va + f * (vb - va)) });
                }
                g_ccT0 = lo; g_ccT1 = hi;
                break;
            }
            case CcErase: g_ccT1 = mT; break;
            case CcMove:
            {
                // Toute la sélection : temps (aimanté sur le point saisi) et valeur
                const double raw = g_ccRefT + (mT - g_ccStartT);
                g_ccDT = (g_snap ? stepT(raw) : raw) - g_ccRefT;
                g_ccDV = (int)std::lround((g_ccStartY - io.MousePos.y) / std::max(1.f, velBot - velTop) * maxV);
                break;
            }
            default: break;
            }
        }
        if (g_ccDrag != CcNone && !ccAct && g_activeLane == li)
        {
            const int type = g_laneType;
            if (g_ccDrag == CcMove)
            {
                if (g_ccDT != 0.0 || g_ccDV != 0)
                {
                    struct W { int idx; double t; int v; bool moveT; };
                    std::vector<W> w;
                    for (const Cc& c : ccs)
                        if (std::find(g_ccMoveSet.begin(), g_ccMoveSet.end(), c.idx) != g_ccMoveSet.end())
                            w.push_back({ c.idx, c.t + g_ccDT, std::clamp(c.v + g_ccDV, 0, maxV), g_ccDT != 0.0 });
                    deferred::Post([take, type, w] {
                        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                        const bool noSort = true;
                        for (const W& e : w)
                        {
                            // Temps inchangé : position non réécrite (l'aller-retour temps <-> ticks décalait le point)
                            double ppq = std::round(MIDI_GetPPQPosFromProjTime(take, e.t));
                            int m2 = type == kLanePitch ? (e.v & 127) : type < 128 ? type : (e.v & 127);
                            int m3 = type == kLanePitch ? ((e.v >> 7) & 127) : type < 128 ? (e.v & 127) : 0;
                            MIDI_SetCC(take, e.idx, nullptr, nullptr, e.moveT ? &ppq : nullptr, nullptr, nullptr, &m2, &m3, &noSort);
                        }
                        MIDI_Sort(take);
                        trk::UndoPoint("rvfCubaseLayout: move MIDI controllers", 4);
                    });
                }
            }
            else if (g_ccDrag == CcMarquee)
            {
                const ImVec2 m0(std::min(g_ccMarq0.x, io.MousePos.x), std::min(g_ccMarq0.y, io.MousePos.y));
                const ImVec2 m1(std::max(g_ccMarq0.x, io.MousePos.x), std::max(g_ccMarq0.y, io.MousePos.y));
                const bool click = m1.x - m0.x < 3.f && m1.y - m0.y < 3.f;
                std::vector<std::pair<int, bool>> sel;
                for (const Cc& c : ccs)
                {
                    const float px = X(c.t), py = ccY(c.v);
                    const bool in = !click && px >= m0.x && px <= m1.x && py >= m0.y - 3.f * s && py <= m1.y + 3.f * s;
                    const bool want = in || (g_ccMarqAdd && c.sel);
                    if (want != c.sel) sel.push_back({ c.idx, want });
                }
                postSel(sel);
            }
            else
            {
                // Peinture / ligne : les anciens points de la plage sont remplacés ; gomme : supprimés
                const double half = g_ccDrag == CcErase ? 0.0 : (TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, g_ccT0) + stepQN) - g_ccT0) * 0.5;
                const double lo = std::min(g_ccT0, g_ccT1) - half, hi = std::max(g_ccT0, g_ccT1) + half;
                const std::vector<std::pair<double, int>> edits = g_ccEdits;
                const bool erase = g_ccDrag == CcErase;
                deferred::Post([take, type, laneChan, lo, hi, edits, erase] {
                    if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                    int n = 0;
                    MIDI_CountEvts(take, nullptr, &n, nullptr);
                    for (int k = n - 1; k >= 0; --k)
                    {
                        double ppq = 0.0;
                        int chanmsg = 0, chan = 0, m2 = 0, m3 = 0, v = 0;
                        if (!MIDI_GetCC(take, k, nullptr, nullptr, &ppq, &chanmsg, &chan, &m2, &m3) || !CcMatches(type, chanmsg, m2, m3, &v)) continue;
                        if ((chan & 15) != laneChan) continue;   // autres canaux : pas touchés
                        const double t = MIDI_GetProjTimeFromPPQPos(take, ppq);
                        if (t >= lo - 1e-6 && t <= hi + 1e-6) MIDI_DeleteCC(take, k);
                    }
                    if (!erase)
                        for (const auto& [t, v] : edits) InsertCcEvent(take, type, laneChan, std::round(MIDI_GetPPQPosFromProjTime(take, t)), v);
                    MIDI_Sort(take);
                    trk::UndoPoint(erase ? "rvfCubaseLayout: erase MIDI controllers" : "rvfCubaseLayout: draw MIDI controllers", 4);
                });
            }
            g_ccLast = g_ccDrag;
            g_ccLastFrame = ImGui::GetFrameCount();
            g_ccDrag = CcNone;
        }
        // Suppr / Retour arrière : points sélectionnés de cette lane (les notes sélectionnées aussi, plus haut)
        if (!io.WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
        {
            std::vector<int> del;
            for (const Cc& c : ccs) if (c.sel) del.push_back(c.idx);
            QueueCcDelete(take, del);   // une seule suppression pour toutes les lanes de cette image
        }

        // Curseur de la souris
        if (g_midDrag) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        else if (ccHov || ccAct)
        {
            if (g_tool == ToolDraw) PencilCursor(io.MousePos);
            else if (g_tool == ToolSelect) ImGui::SetMouseCursor((ptHit >= 0 || g_ccDrag == CcMove) ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_Arrow);
            else if (g_tool == ToolErase)
                ui::ExternalIcon(ImGui::GetForegroundDrawList(), ImVec2(io.MousePos.x + 12.f * s, io.MousePos.y - 10.f * s), col::Text, "#erase", 0.8f);
        }

        // Dessin : courbe en escalier (la valeur tient jusqu'au point suivant), aire translucide, points
        DL()->PushClipRect(ImVec2(x0, lY0), ImVec2(x1, lY1), true);
        for (const int g : { maxV / 4, maxV / 2, maxV * 3 / 4 })
        {
            const float gy = std::floor(ccY(g)) + 0.5f;
            DL()->AddLine(ImVec2(x0, gy), ImVec2(x1, gy), IM_COL32(255, 255, 255, g == maxV / 2 ? (pitch ? 60 : 30) : 16), 1.f);
        }
        struct Pt { double t; int v; bool sel; };
        std::vector<Pt> pts;   // ce qui est affiché (édition en cours comprise)
        const CcDrag shownCc = g_activeLane != li ? CcNone : g_ccDrag != CcNone ? g_ccDrag : (g_ccLastFrame == ImGui::GetFrameCount() ? g_ccLast : CcNone);
        const bool replacing = shownCc == CcPaint || shownCc == CcLine || shownCc == CcErase;
        const double rlo = std::min(g_ccT0, g_ccT1), rhi = std::max(g_ccT0, g_ccT1);
        for (const Cc& c : ccs)
        {
            if (replacing && c.t >= rlo - 1e-6 && c.t <= rhi + 1e-6) continue;
            const bool mv = shownCc == CcMove && std::find(g_ccMoveSet.begin(), g_ccMoveSet.end(), c.idx) != g_ccMoveSet.end();
            pts.push_back({ mv ? c.t + g_ccDT : c.t, mv ? std::clamp(c.v + g_ccDV, 0, maxV) : c.v, c.sel || mv });
        }
        if (shownCc == CcPaint || shownCc == CcLine) for (const auto& e : g_ccEdits) pts.push_back({ e.first, e.second, false });
        std::sort(pts.begin(), pts.end(), [](const Pt& p1, const Pt& p2) { return p1.t < p2.t; });
        const ImU32 lc = IM_COL32(0x6C, 0xB8, 0xF0, 255), fc = IM_COL32(0x6C, 0xB8, 0xF0, 50);
        const float baseY = pitch ? ccY(8192) : velBot;
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const float px = X(pts[i].t), py = std::floor(ccY(pts[i].v)) + 0.5f;
            const float nx = i + 1 < pts.size() ? X(pts[i + 1].t) : std::min(x1, ix1);
            if (nx < x0 || px > x1) continue;
            DL()->AddRectFilled(ImVec2(px, std::min(py, baseY)), ImVec2(nx, std::max(py, baseY)), fc);
            DL()->AddLine(ImVec2(px, py), ImVec2(nx, py), lc, 1.5f * s);
            if (i + 1 < pts.size())
                DL()->AddLine(ImVec2(nx, py), ImVec2(nx, std::floor(ccY(pts[i + 1].v)) + 0.5f), lc, 1.5f * s);
            if (pts[i].sel)   // point sélectionné : plus gros, blanc
            {
                DL()->AddRectFilled(ImVec2(px - 3.5f * s, py - 3.5f * s), ImVec2(px + 3.5f * s, py + 3.5f * s), IM_COL32(0xFF, 0xFF, 0xFF, 255));
                DL()->AddRect(ImVec2(px - 3.5f * s, py - 3.5f * s), ImVec2(px + 3.5f * s, py + 3.5f * s), lc);
            }
            else DL()->AddRectFilled(ImVec2(px - 2.f * s, py - 2.f * s), ImVec2(px + 2.f * s, py + 2.f * s), lc);
        }
        if (g_ccDrag == CcLine) DL()->AddLine(g_ccLineA, io.MousePos, IM_COL32(0xFF, 0xFF, 0xFF, 220), 1.5f * s);
        if (g_ccDrag == CcErase)
            DL()->AddRectFilled(ImVec2(X(rlo), lY0), ImVec2(X(rhi), lY1), IM_COL32(0xFF, 0x60, 0x50, 50));
        if (g_ccDrag == CcMarquee)   // cadre de sélection
        {
            const ImVec2 m0(std::min(g_ccMarq0.x, io.MousePos.x), std::min(g_ccMarq0.y, io.MousePos.y));
            const ImVec2 m1(std::max(g_ccMarq0.x, io.MousePos.x), std::max(g_ccMarq0.y, io.MousePos.y));
            DL()->AddRectFilled(m0, m1, IM_COL32(0x59, 0xB9, 0xFF, 40));
            DL()->AddRect(m0, m1, IM_COL32(0x59, 0xB9, 0xFF, 200), 0.f, 0, 1.f);
        }
        DL()->PopClipRect();

        // Valeur sous la souris (boîte comme Cubase) ; pitchbend : -8192..8191
        if ((ccHov || (g_ccDrag != CcNone && g_activeLane == li)) && !g_midDrag && g_ccDrag != CcMarquee && (g_tool != ToolSelect || ptHit >= 0 || g_ccDrag == CcMove))
        {
            int v = ptHit >= 0 ? ccs[(size_t)ptHit].v : ccFromY(io.MousePos.y);
            if (g_ccDrag == CcMove)   // valeur du point saisi après déplacement
                for (const Cc& c : ccs) if (std::fabs(c.t - g_ccRefT) < 1e-9) { v = std::clamp(c.v + g_ccDV, 0, maxV); break; }
            char vt[16];
            std::snprintf(vt, sizeof(vt), "%d", pitch ? v - 8192 : v);
            ui::ValueBox(io.MousePos, vt);
        }
    }

    ImGui::PopID();
    }
    // Ajout / retrait de lanes (après la boucle)
    if (removeLane >= 0 && nLanes > 1)
    {
        g_lanes.erase(g_lanes.begin() + removeLane);
        if (g_activeLane >= (int)g_lanes.size()) g_activeLane = -1;
        SaveLanes();
    }
    if (addLane && (int)g_lanes.size() < kMaxLanes)
    {
        int t = 1;   // première lane libre parmi CC 1, CC 11, CC 7, CC 64, Pitchbend
        for (const int c : { 1, 11, 7, 64, (int)kLanePitch })
            if (std::find(g_lanes.begin(), g_lanes.end(), c) == g_lanes.end()) { t = c; break; }
        g_lanes.push_back(t);
        SaveLanes();
    }

    // --- MIDI Map (comme Cubase) : panneau en bas à gauche (liste des sons), petit bouton en haut à
    // gauche sinon (colonne du clavier trop étroite) ; mêmes menus que la section MIDI Map de l'Inspector
    {
        auto field = [&](const char* id, ImVec2 p0, float w, const char* value, const char* tip) {
            const float h = std::floor(fs + 6.f * s);
            ImGui::SetCursorScreenPos(p0);
            const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetTooltip("%s", tip);
            DL()->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), hov ? col::FieldHover : col::FieldBg, 2.f * s);
            DL()->AddRect(p0, ImVec2(p0.x + w, p0.y + h), col::FieldBorder, 2.f * s);
            const ImVec4 clip(p0.x + 3.f * s, p0.y, p0.x + w - 14.f * s, p0.y + h);
            DL()->AddText(theme::Regular(), fs, ImVec2(p0.x + 5.f * s, p0.y + 3.f * s), col::Text, value, nullptr, 0.f, &clip);
            const float tx = p0.x + w - 8.f * s, ty = p0.y + h * 0.5f;
            DL()->AddTriangleFilled(ImVec2(tx - 3.f * s, ty - 1.5f * s), ImVec2(tx + 3.f * s, ty - 1.5f * s), ImVec2(tx, ty + 2.f * s), col::TextDim);
            return clicked;
        };
        const char* mapTip = "MIDI Map of this track: names of the sounds, files (.txt, .drm)";
        if (listMode)
        {
            const float px = a.x, pw = mapW - 1.f;
            DL()->AddRectFilled(ImVec2(px, laneY0), ImVec2(px + pw, laneY1), IM_COL32(0x26, 0x27, 0x29, 255));
            const float lfs = std::floor(fs * 0.9f), fw = pw - 8.f * s, fh = std::floor(fs + 6.f * s);
            float y = laneY0 + 4.f * s;
            if (y + 2.f * (lfs + fh + 4.f * s) <= laneY1)
            {
                DL()->AddText(theme::Regular(), lfs, ImVec2(px + 5.f * s, y), col::TextDim, "Map");
                y += lfs + 2.f * s;
                if (field("##mapfield", ImVec2(px + 4.f * s, y), fw, drum::MapLabel(dst), mapTip)) ImGui::OpenPopup("##editormap");
                y += fh + 6.f * s;
                DL()->AddText(theme::Regular(), lfs, ImVec2(px + 5.f * s, y), col::TextDim, "Rows");
                y += lfs + 2.f * s;
                if (field("##rowsfield", ImVec2(px + 4.f * s, y), fw, dst.namedOnly ? "Named sounds" : "All notes",
                          "Rows: all 128 notes, or only the named sounds")) ImGui::OpenPopup("##editorrows");
            }
            else if (field("##mapfield", ImVec2(px + 4.f * s, laneY0 + 2.f * s), fw, drum::MapLabel(dst), mapTip)) ImGui::OpenPopup("##editormap");
        }
        else
        {
            // Clavier : champ Map en bas à gauche, dans la colonne de la dernière lane, entre son libellé
            // (en haut) et les boutons − / + (en bas) ; lane trop basse : au-dessus du clavier, près de la règle
            const float lh = std::floor(fs * 0.9f + 8.f * s), bsz = std::floor(fs * 0.9f + 4.f * s), fh = std::floor(fs + 6.f * s);
            const float lastTop = laneY0 + (nLanes - 1) * (eachH + laneGap);
            const float fy = laneY1 - bsz - 3.f * s - fh - 5.f * s;
            ImVec2 fp(a.x + 4.f * s, fy);
            if (fy < lastTop + lh + 2.f * s) fp = ImVec2(a.x + 2.f * s, rulerY0 + std::max(0.f, (rulerH - fh) * 0.5f));
            if (field("##mapfield", fp, kbW - 9.f * s, drum::MapLabel(dst), mapTip)) ImGui::OpenPopup("##editormap");
        }
        if (ImGui::BeginPopup("##editormap")) { drum::MapMenuItems(track); ImGui::EndPopup(); }
        if (ImGui::BeginPopup("##editorrows")) { drum::RowsMenuItems(track); ImGui::EndPopup(); }
    }

    // --- Curseurs ---------------------------------------------------------------------------------
    DL()->PushClipRect(ImVec2(x0, rulerY0), ImVec2(x1, laneY1), true);
    const float ec = std::floor(X(GetCursorPosition()));
    DL()->AddRectFilled(ImVec2(ec, rulerY0), ImVec2(ec + 1.f, laneY1), col::EditCursor);
    if (GetPlayState() & 1)
    {
        const float pc = std::floor(X(GetPlayPosition()));
        DL()->AddRectFilled(ImVec2(pc, rulerY0), ImVec2(pc + 1.5f * s, laneY1), col::PlayCursor);
    }
    DL()->PopClipRect();

    // --- Barre de défilement horizontale ----------------------------------------------------------
    {
        const float sy0 = bottomY + 3.f * s, sy1 = sy0 + sbH;
        const double total = rangeT1 - rangeT0, viewLen = (x1 - x0) / g_pps;
        const float tw = x1 - x0;
        const float th0 = x0 + (float)((g_start - rangeT0) / total) * tw;
        const float th1 = th0 + std::max(20.f * s, (float)(viewLen / total) * tw);
        DL()->AddRectFilled(ImVec2(x0, sy0), ImVec2(x1, sy1), IM_COL32(0x14, 0x14, 0x15, 255), sbH * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(x0, sy0));
        ImGui::InvisibleButton("##midiscroll", ImVec2(tw, sbH));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (ImGui::IsItemActivated())
        {
            const float mx = io.MousePos.x;
            g_dragOff = (mx >= th0 && mx <= th1) ? mx - th0 : (th1 - th0) * 0.5f;
        }
        if (act) { g_start = rangeT0 + (io.MousePos.x - g_dragOff - x0) / tw * total; clampView(); }
        DL()->AddRectFilled(ImVec2(th0, sy0 + 1.f * s), ImVec2(th1, sy1 - 1.f * s),
                            (hov || act) ? IM_COL32(0xB0, 0xB2, 0xB5, 255) : IM_COL32(0x80, 0x82, 0x85, 255), sbH * 0.5f);
    }

}

} // namespace rvf::midied
