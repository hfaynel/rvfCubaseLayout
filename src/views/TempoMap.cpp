#include "views/TempoMap.h"
#include "views/Automation.h"
#include "core/Deferred.h"
#include "ui/IconsData.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rvf::tempo {

namespace {
constexpr int kCmdToggleTempoEnv = 41046;   // Track: Toggle show master tempo envelope

struct Marker { double t = 0.0, bpm = 120.0; int num = 0, den = 0; bool linear = false; };
Marker Get(int i)
{
    Marker m;
    GetTempoTimeSigMarker(nullptr, i, &m.t, nullptr, nullptr, &m.bpm, &m.num, &m.den, &m.linear);
    return m;
}

void Apply(const Signature& sig, int num, int den)
{
    Undo_BeginBlock2(nullptr);
    if (sig.marker >= 0)
    {
        const Marker m = Get(sig.marker);
        SetTempoTimeSigMarker(nullptr, sig.marker, m.t, -1, -1.0, m.bpm, num, den, m.linear);
    }
    else
    {
        // Pas encore de marqueur ici : on en crée un, au tempo courant
        SetTempoTimeSigMarker(nullptr, -1, sig.time, -1, -1.0, BpmAt(sig.time), num, den, false);
    }
    UpdateTimeline();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: time signature", -1);
}

void Remove(const Signature& sig)
{
    if (sig.marker < 0) return;
    Undo_BeginBlock2(nullptr);
    const Marker m = Get(sig.marker);
    const Marker prev = sig.marker > 0 ? Get(sig.marker - 1) : Marker{};
    // Marqueur qui ne servait qu'à la signature (même tempo qu'avant) : supprimé ; sinon on garde
    // le changement de tempo et on retire seulement la signature.
    if (sig.marker > 0 && std::fabs(m.bpm - prev.bpm) < 1e-6 && !m.linear) DeleteTempoTimeSigMarker(nullptr, sig.marker);
    else SetTempoTimeSigMarker(nullptr, sig.marker, m.t, -1, -1.0, m.bpm, 0, 0, m.linear);
    UpdateTimeline();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove time signature", -1);
}
} // namespace

std::vector<Signature> Signatures()
{
    std::vector<Signature> out;
    const int n = CountTempoTimeSigMarkers(nullptr);
    for (int i = 0; i < n; ++i)
    {
        const Marker m = Get(i);
        if (m.num <= 0) continue;
        out.push_back({ m.t, m.num, m.den > 0 ? m.den : 4, i });
    }
    if (out.empty() || out.front().time > 1e-9)   // signature du projet, au début
    {
        Signature first;
        SignatureAt(0.0, &first.num, &first.den);
        out.insert(out.begin(), first);
    }
    return out;
}

double BpmAt(double time)
{
    int n = 4, d = 4;
    double bpm = 120.0;
    TimeMap_GetTimeSigAtTime(nullptr, time, &n, &d, &bpm);
    return bpm;
}

void SignatureAt(double time, int* num, int* den)
{
    double bpm = 0.0;
    TimeMap_GetTimeSigAtTime(nullptr, time, num, den, &bpm);
}

void SignatureMenu(const Signature& sig, bool canRemove)
{
    static const int kSigs[][2] = { {2,4}, {3,4}, {4,4}, {5,4}, {6,4}, {7,4}, {3,8}, {5,8}, {6,8}, {7,8}, {9,8}, {12,8} };
    ImGui::TextDisabled("Time signature");
    ImGui::Separator();
    char label[16];
    for (const auto& k : kSigs)
    {
        std::snprintf(label, sizeof(label), "%d/%d", k[0], k[1]);
        if (ImGui::MenuItem(label, nullptr, sig.num == k[0] && sig.den == k[1]))
        {
            const Signature s = sig;
            const int num = k[0], den = k[1];
            deferred::Post([s, num, den] { Apply(s, num, den); });
        }
    }
    if (canRemove && sig.marker >= 0)
    {
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_TRASH_2 "  Remove"))
        {
            const Signature s = sig;
            deferred::Post([s] { Remove(s); });
        }
    }
}

void MoveToMeasure(const Signature& sig, int measure)
{
    if (sig.marker < 0) return;
    Undo_BeginBlock2(nullptr);
    const Marker m = Get(sig.marker);
    // timepos = -1 : REAPER place le marqueur par mesure / temps (début de la mesure)
    SetTempoTimeSigMarker(nullptr, sig.marker, -1.0, measure, 0.0, m.bpm, m.num, m.den, m.linear);
    UpdateTimeline();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: move time signature", -1);
}

void TempoPointMenu(int marker)
{
    if (marker < 0 || marker >= CountTempoTimeSigMarkers(nullptr)) { ImGui::CloseCurrentPopup(); return; }
    const Marker m = Get(marker);
    static double s_bpm = 120.0;
    if (ImGui::IsWindowAppearing()) s_bpm = m.bpm;
    ImGui::TextDisabled("Tempo point %d", marker + 1);
    ImGui::Separator();
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("000.000 BPM").x + ImGui::GetStyle().FramePadding.x * 2.f);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::InputDouble("BPM", &s_bpm, 0.0, 0.0, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
    {
        const double bpm = std::clamp(s_bpm, 1.0, 960.0);
        deferred::Post([marker, bpm] {
            const Marker k = Get(marker);
            Undo_BeginBlock2(nullptr);
            SetTempoTimeSigMarker(nullptr, marker, k.t, -1, -1.0, bpm, k.num, k.den, k.linear);
            UpdateTimeline();
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: tempo", -1);
        });
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Type the tempo, Enter to apply");
    ImGui::Separator();
    auto shape = [marker](bool linear) {
        deferred::Post([marker, linear] {
            const Marker k = Get(marker);
            Undo_BeginBlock2(nullptr);
            SetTempoTimeSigMarker(nullptr, marker, k.t, -1, -1.0, k.bpm, k.num, k.den, linear);
            UpdateTimeline();
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: tempo shape", -1);
        });
    };
    if (ImGui::MenuItem("Jump", nullptr, !m.linear) && m.linear) shape(false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo changes at this point (square)");
    if (ImGui::MenuItem("Ramp", nullptr, m.linear) && !m.linear) shape(true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo glides to the next point (linear)");
    if (marker > 0)
    {
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_TRASH_2 "  Remove"))
            deferred::Post([marker] {
                Undo_BeginBlock2(nullptr);
                DeleteTempoTimeSigMarker(nullptr, marker);
                UpdateTimeline();
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove tempo point", -1);
            });
    }
}

// L'enveloppe de tempo est affichée par REAPER selon son propre état (action « Toggle show master
// tempo envelope ») : la ligne VIS de son état peut dire 1 alors que REAPER la tient masquée
// (VISIBLE = 0, hauteur 0). On demande donc à REAPER, et on passe par son action pour l'afficher.
static bool TempoEnvVisible(TrackEnvelope* env)
{
    if (!env) return false;
    char vis[8] = {};
    return GetSetEnvelopeInfo_String(env, "VISIBLE", vis, false) && vis[0] == '1';
}

// fresh = true : relecture de l'état de l'enveloppe sans cache (ToggleTempoLane, hors du dessin)
static bool TempoLaneShownImpl(bool fresh)
{
    // Allumé seulement si la lane est vraiment là : la piste master visible dans la liste des pistes (la
    // lane est sous elle), l'enveloppe visible pour REAPER, et dans sa propre lane (VIS 1 1 : VIS 1 0 =
    // dessinée par-dessus le média, que nos vues ne montrent pas)
    if (!(GetMasterTrackVisibility() & 1)) return false;
    TrackEnvelope* env = GetTrackEnvelopeByName(GetMasterTrack(nullptr), "Tempo map");
    if (!TempoEnvVisible(env)) return false;
    // Cache de « dans sa propre lane » : IsShownInLane lit l'état complet de l'enveloppe de tempo (tous ses
    // points), appelé plusieurs fois par image (liste des pistes, transport). Les tests ci-dessus restent
    // faits à chaque appel (bon marché). Clé : enveloppe + compteur d'état du projet ; la visibilité des
    // lanes peut changer sans toucher au compteur, d'où une relecture au moins toutes les 250 ms.
    static TrackEnvelope* s_env = nullptr;
    static int s_psc = -1;
    static DWORD s_tick = 0;
    static bool s_inLane = false;
    const int psc = GetProjectStateChangeCount(nullptr);
    const DWORD tick = GetTickCount();
    if (fresh || env != s_env || psc != s_psc || tick - s_tick >= 250)
    {
        s_env = env;
        s_psc = psc;
        s_tick = tick;
        s_inLane = autom::IsShownInLane(env);
    }
    return s_inLane;
}

bool TempoLaneShown() { return TempoLaneShownImpl(false); }

void ToggleTempoLane()
{
    deferred::Post([] {
        MediaTrack* master = GetMasterTrack(nullptr);
        Undo_BeginBlock2(nullptr);
        const bool on = TempoLaneShownImpl(true);   // état exact, sans cache
        // La lane de tempo est sous la piste master : elle doit être visible dans la liste des pistes
        if (!on && !(GetMasterTrackVisibility() & 1)) SetMasterTrackVisibility(GetMasterTrackVisibility() | 1);
        TrackEnvelope* env = GetTrackEnvelopeByName(master, "Tempo map");
        // Action de REAPER : elle crée l'enveloppe au besoin et l'affiche (ou la masque) pour de bon
        if (on || !TempoEnvVisible(env)) Main_OnCommand(kCmdToggleTempoEnv, 0);
        if (!on)
        {
            env = GetTrackEnvelopeByName(master, "Tempo map");
            autom::SetShown(env, true);   // dans sa propre lane (VIS 1 1), pas par-dessus le média
        }
        TrackList_AdjustWindows(false);
        UpdateArrange();
        Undo_EndBlock2(nullptr, "rvfCubaseLayout: tempo lane", -1);
    });
}

} // namespace rvf::tempo
