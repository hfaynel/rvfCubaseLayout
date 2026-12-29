#include "views/TrackUtil.h"
#include "platform/ReaperWindows.h"
#include "views/MixConsoleView.h"
#include "core/LinkGroups.h"
#include "core/ActionLookup.h"
#include "core/ExtData.h"
#include "core/Guids.h"
#include "ui/IconsData.h"
#include <unordered_map>
#include <unordered_set>
#include "imgui.h"
#include "core/AudioIO.h"
#include "core/Settings.h"
#include "core/Touch.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <string>

namespace rvf::trk {

namespace {
// Routage modifié par nous : le cache des sorties / entrées (Routes) est oublié avant et après
int g_routeEdits = 0;
struct RouteEdit
{
    RouteEdit() { ++g_routeEdits; }
    ~RouteEdit() { ++g_routeEdits; }
};
} // namespace

// Piste à cette hauteur dans la liste de pistes ou la timeline (nos vues recouvrent celles de REAPER :
// GetTrackFromPoint ne les voit pas). I_TCPY est relatif au haut de l'arrange, épinglées comprises.
static MediaTrack* TrackAtArrange(POINT pt)
{
    rw::NativeRects nr;
    if (!rw::GetNativeRects(&nr) || !nr.hasArrange) return nullptr;
    const bool inList = nr.hasTcp && PtInRect(&nr.tcp, pt);
    const bool inLanes = PtInRect(&nr.arrangeClient, pt);
    if (!inList && !inLanes) return nullptr;
    const int y = pt.y - nr.arrangeClient.top;
    MediaTrack* found = nullptr;
    auto test = [&](MediaTrack* t) {
        const int h = (int)GetMediaTrackInfo_Value(t, "I_TCPH");
        if (h <= 0) return;
        const int ty = (int)GetMediaTrackInfo_Value(t, "I_TCPY");
        const int wh = std::max(h, (int)GetMediaTrackInfo_Value(t, "I_WNDH"));
        if (y < ty || y >= ty + wh) return;
        // Une piste épinglée passe devant celles qui défilent dessous
        if (!found || GetMediaTrackInfo_Value(t, "B_TCPPIN") != 0.0) found = t;
    };
    if (GetMasterTrackVisibility() & 1) test(GetMasterTrack(nullptr));
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) test(GetTrack(nullptr, i));
    return found;
}

MediaTrack* TrackAtScreen(POINT pt)
{
    if (MediaTrack* tr = mixconsole::TrackAtScreen(pt)) return tr;
    if (MediaTrack* tr = TrackAtArrange(pt)) return tr;
    return GetTrackFromPoint(pt.x, pt.y, nullptr);
}

MediaTrack* Current()
{
    MediaTrack* tr = GetSelectedTrack(nullptr, 0);
    if (tr && !ValidatePtr2(nullptr, tr, "MediaTrack*")) tr = nullptr;
    return tr;
}

int PanMode(MediaTrack* tr)
{
    const int m = (int)GetMediaTrackInfo_Value(tr, "I_PANMODE");
    return m < 0 ? 3 : m;
}

void PanModeMenuItems(MediaTrack* tr)
{
    const int cur = (int)GetMediaTrackInfo_Value(tr, "I_PANMODE");
    ImGui::TextDisabled("Pan mode");
    ImGui::Separator();
    const struct { const char* name; int mode; } modes[] = {
        { "Project default", -1 }, { "Stereo balance / mono pan", 3 }, { "Stereo pan (pan + width)", 5 },
        { "Dual pan (L / R)", 6 }, { "Balance (REAPER 3.x)", 0 } };
    for (const auto& m : modes)
        if (ImGui::MenuItem(m.name, nullptr, cur == m.mode))
        {
            SetMediaTrackInfo_Value(tr, "I_PANMODE", m.mode);
            UndoPoint("rvfCubaseLayout: pan mode");
        }
}

void FormatPanRange(double l, double r, char* buf, size_t n)
{
    char a[16], b[16];
    FormatPan(l, a, sizeof(a));
    FormatPan(r, b, sizeof(b));
    std::snprintf(buf, n, "%s %s", a, b);
}

bool MultichannelMeter(MediaTrack* tr) { return ((int)GetMediaTrackInfo_Value(tr, "I_VUMODE") & 30) == 2; }

int MeterChannels(MediaTrack* tr)
{
    if (!MultichannelMeter(tr)) return 2;
    return std::clamp((int)GetMediaTrackInfo_Value(tr, "I_NCHAN"), 1, 64);
}

void SetMultichannelMeter(MediaTrack* tr, bool on)
{
    const int mode = (int)GetMediaTrackInfo_Value(tr, "I_VUMODE");
    SetMediaTrackInfo_Value(tr, "I_VUMODE", (mode & ~30) | (on ? 2 : 0));
}

void SyncMeterModes()
{
    if (!settings::MeterFollowsChannels()) return;
    auto sync = [](MediaTrack* tr) {
        const int mode = (int)GetMediaTrackInfo_Value(tr, "I_VUMODE");
        const int kind = mode & 30;
        if (kind != 0 && kind != 2) return;   // RMS, LUFS... : choix de l'utilisateur, on n'y touche pas
        // Canaux qui SORTENT de la piste : une side-chain ou des sorties d'instrument ajoutent des
        // canaux internes, mais l'envoi au parent n'en garde que 2 (C_MAINSEND_NCH) : vu-mètre stéréo
        const int nch = (int)GetMediaTrackInfo_Value(tr, "I_NCHAN");
        const int sendCh = tr == GetMasterTrack(nullptr) ? 0 : (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH");
        const bool want = (sendCh > 0 && sendCh < nch ? sendCh : nch) > 2;
        if ((kind == 2) != want) SetMediaTrackInfo_Value(tr, "I_VUMODE", (mode & ~30) | (want ? 2 : 0));
    };
    sync(GetMasterTrack(nullptr));
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) sync(GetTrack(nullptr, i));
}

int MinZoomCommand()
{
    static const int id = actions::FirstContaining({ "track zoom to minimum height", "toggle" });
    return id;
}

void ExitReaperMinZoom()
{
    const int cmd = MinZoomCommand();
    if (cmd && GetToggleCommandState(cmd) == 1) Main_OnCommand(cmd, 0);
}

void UndoPoint(const char* desc, int flags)
{
    Undo_BeginBlock2(nullptr);
    Undo_EndBlock2(nullptr, desc, flags);
}

void SetTimeTimebase(MediaTrack* tr)
{
    // -1 = réglage du projet, 0 = Time, 1 = Beats (position, longueur, vitesse), 2 = Beats (position)
    if (tr) SetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE", 0.0);
}

void AddTrackAtEnd()
{
    const int at = CountTracks(nullptr);
    Undo_BeginBlock2(nullptr);
    InsertTrackAtIndex(at, true);
    SetTimeTimebase(GetTrack(nullptr, at));
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: add track", -1);
}

void InsertTrackNative()
{
    std::vector<MediaTrack*> before;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) before.push_back(GetTrack(nullptr, i));
    Undo_BeginBlock2(nullptr);
    Main_OnCommand(40001, 0);   // Track: Insert new track
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        if (std::find(before.begin(), before.end(), tr) == before.end()) SetTimeTimebase(tr);
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: insert track", -1);
}

namespace {
// Dernière annulation possible = ajout de fichiers (« Insert media items »...), pas une duplication, un
// collage, un déplacement d'item ou une de nos actions
bool LastEditInsertedMedia()
{
    const char* u = Undo_CanUndo2(nullptr);
    std::string s = u ? u : "";
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (s.find("rvf") != std::string::npos) return false;
    return s.find("insert media") != std::string::npos || s.find("drop") != std::string::npos;
}

bool HasAudioItem(MediaTrack* tr)
{
    for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i)
        if (MediaItem_Take* t = GetActiveTake(GetTrackMediaItem(tr, i)); t && !TakeIsMIDI(t)) return true;
    return false;
}
} // namespace

void WatchDroppedTracks()
{
    static ReaProject* s_proj = nullptr;
    static int s_state = -1;
    static std::unordered_set<std::string> s_seen;      // pistes déjà vues dans ce projet (même supprimées)
    static std::unordered_set<std::string> s_present;   // pistes présentes au dernier passage
    static std::unordered_set<std::string> s_forced;    // pistes mises en Time ici
    static std::unordered_map<std::string, DWORD> s_new;   // nouvelles pistes, à juger pendant 3 s

    ReaProject* proj = EnumProjects(-1, nullptr, 0);
    const int state = GetProjectStateChangeCount(proj);
    const bool switched = proj != s_proj;
    if (!switched && state == s_state && s_new.empty()) return;
    s_proj = proj;
    s_state = state;
    if (switched) { s_seen.clear(); s_present.clear(); s_new.clear(); }

    // REAPER crée son point d'annulation parfois après les pistes (plusieurs fichiers, fenêtre de
    // question) : une piste nouvelle reste candidate un moment.
    const bool media = LastEditInsertedMedia();
    const bool canRedo = Undo_CanRedo2(proj) != nullptr;
    const DWORD now = GetTickCount();
    std::unordered_set<std::string> present;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const std::string g = guid::TrackGuid(tr);
        present.insert(g);
        if (s_seen.insert(g).second && !switched) s_new[g] = now;
        if (const auto it = s_new.find(g); it != s_new.end())
        {
            if (media && HasAudioItem(tr))
            {
                // Seulement si la piste suit encore le réglage du projet. Pas de point d'annulation à
                // part : une seule annulation retire toujours les fichiers déposés.
                if (GetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE") < 0.0) { SetTimeTimebase(tr); s_forced.insert(g); }
                s_new.erase(it);
            }
            else if (now - it->second > 3000) s_new.erase(it);
        }
        else if (s_forced.count(g) && GetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE") < 0.0)
        {
            // Annuler / rétablir ramène l'état d'avant notre réglage : on le remet. Sinon l'utilisateur
            // a choisi lui-même le réglage du projet : on n'y touche plus.
            if (canRedo || !s_present.count(g)) SetTimeTimebase(tr);
            else s_forced.erase(g);
        }
    }
    for (auto it = s_new.begin(); it != s_new.end();) it = present.count(it->first) ? std::next(it) : s_new.erase(it);
    s_present.swap(present);
}

ImU32 Color(MediaTrack* tr)
{
    const int native = GetTrackColor(tr);
    // Pas de couleur perso : couleur par défaut des pistes MIDI (Settings), sinon gris
    if (!(native & 0x1000000))
        return GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER") >= 1.0 && HasMidiItems(tr) ? theme::col::MidiTrackColor
                                                                                  : theme::col::NoTrackColor;
    int r = 0, g = 0, b = 0;
    ColorFromNative(native & 0xFFFFFF, &r, &g, &b);
    return IM_COL32(r, g, b, 255);
}

// Courbe des faders de REAPER, jusqu'à +12 dB comme REAPER (Cubase s'arrête à +6).
namespace { constexpr double kMaxDb = 12.0; double Top() { return DB2SLIDER(kMaxDb); } }

float VolToPos(double vol)
{
    const double db = vol > 1e-10 ? 20.0 * std::log10(vol) : -150.0;
    return (float)std::clamp(DB2SLIDER(db) / Top(), 0.0, 1.0);
}

double PosToVol(float pos)
{
    const double db = SLIDER2DB(std::clamp((double)pos, 0.0, 1.0) * Top());
    return db <= -149.0 ? 0.0 : std::pow(10.0, std::min(db, kMaxDb) / 20.0);
}

float DbToPos(float db) { return (float)std::clamp(DB2SLIDER(db) / Top(), 0.0, 1.0); }

void FormatDb(double vol, char* buf, size_t n, bool withUnit)
{
    if (vol < 1e-8) { std::snprintf(buf, n, withUnit ? "-inf dB" : "-inf"); return; }
    std::snprintf(buf, n, withUnit ? "%.2f dB" : "%.2f", 20.0 * std::log10(vol));
}

void FormatPan(double pan, char* buf, size_t n)
{
    const int v = (int)std::lround(pan * 100.0);
    if (v == 0) std::snprintf(buf, n, "C");
    else std::snprintf(buf, n, "%d%c", std::abs(v), v < 0 ? 'L' : 'R');
}

void FormatRecInput(int in, char* buf, size_t n)
{
    if (in < 0) { std::snprintf(buf, n, "None"); return; }
    if (in & 4096)
    {
        const int ch = in & 31, dev = (in >> 5) & 63;
        char dname[128] = "All inputs";
        if (dev == 62) std::snprintf(dname, sizeof(dname), "Virtual keyboard");
        else if (dev != 63 && !GetMIDIInputName(dev, dname, sizeof(dname))) std::snprintf(dname, sizeof(dname), "None");
        if (ch == 0) std::snprintf(buf, n, "MIDI: %s", dname);
        else         std::snprintf(buf, n, "MIDI: %s, channel %d", dname, ch);
        return;
    }
    // Bus nommé dans Audio Connections (comme Cubase) : son nom
    if (const audioio::Bus* bus = audioio::InputBusFor(in)) { std::snprintf(buf, n, "%s", bus->name.c_str()); return; }
    // Entrée audio : nom fourni par le pilote. Introuvable (pas de carte son, entrée absente) : « None »
    const int idx = in & 1023;
    const char* name = GetInputChannelName(idx);
    const char* name2 = GetInputChannelName(idx + 1);
    if (!name || !*name) { std::snprintf(buf, n, "None"); return; }
    if (in & 2048)      std::snprintf(buf, n, "%s+ (multichannel)", name);
    else if (in & 1024) std::snprintf(buf, n, "%s / %s", name, name2 && *name2 ? name2 : "None");
    else                std::snprintf(buf, n, "%s", name);
}

// --- Bypass global des sends -----------------------------------------------------------
namespace {
constexpr const char* kSendsKey = "P_EXT:rvf_sends_bypass";   // "" = actifs ; sinon mutes d'origine (« #clé=1;... »)

// Identité d'un envoi qui survit à un changement d'ordre (envoi supprimé ou ajouté pendant le bypass) :
// cat 0 = GUID de la piste destination, cat 1 = canal de la sortie matérielle ; suffixée de son rang
// parmi les envois de même identité (deux envois vers la même piste)
std::string SendKey(MediaTrack* tr, int cat, int i)
{
    auto base = [&](int k) -> std::string {
        if (cat == 0)
        {
            char g[64] = {};
            if (auto* dst = (MediaTrack*)(intptr_t)GetTrackSendInfo_Value(tr, 0, k, "P_DESTTRACK"))
                if (const GUID* id = GetTrackGUID(dst)) guidToString(id, g);
            return g;
        }
        return "o" + std::to_string((int)GetTrackSendInfo_Value(tr, cat, k, "I_DSTCHAN"));
    };
    const std::string b = base(i);
    int rank = 0;
    for (int k = 0; k < i; ++k)
        if (base(k) == b) ++rank;
    return b + "~" + std::to_string(rank);
}

std::string FxKey(MediaTrack* tr, int fx)
{
    char g[64] = {};
    if (const GUID* id = TrackFX_GetFXGUID(tr, fx)) guidToString(id, g);
    return g;
}

// États 0/1 mémorisés : par identité (« #clé=1;clé=0; », format actuel) ou par position (« 0101 »,
// projets enregistrés par une version plus ancienne)
struct SavedFlags
{
    bool byKey = false;
    std::string pos;
    std::unordered_map<std::string, bool> keys;

    explicit SavedFlags(const std::string& s)
    {
        if (s.empty() || s[0] != '#') { pos = s; return; }
        byKey = true;
        for (size_t p = 1; p < s.size();)
        {
            size_t end = s.find(';', p);
            if (end == std::string::npos) end = s.size();
            const std::string item = s.substr(p, end - p);
            if (const size_t eq = item.rfind('='); eq != std::string::npos) keys[item.substr(0, eq)] = item.substr(eq + 1) == "1";
            p = end + 1;
        }
    }
    // Élément absent (ajouté entre-temps) : 0, comme avant
    bool Get(int i, const std::string& key) const
    {
        if (!byKey) return i < (int)pos.size() && pos[(size_t)i] == '1';
        const auto it = keys.find(key);
        return it != keys.end() && it->second;
    }
};

std::string SaveSendMutes(MediaTrack* tr, int cat)
{
    std::string out = "#";
    for (int i = 0, n = GetTrackNumSends(tr, cat); i < n; ++i)
        out += SendKey(tr, cat, i) + (GetTrackSendInfo_Value(tr, cat, i, "B_MUTE") != 0.0 ? "=1;" : "=0;");
    return out;
}

void RestoreSendMutes(MediaTrack* tr, int cat, const std::string& saved)
{
    const SavedFlags f(saved);
    for (int i = 0, n = GetTrackNumSends(tr, cat); i < n; ++i)
        SetTrackSendInfo_Value(tr, cat, i, "B_MUTE", f.Get(i, f.byKey ? SendKey(tr, cat, i) : std::string()) ? 1.0 : 0.0);
}
}

int SendsGlobalState(MediaTrack* tr)
{
    return ext::Get(tr, kSendsKey).empty() ? 1 : 0;
}

void ToggleSendsGlobal(MediaTrack* tr)
{
    const std::string buf = ext::Get(tr, kSendsKey);
    const int n = GetTrackNumSends(tr, 0);

    if (!buf.empty())   // réactiver : on restaure les mutes individuels d'avant le bypass (par destination)
    {
        RestoreSendMutes(tr, 0, buf == "-" ? std::string() : buf);
        char empty[1] = "";
        GetSetMediaTrackInfo_String(tr, kSendsKey, empty, true);
        UndoPoint("rvfCubaseLayout: activate sends");
    }
    else          // bypass : on mémorise les mutes puis on coupe tout
    {
        std::string mask = SaveSendMutes(tr, 0);   // jamais vide (« # ») : vide signifie « sends actifs »
        for (int i = 0; i < n; ++i) SetTrackSendInfo_Value(tr, 0, i, "B_MUTE", 1.0);
        GetSetMediaTrackInfo_String(tr, kSendsKey, mask.data(), true);
        UndoPoint("rvfCubaseLayout: bypass sends");
    }
}

// --- Menu des entrées ----------------------------------------------------------------------
void InputMenuItems(MediaTrack* tr)
{
    const int cur = (int)GetMediaTrackInfo_Value(tr, "I_RECINPUT");
    auto set = [&](int v)
    {
        Undo_BeginBlock2(nullptr);
        SetInputTrack(tr, nullptr);   // une entrée matérielle remplace l'entrée depuis une piste
        SetMediaTrackInfo_Value(tr, "I_RECINPUT", v);
        Undo_EndBlock2(nullptr, "rvfCubaseLayout: record input", -1);
    };
    const int curCh = (cur >= 0 && (cur & 4096)) ? (cur & 31) : 0;   // canal MIDI gardé en changeant d'entrée

    if (ImGui::MenuItem("None", nullptr, cur < 0)) set(-1);
    ImGui::Separator();

    // Bus d'entrée (Audio Connections), en premier comme Cubase ; ports bruts dans Mono / Stereo
    {
        const std::vector<audioio::Bus>& buses = audioio::Buses(audioio::In);
        for (size_t k = 0; k < buses.size(); ++k)
        {
            const audioio::Bus& b = buses[k];
            char label[200];
            std::snprintf(label, sizeof(label), "%s##bus%d", b.name.c_str(), (int)k);
            const bool on = audioio::InputBusFor(cur, tr) == &b;
            if (ImGui::MenuItem(label, audioio::SpeakerName(b.channels), on, audioio::Connected(audioio::In, b)))
            {
                Undo_BeginBlock2(nullptr);
                SetInputTrack(tr, nullptr);
                audioio::SetRecInputBus(tr, b);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: record input", -1);
            }
        }
        if (!buses.empty()) ImGui::Separator();
    }

    const int nAudio = GetNumAudioInputs();
    if (ImGui::BeginMenu("Mono"))
    {
        for (int i = 0; i < nAudio; ++i)
        {
            const char* nm = GetInputChannelName(i);
            char label[160];
            std::snprintf(label, sizeof(label), "%s##m%d", nm ? nm : "None", i);
            if (ImGui::MenuItem(label, nullptr, cur == i)) set(i);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Stereo"))
    {
        for (int i = 0; i + 1 < nAudio; ++i)
        {
            const char* a = GetInputChannelName(i);
            const char* b = GetInputChannelName(i + 1);
            char label[200];
            std::snprintf(label, sizeof(label), "%s / %s##s%d", a ? a : "None", b ? b : "None", i);
            if (ImGui::MenuItem(label, nullptr, cur == (1024 | i))) set(1024 | i);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("MIDI"))
    {
        const int allMidi = 4096 | (63 << 5);
        if (ImGui::MenuItem("All MIDI inputs", nullptr, (cur & ~31) == allMidi)) set(allMidi | curCh);
        const int vkb = 4096 | (62 << 5);
        if (ImGui::MenuItem("Virtual keyboard", nullptr, (cur & ~31) == vkb)) set(vkb | curCh);
        ImGui::Separator();
        const int nMidi = GetNumMIDIInputs();
        for (int d = 0; d < nMidi; ++d)
        {
            char nm[128];
            if (!GetMIDIInputName(d, nm, sizeof(nm))) continue;   // périphérique désactivé
            const int v = 4096 | (d << 5);
            char label[160];
            std::snprintf(label, sizeof(label), "%s##d%d", nm, d);
            if (ImGui::MenuItem(label, nullptr, cur >= 0 && (cur & ~31) == v)) set(v | curCh);
        }
        ImGui::EndMenu();
    }

    // Entrée depuis une autre piste (comme Cubase) : une réception de cette piste
    ImGui::Separator();
    if (ImGui::BeginMenu("Track"))
    {
        MediaTrack* src = InputTrack(tr);
        char name[256], label[300];
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        {
            MediaTrack* t = GetTrack(nullptr, i);
            if (t == tr) continue;
            name[0] = 0;
            GetTrackName(t, name, sizeof(name));
            std::snprintf(label, sizeof(label), "%02d  %s##t%d", i + 1, name, i);
            if (ImGui::MenuItem(label, nullptr, t == src) && t != src)
            {
                Undo_BeginBlock2(nullptr);
                SetInputTrack(tr, t);
                TrackList_AdjustWindows(false);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: input from track", -1);
            }
        }
        ImGui::EndMenu();
    }
}

// =============================================================================================
bool HasMidiItems(MediaTrack* tr)
{
    static std::unordered_map<MediaTrack*, bool> cache;
    static int cacheState = -1;
    const int state = GetProjectStateChangeCount(nullptr);
    if (state != cacheState) { cache.clear(); cacheState = state; }
    if (auto it = cache.find(tr); it != cache.end()) return it->second;
    bool midi = false;
    for (int i = 0, n = CountTrackMediaItems(tr); i < n && !midi; ++i)
        if (MediaItem_Take* tk = GetActiveTake(GetTrackMediaItem(tr, i))) midi = TakeIsMIDI(tk);
    cache[tr] = midi;
    return midi;
}

bool SoloDefeat(MediaTrack* tr) { return GetMediaTrackInfo_Value(tr, "B_SOLO_DEFEAT") != 0.0; }
bool SoloOn(MediaTrack* tr) { return SoloDefeat(tr) || GetMediaTrackInfo_Value(tr, "I_SOLO") != 0.0; }
const char* SoloLabel(MediaTrack* tr) { return SoloDefeat(tr) ? "D" : "S"; }
ImU32 SoloColor(MediaTrack* tr) { return SoloDefeat(tr) ? theme::col::MuteDefeat : theme::col::Solo; }
const char* SoloTip(MediaTrack* tr)
{
    return SoloDefeat(tr) ? "Solo defeat (stays audible when other tracks are soloed)\nAlt+click: back to normal"
                          : "Solo\nCtrl+click: exclusive solo (unsolo all other tracks)\nAlt+click: solo defeat";
}
void SoloClick(MediaTrack* tr)
{
    if (ImGui::GetIO().KeyAlt)
    {
        SetMediaTrackInfo_Value(tr, "B_SOLO_DEFEAT", SoloDefeat(tr) ? 0 : 1);
        CopyToLinked(tr, "B_SOLO_DEFEAT");
        UndoPoint("rvfCubaseLayout: solo defeat");
        return;
    }
    if (ImGui::GetIO().KeyCtrl)
    {
        // Solo exclusif, comme Ctrl+clic dans Cubase : les autres solos enlevés, cette piste (et ses
        // pistes liées) en solo. Les solo defeat restent tels quels.
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            if (MediaTrack* t = GetTrack(nullptr, i); t != tr && GetMediaTrackInfo_Value(t, "I_SOLO") != 0.0)
                SetMediaTrackInfo_Value(t, "I_SOLO", 0);
        SetMediaTrackInfo_Value(tr, "I_SOLO", 2);
        CopyToLinked(tr, "I_SOLO");
        UndoPoint("rvfCubaseLayout: exclusive solo");
        return;
    }
    SetMediaTrackInfo_Value(tr, "I_SOLO", GetMediaTrackInfo_Value(tr, "I_SOLO") != 0.0 ? 0 : 2);
    CopyToLinked(tr, "I_SOLO");
    UndoPoint("rvfCubaseLayout: solo");
}

static int s_qlink = -1;   // -1 : pas encore lu

bool QLink()
{
    if (s_qlink < 0)
    {
        const char* v = GetExtState("rvfStudio", "mix_qlink");
        s_qlink = v && *v == '1' ? 1 : 0;
    }
    return s_qlink == 1;
}

void SetQLink(bool on)
{
    s_qlink = on ? 1 : 0;
    SetExtState("rvfStudio", "mix_qlink", on ? "1" : "0", true);
}

std::vector<MediaTrack*> QLinked(MediaTrack* tr)
{
    std::vector<MediaTrack*> out;
    if (!QLink() || !tr || !IsTrackSelected(tr) || GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER") < 0) return out;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); t != tr && IsTrackSelected(t)) out.push_back(t);
    return out;
}

void SetTrackParam(MediaTrack* tr, const char* key, double v, bool gang)
{
    if (!tr) return;
    if (!std::strcmp(key, "D_VOL"))
    {
        const double r = CSurf_OnVolumeChangeEx(tr, v, false, gang);
        CSurf_SetSurfaceVolume(tr, r, nullptr);   // les autres surfaces suivent
    }
    else if (!std::strcmp(key, "D_PAN"))
    {
        const double r = CSurf_OnPanChangeEx(tr, v, false, gang);
        CSurf_SetSurfacePan(tr, r, nullptr);
    }
    else if (!std::strcmp(key, "D_WIDTH")) CSurf_OnWidthChangeEx(tr, v, false, gang);
    else SetMediaTrackInfo_Value(tr, key, v);
}

// Gain d'un fondu entrant à la position x (0..1) selon la forme REAPER (C_FADEINSHAPE 0..6) et la
// courbure (-1..1). Approximation visuelle des courbes de REAPER ; le fondu sortant est le miroir.
float FadeGain(int shape, double curvature, float x)
{
    x = std::clamp(x, 0.f, 1.f);
    const float ix = 1.f - x;
    float g;
    switch (shape)
    {
    case 1:  g = 1.f - ix * ix; break;                          // rapide au début
    case 2:  g = x * x; break;                                  // rapide à la fin
    case 3:  g = 1.f - ix * ix * ix * ix; break;                // rapide au début (accentué)
    case 4:  g = x * x * x * x; break;                          // rapide à la fin (accentué)
    case 5:  g = x * x * (3.f - 2.f * x); break;                // lent début/fin (courbe en S)
    case 6:  { const float t = x * x * (3.f - 2.f * x); g = t * t * (3.f - 2.f * t); } break;   // S accentué
    default: g = x; break;                                      // linéaire
    }
    if (curvature != 0.0) g = std::pow(g, (float)std::pow(4.0, -curvature));   // courbure : bombé / creusé
    return std::clamp(g, 0.f, 1.f);
}

void Hold(MediaTrack* tr, const char* key)
{
    if (!std::strcmp(key, "D_VOL")) touch::Hold(tr, touch::Volume);
    else if (!std::strcmp(key, "D_PAN") || !std::strcmp(key, "D_DUALPANL")) touch::Hold(tr, touch::Pan);
    else if (!std::strcmp(key, "D_WIDTH") || !std::strcmp(key, "D_DUALPANR")) touch::Hold(tr, touch::Width);
}

void CopyToQLinked(MediaTrack* tr, const char* key)
{
    const double v = GetMediaTrackInfo_Value(tr, key);
    for (MediaTrack* t : QLinked(tr)) SetMediaTrackInfo_Value(t, key, v);
    CopyToLinked(tr, key);
}

void CopyToLinked(MediaTrack* tr, const char* key)
{
    // Volume / pan / largeur : REAPER les fait suivre lui-même (groupe de REAPER du Link)
    if (link::NativeKey(key)) return;
    const double v = GetMediaTrackInfo_Value(tr, key);
    for (MediaTrack* t : link::Followers(tr, key)) SetMediaTrackInfo_Value(t, key, v);
}

int MixZone(MediaTrack* tr)
{
    const std::string z = ext::Get(tr, "P_EXT:rvf_mixzone");
    return z.empty() ? 1 : z[0] == 'L' ? 0 : z[0] == 'R' ? 2 : 1;
}

void SetMixZone(MediaTrack* tr, int zone)
{
    char buf[4] = { zone == 0 ? 'L' : zone == 2 ? 'R' : '\0', 0 };
    GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_mixzone", buf, true);
}

std::string UserType(MediaTrack* tr)
{
    return ext::Get(tr, "P_EXT:rvf_type");
}

void SetUserType(MediaTrack* tr, const char* type)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s", type ? type : "");
    GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_type", buf, true);
}

const char* TypeIcon(MediaTrack* tr, bool folder, int compact)
{
    const std::string type = UserType(tr);
    if (type == "instrument") return ICON_PIANO;
    if (folder) return compact == 2 ? "#folderClosed" : "#folderOpen";
    if (HasMidiItems(tr)) return ICON_KEYBOARD_MUSIC;   // police Steinberg : prise MIDI de Cubase
    if (type == "fx") return "#fxChannel";
    if (type == "group") return "#groupChannel";
    return ICON_AUDIO_WAVEFORM;
}

const char* FallbackIcon(const char* icon)
{
    if (!icon || icon[0] != '#') return icon;
    if (!std::strcmp(icon, "#folderClosed")) return ICON_FOLDER;
    if (!std::strcmp(icon, "#folderOpen"))   return ICON_FOLDER_OPEN;
    if (!std::strcmp(icon, "#fxChannel"))    return ICON_ZAP;
    if (!std::strcmp(icon, "#groupChannel")) return ICON_LAYERS;
    return ICON_AUDIO_WAVEFORM;
}

// =============================================================================================
namespace {
MediaTrack* SendDest(MediaTrack* tr, int i)
{
    return (MediaTrack*)(intptr_t)GetTrackSendInfo_Value(tr, 0, i, "P_DESTTRACK");
}
int SendIndexTo(MediaTrack* tr, MediaTrack* dest)
{
    for (int i = 0, n = GetTrackNumSends(tr, 0); i < n; ++i) if (SendDest(tr, i) == dest) return i;
    return -1;
}
std::string GuidOf(MediaTrack* tr)
{
    char g[64] = {};
    guidToString(GetTrackGUID(tr), g);
    return g;
}
bool LabelMatches(const char* text, const char* search)
{
    if (!search || !*search) return true;
    std::string t(text), q(search);
    for (char& c : t) c = (char)std::tolower((unsigned char)c);
    for (char& c : q) c = (char)std::tolower((unsigned char)c);
    return t.find(q) != std::string::npos;
}
// Remplace la sortie : nullptr + toMain = Master / parent, nullptr + !toMain = aucune
void SetOutput(MediaTrack* tr, MediaTrack* dest, bool toMain)
{
    RouteEdit edit;
    if (MediaTrack* old = OutputTrack(tr))
        if (const int i = SendIndexTo(tr, old); i >= 0) RemoveTrackSend(tr, 0, i);
    char buf[64] = {};
    if (dest)
    {
        int i = SendIndexTo(tr, dest);
        if (i < 0) i = CreateTrackSend(tr, dest);
        if (i >= 0)
        {
            const int nch = (int)GetMediaTrackInfo_Value(tr, "I_NCHAN");
            SetTrackSendInfo_Value(tr, 0, i, "D_VOL", 1.0);
            SetTrackSendInfo_Value(tr, 0, i, "I_SENDMODE", 0);   // post-fader
            SetTrackSendInfo_Value(tr, 0, i, "I_SRCCHAN", nch > 2 ? (double)((nch / 2) << 10) : 0.0);
            SetTrackSendInfo_Value(tr, 0, i, "I_DSTCHAN", 0);
        }
        std::snprintf(buf, sizeof(buf), "%s", GuidOf(dest).c_str());
    }
    GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_out", buf, true);
    SetMediaTrackInfo_Value(tr, "B_MAINSEND", toMain ? 1.0 : 0.0);
}
} // namespace

namespace {
// Sortie / entrée de chaque piste, gardées tant que le projet (onglet et état) n'a pas changé : le
// mixer et l'Inspector les demandent par tranche et par image (l'entrée parcourt tout le projet)
struct RouteCache
{
    ReaProject* proj = nullptr;
    int psc = -1, edits = -1;
    std::unordered_map<MediaTrack*, MediaTrack*> out, in;
};
RouteCache& Routes()
{
    static RouteCache c;
    ReaProject* p = EnumProjects(-1, nullptr, 0);
    const int psc = GetProjectStateChangeCount(nullptr);
    if (c.proj != p || c.psc != psc || c.edits != g_routeEdits)
    { c.out.clear(); c.in.clear(); c.proj = p; c.psc = psc; c.edits = g_routeEdits; }
    return c;
}
MediaTrack* OutputTrackNow(MediaTrack* tr);
MediaTrack* InputTrackNow(MediaTrack* tr);
} // namespace

MediaTrack* OutputTrack(MediaTrack* tr)
{
    if (!tr) return nullptr;
    RouteCache& c = Routes();
    if (auto it = c.out.find(tr); it != c.out.end()) return it->second;
    return c.out[tr] = OutputTrackNow(tr);
}

MediaTrack* InputTrack(MediaTrack* tr)
{
    if (!tr) return nullptr;
    RouteCache& c = Routes();
    if (auto it = c.in.find(tr); it != c.in.end()) return it->second;
    return c.in[tr] = InputTrackNow(tr);
}

namespace {
MediaTrack* OutputTrackNow(MediaTrack* tr)
{
    const std::string g = ext::Get(tr, "P_EXT:rvf_out");
    if (g.empty())
    {
        // Routage fait ailleurs (REAPER, import DAWproject...) : sans envoi au parent / master et avec un
        // seul envoi, cet envoi est la sortie de la piste
        if (GetMediaTrackInfo_Value(tr, "B_MAINSEND") == 0.0 && GetTrackNumSends(tr, 0) == 1) return SendDest(tr, 0);
        return nullptr;
    }
    for (int i = 0, n = GetTrackNumSends(tr, 0); i < n; ++i)
        if (MediaTrack* d = SendDest(tr, i); d && GuidOf(d) == g) return d;
    return nullptr;   // send supprimé ailleurs : plus de sortie vers une piste
}
} // namespace

void OutputLabel(MediaTrack* tr, char* buf, int size)
{
    if (MediaTrack* d = OutputTrack(tr)) { GetTrackName(d, buf, size); return; }
    if (GetMediaTrackInfo_Value(tr, "B_MAINSEND") != 0.0)
    {
        if (MediaTrack* p = GetParentTrack(tr)) { char n[200] = {}; GetTrackName(p, n, sizeof(n)); std::snprintf(buf, (size_t)size, "%s (parent)", n); }
        else std::snprintf(buf, (size_t)size, "Master");
        return;
    }
    if (const audioio::Bus* bus = audioio::OutputBusOf(tr)) { std::snprintf(buf, (size_t)size, "%s", bus->name.c_str()); return; }
    // Plusieurs envois sans sortie choisie : le son part par eux
    if (const int ns = GetTrackNumSends(tr, 0); ns > 1) { std::snprintf(buf, (size_t)size, "%d sends", ns); return; }
    std::snprintf(buf, (size_t)size, "None");
}

void OutputMenu(MediaTrack* tr, char* search, int searchSize)
{
    MediaTrack* cur = OutputTrack(tr);
    const bool main = !cur && GetMediaTrackInfo_Value(tr, "B_MAINSEND") != 0.0;
    const audioio::Bus* curBus = !cur && !main ? audioio::OutputBusOf(tr) : nullptr;
    auto apply = [tr](MediaTrack* dest, bool toMain) {
        Undo_BeginBlock2(nullptr);
        audioio::ClearOutputBus(tr);   // une seule sortie, comme Cubase
        SetOutput(tr, dest, toMain);
        TrackList_AdjustWindows(false);
        Undo_EndBlock2(nullptr, "rvfCubaseLayout: track output", -1);
    };
    if (ImGui::IsWindowAppearing()) { search[0] = 0; ImGui::SetKeyboardFocusHere(); }
    ImGui::SetNextItemWidth(220.f * ImGui::GetFontSize() / 13.5f);
    ImGui::InputTextWithHint("##outsearch", "Search track", search, (size_t)searchSize);
    ImGui::Separator();
    if (ImGui::MenuItem(GetParentTrack(tr) ? "Parent folder" : "Master", nullptr, main)) { apply(nullptr, true); ImGui::CloseCurrentPopup(); }
    if (ImGui::MenuItem("None", nullptr, !cur && !main && !curBus)) { apply(nullptr, false); ImGui::CloseCurrentPopup(); }
    // Bus de sortie (Audio Connections) : envoi matériel, sans passer par le Master
    {
        const std::vector<audioio::Bus>& buses = audioio::Buses(audioio::Out);
        if (!buses.empty()) ImGui::Separator();
        for (size_t k = 0; k < buses.size(); ++k)
        {
            const audioio::Bus& b = buses[k];
            char label[200];
            std::snprintf(label, sizeof(label), "%s##obus%d", b.name.c_str(), (int)k);
            if (ImGui::MenuItem(label, audioio::SpeakerName(b.channels), curBus == &b, audioio::Connected(audioio::Out, b)) && curBus != &b)
            {
                Undo_BeginBlock2(nullptr);
                SetOutput(tr, nullptr, false);
                audioio::SetOutputBus(tr, b);
                TrackList_AdjustWindows(false);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: track output bus", -1);
                ImGui::CloseCurrentPopup();
            }
        }
        if (ImGui::MenuItem("Audio Connections...")) { audioio::OpenWindow(); ImGui::CloseCurrentPopup(); }
    }
    ImGui::Separator();
    ImGui::BeginChild("##outlist", ImVec2(0.f, std::min(320.f * ImGui::GetFontSize() / 13.5f,
                      ImGui::GetTextLineHeightWithSpacing() * (float)std::max(1, CountTracks(nullptr)) + 4.f)),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    char name[256], label[300];
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        if (t == tr) continue;
        // pas de boucle directe : une piste qui envoie déjà vers celle-ci
        bool loop = false;
        for (int k = 0, ns = GetTrackNumSends(t, 0); k < ns && !loop; ++k) loop = SendDest(t, k) == tr;
        name[0] = 0;
        GetTrackName(t, name, sizeof(name));
        std::snprintf(label, sizeof(label), "%02d  %s", i + 1, name);
        if (!LabelMatches(label, search)) continue;
        ImGui::PushID(i);
        if (ImGui::MenuItem(label, nullptr, t == cur, !loop)) { apply(t, false); ImGui::CloseCurrentPopup(); }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void SetOutputTo(MediaTrack* tr, MediaTrack* dest)
{
    audioio::ClearOutputBus(tr);
    SetOutput(tr, dest, dest == nullptr);
}

void SetOutputToBus(MediaTrack* tr, int bus)
{
    const std::vector<audioio::Bus>& buses = audioio::Buses(audioio::Out);
    if (bus < 0 || bus >= (int)buses.size()) return;
    SetOutput(tr, nullptr, false);
    audioio::SetOutputBus(tr, buses[(size_t)bus]);
}

namespace {
MediaTrack* InputTrackNow(MediaTrack* tr)
{
    const std::string g = ext::Get(tr, "P_EXT:rvf_in");
    if (g.empty()) return nullptr;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        if (GuidOf(t) == g) return SendIndexTo(t, tr) >= 0 ? t : nullptr;   // réception supprimée ailleurs
    }
    return nullptr;
}
} // namespace

void SetInputTrack(MediaTrack* tr, MediaTrack* src)
{
    RouteEdit edit;
    if (MediaTrack* old = InputTrack(tr))
        if (const int i = SendIndexTo(old, tr); i >= 0) RemoveTrackSend(old, 0, i);
    char buf[64] = {};
    if (src)
    {
        int i = SendIndexTo(src, tr);
        if (i < 0) i = CreateTrackSend(src, tr);
        if (i >= 0)
        {
            const int nch = (int)GetMediaTrackInfo_Value(src, "I_NCHAN");
            SetTrackSendInfo_Value(src, 0, i, "D_VOL", 1.0);
            SetTrackSendInfo_Value(src, 0, i, "I_SENDMODE", 0);   // post-fader
            SetTrackSendInfo_Value(src, 0, i, "I_SRCCHAN", nch > 2 ? (double)((nch / 2) << 10) : 0.0);
            SetTrackSendInfo_Value(src, 0, i, "I_DSTCHAN", 0);
        }
        std::snprintf(buf, sizeof(buf), "%s", GuidOf(src).c_str());
    }
    GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_in", buf, true);
}

void SyncInstrumentTypes()
{
    static std::unordered_map<MediaTrack*, bool> s_had;   // la piste avait un plugin instrument
    std::unordered_map<MediaTrack*, bool> now;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const bool inst = TrackFX_GetInstrument(tr) >= 0;
        now[tr] = inst;
        const auto it = s_had.find(tr);
        if (it == s_had.end() || it->second == inst) continue;   // pas de changement (ou piste nouvelle)
        const std::string type = UserType(tr);
        const std::string was = ext::Get(tr, "P_EXT:rvf_type_was");
        if (!inst && type == "instrument")
        {
            // dernier instrument supprimé : icône automatique, en retenant l'ancien type
            char mark[] = "instrument";
            GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_type_was", mark, true);
            SetUserType(tr, "");
        }
        else if (inst && type.empty() && was == "instrument")
        {
            SetUserType(tr, "instrument");   // instrument revenu (annulation, nouvel instrument)
            char none[1] = {};
            GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_type_was", none, true);
        }
    }
    s_had.swap(now);
}

namespace {
std::vector<MediaTrack*> s_beforeInstrument;   // pistes existantes au lancement de l'action
int s_instrumentWatch = 0;                     // ticks restants à surveiller (0 = inactif)
}

int InstrumentInsertCommand()
{
    static const int id = actions::FirstContaining({ "insert virtual instrument on new track" });
    return id;
}

void ArmNewInstrumentWatch()
{
    s_beforeInstrument.clear();
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) s_beforeInstrument.push_back(GetTrack(nullptr, i));
    s_instrumentWatch = 30 * 120;   // le navigateur de plugins peut rester ouvert : 2 minutes
}

void WatchNewInstrumentTracks()
{
    if (s_instrumentWatch <= 0) return;
    --s_instrumentWatch;
    bool found = false;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        if (std::find(s_beforeInstrument.begin(), s_beforeInstrument.end(), tr) != s_beforeInstrument.end()) continue;
        if (TrackFX_GetCount(tr) <= 0) continue;   // plugin pas encore inséré
        SetUserType(tr, "instrument");
        found = true;
    }
    if (found) { s_instrumentWatch = 0; s_beforeInstrument.clear(); }
}

MediaTrack* FrozenOwner(MediaTrack* tr)
{
    for (MediaTrack* t = tr; t; t = GetParentTrack(t))
        if (GetMediaTrackInfo_Value(t, "I_FREEZECOUNT") > 0.0) return t;
    return nullptr;
}

bool IsFrozen(MediaTrack* tr)
{
    return FrozenOwner(tr) != nullptr;
}

void Freeze(MediaTrack* tr, bool on)
{
    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
    if (!on) { tr = FrozenOwner(tr); if (!tr) return; }   // enfant d'un dossier gelé : on dégèle le dossier
    // Track: Freeze to stereo (render pre-fader, save/remove items and online FX) / Track: Unfreeze tracks
    const int cmd = on ? 41223 : 41644;
    // Garde-fou : on vérifie le nom de l'action avant de la lancer
    const char* name = kbd_getTextFromCmd(cmd, nullptr);
    if (!name || !std::strstr(name, on ? "Freeze to stereo" : "Unfreeze"))
    {
        ShowConsoleMsg("rvfCubaseLayout: freeze action not found in this REAPER version\n");
        return;
    }
    std::vector<MediaTrack*> sel;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (IsTrackSelected(GetTrack(nullptr, i))) sel.push_back(GetTrack(nullptr, i));
    SetOnlyTrackSelected(tr);
    Main_OnCommand(cmd, 0);   // l'action crée son propre point d'annulation
    SetTrackSelected(tr, false);
    for (MediaTrack* t : sel) if (ValidatePtr2(nullptr, t, "MediaTrack*")) SetTrackSelected(t, true);
}

namespace {
constexpr const char* kDisabledKey = "P_EXT:rvf_disabled";
}

bool IsDisabled(MediaTrack* tr)
{
    if (!tr) return false;
    return !ext::Get(tr, kDisabledKey).empty();
}

bool AnyMuted()
{
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); GetMediaTrackInfo_Value(t, "B_MUTE") != 0.0 && !IsDisabled(t)) return true;
    return false;
}

void UnmuteAll()
{
    Undo_BeginBlock2(nullptr);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); !IsDisabled(t)) SetMediaTrackInfo_Value(t, "B_MUTE", 0);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: unmute all", -1);
}

// État mémorisé : « m a o s | mutes des sends | mutes des sorties matérielles | FX hors ligne »
// (chiffres 0/1 ; m = mute, a = armement, o = monitoring, s = envoi au parent ; s absent dans les
// pistes désactivées par une version plus ancienne : l'envoi n'avait alors pas été coupé)
void SetDisabled(MediaTrack* tr, bool on)
{
    if (!ValidatePtr2(nullptr, tr, "MediaTrack*") || IsDisabled(tr) == on) return;
    const int fxN = TrackFX_GetCount(tr);
    if (on)
    {
        std::string st;
        st += std::to_string((int)GetMediaTrackInfo_Value(tr, "B_MUTE")) + " ";
        st += std::to_string((int)GetMediaTrackInfo_Value(tr, "I_RECARM")) + " ";
        st += std::to_string((int)GetMediaTrackInfo_Value(tr, "I_RECMON")) + " ";
        st += std::to_string((int)GetMediaTrackInfo_Value(tr, "B_MAINSEND")) + "|";
        // Envois, sorties et plugins notés par identité (GUID...) : restaurés correctement même si
        // l'ordre a changé pendant la désactivation
        for (int cat = 0; cat <= 1; ++cat) st += SaveSendMutes(tr, cat) + "|";
        st += "#";
        for (int i = 0; i < fxN; ++i) st += FxKey(tr, i) + (TrackFX_GetOffline(tr, i) ? "=1;" : "=0;");
        GetSetMediaTrackInfo_String(tr, kDisabledKey, (char*)st.c_str(), true);

        SetMediaTrackInfo_Value(tr, "B_MUTE", 1);
        SetMediaTrackInfo_Value(tr, "I_RECARM", 0);
        SetMediaTrackInfo_Value(tr, "I_RECMON", 0);
        SetMediaTrackInfo_Value(tr, "B_MAINSEND", 0);   // silencieuse même si on la démute
        for (int cat = 0; cat <= 1; ++cat)
            for (int i = 0, n = GetTrackNumSends(tr, cat); i < n; ++i) SetTrackSendInfo_Value(tr, cat, i, "B_MUTE", 1);
        for (int i = 0; i < fxN; ++i) TrackFX_SetOffline(tr, i, true);   // plugins déchargés : ni CPU ni mémoire
        return;
    }
    const std::string st = ext::Get(tr, kDisabledKey);
    int m = 0, a = 0, o = 0, s = 1;
    const bool hasSend = std::sscanf(st.c_str(), "%d %d %d %d", &m, &a, &o, &s) == 4;
    std::vector<std::string> parts;
    for (size_t pos = 0;;)
    {
        const size_t bar = st.find('|', pos);
        parts.push_back(st.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
        if (bar == std::string::npos) break;
        pos = bar + 1;
    }
    {
        const SavedFlags offline(parts.size() > 3 ? parts[3] : std::string());
        for (int i = 0; i < fxN; ++i)
            TrackFX_SetOffline(tr, i, offline.Get(i, offline.byKey ? FxKey(tr, i) : std::string()));
    }
    for (int cat = 0; cat <= 1; ++cat)
        RestoreSendMutes(tr, cat, (int)parts.size() > cat + 1 ? parts[(size_t)cat + 1] : std::string());
    SetMediaTrackInfo_Value(tr, "B_MUTE", m);
    SetMediaTrackInfo_Value(tr, "I_RECARM", a);
    SetMediaTrackInfo_Value(tr, "I_RECMON", o);
    if (hasSend) SetMediaTrackInfo_Value(tr, "B_MAINSEND", s);
    GetSetMediaTrackInfo_String(tr, kDisabledKey, (char*)"", true);
}

namespace {
void ApplyDisabled(const std::vector<MediaTrack*>& tracks, bool on)
{
    if (tracks.empty()) return;
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    for (MediaTrack* t : tracks) SetDisabled(t, on);
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    UpdateArrange();
    Undo_EndBlock2(nullptr, on ? "rvfCubaseLayout: disable track" : "rvfCubaseLayout: enable track", -1);
}
} // namespace

void ToggleDisabled(MediaTrack* tr)
{
    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
    const bool on = !IsDisabled(tr);
    std::vector<MediaTrack*> tracks;
    const bool sel = IsTrackSelected(tr);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); t == tr || (sel && IsTrackSelected(t))) tracks.push_back(t);
    ApplyDisabled(tracks, on);
}

bool PreventsAnticipative(MediaTrack* tr)
{
    return tr && ((int)GetMediaTrackInfo_Value(tr, "I_PERFFLAGS") & 2) != 0;
}

void SetPreventAnticipative(MediaTrack* tr, bool on)
{
    if (!tr) return;
    const int f = (int)GetMediaTrackInfo_Value(tr, "I_PERFFLAGS");
    SetMediaTrackInfo_Value(tr, "I_PERFFLAGS", on ? (f | 2) : (f & ~2));
}

void TogglePreventAnticipative(MediaTrack* tr)
{
    if (!tr) return;
    const bool on = !PreventsAnticipative(tr);
    const bool sel = IsTrackSelected(tr);
    Undo_BeginBlock2(nullptr);
    SetPreventAnticipative(tr, on);
    if (sel)
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            if (MediaTrack* o = GetTrack(nullptr, i); o != tr && IsTrackSelected(o)) SetPreventAnticipative(o, on);
    Undo_EndBlock2(nullptr, on ? "rvfCubaseLayout: prevent anticipative FX" : "rvfCubaseLayout: allow anticipative FX", -1);
}

void ToggleDisabledSelected()
{
    std::vector<MediaTrack*> tracks;
    bool anyEnabled = false;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); IsTrackSelected(t)) { tracks.push_back(t); anyEnabled |= !IsDisabled(t); }
    ApplyDisabled(tracks, anyEnabled);
}

const std::vector<std::string>& FrozenFxNames(MediaTrack* tr)
{
    // Cache par piste, rafraîchi quand le nombre de gels change (lecture de l'état : coûteuse)
    // (rangé par piste et vérifié par son GUID : une piste recréée à la même adresse n'hérite pas
    // des noms de l'ancienne)
    struct Cached { int count = -1; std::string guid; std::vector<std::string> names; };
    static std::unordered_map<MediaTrack*, Cached> s_cache;
    static const std::vector<std::string> s_none;
    if (!tr) return s_none;
    const int count = (int)GetMediaTrackInfo_Value(tr, "I_FREEZECOUNT");
    Cached& c = s_cache[tr];
    if (count > 0)
        if (const std::string g = GuidOf(tr); g != c.guid) { c.guid = g; c.count = -1; }
    if (count <= 0)
    {
        // Enfant d'un dossier gelé sans gel propre : ses plugins actuels
        c.count = -1;
        c.names.clear();
        char name[256];
        for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
            if (TrackFX_GetFXName(tr, i, name, sizeof(name))) c.names.push_back(name);
        return c.names;
    }
    if (c.count == count) return c.names;
    c.count = count;
    c.names.clear();

    std::vector<char> buf(1 << 20);
    while (true)
    {
        buf[0] = 0;
        if (!GetTrackStateChunk(tr, buf.data(), (int)buf.size(), false)) return c.names;
        if (std::strlen(buf.data()) < buf.size() - 2) break;   // tout tient dans le tampon
        if (buf.size() >= (size_t)256 << 20) return c.names;
        buf.resize(buf.size() * 4);
    }
    // Plugins à l'intérieur des blocs <FREEZE (profondeur des blocs suivie ligne par ligne)
    int depth = 0, freezeDepth = 0;
    const char* p = buf.data();
    while (*p)
    {
        const char* eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') ++eol;
        const char* l = p;
        while (l < eol && (*l == ' ' || *l == '\t')) ++l;
        const std::string line(l, eol);
        if (!line.empty() && line[0] == '<')
        {
            ++depth;
            if (!freezeDepth && line.compare(0, 7, "<FREEZE") == 0) freezeDepth = depth;
            else if (freezeDepth)
            {
                static const char* const kTypes[] = { "<VST ", "<AU ", "<CLAP ", "<DX ", "<LV2 ", "<JS " };
                for (const char* t : kTypes)
                {
                    if (line.compare(0, std::strlen(t), t) != 0) continue;
                    std::string name;
                    const size_t q0 = line.find('"');
                    const size_t q1 = q0 == std::string::npos ? q0 : line.find('"', q0 + 1);
                    if (q1 != std::string::npos) name = line.substr(q0 + 1, q1 - q0 - 1);
                    if (std::strcmp(t, "<JS ") == 0)
                    {
                        // JSFX : chemin du script (entre guillemets ou non) -> dernier élément
                        if (q0 != 5) { const size_t e = line.find(' ', 4); name = line.substr(4, e == std::string::npos ? std::string::npos : e - 4); }
                        const size_t sl = name.find_last_of("/\\");
                        if (sl != std::string::npos) name = name.substr(sl + 1);
                        name = "JS: " + name;
                    }
                    if (!name.empty()) c.names.push_back(name);
                    break;
                }
            }
        }
        else if (line == ">")
        {
            if (freezeDepth == depth) freezeDepth = 0;
            --depth;
        }
        p = eol;
        while (*p == '\n' || *p == '\r') ++p;
    }
    return c.names;
}

int* FreezeTailMs()
{
    int sz = 0;
    int* v = (int*)get_config_var("rendertaillen", &sz);
    return v && sz == (int)sizeof(int) ? v : nullptr;
}

} // namespace rvf::trk
