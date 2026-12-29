#include "views/InspectorPane.h"
#include "views/DrumMap.h"
#include "views/LowerZone.h"
#include "views/FreezeDialog.h"
#include "core/Hitpoints.h"
#include "core/VariAudio.h"
#include "core/Deferred.h"
#include "core/ExtData.h"
#include "views/TrackUtil.h"
#include "core/Settings.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui.h"
#include "imgui_internal.h"   // MarkItemEdited
#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rvf {

using namespace rvf::theme;

namespace {
const char* inFolderLabel(MediaTrack* tr) { return GetParentTrack(tr) ? "Send to parent" : "Send to master"; }
}

InspectorPane::InspectorPane() { Load(); }

void InspectorPane::Load()
{
    if (const char* v = GetExtState("rvfStudio", "insp_sections"); v && *v)
    {
        const int m = std::atoi(v);
        for (int i = 0; i < SectionCount; ++i) m_open[i] = (m >> i) & 1;
    }
}

void InspectorPane::Save()
{
    int m = 0;
    for (int i = 0; i < SectionCount; ++i) if (m_open[i]) m |= 1 << i;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d", m);
    SetExtState("rvfStudio", "insp_sections", buf, true);
}

void InspectorPane::Draw(MediaTrack* tr)
{
    // Item ouvert dans le rvf Editor (contexte actif) : sections de l'événement
    if (MediaItem* item = lowerzone::InspectorItem()) { DrawItem(item); return; }
    const float s = ui::S();
    bool before[SectionCount];
    std::memcpy(before, m_open, sizeof(m_open));

    char name[512] = {}, newName[512];
    GetTrackName(tr, name, sizeof(name));
    if (ui::TrackTitle("insptitle", name, trk::Color(tr), (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"),
                       newName, sizeof(newName)))
    {
        GetSetMediaTrackInfo_String(tr, "P_NAME", newName, true);
        trk::UndoPoint("rvfCubaseLayout: rename track");
    }
    ImGui::Dummy(ImVec2(0, 2.f * s));

    // Piste désactivée : bouton pour la réactiver, le reste bloqué et voilé
    const bool disabledTrack = trk::IsDisabled(tr);
    if (disabledTrack)
    {
        if (ImGui::Button(ICON_POWER "  Track disabled - click to enable", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
            deferred::Post([tr] { trk::ToggleDisabled(tr); });
        ImGui::Dummy(ImVec2(0, 2.f * s));
    }
    const ImVec2 veil0 = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(disabledTrack);

    ui::BeginSectionBody("main");
    DrawButtons(tr);
    ImGui::Dummy(ImVec2(0, 2.f * s));
    DrawLevels(tr);
    ui::EndSectionBody();

    if (ui::SectionHeader(ICON_ROUTE "  Routing", &m_open[Routing]))
    { ui::BeginSectionBody("routing"); DrawRouting(tr); ui::EndSectionBody(); }

    // Pistes MIDI (section MIDI Map) : éditeur (Key / Drum) à l'ouverture de leurs items MIDI, noms des sons
    const int recIn = (int)GetMediaTrackInfo_Value(tr, "I_RECINPUT");   // < 0 : aucune entrée
    const bool midiTrack = trk::HasMidiItems(tr) || TrackFX_GetInstrument(tr) >= 0 || trk::UserType(tr) == "instrument"
                        || (recIn >= 0 && (recIn & 4096));
    if (midiTrack && ui::SectionHeader(ICON_MUSIC "  MIDI Map", &m_open[DrumMap]))
    { ui::BeginSectionBody("drummap"); DrawDrumMap(tr); ui::EndSectionBody(); }

    if (ui::SectionHeader(ICON_SPLIT "  Audio Channels", &m_open[Channels]))
    { ui::BeginSectionBody("channels"); DrawChannels(tr); ui::EndSectionBody(); }

    if (ui::SectionHeader(ICON_NOTEBOOK_PEN "  Notepad", &m_open[Notepad]))
    { ui::BeginSectionBody("notepad"); DrawNotepad(tr); ui::EndSectionBody(); }

    ImGui::EndDisabled();
    if (disabledTrack)
        ui::DisabledVeil(veil0, ImVec2(veil0.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));

    if (std::memcmp(before, m_open, sizeof(m_open)) != 0) Save();
}

// =============================================================================================
// Mode événement : bandeau (nom de la prise, couleur), puis les sections de l'événement
void InspectorPane::DrawItem(MediaItem* item)
{
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    MediaItem_Take* take = GetActiveTake(item);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Bandeau : [onde  nom de la prise ............ Track]
    const float w = ImGui::GetContentRegionAvail().x, h = std::floor(fs + 12.f * s);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImU32 color = IM_COL32(0x5A, 0x8F, 0xB5, 255);
    {
        int c = (int)GetMediaItemInfo_Value(item, "I_CUSTOMCOLOR");
        if (!(c & 0x1000000) && take) c = (int)GetMediaItemTakeInfo_Value(take, "I_CUSTOMCOLOR");
        if (!(c & 0x1000000)) if (MediaTrack* tr = GetMediaItem_Track(item)) c = GetTrackColor(tr);
        if (c & 0x1000000) { int r = 0, g = 0, b = 0; ColorFromNative(c & 0xFFFFFF, &r, &g, &b); color = IM_COL32(r, g, b, 255); }
    }
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), color, 3.f * s);
    const char* backLabel = "Track";
    const float bw = ImGui::CalcTextSize(backLabel).x + 14.f * s;
    const ImVec2 b0(p.x + w - bw - 3.f * s, p.y + 3.f * s), b1(p.x + w - 3.f * s, p.y + h - 3.f * s);
    {
        const ImU32 ink = IM_COL32(0x10, 0x10, 0x10, 255);
        const char* name = take ? GetTakeName(take) : "";
        const ImVec4 clip(p.x + 6.f * s, p.y, b0.x - 6.f * s, p.y + h);
        // Icône « audio » de Cubase (police Steinberg), sinon l'onde intégrée
        const ImVec2 ic(p.x + 8.f * s + 8.f * s, p.y + h * 0.5f);
        if (!ui::ExternalIcon(dl, ic, ink, ICON_AUDIO_WAVEFORM))
            dl->AddText(theme::Regular(), fs, ImVec2(p.x + 8.f * s, p.y + (h - fs) * 0.5f), ink, ICON_AUDIO_WAVEFORM);
        const float iw = 22.f * s;
        dl->AddText(theme::Bold(), fs, ImVec2(p.x + 8.f * s + iw, p.y + (h - fs) * 0.5f), ink, name, nullptr, 0.f, &clip);
    }
    ImGui::SetCursorScreenPos(b0);
    if (ImGui::InvisibleButton("##backtotrack", ImVec2(b1.x - b0.x, b1.y - b0.y))) lowerzone::ReleaseInspector();
    {
        const bool hov = ImGui::IsItemHovered();
        if (hov) ui::Tooltip("Show the track in the Inspector");
        dl->AddRectFilled(b0, b1, hov ? IM_COL32(0, 0, 0, 90) : IM_COL32(0, 0, 0, 55), 3.f * s);
        dl->AddText(ImVec2(b0.x + 7.f * s, b0.y + (b1.y - b0.y - fs) * 0.5f), IM_COL32(0xF5, 0xF5, 0xF5, 255), backLabel);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 4.f * s));
    ImGui::Dummy(ImVec2(0, 0));

    if (!take) return;

    // Sections du type d'item, dans l'ordre de Cubase. Pour un nouveau module : l'ajouter ici (et à
    // lowerzone::Module), l'éditeur teste lowerzone::ModuleActive(...) pour afficher ses éléments.
    using lowerzone::Module;
    static const ItemSectionDef kAudio[] = {
        { (int)Module::Definition, ICON_TRIANGLE "  Definition", "definition", &InspectorPane::DrawDefinition },
        { (int)Module::AudioWarp,  ICON_SETTINGS_2 "  AudioWarp", "audiowarp", &InspectorPane::DrawAudioWarp },
        { (int)Module::VariAudio,  ICON_AUDIO_LINES "  PitchLab", "variaudio", &InspectorPane::DrawVariAudio },
        { (int)Module::Hitpoints,  ICON_CROSSHAIR "  Hitpoints", "hitpoints", &InspectorPane::DrawHitpoints },
        { (int)Module::Ranges,     ICON_ELLIPSIS "  Ranges", "ranges", &InspectorPane::DrawRanges },
        { (int)Module::Process,    ICON_REPEAT "  Process", "process", &InspectorPane::DrawProcess },
    };
    // MIDI : pas encore de section (l'éditeur MIDI a ses outils dans sa barre)
    const lowerzone::ItemKind kind = lowerzone::KindOf(take);
    const ItemSectionDef* defs = nullptr;
    size_t count = 0;
    if (kind == lowerzone::ItemKind::Audio) { defs = kAudio; count = std::size(kAudio); }
    if (count == 0) { ImGui::TextDisabled("MIDI event: no sections yet"); return; }

    // Accordéon : ouvrir une section ferme les autres (mémorisé par type d'item)
    const Module openNow = lowerzone::OpenModule(kind);
    for (size_t k = 0; k < count; ++k)
    {
        const ItemSectionDef& d = defs[k];
        bool open = (int)openNow == d.module;
        const bool shown = ui::SectionHeader(d.label, &open);
        if (open != ((int)openNow == d.module))
            lowerzone::SetOpenModule(kind, open ? (Module)d.module : Module::None);
        if (shown && open)
        {
            ui::BeginSectionBody(d.id);
            (this->*d.draw)(item, take);
            ui::EndSectionBody();
        }
    }
}

// =============================================================================================
// Aides des sections de l'événement : écritures après la frame, annulation au relâchement
namespace {

void PostItemValue(MediaItem* item, const char* key, double v)
{
    deferred::Post([item, key, v] {
        if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
        SetMediaItemInfo_Value(item, key, v);
        UpdateArrange();
    });
}

void PostTakeValue(MediaItem_Take* take, const char* key, double v)
{
    deferred::Post([take, key, v] {
        if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
        SetMediaItemTakeInfo_Value(take, key, v);
        UpdateArrange();
    });
}

void PostUndo(const char* desc) { deferred::Post([desc] { trk::UndoPoint(desc, 4); }); }

// Action REAPER sur cet item seul (il devient l'item sélectionné)
void RunOnItem(MediaItem* item, int cmd)
{
    deferred::Post([item, cmd] {
        if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
        SelectAllMediaItems(nullptr, false);
        SetMediaItemSelected(item, true);
        Main_OnCommand(cmd, 0);
        UpdateArrange();
    });
}

// Ligne [libellé ....... champ] ; renvoie la largeur du champ et place le curseur
float Row(const char* label)
{
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float lw = std::floor(std::min(w * 0.45f, ImGui::CalcTextSize("Minimum Length").x + 10.f * s));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(lw);
    ImGui::SetNextItemWidth(w - lw);
    return w - lw;
}

// Champ de nombre (double) avec annulation au relâchement
bool DragDouble(const char* id, double* v, float speed, double lo, double hi, const char* fmt, const char* undo, bool* released)
{
    const bool ch = ImGui::DragScalar(id, ImGuiDataType_Double, v, speed, &lo, &hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) { PostUndo(undo); if (released) *released = true; }
    return ch;
}

const char* kFadeShapes[] = { "Linear", "Fast start", "Fast end", "Fast start (steep)", "Fast end (steep)", "Slow start/end", "Slow start/end (steep)" };

} // namespace

// Section Definition (Cubase : mode musical) : base de temps de l'item dans REAPER
void InspectorPane::DrawDefinition(MediaItem* item, MediaItem_Take* take)
{
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    (void)take;
    const int mode = (int)GetMediaItemInfo_Value(item, "C_BEATATTACHMODE");   // -1 défaut, 0 temps, 1 beats (pos/long/rate), 2 beats (pos)
    const bool stretch = GetMediaItemInfo_Value(item, "C_AUTOSTRETCH") != 0.0;
    const bool musical = mode == 1 && stretch;
    if (ui::ToggleButton("musical", ICON_MUSIC "  Musical Mode", musical, col::Accent, ImVec2(w, std::floor(ImGui::GetFontSize() + 8.f * s)),
                         "Musical Mode: the event follows the project tempo\n(timebase Beats: position, length, rate + auto-stretch)"))
    {
        const bool on = !musical;
        deferred::Post([item, on] {
            if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
            SetMediaItemInfo_Value(item, "C_BEATATTACHMODE", on ? 1 : -1);
            SetMediaItemInfo_Value(item, "C_AUTOSTRETCH", on ? 1 : 0);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: musical mode", 4);
        });
    }
    ImGui::Dummy(ImVec2(0, 2.f * s));
    static const char* kTb[] = { "Project default", "Time", "Beats (position, length, rate)", "Beats (position only)" };
    int idx = std::clamp(mode + 1, 0, 3);
    Row("Timebase");
    if (ImGui::Combo("##timebase", &idx, kTb, 4)) { PostItemValue(item, "C_BEATATTACHMODE", idx - 1); PostUndo("rvfCubaseLayout: item timebase"); }
    bool as = stretch;
    if (ImGui::Checkbox("Auto-stretch at tempo changes", &as)) { PostItemValue(item, "C_AUTOSTRETCH", as ? 1 : 0); PostUndo("rvfCubaseLayout: auto-stretch"); }
    // Longueur en temps musicaux (repère, comme l'Inspector de Cubase)
    const double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
    const double beats = TimeMap2_timeToQN(nullptr, pos + len) - TimeMap2_timeToQN(nullptr, pos);
    ImGui::TextDisabled("Length: %.2f beats  (%.3f s)", beats, len);
}

// Section AudioWarp : vitesse, hauteur, algorithme de stretch, warp markers (stretch markers de REAPER)
void InspectorPane::DrawAudioWarp(MediaItem* item, MediaItem_Take* take)
{
    const float s = ui::S();
    double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
    Row("Playrate");
    if (DragDouble("##rate", &rate, 0.002f, 0.05, 8.0, "%.3fx", "rvfCubaseLayout: playrate", nullptr)) PostTakeValue(take, "D_PLAYRATE", rate);
    {
        const float bw = std::floor((ImGui::GetContentRegionAvail().x - 8.f * s) / 3.f);
        for (const double r : { 0.5, 1.0, 2.0 })
        {
            char lbl[16];
            std::snprintf(lbl, sizeof(lbl), "x%g", r);
            if (ImGui::Button(lbl, ImVec2(bw, 0))) { PostTakeValue(take, "D_PLAYRATE", r); PostUndo("rvfCubaseLayout: playrate"); }
            if (r != 2.0) ImGui::SameLine(0.f, 4.f * s);
        }
    }
    bool pp = GetMediaItemTakeInfo_Value(take, "B_PPITCH") != 0.0;
    if (ImGui::Checkbox("Preserve pitch when changing rate", &pp)) { PostTakeValue(take, "B_PPITCH", pp ? 1 : 0); PostUndo("rvfCubaseLayout: preserve pitch"); }
    double pitch = GetMediaItemTakeInfo_Value(take, "D_PITCH");
    Row("Pitch");
    if (DragDouble("##pitch", &pitch, 0.02f, -48.0, 48.0, "%+.2f semitones", "rvfCubaseLayout: take pitch", nullptr)) PostTakeValue(take, "D_PITCH", pitch);

    // Algorithme (pitch shift / time stretch) : modes et sous-modes de REAPER
    const int pm = (int)GetMediaItemTakeInfo_Value(take, "I_PITCHMODE");
    const int mode = pm < 0 ? -1 : (pm >> 16), sub = pm < 0 ? 0 : (pm & 0xFFFF);
    const char* modeName = "Project default";
    if (mode >= 0) { const char* nm = nullptr; if (EnumPitchShiftModes(mode, &nm) && nm) modeName = nm; }
    Row("Algorithm");
    if (ImGui::BeginCombo("##algo", modeName))
    {
        if (ImGui::Selectable("Project default", mode < 0)) { PostTakeValue(take, "I_PITCHMODE", -1); PostUndo("rvfCubaseLayout: stretch algorithm"); }
        for (int m = 0; m < 64; ++m)
        {
            const char* nm = nullptr;
            if (!EnumPitchShiftModes(m, &nm)) break;
            if (!nm || !*nm) continue;
            ImGui::PushID(m);
            if (ImGui::Selectable(nm, m == mode)) { PostTakeValue(take, "I_PITCHMODE", (double)(m << 16)); PostUndo("rvfCubaseLayout: stretch algorithm"); }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (mode >= 0)
    {
        const char* subName = EnumPitchShiftSubModes(mode, sub);
        Row("Mode");
        if (ImGui::BeginCombo("##submode", subName ? subName : "-"))
        {
            for (int k = 0; k < 256; ++k)
            {
                const char* nm = EnumPitchShiftSubModes(mode, k);
                if (!nm) break;
                ImGui::PushID(k);
                if (ImGui::Selectable(nm, k == sub)) { PostTakeValue(take, "I_PITCHMODE", (double)((mode << 16) | k)); PostUndo("rvfCubaseLayout: stretch algorithm"); }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }

    // Warp markers (stretch markers de REAPER)
    ImGui::Dummy(ImVec2(0, 2.f * s));
    ImGui::SeparatorText("Warp Markers");
    ImGui::TextDisabled("%d warp markers", GetTakeNumStretchMarkers(take));
    const float half = std::floor((ImGui::GetContentRegionAvail().x - 4.f * s) * 0.5f);
    if (ImGui::Button("Add at cursor", ImVec2(half, 0)))
        deferred::Post([item, take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            const double t = GetCursorPosition() - GetMediaItemInfo_Value(item, "D_POSITION");
            if (t > 0.0 && t < GetMediaItemInfo_Value(item, "D_LENGTH")) SetTakeStretchMarker(take, -1, t, nullptr);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: add warp marker", 4);
        });
    if (ImGui::IsItemHovered()) ui::Tooltip("Warp marker at the edit cursor (drag it in REAPER's arrange to warp the audio)");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Remove All##warp", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
        deferred::Post([take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            const int n = GetTakeNumStretchMarkers(take);
            if (n > 0) DeleteTakeStretchMarkers(take, 0, &n);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: remove warp markers", 4);
        });
}

// Section Ranges : position, longueur, décalage dans la source ; sélection, découpes, verrou
void InspectorPane::DrawRanges(MediaItem* item, MediaItem_Take* take)
{
    const float s = ui::S();
    double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
    double offs = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS"), snap = GetMediaItemInfo_Value(item, "D_SNAPOFFSET");
    Row("Position");
    if (DragDouble("##pos", &pos, 0.005f, 0.0, 1e7, "%.3f s", "rvfCubaseLayout: event position", nullptr)) PostItemValue(item, "D_POSITION", pos);
    Row("Length");
    if (DragDouble("##len", &len, 0.005f, 0.001, 1e7, "%.3f s", "rvfCubaseLayout: event length", nullptr)) PostItemValue(item, "D_LENGTH", len);
    Row("Start offset");
    if (DragDouble("##offs", &offs, 0.002f, -1e7, 1e7, "%.3f s", "rvfCubaseLayout: event offset", nullptr)) PostTakeValue(take, "D_STARTOFFS", offs);
    Row("Snap offset");
    if (DragDouble("##snapoffs", &snap, 0.002f, 0.0, 1e7, "%.3f s", "rvfCubaseLayout: snap offset", nullptr)) PostItemValue(item, "D_SNAPOFFSET", snap);

    ImGui::Dummy(ImVec2(0, 2.f * s));
    const float w = ImGui::GetContentRegionAvail().x, half = std::floor((w - 4.f * s) * 0.5f);
    if (ImGui::Button("Select range", ImVec2(half, 0)))
        deferred::Post([item] {
            if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
            double a = GetMediaItemInfo_Value(item, "D_POSITION"), b = a + GetMediaItemInfo_Value(item, "D_LENGTH");
            GetSet_LoopTimeRange2(nullptr, true, false, &a, &b, false);
        });
    if (ImGui::IsItemHovered()) ui::Tooltip("Time selection = the event");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Crop to selection", ImVec2(w - half - 4.f * s, 0)))
        deferred::Post([item, take] {
            if (!ValidatePtr2(nullptr, item, "MediaItem*") || !ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            double ts = 0.0, te = 0.0;
            GetSet_LoopTimeRange2(nullptr, false, false, &ts, &te, false);
            const double p = GetMediaItemInfo_Value(item, "D_POSITION"), l = GetMediaItemInfo_Value(item, "D_LENGTH");
            const double a = std::max(p, ts), b = std::min(p + l, te);
            if (te <= ts || b <= a) return;
            const double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
            SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", GetMediaItemTakeInfo_Value(take, "D_STARTOFFS") + (a - p) * rate);
            SetMediaItemInfo_Value(item, "D_POSITION", a);
            SetMediaItemInfo_Value(item, "D_LENGTH", b - a);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: crop event", 4);
        });
    if (ImGui::IsItemHovered()) ui::Tooltip("Keep only the part of the event inside the time selection");
    if (ImGui::Button("Split at cursor", ImVec2(half, 0)))
        deferred::Post([item] {
            if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
            const double t = GetCursorPosition(), p = GetMediaItemInfo_Value(item, "D_POSITION");
            if (t > p && t < p + GetMediaItemInfo_Value(item, "D_LENGTH")) SplitMediaItem(item, t);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: split event", 4);
        });
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Split at selection", ImVec2(w - half - 4.f * s, 0)))
        deferred::Post([item] {
            if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
            double ts = 0.0, te = 0.0;
            GetSet_LoopTimeRange2(nullptr, false, false, &ts, &te, false);
            if (te <= ts) return;
            MediaItem* right = item;
            const double p = GetMediaItemInfo_Value(item, "D_POSITION"), l = GetMediaItemInfo_Value(item, "D_LENGTH");
            if (te > p && te < p + l) SplitMediaItem(right, te);
            if (ts > p && ts < p + l) SplitMediaItem(right, ts);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: split event at selection", 4);
        });
    bool mute = GetMediaItemInfo_Value(item, "B_MUTE") != 0.0;
    if (ImGui::Checkbox("Mute", &mute)) { PostItemValue(item, "B_MUTE", mute ? 1 : 0); PostUndo("rvfCubaseLayout: mute event"); }
    ImGui::SameLine(0.f, 16.f * s);
    bool lock = ((int)GetMediaItemInfo_Value(item, "C_LOCK") & 1) != 0;
    if (ImGui::Checkbox("Lock", &lock)) { PostItemValue(item, "C_LOCK", lock ? 1 : 0); PostUndo("rvfCubaseLayout: lock event"); }
}

// Section Process : gain, normalisation, fondus, inversion, polarité, application des FX
void InspectorPane::DrawProcess(MediaItem* item, MediaItem_Take* take)
{
    const float s = ui::S();
    const double vol = GetMediaItemInfo_Value(item, "D_VOL");
    double db = vol > 1e-8 ? 20.0 * std::log10(vol) : -150.0;
    Row("Gain");
    if (DragDouble("##gain", &db, 0.05f, -150.0, 24.0, db <= -149.0 ? "-inf dB" : "%+.2f dB", "rvfCubaseLayout: event gain", nullptr))
        PostItemValue(item, "D_VOL", db <= -149.0 ? 0.0 : std::pow(10.0, db / 20.0));
    const float w = ImGui::GetContentRegionAvail().x, half = std::floor((w - 4.f * s) * 0.5f);
    if (ImGui::Button("Normalize", ImVec2(half, 0))) RunOnItem(item, 40108);   // Item properties: Normalize items
    if (ImGui::IsItemHovered()) ui::Tooltip("Normalize the event (peak to 0 dB)");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Reset gain", ImVec2(w - half - 4.f * s, 0))) { PostItemValue(item, "D_VOL", 1.0); PostUndo("rvfCubaseLayout: event gain"); }

    ImGui::SeparatorText("Fades");
    double fin = GetMediaItemInfo_Value(item, "D_FADEINLEN") * 1000.0, fout = GetMediaItemInfo_Value(item, "D_FADEOUTLEN") * 1000.0;
    Row("Fade in");
    if (DragDouble("##fin", &fin, 1.f, 0.0, 600000.0, "%.0f ms", "rvfCubaseLayout: fade in", nullptr)) PostItemValue(item, "D_FADEINLEN", fin / 1000.0);
    int sin = std::clamp((int)GetMediaItemInfo_Value(item, "C_FADEINSHAPE"), 0, 6);
    Row("Shape");
    if (ImGui::Combo("##finshape", &sin, kFadeShapes, 7)) { PostItemValue(item, "C_FADEINSHAPE", sin); PostUndo("rvfCubaseLayout: fade shape"); }
    Row("Fade out");
    if (DragDouble("##fout", &fout, 1.f, 0.0, 600000.0, "%.0f ms", "rvfCubaseLayout: fade out", nullptr)) PostItemValue(item, "D_FADEOUTLEN", fout / 1000.0);
    int sout = std::clamp((int)GetMediaItemInfo_Value(item, "C_FADEOUTSHAPE"), 0, 6);
    Row("Shape");
    if (ImGui::Combo("##foutshape", &sout, kFadeShapes, 7)) { PostItemValue(item, "C_FADEOUTSHAPE", sout); PostUndo("rvfCubaseLayout: fade shape"); }

    ImGui::SeparatorText("Process");
    const bool inverted = GetMediaItemTakeInfo_Value(take, "D_VOL") < 0.0;   // polarité : volume de prise négatif
    if (ImGui::Button("Reverse", ImVec2(half, 0))) RunOnItem(item, 41051);   // Item properties: Toggle take reverse
    if (ImGui::IsItemHovered()) ui::Tooltip("Reverse the audio of the event");
    ImGui::SameLine(0.f, 4.f * s);
    if (ui::ToggleButton("polarity", "Invert Phase", inverted, col::Accent, ImVec2(w - half - 4.f * s, ImGui::GetFrameHeight()), "Invert the polarity of the take"))
    {
        PostTakeValue(take, "D_VOL", -GetMediaItemTakeInfo_Value(take, "D_VOL"));
        PostUndo("rvfCubaseLayout: invert phase");
    }
    if (ImGui::Button("Apply FX", ImVec2(half, 0))) RunOnItem(item, 40209);   // Item: Apply track/take FX to items
    if (ImGui::IsItemHovered()) ui::Tooltip("Render the track / take FX into a new take of the event");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Glue", ImVec2(w - half - 4.f * s, 0))) RunOnItem(item, 40362);   // Item: Glue items
    if (ImGui::IsItemHovered()) ui::Tooltip("Glue the event into a new audio file (applies its edits)");
}

// Section Hitpoints (comme Cubase) : réglages de détection, Remove All, Create. Section ouverte =
// hitpoints éditables dans le rvf Editor (glisser, Alt+clic : supprimer, double-clic : ajouter).
// VariAudio (comme la section de Cubase) : Correct Pitch, Straighten Curve, Scale Assistant,
// fonctions. Les réglages s'appliquent aux segments sélectionnés dans le rvf Editor (tous sinon).
void InspectorPane::DrawVariAudio(MediaItem* /*item*/, MediaItem_Take* take)
{
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    const float w = ImGui::GetContentRegionAvail().x;
    const vari::State st = vari::Request(take);
    const std::shared_ptr<const vari::Analysis> aHold = vari::Get(take);   // gardée pendant le dessin
    const vari::Analysis* a = aHold.get();
    if (!a)
    {
        if (st == vari::State::Failed) ImGui::TextDisabled("Pitch analysis failed");
        else ImGui::TextDisabled("Analyzing pitch...  %d %%", (int)(vari::Progress(take) * 100.f));
        return;
    }
    std::vector<char>& sel = vari::Selection(take);
    const int nn = (int)a->notes.size();
    int nsel = 0;
    for (int k = 0; k < nn; ++k) if (sel[(size_t)k]) ++nsel;
    ImGui::TextDisabled(nsel ? "%d of %d segments selected" : "%d segments (none selected: settings apply to all)", nsel ? nsel : nn, nn);
    ImGui::TextDisabled("rvf Editor: drag a segment, Up / Down, Alt+click: cut");
    ImGui::Dummy(ImVec2(0, 2.f * s));

    // Comparaison : toutes les corrections, ou celles des segments sélectionnés
    {
        const bool all = vari::Bypassed(take);
        const float bw = std::floor((w - 4.f * s) * 0.5f);
        if (all) { ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0xE8, 0xB0, 0x30, 255)); ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0x22, 0x1A, 0x08, 255)); }
        if (ImGui::Button("Bypass All", ImVec2(bw, 0)))
            deferred::Post([take, all] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                vari::SetBypassed(take, !all);
                vari::Commit(take, !all ? "rvfCubaseLayout: PitchLab bypass all" : "rvfCubaseLayout: PitchLab corrections on");
            });
        if (all) ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ui::Tooltip("Turn every pitch correction of this item off / on (compare)");
        ImGui::SameLine(0.f, 4.f * s);
        ImGui::BeginDisabled(nsel == 0);
        if (ImGui::Button("Bypass Selected", ImVec2(w - bw - 4.f * s, 0)))
            deferred::Post([take] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                vari::ToggleSelectedOff(take);
                vari::Commit(take, "rvfCubaseLayout: PitchLab bypass selected");
            });
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(nsel ? "Turn the correction of the selected segments off / on" : "Select segments in the rvf Editor first");
    }
    ImGui::Dummy(ImVec2(0, 2.f * s));

    // Segments visés : la sélection, sinon tous
    auto targets = [&] {
        std::vector<int> t;
        for (int k = 0; k < nn; ++k) if (!nsel || sel[(size_t)k]) t.push_back(k);
        return t;
    };
    const std::vector<int> tg = targets();
    // Valeurs des segments visés : un glisser à la main remet Correct Pitch du segment à 0, les
    // valeurs peuvent donc différer (affichées « min-max % », le curseur sur la plus grande)
    auto spread = [&](float vari::Edit::*field, float* mn, float* mx) {
        *mn = 1e9f; *mx = -1e9f;
        for (int k : tg)
        {
            const float v = vari::GetEdit(take, a->notes[(size_t)k]).*field;
            *mn = std::min(*mn, v); *mx = std::max(*mx, v);
        }
        if (tg.empty()) *mn = *mx = 0.f;
    };
    const float valueW = std::floor(ImGui::CalcTextSize("100-100 %").x + 8.f * s);
    const float rowH = std::floor(fs + 8.f * s);
    bool release = false;
    auto slider = [&](const char* id, const char* label, float vari::Edit::*field, const char* tip, float resetV) {
        // Portée visible dans le libellé : sélection de l'éditeur, sinon tous les segments
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
        ImGui::TextDisabled(nsel ? "(%d selected)" : "(all segments)", nsel);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        float mn = 0.f, mx = 0.f;
        spread(field, &mn, &mx);
        float v = mx;
        if (ui::LineSlider(id, &v, w - valueW, rowH, resetV, col::VolumeBlue))
            for (int k : tg)
            {
                vari::Edit e = vari::GetEdit(take, a->notes[(size_t)k]);
                e.*field = std::clamp(v, 0.f, 1.f);
                vari::SetEdit(take, a->notes[(size_t)k], e);
            }
        if (ImGui::IsItemHovered())
            ui::Tooltip("%s\nApplies to the segments selected in the rvf Editor (all if none)", tip);
        if (ImGui::IsItemDeactivatedAfterEdit()) release = true;
        char t[24];
        if (std::lround(mn * 100.f) != std::lround(mx * 100.f) && !ImGui::IsItemActive())
            std::snprintf(t, sizeof(t), "%.0f-%.0f %%", mn * 100.f, mx * 100.f);
        else std::snprintf(t, sizeof(t), "%.0f %%", v * 100.f);
        const float tw = ImGui::CalcTextSize(t).x;
        ImGui::GetWindowDrawList()->AddText(ImVec2(o.x + w - tw, o.y + (rowH - fs) * 0.5f), col::Text, t);
    };
    slider("##vacorrect", "Correct Pitch", &vari::Edit::quant,
           "Moves each segment toward the nearest semitone\n(or the nearest note of the editor scale)", 0.f);
    slider("##vastraight", "Straighten Curve", &vari::Edit::straight,
           "Flattens the pitch curve inside each segment\n(less vibrato and drift)", 0.f);
    slider("##vaamount", "Amount", &vari::Edit::amount,
           "How much of the correction is heard: hand moves, Correct Pitch and Straighten\n(100 %: all of it, 0 %: the original pitch)", 1.f);
    // Volume des segments (étape 3) : enveloppe de volume de la prise
    {
        ImGui::TextUnformatted("Volume");
        ImGui::SameLine();
        ImGui::TextDisabled(nsel ? "(%d selected)" : "(all segments)", nsel);
        float mn = 0.f, mx = 0.f;
        spread(&vari::Edit::gain, &mn, &mx);
        float g = mx;
        ImGui::SetNextItemWidth(w);
        if (ImGui::SliderFloat("##vagain", &g, -24.f, 12.f, "%+.1f dB"))
            for (int k : tg)
            {
                vari::Edit e = vari::GetEdit(take, a->notes[(size_t)k]);
                e.gain = std::abs(g) < 0.05f ? 0.f : g;
                vari::SetEdit(take, a->notes[(size_t)k], e);
            }
        if (ImGui::IsItemHovered())
            ui::Tooltip("Volume of each segment (take volume envelope)\nApplies to the segments selected in the rvf Editor (all if none)\nCtrl+click: type a value");
        if (ImGui::IsItemDeactivatedAfterEdit()) release = true;
    }
    // Timing (outil Warp) : stretch markers de la prise
    if (const int nw = vari::WarpMarkerCount(take); nw > 0)
    {
        char wl[48];
        std::snprintf(wl, sizeof(wl), "Reset Warp (%d markers)", nw);
        if (ImGui::Button(wl, ImVec2(w, 0)))
            deferred::Post([take] {
                if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
                Undo_BeginBlock2(nullptr);
                vari::ResetWarp(take);
                vari::Commit(take, "rvfCubaseLayout: PitchLab reset warp");
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: PitchLab reset warp", -1);
            });
        if (ImGui::IsItemHovered()) ui::Tooltip("Remove the stretch markers of this event: the segments get their original timing back");
    }
    if (release) deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab"); });

    // --- Scale Assistant ------------------------------------------------------------------------
    ImGui::Dummy(ImVec2(0, 4.f * s));
    ImGui::SeparatorText("Scale Assistant");
    vari::Scale sc = vari::GetScale(take);
    bool scChanged = false;
    int nr = 0, ns = 0;
    const char* const* roots = vari::RootNames(&nr);
    const char* const* scales = vari::ScaleNames(&ns);
    ImGui::TextUnformatted("Editor Scale");
    const float rootW = std::floor(w * 0.28f);
    ImGui::SetNextItemWidth(rootW);
    if (ImGui::Combo("##varoot", &sc.root, roots, nr)) scChanged = true;
    ImGui::SameLine(0.f, 2.f * s);
    ImGui::SetNextItemWidth(w - rootW - 2.f * s);
    if (ImGui::Combo("##vascale", &sc.type, scales, ns)) scChanged = true;
    if (ImGui::Checkbox("Show Scale Note Guides", &sc.guides)) scChanged = true;
    if (ImGui::IsItemHovered())
        ui::Tooltip(sc.type == 0 ? "Choose a scale (not Chromatic) to see its notes in the rvf Editor"
                                       : "Tints the rows of the scale notes in the rvf Editor (root darker)");
    if (ImGui::Checkbox("Snap Pitch Editing", &sc.snap)) scChanged = true;
    if (ImGui::IsItemHovered()) ui::Tooltip("Dragging a segment snaps to the notes of the scale\n(off: to any semitone)");
    if (scChanged)
    {
        vari::SetScale(take, sc);
        deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab scale"); });
    }
    if (ImGui::Button("Quantize Pitches", ImVec2(w, 0)))
    {
        for (int k : tg)
        {
            vari::Edit e = vari::GetEdit(take, a->notes[(size_t)k]);
            e.quant = 1.f;
            vari::SetEdit(take, a->notes[(size_t)k], e);
        }
        deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab quantize pitches"); });
    }
    if (ImGui::IsItemHovered()) ui::Tooltip("Correct Pitch 100 %%: every segment on its note (of the scale if one is chosen)");

    // --- Fonctions --------------------------------------------------------------------------------
    ImGui::Dummy(ImVec2(0, 4.f * s));
    ImGui::SeparatorText("Functions");
    const float half = std::floor((w - 4.f * s) * 0.5f);
    if (ImGui::Button(nsel ? "Reset Selected" : "Reset All", ImVec2(half, 0)))
    {
        vari::ResetEdits(take, nsel > 0);
        deferred::Post([take] { vari::Commit(take, "rvfCubaseLayout: PitchLab reset"); });
    }
    if (ImGui::IsItemHovered()) ui::Tooltip("Back to the original pitch");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Extract MIDI", ImVec2(w - half - 4.f * s, 0)))
        deferred::Post([take] { if (ValidatePtr2(nullptr, take, "MediaItem_Take*")) vari::ExtractMidi(take); });
    if (ImGui::IsItemHovered()) ui::Tooltip("New MIDI track under this one: one note per segment (corrected pitch)");
    if (ImGui::Button("Re-analyze", ImVec2(w, 0))) vari::Reanalyze(take);
    if (ImGui::IsItemHovered()) ui::Tooltip("Detect the pitch and the segments again\n(edits stay on the segments found at the same place)");

    // Plage de l'enveloppe de hauteur de REAPER : les corrections au-delà sont écrêtées
    const int range = vari::PitchEnvRange();
    if (range > 0 && range < 12)
    {
        ImGui::Dummy(ImVec2(0, 4.f * s));
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0xF0, 0xA0, 0x50, 255));
        ImGui::TextWrapped("REAPER's take pitch envelope range is +/- %d semitones: bigger corrections are clipped.", range);
        ImGui::PopStyleColor();
        if (ImGui::Button("Set the range to 24 semitones", ImVec2(w, 0))) vari::SetPitchEnvRange(24);
        if (ImGui::IsItemHovered())
            ui::Tooltip("Preferences > Editing Behavior > Envelope Display > Default pitch envelope range");
    }
}

void InspectorPane::DrawHitpoints(MediaItem* item, MediaItem_Take* take)
{
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    hp::Params p = hp::Get(take);
    // Première utilisation de la section pour cette prise : la détection s'active (marqueurs « HP »)
    if (!p.active)
    {
        p.active = true;
        deferred::Post([take, p] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            hp::Set(take, p);
            hp::Refresh(take);
        });
    }
    bool changed = false, release = false;
    const float w = ImGui::GetContentRegionAvail().x;
    const float valueW = std::floor(ImGui::CalcTextSize("100 %").x + 8.f * s);
    const float rowH = std::floor(fs + 8.f * s);

    ImGui::TextDisabled("rvf Editor: drag a hitpoint, Alt+click: delete, double-click: add");
    ImGui::Dummy(ImVec2(0, 2.f * s));
    auto slider = [&](const char* id, const char* label, float* value, float reset) {
        ImGui::TextUnformatted(label);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        float v01 = *value / 100.f;
        if (ui::LineSlider(id, &v01, w - valueW, rowH, reset / 100.f, col::VolumeBlue))
        { *value = std::round(v01 * 1000.f) / 10.f; changed = true; }
        if (ImGui::IsItemDeactivatedAfterEdit()) release = true;
        char t[16];
        if (value == &p.threshold && *value <= 0.f) std::snprintf(t, sizeof(t), "Off");
        else std::snprintf(t, sizeof(t), "%.0f %%", *value);
        const float tw = ImGui::CalcTextSize(t).x;
        ImGui::GetWindowDrawList()->AddText(ImVec2(o.x + w - tw, o.y + (rowH - fs) * 0.5f), col::Text, t);
    };
    slider("##hpthr", "Threshold", &p.threshold, 0.f);
    if (ImGui::IsItemHovered())
    {
        if (p.threshold <= 0.f) ui::Tooltip("Off: no hitpoints detected, none shown on the item in the project");
        else ui::Tooltip("Minimum peak level: %.1f dB", hp::ThresholdDb(p));
    }
    slider("##hpint", "Intensity", &p.intensity, 20.f);   // remise à zéro : 20 %

    const float labelW = std::floor(ImGui::CalcTextSize("Minimum Length").x + 10.f * s);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Minimum Length");
    ImGui::SameLine(labelW);
    ImGui::SetNextItemWidth(w - labelW);
    if (ImGui::DragInt("##hpminlen", &p.minLenMs, 0.5f, 1, 2000, "%d ms", ImGuiSliderFlags_AlwaysClamp)) changed = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) release = true;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Beats");
    ImGui::SameLine(labelW);
    ImGui::SetNextItemWidth(w - labelW);
    int nb = 0;
    const char* const* beats = hp::BeatLabels(&nb);
    if (ImGui::Combo("##hpbeats", &p.beats, beats, nb)) changed = release = true;

    // Nombre de hitpoints, Re-analyze, Remove All
    char info[64];
    std::snprintf(info, sizeof(info), "%d hitpoints", hp::IsLive(take) ? (int)hp::Preview(take).size() : hp::Count(take));
    ImGui::TextDisabled("%s", info);
    const float half = std::floor((w - 4.f * s) * 0.5f);
    if (ImGui::Button("Re-analyze", ImVec2(half, 0)))
        deferred::Post([take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            hp::ReAnalyze(take);
            trk::UndoPoint("rvfCubaseLayout: hitpoints", 4);
        });
    if (ImGui::IsItemHovered()) ui::Tooltip("Analyze the audio again (after editing the source)");
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("Remove All", ImVec2(w - half - 4.f * s, 0)))
    {
        deferred::Post([take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            hp::RemoveAll(take);
            UpdateArrange();
            trk::UndoPoint("rvfCubaseLayout: remove hitpoints", 4);
        });
    }
    if (ImGui::IsItemHovered()) ui::Tooltip("Remove every hitpoint (moving a setting detects them again)");

    // Create
    ImGui::Dummy(ImVec2(0, 4.f * s));
    ImGui::SeparatorText("Create");
    static const hp::Create kCreate[] = { hp::Create::Slices, hp::Create::Groove, hp::Create::Markers, hp::Create::Regions,
                                          hp::Create::Events, hp::Create::WarpMarkers, hp::Create::MidiNotes };
    for (hp::Create c : kCreate)
    {
        if (ImGui::Button(hp::CreateLabel(c), ImVec2(w, 0)))
            deferred::Post([item, c] { if (ValidatePtr2(nullptr, item, "MediaItem*")) hp::RunCreate(item, c); });
        if (ImGui::IsItemHovered()) ui::Tooltip("%s", hp::CreateTip(c));
    }

    // Pendant un glisser : aperçu en mémoire seulement (instantané). Au relâchement (ou pour un
    // réglage ponctuel : Beats, Edit) : réglages et marqueurs écrits après la frame.
    if (changed) hp::SetLive(take, p);
    if (release)
        deferred::Post([take] {
            if (!ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
            hp::Commit(take);
            trk::UndoPoint("rvfCubaseLayout: hitpoints", 4);
        });
}

// Rangée de boutons d'état (comme le haut de l'Inspector de Cubase), avec retour à la ligne
void InspectorPane::DrawButtons(MediaTrack* tr)
{
    const float s = ui::S();
    const float b = 22.f * s, gap = 3.f * s;
    const float avail = ImGui::GetContentRegionAvail().x;
    float x = 0.f;
    auto next = [&](bool groupGap = false)
    {
        x += b + gap;
        const float extra = groupGap ? 5.f * s : 0.f;
        if (x + extra + b <= avail) { ImGui::SameLine(0.f, gap + extra); x += extra; }
        else x = 0.f;
    };

    const int  am    = (int)GetMediaTrackInfo_Value(tr, "I_AUTOMODE");
    const bool arm   = GetMediaTrackInfo_Value(tr, "I_RECARM") != 0.0;
    const int  mon   = (int)GetMediaTrackInfo_Value(tr, "I_RECMON");
    const bool phase = GetMediaTrackInfo_Value(tr, "B_PHASE") != 0.0;
    const bool fxOn  = GetMediaTrackInfo_Value(tr, "I_FXEN") != 0.0;
    const ImVec2 sz(b, b);

    const bool mute = GetMediaTrackInfo_Value(tr, "B_MUTE") != 0.0;
    if (ui::ToggleButton("m", "M", mute, col::Mute, sz, "Mute"))
    { SetMediaTrackInfo_Value(tr, "B_MUTE", mute ? 0 : 1); trk::CopyToLinked(tr, "B_MUTE"); trk::UndoPoint("rvfCubaseLayout: mute"); }
    next();
    if (ui::ToggleButton("s", trk::SoloLabel(tr), trk::SoloOn(tr), trk::SoloColor(tr), sz, trk::SoloTip(tr))) trk::SoloClick(tr);
    next(true);
    if (ui::ToggleButton("r", "R", am >= 1, col::Read, sz, "Read automation"))
    { SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 1 ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: automation mode"); }
    next();
    if (ui::ToggleButton("w", "W", am >= 2, col::Write, sz, "Write automation (Touch)"))
    { SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 2 ? 1 : 2); trk::UndoPoint("rvfCubaseLayout: automation mode"); }
    next(true);
    if (ui::ToggleButton("arm", "", arm, col::Arm, sz, "Record enable"))
    { SetMediaTrackInfo_Value(tr, "I_RECARM", arm ? 0 : 1); trk::CopyToLinked(tr, "I_RECARM"); trk::UndoPoint("rvfCubaseLayout: record enable"); }
    next();
    const char* monTip = mon == 2 ? "Monitoring: auto (not when playing)\nRight-click: change mode" :
                                    "Input monitoring\nRight-click: auto mode";
    if (ui::ToggleButton("mon", ICON_VOLUME_2, mon != 0, col::Monitor, sz, monTip))
    { SetMediaTrackInfo_Value(tr, "I_RECMON", mon ? 0 : 1); trk::CopyToLinked(tr, "I_RECMON"); trk::UndoPoint("rvfCubaseLayout: monitoring"); }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
    { SetMediaTrackInfo_Value(tr, "I_RECMON", mon == 2 ? 1 : 2); trk::CopyToLinked(tr, "I_RECMON"); trk::UndoPoint("rvfCubaseLayout: monitoring"); }
    next(true);
    // Icône de phase de la police rvf (U+EF05) ; sinon la lettre Ø
    if (ui::ToggleButton("phase", theme::ExternalGlyph("#phase") ? "#phase" : "\xC3\x98", phase, col::Accent, sz, "Invert phase"))
    { SetMediaTrackInfo_Value(tr, "B_PHASE", phase ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: phase"); }
    next();
    if (ui::ToggleButton("fx", ICON_POWER, fxOn, col::GlobalOn, sz, fxOn ? "Inserts active (click to bypass)" : "Inserts bypassed"))
    { SetMediaTrackInfo_Value(tr, "I_FXEN", fxOn ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: bypass inserts", trk::kUndoFx); }
    next(true);
    // Freeze Channel : gelée -> clic = dégeler ; sinon la fenêtre d'options (Tail Size) puis le gel
    const bool frozen = trk::IsFrozen(tr);
    if (ui::ToggleButton("freeze", "", frozen, col::Freeze, sz, frozen ? "Unfreeze Channel" : "Freeze Channel"))
    {
        if (frozen) deferred::Post([tr] { trk::Freeze(tr, false); });
        else freezedialog::Open(tr);
    }
    ui::FreezeIcon(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), frozen ? IM_COL32(0x1A, 0x1A, 0x1A, 255) : col::Text);
}

// Volume, pan, délai de piste : un cadre de trois lignes, comme l'Inspector de Cubase
//   [◢  ━━━━━━━━━━━●──────  0.00 dB]
//   [◣◢ ─────────●────────        C]
//   [⏱                      0.00 ms]
void InspectorPane::DrawLevels(MediaTrack* tr)
{
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float rowH = 24.f * s, iconW = 24.f * s, valueW = 62.f * s, pad = 6.f * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Mode « stereo pan » : une ligne de plus (largeur) ; le délai passe en dernière ligne
    const int panMode = trk::PanMode(tr);
    const int delayRow = panMode == 5 ? 3 : 2, rowsN = delayRow + 1;
    ui::FieldBox(o, ImVec2(o.x + w, o.y + rowsN * rowH));
    for (int k = 1; k < rowsN; ++k) ui::FieldSeparator(o.x + 1.f, o.x + w - 1.f, o.y + k * rowH);
    const float sliderX = o.x + iconW, sliderW = std::max(30.f * s, w - iconW - valueW - pad);
    const float fs = ImGui::GetFontSize();

    auto value = [&](int row, const char* t)
    {
        const float tw = ImGui::CalcTextSize(t).x;
        dl->AddText(ImVec2(o.x + w - pad - tw, std::floor(o.y + row * rowH + (rowH - fs) * 0.5f)), col::Text, t);
    };
    auto iconArea = [&](int row, const char* tip)
    {
        ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + row * rowH));
        ImGui::InvisibleButton(tip, ImVec2(iconW, rowH));
        if (ImGui::IsItemHovered()) ui::Tooltip("%s", tip);
    };
    const ImU32 ic = col::Text;
    const float lx = o.x + pad;

    // Volume : triangle ◢
    {
        const float cy = o.y + rowH * 0.5f, tb = std::floor(cy + 4.f * s), tt = tb - 8.f * s;
        if (!ui::ExternalIcon(dl, ImVec2(lx + 6.f * s, cy), ic, "#volume"))
            dl->AddTriangleFilled(ImVec2(lx, tb), ImVec2(lx + 11.f * s, tb), ImVec2(lx + 11.f * s, tt), ic);
        iconArea(0, "Volume");
        const double vol = GetMediaTrackInfo_Value(tr, "D_VOL");
        float pos = trk::VolToPos(vol);
        ImGui::SetCursorScreenPos(ImVec2(sliderX, o.y));
        if (ui::LineSlider("##vol", &pos, sliderW, rowH, trk::DbToPos(0.f), col::VolumeBlue))
            trk::SetTrackParam(tr, "D_VOL", trk::PosToVol(pos));
        if (ImGui::IsItemActive()) trk::Hold(tr, "D_VOL");   // automation Touch
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: volume");
        char t[32];
        trk::FormatDb(vol, t, sizeof(t));
        value(0, t);
    }
    // Pan : deux triangles ◣◢
    {
        const float cy = o.y + rowH * 1.5f, tb = std::floor(cy + 4.f * s), tt = tb - 8.f * s;
        const float l = lx, r = lx + 12.f * s, m = (l + r) * 0.5f, g = 0.5f * s;
        if (!ui::ExternalIcon(dl, ImVec2(m, cy), ic, "#pan"))
        {
            dl->AddTriangleFilled(ImVec2(l, tt), ImVec2(l, tb), ImVec2(m - g, tb), ic);
            dl->AddTriangleFilled(ImVec2(r, tt), ImVec2(m + g, tb), ImVec2(r, tb), ic);
        }
        iconArea(1, "Pan  (right-click: pan mode)");
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##panmode");
        ImGui::SetCursorScreenPos(ImVec2(sliderX, o.y + rowH));
        char t[32];
        if (panMode == 6)   // dual pan : L et R
        {
            float panL = (float)GetMediaTrackInfo_Value(tr, "D_DUALPANL"), panR = (float)GetMediaTrackInfo_Value(tr, "D_DUALPANR");
            if (ui::RangePan("##dualpan", &panL, &panR, sliderW, rowH, true))
            { trk::SetTrackParam(tr, "D_DUALPANL", panL); trk::SetTrackParam(tr, "D_DUALPANR", panR); }
            if (ImGui::IsItemActive()) { trk::Hold(tr, "D_DUALPANL"); trk::Hold(tr, "D_DUALPANR"); }
            if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: pan");
            if (ImGui::IsItemHovered()) ui::Tooltip("Dual pan - drag L, R or the range | right-click: pan mode");
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##panmode");
            trk::FormatPanRange(panL, panR, t, sizeof(t));
        }
        else
        {
            float pan = (float)GetMediaTrackInfo_Value(tr, "D_PAN");
            float pos = (pan + 1.f) * 0.5f;
            if (ui::LineSlider("##pan", &pos, sliderW, rowH, 0.5f, 0))
                trk::SetTrackParam(tr, "D_PAN", std::clamp(pos * 2.f - 1.f, -1.f, 1.f));
            if (ImGui::IsItemActive()) trk::Hold(tr, "D_PAN");
            if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: pan");
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##panmode");
            trk::FormatPan(pan, t, sizeof(t));
        }
        value(1, t);
        if (ImGui::BeginPopup("##panmode")) { trk::PanModeMenuItems(tr); ImGui::EndPopup(); }
    }
    // Stereo pan : largeur (ligne en plus)
    if (panMode == 5)
    {
        const float cy = o.y + rowH * 2.5f;
        dl->AddText(theme::Bold(), fs, ImVec2(lx + 1.f * s, std::floor(cy - fs * 0.5f)), ic, "W");   // largeur
        iconArea(2, "Stereo width");
        float width = (float)GetMediaTrackInfo_Value(tr, "D_WIDTH");
        float pos = (width + 1.f) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(sliderX, o.y + 2.f * rowH));
        if (ui::LineSlider("##width", &pos, sliderW, rowH, 1.f, 0))
            trk::SetTrackParam(tr, "D_WIDTH", std::clamp(pos * 2.f - 1.f, -1.f, 1.f));
        if (ImGui::IsItemActive()) trk::Hold(tr, "D_WIDTH");
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: width");
        char t[16];
        std::snprintf(t, sizeof(t), "%d%%", (int)std::lround(width * 100.0));
        value(2, t);
    }
    // Délai de piste (décalage de lecture du média, en ms ou en échantillons selon REAPER) :
    // glisser horizontalement sur la ligne, Shift = fin, double-clic = 0, Ctrl+clic = saisir.
    {
        const float cy = o.y + rowH * (delayRow + 0.5f);
        if (!ui::ExternalIcon(dl, ImVec2(lx + 6.f * s, cy), ic, "#delay"))
        {
            dl->AddCircle(ImVec2(lx + 6.f * s, cy), 5.5f * s, ic, 16, 1.5f * s);
            dl->AddLine(ImVec2(lx + 6.f * s, cy), ImVec2(lx + 6.f * s, cy - 3.5f * s), ic, 1.5f * s);
            dl->AddLine(ImVec2(lx + 6.f * s, cy), ImVec2(lx + 8.5f * s, cy + 1.5f * s), ic, 1.5f * s);
        }
        iconArea(delayRow, "Track delay (playback offset)");
        const int flags = (int)GetMediaTrackInfo_Value(tr, "I_PLAY_OFFSET_FLAG");
        const bool samples = (flags & 2) != 0, bypassed = (flags & 1) != 0;
        const double off = GetMediaTrackInfo_Value(tr, "D_PLAY_OFFSET");
        const float lo = samples ? -48000.f : -500.f, hi = samples ? 48000.f : 500.f;
        float shown = bypassed ? 0.f : (float)(samples ? off : off * 1000.0);
        auto apply = [&](float v)
        {
            v = std::clamp(v, lo, hi);
            SetMediaTrackInfo_Value(tr, "D_PLAY_OFFSET", samples ? v : v / 1000.0);
            SetMediaTrackInfo_Value(tr, "I_PLAY_OFFSET_FLAG", flags & ~1);   // active le décalage
        };

        ImGui::SetCursorScreenPos(ImVec2(sliderX, o.y + delayRow * rowH));
        ImGui::InvisibleButton("##delay", ImVec2(w - iconW, rowH));
        const ImGuiIO& io = ImGui::GetIO();
        const bool hov = ImGui::IsItemHovered();
        if (hov) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); ui::Tooltip("Drag: change (Shift: fine)\nDouble-click: 0\nCtrl+click: type a value"); }
        if (hov && io.KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        { m_delayEdit = shown; ImGui::OpenPopup("##delayedit"); }
        else if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { apply(0.f); trk::UndoPoint("rvfCubaseLayout: track delay"); }
        else if (ImGui::IsItemActive() && !io.KeyCtrl && io.MouseDelta.x != 0.f)
        {
            apply(shown + io.MouseDelta.x * (samples ? 1.f : 0.1f) * (io.KeyShift ? 0.1f : 1.f));
            ImGui::MarkItemEdited(ImGui::GetItemID());
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: track delay");
        if (hov) dl->AddRectFilled(ImVec2(sliderX, o.y + delayRow * rowH + 1.f), ImVec2(o.x + w - 1.f, o.y + rowsN * rowH - 1.f), IM_COL32(255, 255, 255, 10));

        char t[32];
        std::snprintf(t, sizeof(t), samples ? "%.0f smp" : "%.2f ms", shown);
        value(delayRow, t);

        if (ImGui::BeginPopup("##delayedit"))
        {
            ImGui::SetNextItemWidth(120.f * s);
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            if (ImGui::InputFloat(samples ? "smp" : "ms", &m_delayEdit, 0.f, 0.f, samples ? "%.0f" : "%.2f",
                                  ImGuiInputTextFlags_EnterReturnsTrue))
            {
                apply(m_delayEdit);
                trk::UndoPoint("rvfCubaseLayout: track delay");
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + rowsN * rowH));
    ImGui::Dummy(ImVec2(w, 0.f));
}

void InspectorPane::DrawRouting(MediaTrack* tr, bool alignRows)
{
    char buf[256];
    // Entrée : piste source, ou entrée d'enregistrement (MIDI : le canal a sa propre ligne)
    const int in = (int)GetMediaTrackInfo_Value(tr, "I_RECINPUT");
    MediaTrack* src = trk::InputTrack(tr);
    const bool midi = !src && in >= 0 && (in & 4096);
    if (src) GetTrackName(src, buf, sizeof(buf));
    else trk::FormatRecInput(midi ? (in & ~31) : in, buf, sizeof(buf));
    if (ui::ValueRow("in", ICON_LOG_IN, buf)) ImGui::OpenPopup("inputs");
    if (ImGui::IsItemHovered()) ui::Tooltip("Input\nClick: record input, or another track");
    if (ImGui::BeginPopup("inputs")) { trk::InputMenuItems(tr); ImGui::EndPopup(); }

    // Canal MIDI (comme « Any Input » / « Channel 1 » de Cubase)
    if (midi)
    {
        const int ch = in & 31;
        if (ch == 0) std::snprintf(buf, sizeof(buf), "Any Input");
        else         std::snprintf(buf, sizeof(buf), "Channel %d", ch);
        if (ui::ValueRow("midich", ICON_KEYBOARD_MUSIC, buf)) ImGui::OpenPopup("midich");
        if (ImGui::IsItemHovered()) ui::Tooltip("MIDI input channel");
        if (ImGui::BeginPopup("midich"))
        {
            for (int c = 0; c <= 16; ++c)
            {
                char label[24];
                if (c == 0) std::snprintf(label, sizeof(label), "Any Input");
                else        std::snprintf(label, sizeof(label), "Channel %d", c);
                if (ImGui::MenuItem(label, nullptr, c == ch))
                {
                    SetMediaTrackInfo_Value(tr, "I_RECINPUT", (in & ~31) | c);
                    trk::UndoPoint("rvfCubaseLayout: MIDI input channel");
                }
                if (c == 0) ImGui::Separator();
            }
            ImGui::EndPopup();
        }
    }
    // même hauteur qu'une ligne collée à la précédente (bord partagé : 1 px et l'espacement en moins)
    else if (alignRows) ImGui::Dummy(ImVec2(0.f, metric::RowHeight * ui::S() - 1.f - ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.f, 3.f * ui::S()));   // bloc entrée / bloc sortie, comme Cubase

    // Sortie : Master / dossier parent, aucune, ou une autre piste (liste avec recherche)
    static char s_search[64] = {};
    trk::OutputLabel(tr, buf, sizeof(buf));
    // Sortie vers le master de REAPER (sortie finale, à part) en vert pâle
    const bool toMaster = !trk::OutputTrack(tr) && !GetParentTrack(tr) && GetMediaTrackInfo_Value(tr, "B_MAINSEND") != 0.0;
    if (ui::ValueRow("out", ICON_LOG_OUT, buf, nullptr, true, toMaster ? col::OutputMaster : 0)) ImGui::OpenPopup("outputs");
    if (ImGui::IsItemHovered()) ui::Tooltip("Output\nClick: Master, None or another track");
    if (ImGui::BeginPopup("outputs")) { trk::OutputMenu(tr, s_search, sizeof(s_search)); ImGui::EndPopup(); }
}

// Section MIDI Map : noms des notes de la piste (comme une Drum Map de Cubase, sans remap) ; avec une map,
// l'éditeur MIDI montre la liste des sons (M | Pitch | Name | Snap) au lieu du clavier. Noms : noms de notes
// de la piste dans REAPER ; GM Map : GM pour celles qui n'en ont pas. Le Snap de chaque son se règle dans la
// liste de l'éditeur. La forme des notes (losanges / longueurs) est dans la barre de l'éditeur.
void InspectorPane::DrawDrumMap(MediaTrack* tr)
{
    const drum::Settings st = drum::Get(tr);
    if (ui::ValueRow("midimap", ICON_LIST, drum::MapLabel(st), "Map")) ImGui::OpenPopup("midimap");
    if (ImGui::IsItemHovered()) ui::Tooltip("Note names of this track. With a map, the MIDI editor shows the list of sounds\n(names, Snap, mute) instead of the keyboard");
    if (ImGui::BeginPopup("midimap")) { drum::MapMenuItems(tr); ImGui::EndPopup(); }

    if (!st.drum) return;
    if (ui::ValueRow("drumrows", ICON_LAYERS, st.namedOnly ? "Named sounds" : "All notes", "Rows")) ImGui::OpenPopup("drumrows");
    if (ImGui::IsItemHovered()) ui::Tooltip("Rows of the MIDI editor: all 128 notes, or only the named sounds\n(notes that are used always get a row)");
    if (ImGui::BeginPopup("drumrows")) { drum::RowsMenuItems(tr); ImGui::EndPopup(); }
}

// Canaux de la piste et envoi vers le parent (comme « Track channels » et « Master send channels
// from/to » de la fenêtre Routing de REAPER)
void InspectorPane::DrawChannels(MediaTrack* tr)
{
    const int nch = (int)GetMediaTrackInfo_Value(tr, "I_NCHAN");
    const bool toParent = GetMediaTrackInfo_Value(tr, "B_MAINSEND") != 0.0;
    const int sendN = (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH");    // 0 = tous, 1 = mono
    const int offs  = (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_OFFS");   // canal de départ sur le parent
    MediaTrack* parent = GetParentTrack(tr);
    if (!parent) parent = GetMasterTrack(nullptr);
    const int parentN = std::max(2, (int)GetMediaTrackInfo_Value(parent, "I_NCHAN"));
    const int used = sendN == 0 ? nch : sendN;   // canaux réellement envoyés
    char v[32];

    // Nombre de canaux de la piste
    std::snprintf(v, sizeof(v), "%d", nch);
    if (ui::ValueRow("nchan", ICON_LAYERS, v, "Audio channels")) ImGui::OpenPopup("nchanmenu");
    if (ImGui::IsItemHovered()) ui::Tooltip("Number of audio channels of this track (REAPER: Track channels)");
    if (ImGui::BeginPopup("nchanmenu"))
    {
        for (int n = 2; n <= 64; n += 2)
        {
            std::snprintf(v, sizeof(v), "%d", n);
            if (ImGui::MenuItem(v, nullptr, n == nch))
            {
                SetMediaTrackInfo_Value(tr, "I_NCHAN", n);
                if (n > 2) trk::SetMultichannelMeter(tr, true);   // sinon REAPER ne mesure que 2 canaux
                trk::UndoPoint("rvfCubaseLayout: track channels");
            }
        }
        ImGui::EndPopup();
    }

    // Items plus larges que la piste : REAPER ne lit que les canaux de la piste (le reste est
    // perdu). On le signale, avec un bouton pour ajuster.
    // Cache : la piste peut avoir des milliers d'items. Ajout / suppression d'items, changement de prise,
    // de mode de canaux ou de source passent par un point d'annulation (compteur d'état du projet) ; par
    // prudence (scripts, sources remplacées sans point d'annulation), relecture au moins chaque seconde.
    const int psc = GetProjectStateChangeCount(nullptr);
    const unsigned long tick = GetTickCount();
    if (tr != m_itemChTrack || psc != m_itemChPsc || tick - m_itemChTick >= 1000)
    {
        m_itemChTrack = tr;
        m_itemChPsc = psc;
        m_itemChTick = tick;
        m_itemCh = 0;
        for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i)
            if (MediaItem_Take* tk = GetActiveTake(GetTrackMediaItem(tr, i)))
            {
                const int mode = (int)GetMediaItemTakeInfo_Value(tk, "I_CHANMODE");
                if (mode != 0 && mode != 1) continue;   // prise en mono / paire : pas plus de 2 canaux
                if (PCM_source* src = GetMediaItemTake_Source(tk)) m_itemCh = std::max(m_itemCh, GetMediaSourceNumChannels(src));
            }
    }
    const int itemCh = m_itemCh;
    if (itemCh > nch)
    {
        const int want = std::min(64, (itemCh + 1) / 2 * 2);   // REAPER : nombre pair
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Items have %d channels, track plays %d", itemCh, nch);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col::Mute));
        ImGui::TextWrapped("%s", msg);
        ImGui::PopStyleColor();
        std::snprintf(msg, sizeof(msg), "Set track to %d channels", want);
        if (ImGui::Button(msg, ImVec2(-FLT_MIN, 0.f)))
        {
            SetMediaTrackInfo_Value(tr, "I_NCHAN", want);
            trk::SetMultichannelMeter(tr, true);
            trk::UndoPoint("rvfCubaseLayout: track channels");
        }
    }

    // Vu-mètres : stéréo (2 barres) ou multicanal (une barre par canal)
    const bool multi = trk::MultichannelMeter(tr);
    const bool follow = settings::MeterFollowsChannels();
    if (ui::ValueRow("vumode", ICON_AUDIO_LINES, follow ? (multi ? "Auto (multichannel)" : "Auto (stereo)") : (multi ? "Multichannel" : "Stereo"), "Meters"))
        ImGui::OpenPopup("vumodemenu");
    if (ImGui::IsItemHovered()) ui::Tooltip("Meter display (REAPER track meter mode)");
    if (ImGui::BeginPopup("vumodemenu"))
    {
        if (ImGui::MenuItem("Follow track channels (all tracks)", nullptr, follow))
        { settings::SetMeterFollowsChannels(!follow); trk::SyncMeterModes(); }
        ImGui::Separator();
        if (ImGui::MenuItem("Stereo peaks", nullptr, !multi, !follow))
        { trk::SetMultichannelMeter(tr, false); trk::UndoPoint("rvfCubaseLayout: meter mode"); }
        if (ImGui::MenuItem("Multichannel peaks", nullptr, multi, !follow))
        { trk::SetMultichannelMeter(tr, true); trk::UndoPoint("rvfCubaseLayout: meter mode"); }
        ImGui::EndPopup();
    }

    // Envoi vers le parent : quels canaux (« All » ou les N premiers)...
    if (sendN == 0) std::snprintf(v, sizeof(v), "All");
    else if (sendN == 1) std::snprintf(v, sizeof(v), "Mono (1)");
    else std::snprintf(v, sizeof(v), "1-%d", sendN);
    if (ui::ValueRow("sendn", ICON_LOG_OUT, v, inFolderLabel(tr), toParent)) ImGui::OpenPopup("sendnmenu");
    if (ImGui::IsItemHovered()) ui::Tooltip(toParent ? "Channels sent to the parent / master" : "Parent / master send is off (Routing > Output)");
    if (ImGui::BeginPopup("sendnmenu"))
    {
        if (ImGui::MenuItem("All", nullptr, sendN == 0))
        { SetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH", 0); trk::UndoPoint("rvfCubaseLayout: parent send channels"); }
        if (ImGui::MenuItem("Mono (1)", nullptr, sendN == 1))
        { SetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH", 1); trk::UndoPoint("rvfCubaseLayout: parent send channels"); }
        for (int n = 2; n <= nch; n += 2)
        {
            std::snprintf(v, sizeof(v), "1-%d", n);
            if (ImGui::MenuItem(v, nullptr, sendN == n))
            { SetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH", n); trk::UndoPoint("rvfCubaseLayout: parent send channels"); }
        }
        ImGui::EndPopup();
    }

    // ... et vers quels canaux du parent
    if (used <= 1) std::snprintf(v, sizeof(v), "%d", offs + 1);
    else std::snprintf(v, sizeof(v), "%d-%d", offs + 1, offs + used);
    if (ui::ValueRow("sendto", ICON_ARROW_LEFT_RIGHT, v, "On channels", toParent)) ImGui::OpenPopup("sendtomenu");
    if (ImGui::IsItemHovered()) ui::Tooltip("First channel on the parent / master");
    if (ImGui::BeginPopup("sendtomenu"))
    {
        const int step = used <= 1 ? 1 : 2;
        for (int o = 0; o + std::min(used, parentN) <= parentN; o += step)
        {
            if (used <= 1) std::snprintf(v, sizeof(v), "%d", o + 1);
            else std::snprintf(v, sizeof(v), "%d-%d", o + 1, o + used);
            if (ImGui::MenuItem(v, nullptr, o == offs))
            { SetMediaTrackInfo_Value(tr, "C_MAINSEND_OFFS", o); trk::UndoPoint("rvfCubaseLayout: parent send channels"); }
        }
        ImGui::EndPopup();
    }
}

void InspectorPane::DrawNotepad(MediaTrack* tr)
{
    const ImGuiID notesId = ImGui::GetID("##notes");
    // Piste changée pendant la saisie (clic dans l'arrange : le champ reste actif) : le texte tapé va à
    // la piste où il a été écrit, puis le champ est relâché pour afficher les notes de la nouvelle piste
    if (m_notesTrack != tr && ImGui::GetActiveID() == notesId)
    {
        MediaTrack* prev = m_notesTrack;
        if (prev && ValidatePtr2(nullptr, prev, "MediaTrack*") && m_notes != ext::Get(prev, "P_EXT:rvf_notes"))
        {
            ext::Set(prev, "P_EXT:rvf_notes", m_notes);
            trk::UndoPoint("rvfCubaseLayout: track notes");
        }
        ImGui::ClearActiveID();
    }
    // Relu tant qu'on n'y écrit pas (les notes peuvent changer dans la MixConsole)
    if (m_notesTrack != tr || ImGui::GetActiveID() != notesId)
    {
        m_notes = ext::Get(tr, "P_EXT:rvf_notes");
        m_notesTrack = tr;
    }
    const float h = ImGui::GetTextLineHeight() * 6.f;
    ui::InputTextMultilineStr("##notes", &m_notes, ImVec2(-FLT_MIN, h));
    // (seulement si le texte a changé : après ClearActiveID ci-dessus, ImGui signale aussi une fin d'édition)
    if (ImGui::IsItemDeactivatedAfterEdit() && m_notes != ext::Get(tr, "P_EXT:rvf_notes"))
    {
        ext::Set(tr, "P_EXT:rvf_notes", m_notes);
        trk::UndoPoint("rvfCubaseLayout: track notes");
    }
}

} // namespace rvf
