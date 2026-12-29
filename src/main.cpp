// rvfCubaseLayout — extension REAPER : vues façon Cubase (Left Zone : Channel + Inspector, puis
// liste de pistes...) rendues avec Dear ImGui + D3D11 dans des fenêtres dockables.

#include "core/ReaperApi.h"
#include "core/ExtData.h"
#include "core/ControlSurface.h"
#include "core/Settings.h"
#include "core/CrashLog.h"
#include "core/Host.h"
#ifdef _WIN32
#include "platform/D3D.h"
#endif
#include "platform/DockWindow.h"
#include "views/SettingsView.h"
#include "views/ShapesView.h"
#include "views/TrackUtil.h"
#include "views/TransportView.h"
#include "views/MixConsoleView.h"
#include "views/FxPickerView.h"
#include "ui/Theme.h"
#include "views/LeftZoneView.h"
#include "views/ArrangeView.h"
#include "views/TrackHeaders.h"
#include "views/LowerZone.h"
#include "views/MidiEditor.h"
#include "views/AudioConnectionsView.h"
#include "core/AudioPerf.h"
#include "views/ToolbarView.h"
#include "views/MidiPreview.h"
#include "core/MouseTools.h"
#include "core/InstrumentOutputs.h"
#include "views/AddTrackView.h"
#include "views/SideChainView.h"
#include "views/FreezeDialog.h"
#include "views/DelayCompView.h"
#include "views/AutoFadesView.h"
#include "views/ModulatorsView.h"
#include "core/ReaperModulation.h"
#include "core/AutoQuantize.h"
#include "core/ProjectBundle.h"
#include "core/LinkGroups.h"
#include "views/RemoveSilenceView.h"
#include "core/RemoveSilence.h"
#include "views/ExportView.h"
#include "views/ChannelEqView.h"
#include "views/PaletteView.h"
#include "views/HubView.h"
#include "core/DawProjectImport.h"
#include "core/PtxImport.h"
#include "core/VariAudio.h"
#include "core/Hitpoints.h"

#include "core/MidiCache.h"
#include "core/Prof.h"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

reaper_plugin_info_t* g_rec = nullptr;
HINSTANCE             g_inst = nullptr;
rvf::ControlSurface   g_surface;

// --- Fenêtres ---------------------------------------------------------------------------
std::unique_ptr<rvf::DockWindow> g_leftZoneWnd;
rvf::LeftZoneView*               g_leftZone = nullptr;   // appartient à g_leftZoneWnd
std::unique_ptr<rvf::DockWindow> g_arrangeWnd;   // pistes + timeline, posée sur l'arrange

std::unique_ptr<rvf::DockWindow> g_settingsWnd;  // réglages de l'interface (taille, hauteurs, couleurs)
std::unique_ptr<rvf::DockWindow> g_transportWnd; // barre de transport façon Cubase (remplace celle de REAPER)
std::unique_ptr<rvf::DockWindow> g_mixWnd;       // MixConsole façon Cubase (remplace le mixer de REAPER)
std::unique_ptr<rvf::DockWindow> g_lowerZoneWnd; // zone basse : éditeur de l'item (flottante ou dockée)
std::unique_ptr<rvf::DockWindow> g_audioConnWnd; // Audio Connections : bus d'entrée / de sortie nommés
std::unique_ptr<rvf::DockWindow> g_toolbarWnd;   // toolbar du projet façon Cubase, en haut
std::unique_ptr<rvf::DockWindow> g_shapesWnd;    // Automation Shapes : bibliothèque de formes (fenêtre flottante)
std::unique_ptr<rvf::DockWindow> g_modWnd;       // Modulators façon Cubase 15
// Fenêtres créées
std::vector<rvf::DockWindow*> AllWindows()
{
    std::vector<rvf::DockWindow*> out;
    for (rvf::DockWindow* w : { g_leftZoneWnd.get(), g_arrangeWnd.get(), g_settingsWnd.get(), g_transportWnd.get(), g_mixWnd.get(),
                                g_lowerZoneWnd.get(), g_audioConnWnd.get(), g_toolbarWnd.get(), g_shapesWnd.get(), g_modWnd.get() })
        if (w) out.push_back(w);
    return out;
}

// --- Actions ------------------------------------------------------------------------------
struct Action
{
    const char*           id;      // identifiant stable (raccourcis, toolbars)
    const char*           name;    // affiché dans la liste d'actions
    std::function<void()> run;
    std::function<bool()> isOn;    // état coché (menus, toolbars)
    int                   cmd = 0;
};
std::vector<Action> g_actions;

// Afficher/masquer un panneau de la Left Zone. Masquer le dernier panneau visible ferme la
// fenêtre (et le panneau reste « visible » pour la prochaine ouverture, comme dans Cubase).
void TogglePane(rvf::LeftZoneView::Pane pane)
{
    auto& wnd = *g_leftZoneWnd;
    auto& lz  = *g_leftZone;
    if (!wnd.IsOpen())              { lz.SetShown(pane, true); wnd.Open(); }
    else if (!lz.Shown(pane))       lz.SetShown(pane, true);
    else if (lz.ShownCount() > 1)   lz.SetShown(pane, false);
    else                            wnd.Close();   // dernier panneau : on ferme la Left Zone
}

// Monitoring d'entrée des pistes sélectionnées, marche / arrêt comme le bouton de Cubase (REAPER n'a
// qu'un « cycle » off / on / auto). Si une piste sélectionnée monitore, tout s'arrête ; sinon tout
// passe à « on ». État coché = la première piste sélectionnée monitore.
bool SelectedTracksMonitor()
{
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* tr = GetTrack(nullptr, i); IsTrackSelected(tr))
            return GetMediaTrackInfo_Value(tr, "I_RECMON") != 0.0;
    return false;
}

void ToggleSelectedTracksMonitor()
{
    bool any = false;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* tr = GetTrack(nullptr, i); IsTrackSelected(tr) && GetMediaTrackInfo_Value(tr, "I_RECMON") != 0.0) any = true;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* tr = GetTrack(nullptr, i); IsTrackSelected(tr)) SetMediaTrackInfo_Value(tr, "I_RECMON", any ? 0 : 1);
    rvf::trk::UndoPoint("rvfCubaseLayout: monitoring");
}

void RenderAll()
{
    for (rvf::DockWindow* w : AllWindows()) if (w && w->IsOpen()) w->RenderNow();
}

// Zone basse : sa propre fenêtre (flottante ou dockée, REAPER mémorise sa place)
void OpenLowerZone(MediaItem* item)
{
    rvf::lowerzone::SetItem(item);
    g_lowerZoneWnd->Open();   // crée la fenêtre, ou la réaffiche / l'active dans son docker (masquée par REAPER)
    g_lowerZoneWnd->RenderNow();
}

void EditItem()
{
    MediaItem* item = rvf::lowerzone::ItemForAction();
    if (!item) return;
    OpenLowerZone(item);   // audio ou MIDI : l'éditeur choisit sa vue
    RenderAll();
}

void RegisterActions()
{
    g_actions = {
        { "RVF_STUDIO_LEFTZONE", "rvfCubaseLayout: Show/hide Left Zone (Channel + Inspector)",
          [] { if (g_leftZoneWnd->IsOpen()) g_leftZoneWnd->Close(); else g_leftZoneWnd->Open(); },
          [] { return g_leftZoneWnd->IsOpen(); } },
        { "RVF_STUDIO_CHANNEL", "rvfCubaseLayout: Show/hide Channel",
          [] { TogglePane(rvf::LeftZoneView::Channel); },
          [] { return g_leftZoneWnd->IsOpen() && g_leftZone->Shown(rvf::LeftZoneView::Channel); } },
        // Même identifiant qu'avant : les raccourcis déjà assignés restent valables
        { "RVF_STUDIO_INSPECTOR", "rvfCubaseLayout: Show/hide Inspector",
          [] { TogglePane(rvf::LeftZoneView::Inspector); },
          [] { return g_leftZoneWnd->IsOpen() && g_leftZone->Shown(rvf::LeftZoneView::Inspector); } },
        // Même identifiant que l'ancienne liste de pistes : les raccourcis restent valables
        { "RVF_STUDIO_TRACKLIST", "rvfCubaseLayout: Show/hide Tracks + Timeline (arrange view)",
          [] { if (g_arrangeWnd->IsOpen()) g_arrangeWnd->Close(); else g_arrangeWnd->Open(); },
          [] { return g_arrangeWnd->IsOpen(); } },
        // Taille de l'interface (toutes les fenêtres rvfCubaseLayout)
        { "RVF_STUDIO_UI_BIGGER",  "rvfCubaseLayout: Increase UI size",
          [] { rvf::settings::SetUiScale(rvf::settings::UiScale() + 0.1f); RenderAll(); }, [] { return false; } },
        { "RVF_STUDIO_UI_SMALLER", "rvfCubaseLayout: Decrease UI size",
          [] { rvf::settings::SetUiScale(rvf::settings::UiScale() - 0.1f); RenderAll(); }, [] { return false; } },
        { "RVF_STUDIO_UI_RESET",   "rvfCubaseLayout: Reset UI size",
          [] { rvf::settings::SetUiScale(1.f); RenderAll(); }, [] { return false; } },
        { "RVF_STUDIO_TRANSPORT",  "rvfCubaseLayout: Show/hide Transport (replaces REAPER's)",
          [] { if (g_transportWnd->IsOpen()) g_transportWnd->Close(); else g_transportWnd->Open(); },
          [] { return g_transportWnd->IsOpen(); } },
        { "RVF_STUDIO_MIXCONSOLE", "rvfCubaseLayout: Show/hide MixConsole (replaces REAPER's mixer)",
          [] { if (g_mixWnd->IsOpen()) g_mixWnd->Close(); else g_mixWnd->Open(); },
          [] { return g_mixWnd->IsOpen(); } },
        { "RVF_STUDIO_SETTINGS",   "rvfCubaseLayout: Settings (UI size, heights, colors)",
          [] { if (g_settingsWnd->IsOpen()) g_settingsWnd->Close(); else g_settingsWnd->Open(); },
          [] { return g_settingsWnd->IsOpen(); } },
        { "RVF_STUDIO_TOGGLE_MONITOR", "rvfCubaseLayout: Toggle input monitoring for selected tracks",
          [] { ToggleSelectedTracksMonitor(); }, [] { return SelectedTracksMonitor(); } },
        // Disable Track façon Cubase (plugins hors ligne, piste muette, état d'avant gardé dans la piste)
        // Fenêtre d'accueil façon Cubase Hub (aussi affichée au démarrage sans projet enregistré)
        { "RVF_STUDIO_HUB", "rvfCubaseLayout: Show Hub (open recent project, template...)",
          [] { rvf::hub::Open(); }, [] { return false; } },
        // Import d'un .dawproject (Cubase, Bitwig, Studio One...) : boîtes de dialogue modales, lancé par action
        { "RVF_STUDIO_IMPORT_DAWPROJECT", "rvfCubaseLayout: Import DAWproject...",
          [] { rvf::dawproject::ImportInteractive(); }, [] { return false; } },
        { "RVF_STUDIO_IMPORT_PTX", "rvfCubaseLayout: Import Pro Tools session (.ptx, experimental)...",
          [] { rvf::ptximport::Open(); }, [] { return false; } },
        { "RVF_STUDIO_AUTO_FADES", "rvfCubaseLayout: Auto Fades (fades and crossfades of new items)...",
          [] { rvf::autofades::Toggle(); }, [] { return rvf::autofades::IsOpen(); } },
        // Constrain Delay Compensation façon Cubase : fenêtre des latences, et l'interrupteur seul
        { "RVF_STUDIO_DELAYCOMP", "rvfCubaseLayout: Delay Compensation (plugin latencies, constrain)...",
          [] { rvf::dcompview::Toggle(); }, [] { return rvf::dcompview::IsOpen(); } },
        { "RVF_STUDIO_CONSTRAIN_DELAYCOMP", "rvfCubaseLayout: Constrain Delay Compensation (bypass high-latency plugins)",
          [] { rvf::dcomp::SetActive(!rvf::dcomp::IsActive()); }, [] { return rvf::dcomp::IsActive(); } },
        // Export Audio Mixdown façon Cubase (rendu REAPER, temps réel, Constrain Delay Compensation relâché)
        { "RVF_STUDIO_EXPORT_MIXDOWN", "rvfCubaseLayout: Export Audio Mixdown...",
          [] { rvf::exportview::Toggle(); }, [] { return rvf::exportview::IsOpen(); } },
        // Channel EQ (ReaEQ en tête de chaîne) de la piste sélectionnée, comme la vue EQ du Channel
        { "RVF_STUDIO_CHANNEL_EQ", "rvfCubaseLayout: Channel EQ (selected track)...",
          [] { MediaTrack* t = GetSelectedTrack(nullptr, 0); rvf::ceqview::Open(t ? t : GetMasterTrack(nullptr)); },
          [] { return rvf::ceqview::IsOpen(); } },
        { "RVF_STUDIO_TOGGLE_DISABLE", "rvfCubaseLayout: Disable/enable selected tracks",
          [] { rvf::trk::ToggleDisabledSelected(); }, [] { return false; } },
        // Zone basse (éditeur de l'item)
        { "RVF_STUDIO_LOWERZONE", "rvfCubaseLayout: Show/hide Editor (rvf Editor window)",
          [] { if (g_lowerZoneWnd->IsShown()) g_lowerZoneWnd->Close(); else OpenLowerZone(rvf::lowerzone::ItemForAction()); },
          [] { return g_lowerZoneWnd->IsShown(); } },
        { "RVF_STUDIO_AUDIOCONNECTIONS", "rvfCubaseLayout: Show/hide Audio Connections (input / output buses)",
          [] { if (g_audioConnWnd->IsShown()) g_audioConnWnd->Close(); else { g_audioConnWnd->Open(); g_audioConnWnd->RenderNow(); } },
          [] { return g_audioConnWnd->IsShown(); } },
        { "RVF_STUDIO_TOOLBAR", "rvfCubaseLayout: Show/hide Toolbar (top)",
          [] { if (g_toolbarWnd->IsShown()) g_toolbarWnd->Close(); else { g_toolbarWnd->Open(); g_toolbarWnd->RenderNow(); } },
          [] { return g_toolbarWnd->IsShown(); } },
        // Bibliothèque de formes d'automation (fenêtre flottante, jamais dockée)
        { "RVF_STUDIO_SHAPES", "rvfCubaseLayout: Show/hide Automation Shapes",
          [] { if (g_shapesWnd->IsShown()) g_shapesWnd->Close(); else { g_shapesWnd->Open(); g_shapesWnd->RenderNow(); } },
          [] { return g_shapesWnd && g_shapesWnd->IsShown(); } },
        // Modulators façon Cubase 15 (LFO, Envelope Follower... sur les paramètres des plugins de la piste)
        { "RVF_STUDIO_MODULATORS", "rvfCubaseLayout: Show/hide Modulators (LFO, Envelope Follower, Step... of the selected track)",
          [] { if (g_modWnd->IsShown()) g_modWnd->Close(); else { g_modWnd->Open(); g_modWnd->RenderNow(); } },
          [] { return g_modWnd && g_modWnd->IsShown(); } },
        // AQ (Auto-Quantize) façon Cubase : Input quantize des pistes armées à la grille du projet
        { "RVF_STUDIO_AQ", "rvfCubaseLayout: Auto-Quantize (AQ) - quantize recorded MIDI to the project grid",
          [] { rvf::aq::Toggle(); }, [] { return rvf::aq::IsOn(); } },
        // Project Bundle façon Sonar : projet et médias dans un .zip (core/ProjectBundle.h)
        { "RVF_STUDIO_BUNDLE", "rvfCubaseLayout: Create Project Bundle (project and its media in a .zip)",
          [] { rvf::bundle::Create(); }, [] { return rvf::bundle::Busy(); } },
        { "RVF_STUDIO_BUNDLE_LOAD", "rvfCubaseLayout: Load Project Bundle (update the project from a .zip)",
          [] { rvf::bundle::Load(); }, [] { return false; } },
        { "RVF_STUDIO_EDIT_ITEM", "rvfCubaseLayout: Edit item (open in the rvf Editor)",
          [] { EditItem(); }, [] { return false; } },
        { "RVF_STUDIO_ADD_INSTRUMENT_TRACK", "rvfCubaseLayout: Add Instrument Track...",
          [] { rvf::addtrack::Open(); }, [] { return false; } },
        // Actions sous la souris, lancées par les mouse modifiers des outils (clic sur un item)
        { "RVF_STUDIO_TOOLDO_SPLIT",   "rvfCubaseLayout: Split event under mouse (Split tool)",
          [] { rvf::tools::SplitAtMouse(); }, [] { return false; } },
        // Touche S / Alt+X (à assigner à la place de 40012) : seulement l'item survolé, partie gauche sélectionnée
        { "RVF_STUDIO_SPLIT_HOVERED",  "rvfCubaseLayout: Split event under mouse at mouse position (S key)",
          [] { rvf::tools::SplitHoveredAtMouse(); }, [] { return false; } },
        // Remove Silence : icône de la Toolbar (clic = appliquer, clic droit = réglages)
        { "RVF_STUDIO_REMOVE_SILENCE", "rvfCubaseLayout: Remove silence from selected events",
          [] { rvf::rmsil::ApplyWithSaved(); }, [] { return false; } },
        { "RVF_STUDIO_REMOVE_SILENCE_SETTINGS", "rvfCubaseLayout: Remove silence settings...",
          [] { rvf::rmsilview::OpenAtMouse(); }, [] { return rvf::rmsilview::IsOpen(); } },
        { "RVF_STUDIO_TOOLDO_GLUE",    "rvfCubaseLayout: Glue event under mouse to the next one (Glue tool)",
          [] { rvf::tools::GlueAtMouse(); }, [] { return false; } },
        { "RVF_STUDIO_TOOLDO_ERASE",   "rvfCubaseLayout: Delete event under mouse (Erase tool)",
          [] { rvf::tools::EraseAtMouse(); }, [] { return false; } },
        { "RVF_STUDIO_TOOLDO_MUTE",    "rvfCubaseLayout: Mute/unmute event under mouse (Mute tool)",
          [] { rvf::tools::MuteAtMouse(); }, [] { return false; } },
        { "RVF_STUDIO_TOOLDO_ZOOMIN",  "rvfCubaseLayout: Zoom in at mouse (Zoom tool)",
          [] { rvf::tools::ZoomAtMouse(true); }, [] { return false; } },
        { "RVF_STUDIO_TOOLDO_ZOOMOUT", "rvfCubaseLayout: Zoom out at mouse (Zoom tool)",
          [] { rvf::tools::ZoomAtMouse(false); }, [] { return false; } },
    };
    // Choix de l'outil (Cubase : touches 1 à 8, à assigner dans la liste d'actions)
    // (chaînes statiques : REAPER garde les pointeurs de l'identifiant et du nom)
    static std::string toolIds[rvf::tools::Count], toolNames[rvf::tools::Count];
    for (int t = 0; t < rvf::tools::Count; ++t)
    {
        const rvf::tools::ToolInfo& ti = rvf::tools::Info((rvf::tools::Tool)t);
        toolIds[t] = std::string("RVF_STUDIO_TOOL_") + ti.id;
        toolNames[t] = std::string("rvfCubaseLayout: Tool - ") + ti.name;
        g_actions.push_back({ toolIds[t].c_str(), toolNames[t].c_str(),
            [t] { rvf::tools::Set((rvf::tools::Tool)t); RenderAll(); },
            [t] { return rvf::tools::Current() == t; } });
    }
    for (auto& a : g_actions)
    {
        custom_action_register_t ca{ 0, a.id, a.name, nullptr };
        a.cmd = g_rec->Register("custom_action", &ca);
        if (!a.cmd) rvf::Log("rvfCubaseLayout: failed to register action %s\n", a.id);
    }
}

Action* FindByCommand(int cmd)
{
    for (auto& a : g_actions) if (a.cmd && a.cmd == cmd) return &a;
    return nullptr;
}

// Les actions déclarées via "custom_action" arrivent par "hookcommand2"
// (liste d'actions, raccourcis, toolbars, MIDI).
// « View: Toggle track zoom to minimum height » de REAPER descend sous la hauteur minimale de nos
// pistes (une ligne : icône, M S, nom). Quand la vue Pistes + timeline est ouverte, on la remplace :
// toutes les pistes passent à NOTRE minimum (hauteurs d'origine mémorisées), et le second appel
// les rétablit.
bool s_passThrough = false;   // notre propre appel à l'action de REAPER : on la laisse passer

bool MinZoomToggle()
{
    static bool active = false;
    const int cmd = rvf::trk::MinZoomCommand();
    // Mode « hauteur minimale » de REAPER encore actif : on le coupe (sinon il impose ses hauteurs
    // et ignore toutes les autres), puis on applique le nôtre.
    if (cmd && GetToggleCommandState(cmd) == 1) { s_passThrough = true; Main_OnCommand(cmd, 0); s_passThrough = false; active = false; }
    const float minH = rvf::TrackHeaders::MinTrackHeight();
    Undo_BeginBlock2(nullptr);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        char buf[32] = {};
        if (!active)
        {
            std::snprintf(buf, sizeof(buf), "%d", (int)GetMediaTrackInfo_Value(tr, "I_HEIGHTOVERRIDE"));
            GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_prevh", buf, true);
            SetMediaTrackInfo_Value(tr, "I_HEIGHTOVERRIDE", minH);
        }
        else if (const std::string prev = ext::Get(tr, "P_EXT:rvf_prevh"); !prev.empty())
        {
            SetMediaTrackInfo_Value(tr, "I_HEIGHTOVERRIDE", std::atoi(prev.c_str()));
            buf[0] = 0;
            GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_prevh", buf, true);
        }
    }
    active = !active;
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, active ? "rvfCubaseLayout: tracks to minimum height" : "rvfCubaseLayout: restore track heights", -1);
    return true;
}

bool OnAction(KbdSectionInfo*, int command, int, int, int, HWND)
{
    if (!s_passThrough && command && command == rvf::trk::MinZoomCommand() && g_arrangeWnd && g_arrangeWnd->IsOpen())
        return MinZoomToggle();
    // « Insert virtual instrument on new track » : REAPER la lance ; la piste créée sera marquée
    // instrument (icône), voir WatchNewInstrumentTracks
    if (command && command == rvf::trk::InstrumentInsertCommand()) { rvf::trk::ArmNewInstrumentWatch(); return false; }
    Action* a = FindByCommand(command);
    if (!a) return false;
    rvf::crash::Note("action %s", a->id);
    a->run();
    return true;
}

int ToggleState(int command)
{
    Action* a = FindByCommand(command);
    if (!a) return -1;
    return a->isOn() ? 1 : 0;
}

// --- Clavier ------------------------------------------------------------------------------
// Si une de nos fenêtres a le focus ET qu'ImGui saisit du texte (renommage, notes, recherche),
// les touches vont à la fenêtre. Sinon, ce sont les raccourcis de REAPER (espace = play, etc.).
// Les relâchements de touche vont TOUJOURS à la fenêtre : sinon ImGui peut croire une
// touche (Entrée...) encore enfoncée après la fin d'une saisie.
// Chiffres 0..9 (rangée ou pavé numérique, sans Ctrl / Alt) : outils de la fenêtre SOUS LA SOURIS,
// comme on s'y attend en passant de l'une à l'autre. Sur l'éditeur MIDI : ses outils, tout de suite
// (pas d'attente du focus, qui ne suit qu'un clic, ni de l'image suivante) ; ailleurs : la touche
// suit son chemin (raccourcis de la vue projet). Renvoie true si la touche est prise.
bool EditorToolKey(const MSG* msg)
{
    if (msg->message != WM_KEYDOWN && msg->message != WM_KEYUP) return false;
    const int vk = (int)msg->wParam;
    int digit = -1;
    if (vk >= '0' && vk <= '9') digit = vk - '0';
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) digit = vk - VK_NUMPAD0;
    if (digit < 0 || (GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return false;
    if (!g_lowerZoneWnd || !g_lowerZoneWnd->IsShown() || !rvf::lowerzone::ShowsMidi()) return false;
    if (g_lowerZoneWnd->WantsTextInput()) return false;   // saisie dans un champ de l'éditeur
    POINT pt{};
    GetCursorPos(&pt);
    if (!g_lowerZoneWnd->Owns(WindowFromPoint(pt))) return false;
    if (msg->message == WM_KEYUP) return true;   // l'appui a été pris : le relâchement aussi
    if (!rvf::midied::ToolKey(digit)) return false;   // 0 : pas d'outil dans l'éditeur
    g_lowerZoneWnd->RenderNow();
    return true;
}

int TranslateAccel(MSG* msg, accelerator_register_t*)
{
    if (EditorToolKey(msg)) return 1;   // mangée
    for (rvf::DockWindow* w : rvf::DockWindow::All())
        if (w->Owns(msg->hwnd))
        {
            if (msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP)
            {
                // Ctrl / Maj / Alt relâchés : REAPER a reçu l'appui (-666), il doit aussi recevoir le
                // relâchement, sinon il croit la touche encore enfoncée (après un Ctrl+molette, le
                // clic droit glissé devenait « Ctrl + clic droit » et ne sélectionnait plus rien).
                // ImGui le reçoit directement, REAPER par sa table de raccourcis.
                const WPARAM vk = msg->wParam;
                if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LCONTROL || vk == VK_RCONTROL ||
                    vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LMENU || vk == VK_RMENU)
                {
                    SendMessage(msg->hwnd, msg->message, msg->wParam, msg->lParam);
                    return -666;
                }
                return -1;
            }
            // Saisie de texte : les touches vont au champ. Sinon, on force la table de raccourcis
            // de la fenêtre principale (-666) : zoom, hauteur des pistes, transport... comme si
            // le focus était sur l'arrange de REAPER.
            return (w->WantsTextInput() || w->GetView().WantsAllKeys() || w->GetView().WantsKey((int)msg->wParam)) ? -1 : -666;
        }
    return 0;
}
accelerator_register_t g_accel = { TranslateAccel, true, nullptr };

// --- Réouverture différée -------------------------------------------------------------------
// Au chargement de la DLL, la fenêtre principale n'est pas prête : on attend le premier
// tick du timer de REAPER pour rouvrir les fenêtres laissées ouvertes.
// Tâches de fond légères (~2 fois par seconde) : vu-mètres qui suivent le nombre de canaux
// Fenêtres de plugins toujours devant nos fenêtres à elles (MixConsole plein écran, zone basse
// flottante...), comme dans Cubase. Toutes appartiennent à la fenêtre de REAPER : la dernière activée
// passe devant. Quand l'une des nôtres passe au premier plan (clic dans le mixer, y compris juste après
// l'ouverture d'un plugin depuis un insert), on remonte les plugins ouverts, sans leur donner le clavier.
void KeepPluginWindowsOnTop()
{
    static HWND lastFg = nullptr;
    HWND fg = GetForegroundWindow();
    if (fg == lastFg) return;
    lastFg = fg;
    bool ours = false;
    for (rvf::DockWindow* w : AllWindows())
        if (w && w->Hwnd() && (w->Hwnd() == fg || IsChild(w->Hwnd(), fg))) ours = true;
    if (!ours || GetCurrentProjectInLoadSave()) return;
    auto raise = [](MediaTrack* tr) {
        if (!tr) return;
        for (int i = 0; i < TrackFX_GetCount(tr); ++i)
            if (HWND h = TrackFX_GetFloatingWindow(tr, i); h && IsWindowVisible(h))
                SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    };
    raise(GetMasterTrack(nullptr));
    for (int t = 0; t < CountTracks(nullptr); ++t) raise(GetTrack(nullptr, t));
}

// Coût du timer de fond (mesure, voir rvf_PerfReport)
double g_timerMs = 0.0, g_timerMaxMs = 0.0;
unsigned g_timerCalls = 0;

void BackgroundTimerBody();
void BackgroundTimer()
{
    LARGE_INTEGER qf, q0, q1;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);
    rvf::crash::Heartbeat();   // détecteur de gel (rvfCubaseLayout_freeze.log)
    BackgroundTimerBody();
    QueryPerformanceCounter(&q1);
    const double ms = double(q1.QuadPart - q0.QuadPart) * 1000.0 / double(qf.QuadPart);
    g_timerMs += ms;
    g_timerMaxMs = std::max(g_timerMaxMs, ms);
    ++g_timerCalls;
}

void BackgroundTimerBody()
{
    static int tick = 0;
    KeepPluginWindowsOnTop();
    rvf::hub::Poll();   // Hub au démarrage (une seule fois)
    rvf::trk::WatchNewInstrumentTracks();   // après « Insert virtual instrument on new track »
    rvf::instout::RemoveOrphanOutputs();     // instrument supprimé : ses pistes de sortie aussi
    rvf::lowerzone::PollInspectorContext();  // item sélectionné = Inspector de l'événement, piste = de piste
    rvf::midiprev::Poll();                   // fin des aperçus MIDI
    rvf::bundle::Poll();      // Project Bundle terminé : bilan
    if (!GetCurrentProjectInLoadSave()) rvf::hp::Poll();   // analyses de hitpoints finies (arrière-plan)
    if (!GetCurrentProjectInLoadSave()) rvf::link::Poll();   // Link : sélection liée
    if (++tick % 15) return;   // le timer de REAPER tourne à ~30 Hz
    if (GetCurrentProjectInLoadSave()) return;   // projet en cours de chargement : on n'y touche pas
    rvf::midicache::Prune();
    rvf::tools::SyncDoubleClick(rvf::settings::DoubleClickEdits() && g_arrangeWnd && g_arrangeWnd->IsOpen());
    rvf::aq::Poll();   // AQ : pistes armées et grille suivies
    rvf::trk::WatchDroppedTracks();    // fichiers audio déposés : timebase Time des pistes créées
    rvf::trk::SyncMeterModes();
    rvf::trk::SyncInstrumentTypes();   // dernier plugin instrument supprimé : icône audio
}

void RestoreTimer()
{
    g_rec->Register("-timer", (void*)&RestoreTimer);
    for (rvf::DockWindow* w : AllWindows())
    {
        const char* st = GetExtState("rvfStudio", w->GetView().Ident());
        if (st && st[0] == '1' && w->GetView().RestoreAtStartup()) w->Open();
    }
}

void RegisterApi(bool on);   // plus bas : fonctions pour les scripts

// --- Options de performance du master (Prevent Anticipative FX...) ------------------------------------
// REAPER les garde en mémoire mais ne les écrit pas dans la section MASTER du .RPP (contrairement aux
// pistes, ligne PERF) : on les écrit nous-mêmes dans le projet (et dans les états d'annulation).
bool MasterPerfLine(const char* line, ProjectStateContext*, bool, project_config_extension_t*)
{
    if (std::strncmp(line, "RVF_MASTER_PERF ", 16) != 0) return false;
    ReaProject* p = GetCurrentProjectInLoadSave();
    if (MediaTrack* m = GetMasterTrack(p)) SetMediaTrackInfo_Value(m, "I_PERFFLAGS", std::atoi(line + 16));
    return true;
}

void MasterPerfSave(ProjectStateContext* ctx, bool, project_config_extension_t*)
{
    MediaTrack* m = GetMasterTrack(GetCurrentProjectInLoadSave());
    if (!m || !ctx) return;
    if (const int f = (int)GetMediaTrackInfo_Value(m, "I_PERFFLAGS"); f != 0)
    {
        char line[64];
        std::snprintf(line, sizeof(line), "RVF_MASTER_PERF %d", f);
        ctx->AddLine("%s", line);
    }
}

// Avant le chargement : sans ligne dans le projet, le master revient aux options par défaut
// (sinon il garderait celles du projet chargé avant dans le même onglet)
void MasterPerfBegin(bool, project_config_extension_t*)
{
    if (MediaTrack* m = GetMasterTrack(GetCurrentProjectInLoadSave())) SetMediaTrackInfo_Value(m, "I_PERFFLAGS", 0);
}

project_config_extension_t g_masterPerf = { &MasterPerfLine, &MasterPerfSave, &MasterPerfBegin, nullptr };

bool Init(reaper_plugin_info_t* rec)
{
    if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc) return false;
    if (!rvf::LoadReaperApi(rec)) return false;
    g_rec = rec;
    // Code commun (rvf_ui) : nom, section de réglages et taille de l'interface de cette extension
    rvf::host::Config hc;
    hc.name = "rvfCubaseLayout";
    hc.section = "rvfStudio";
    hc.uiScale = &rvf::settings::UiScale;
    hc.generation = &rvf::ControlSurface::Generation;
    rvf::host::Set(hc);
    rvf::crash::Install();

    rvf::DockWindow::RegisterWindowClass(g_inst);

    auto lz = std::make_unique<rvf::LeftZoneView>();
    g_leftZone = lz.get();
    g_leftZoneWnd = std::make_unique<rvf::DockWindow>(std::move(lz));
    g_arrangeWnd  = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::ArrangeView>());
    g_settingsWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::SettingsView>());
    g_transportWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::TransportView>());
    g_mixWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::MixConsoleView>());
    g_lowerZoneWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::LowerZoneView>());
    g_audioConnWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::AudioConnectionsView>());
    g_toolbarWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::ToolbarView>());
    g_shapesWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::ShapesView>());
    g_modWnd = std::make_unique<rvf::DockWindow>(std::make_unique<rvf::ModulatorsView>());
    rvf::theme::LoadSettings();   // couleurs et hauteurs personnalisées (fenêtre Settings)
    rvf::perf::Start();   // mesure de la charge audio (indicateur du Transport)

    RegisterActions();
    rvf::tools::InstallCursors();   // curseurs des outils (Split, Glue...) au-dessus des pistes
    rvf::tools::ResetAtStartup();   // toujours Object Selection au lancement
    rec->Register("hookcommand2", (void*)&OnAction);
    rec->Register("toggleaction", (void*)&ToggleState);
    rec->Register("accelerator",  &g_accel);
    rec->Register("csurf_inst",   &g_surface);
    rec->Register("timer",        (void*)&RestoreTimer);
    rec->Register("timer",        (void*)&BackgroundTimer);
    rec->Register("projectconfig", &g_masterPerf);
    rvf::ptximport::Init(rec);   // .ptx dans File > Open
    RegisterApi(true);
    return true;
}

// --- Fonctions pour les scripts (ReaScript : reaper.rvf_ImportDAWproject...) -------------------------
// Convention « vararg » : entiers en (INT_PTR), doubles par pointeur, chaînes et objets directs.
int  ApiImportDawProject(const char* path) { return rvf::dawproject::ImportFile(path) ? 1 : 0; }
void* VaImportDawProject(void** a, int n) { return (void*)(INT_PTR)ApiImportDawProject(n > 0 ? (const char*)a[0] : nullptr); }

// Mesure des performances (tests) : remise à zéro, puis rapport écrit dans un fichier texte
DWORD g_perfStart = 0;
void ApiPerfReset()
{
    rvf::prof::Reset();
    g_perfStart = GetTickCount();
    for (rvf::DockWindow* w : rvf::DockWindow::All()) w->ResetStats();
    g_timerMs = g_timerMaxMs = 0.0;
    g_timerCalls = 0;
}
int ApiPerfReport(const char* path)
{
    if (!path || !*path) return 0;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "w") != 0 || !f) return 0;
    const DWORD now = GetTickCount();
    int n = 0;
    std::fprintf(f, "window\tframes\tfps\tavg_ms\tmax_ms\tcpu_pct\n");
    for (rvf::DockWindow* w : rvf::DockWindow::All())
    {
        if (!w->IsOpen()) continue;
        const rvf::DockWindow::Stats& st = w->GetStats();
        const double secs = st.since ? std::max(0.001, (now - st.since) / 1000.0) : 0.001;
        std::fprintf(f, "%s\t%u\t%.1f\t%.3f\t%.3f\t%.2f\n", w->GetView().Ident(), st.frames, st.frames / secs,
                     st.frames ? st.totalMs / st.frames : 0.0, st.maxMs, st.totalMs / secs / 10.0);
        ++n;
    }
    std::fprintf(f, "timer\t%u\t-\t%.3f\t%.3f\t-\n", g_timerCalls, g_timerCalls ? g_timerMs / g_timerCalls : 0.0, g_timerMaxMs);
    rvf::prof::Write(f, g_perfStart ? std::max(0.001, (now - g_perfStart) / 1000.0) : 1.0);
    std::fclose(f);
    return n;
}
void* VaPerfReset(void**, int) { ApiPerfReset(); return nullptr; }
void* VaPerfReport(void** a, int n) { return (void*)(INT_PTR)ApiPerfReport(n > 0 ? (const char*)a[0] : nullptr); }

struct ApiFunc { const char* name; void* func; void* vararg; const char* def; };
const ApiFunc kApi[] = {
    { "rvf_ImportDAWproject", (void*)&ApiImportDawProject, (void*)&VaImportDawProject,
      "int\0const char*\0path\0rvfCubaseLayout: imports a .dawproject (or an unpacked project.xml) without dialogs "
      "and saves the REAPER project next to it. Returns 1 on success; report in the console." },
    { "rvf_PerfReset", (void*)&ApiPerfReset, (void*)&VaPerfReset,
      "void\0\0\0rvfCubaseLayout: resets the drawing time measurements of the windows (see rvf_PerfReport)." },
    { "rvf_PerfReport", (void*)&ApiPerfReport, (void*)&VaPerfReport,
      "int\0const char*\0path\0rvfCubaseLayout: writes the drawing time of each open window since rvf_PerfReset "
      "(frames, fps, average / max ms, CPU %) to a text file. Returns the number of windows." },
};

void RegisterApi(bool on)
{
    for (const ApiFunc& f : kApi)
    {
        const std::string n = f.name;
        g_rec->Register(((on ? "API_" : "-API_") + n).c_str(), f.func);
        g_rec->Register(((on ? "APIvararg_" : "-APIvararg_") + n).c_str(), f.vararg);
        g_rec->Register(((on ? "APIdef_" : "-APIdef_") + n).c_str(), (void*)f.def);
    }
}

void Shutdown()
{
    // On garde l'état « ouvert » pour la prochaine session
    rvf::perf::Stop();
    rvf::fxpicker::Shutdown();
    rvf::addtrack::Shutdown();
    rvf::sidechainview::Shutdown();
    rvf::freezedialog::Shutdown();
    rvf::dcompview::Shutdown();
    rvf::autofades::Shutdown();
    rvf::exportview::Shutdown();
    rvf::ceqview::Shutdown();
    rvf::tools::SyncDoubleClick(false);
    rvf::tools::ShutdownCursors();
    rvf::palette::Shutdown();
    rvf::rmsilview::Shutdown();
    rvf::hub::Shutdown();
    rvf::vari::Shutdown();
    rvf::hp::Shutdown();
    rvf::midiprev::StopAll();
    if (g_shapesWnd) g_shapesWnd->Close(false);
    g_shapesWnd.reset();
    if (g_modWnd) g_modWnd->Close(false);
    g_modWnd.reset();
    if (g_toolbarWnd) g_toolbarWnd->Close(false);
    g_toolbarWnd.reset();
    if (g_audioConnWnd) g_audioConnWnd->Close(false);
    g_audioConnWnd.reset();
    if (g_lowerZoneWnd) g_lowerZoneWnd->Close(false);
    g_lowerZoneWnd.reset();
    if (g_mixWnd) g_mixWnd->Close(false);
    g_mixWnd.reset();
    if (g_transportWnd) g_transportWnd->Close(false);
    g_transportWnd.reset();
    if (g_settingsWnd) g_settingsWnd->Close(false);
    g_settingsWnd.reset();
    if (g_arrangeWnd) g_arrangeWnd->Close(false);
    g_arrangeWnd.reset();
    if (g_leftZoneWnd) g_leftZoneWnd->Close(false);
    g_leftZoneWnd.reset();
    g_leftZone = nullptr;
    if (g_rec)
    {
        g_rec->Register("-csurf_inst",   &g_surface);
        g_rec->Register("-accelerator",  &g_accel);
        g_rec->Register("-toggleaction", (void*)&ToggleState);
        g_rec->Register("-hookcommand2", (void*)&OnAction);
        g_rec->Register("-timer",        (void*)&RestoreTimer);
        g_rec->Register("-timer",        (void*)&BackgroundTimer);
        g_rec->Register("-projectconfig", &g_masterPerf);
        rvf::ptximport::Shutdown();
        RegisterApi(false);
    }
    rvf::bundle::Shutdown();   // bundle en cours : tar.exe arrêté, thread attendu
#ifdef _WIN32
    rvf::d3d::Shutdown();
#else
    rvf::metal::Shutdown();
#endif
    rvf::crash::Uninstall();
    rvf::DockWindow::UnregisterWindowClass(g_inst);
}

} // namespace

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance,
                                                                 reaper_plugin_info_t* rec)
{
    g_inst = hInstance;
    if (!rec) { Shutdown(); return 0; }   // déchargement (fermeture de REAPER)
    return Init(rec) ? 1 : 0;
}
