#include "core/SideChain.h"
#include "core/ExtData.h"
#include "core/ReaperApi.h"
#include "core/CrashLog.h"
#include "core/Guids.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace rvf::sidechain {

namespace {

std::string ExtKey(MediaTrack* tr, int fx)
{
    return "P_EXT:rvf_sc_" + FxGuid(tr, fx);
}

// Index de secours des side-chains de la piste : une ligne « GUID|paire|nom du plugin » par plugin,
// dans l'ordre de la chaîne. Le GUID d'un plugin change après Duplicate track / modèle de piste (la
// clé rvf_sc_<GUID> copiée ne correspond plus) : on retrouve alors sa paire par le nom du plugin.
constexpr const char* kIndexKey = "P_EXT:rvf_sc_index";

std::string FxNameOf(MediaTrack* tr, int fx)
{
    char n[256] = {};
    TrackFX_GetFXName(tr, fx, n, sizeof(n));
    return n;
}

// Paire notée sous le GUID actuel du plugin, -1 si aucune
int StoredChannel(MediaTrack* tr, int fx)
{
    const std::string v = ext::Get(tr, ExtKey(tr, fx).c_str());
    return v.empty() ? -1 : std::atoi(v.c_str());
}

// Paire retrouvée par l'index (piste dupliquée) : entrée dont le plugin n'existe plus sous son GUID,
// de même nom ; le k-ième plugin de ce nom prend la k-ième entrée orpheline de ce nom
// GUID de la piste, en tête de l'index (« #{...} », ligne sans « | », ignorée par la boucle) : une piste
// dupliquée ou créée d'un modèle a un GUID de piste neuf. Sans ce contrôle, l'entrée d'un plugin supprimé
// passait à un autre plugin de même nom inséré ensuite (side-chain jamais choisie).
std::string TrackGuidStr(MediaTrack* tr)
{
    char g[64] = {};
    guidToString(GetTrackGUID(tr), g);
    return g;
}

int IndexedChannel(MediaTrack* tr, int fx)
{
    const std::string idx = ext::Get(tr, kIndexKey);
    if (idx.size() < 2 || idx[0] != '#') return -1;
    // Même piste que celle qui a écrit l'index : pas une copie, rien à retrouver (sortie rapide à chaque image)
    const size_t hdr = idx.find('\n');
    if (hdr == std::string::npos || idx.compare(1, hdr - 1, TrackGuidStr(tr)) == 0) return -1;
    const std::string name = FxNameOf(tr, fx);
    int ordinal = 0;   // plugins de même nom avant celui-ci
    for (int i = 0; i < fx; ++i) if (FxNameOf(tr, i) == name) ++ordinal;
    size_t pos = 0;
    while (pos < idx.size())
    {
        size_t end = idx.find('\n', pos);
        if (end == std::string::npos) end = idx.size();
        const std::string line = idx.substr(pos, end - pos);
        pos = end + 1;
        const size_t a = line.find('|');
        const size_t b = a == std::string::npos ? std::string::npos : line.find('|', a + 1);
        if (b == std::string::npos || line.substr(b + 1) != name) continue;
        if (FindFx(tr, line.substr(0, a)) >= 0) continue;   // entrée d'un plugin encore présent
        if (ordinal-- > 0) continue;
        return std::atoi(line.c_str() + a + 1);
    }
    return -1;
}

// Hors du dessin : note sous leur GUID actuel les paires retrouvées par l'index, puis réécrit l'index
void PersistIndex(MediaTrack* tr)
{
    std::string idx = "#" + TrackGuidStr(tr) + "\n";
    bool any = false;
    char v[16];
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
    {
        int c = StoredChannel(tr, i);
        if (c < 0 && (c = IndexedChannel(tr, i)) >= 0)
        {
            std::snprintf(v, sizeof(v), "%d", c);
            GetSetMediaTrackInfo_String(tr, ExtKey(tr, i).c_str(), v, true);
        }
        if (c >= 0) { idx += FxGuid(tr, i) + "|" + std::to_string(c) + "|" + FxNameOf(tr, i) + "\n"; any = true; }
    }
    // Réécrit avec les seuls plugins présents, sous le GUID actuel de la piste (orphelins oubliés)
    if (!any) idx.clear();
    if (idx !=ext::Get(tr, kIndexKey)) ext::Set(tr, kIndexKey, idx);
}

unsigned long long Mask(MediaTrack* tr, int fx, int isOut, int pin)
{
    int high = 0;
    const int low = TrackFX_GetPinMappings(tr, fx, isOut, pin, &high);
    return (unsigned long long)(unsigned int)low | ((unsigned long long)(unsigned int)high << 32);
}

void SetMask(MediaTrack* tr, int fx, int isOut, int pin, unsigned long long m)
{
    TrackFX_SetPinMappings(tr, fx, isOut, pin, (int)(unsigned int)(m & 0xFFFFFFFFull), (int)(unsigned int)(m >> 32));
}

// Broches d'entrée de la side-chain : d'après leur nom (« Sidechain L », « SC In », « Aux »...),
// sinon celles qui suivent l'entrée principale (autant d'entrées principales que de sorties).
// Attention : un plugin ouvert en multicanal (Pro-Q en 5.1 : 12 entrées) a ses entrées 3/4 qui
// sont des canaux principaux (C / LFE), pas la side-chain.
std::vector<int> AuxPins(MediaTrack* tr, int fx)
{
    std::vector<int> pins;
    int ins = 0, outs = 0;
    if (!tr || fx < 0 || TrackFX_GetIOSize(tr, fx, &ins, &outs) < 0) return pins;
    char key[32], name[128];
    for (int p = 0; p < ins; ++p)
    {
        std::snprintf(key, sizeof(key), "in_pin_%d", p);
        name[0] = 0;
        if (!TrackFX_GetNamedConfigParm(tr, fx, key, name, sizeof(name))) continue;
        std::string l = name;
        for (char& ch : l) ch = (char)std::tolower((unsigned char)ch);
        if (l.find("side") != std::string::npos || l.find("aux") != std::string::npos ||
            l.rfind("sc", 0) == 0 || l.find(" sc") != std::string::npos)
            pins.push_back(p);
    }
    if (pins.empty() && outs > 0)
        for (int p = outs; p < ins; ++p) pins.push_back(p);
    if (pins.size() > 2) pins.resize(2);
    return pins;
}

// Canaux (bits) écrits par les sorties d'un plugin, et lus par ses entrées principales
unsigned long long UsedChannels(MediaTrack* tr, int fx)
{
    int ins = 0, outs = 0;
    TrackFX_GetIOSize(tr, fx, &ins, &outs);
    const std::vector<int> aux = AuxPins(tr, fx);
    unsigned long long used = 0;
    for (int p = 0; p < ins; ++p)
        if (std::find(aux.begin(), aux.end(), p) == aux.end()) used |= Mask(tr, fx, 0, p);
    for (int p = 0; p < outs; ++p) used |= Mask(tr, fx, 1, p);
    return used;
}

// Paire choisie par notre fenêtre (notée sur la piste), -1 si aucune
int NotedChannel(MediaTrack* tr, int fx)
{
    if (const int c = StoredChannel(tr, fx); c >= 0) return c;
    return IndexedChannel(tr, fx);   // piste dupliquée : GUID du plugin changé
}

// Side-chain faite sans notre fenêtre (par un autre plugin, routage de REAPER à la main) :
// paire que les broches auxiliaires lisent vraiment, si un envoi y arrive. -1 sinon.
int DetectedChannel(MediaTrack* tr, int fx)
{
    const int recvs = GetTrackNumSends(tr, -1);
    if (recvs <= 0) return -1;
    const std::vector<int> aux = AuxPins(tr, fx);
    if (aux.empty()) return -1;
    const unsigned long long m0 = Mask(tr, fx, 0, aux[0]);
    int c = 2;   // jamais 1/2 : c'est le signal de la piste
    while (c < 64 && m0 != (1ull << c)) ++c;
    if (c >= 64 || c + 1 > (int)GetMediaTrackInfo_Value(tr, "I_NCHAN")) return -1;
    if (aux.size() > 1 && (c > 62 || Mask(tr, fx, 0, aux[1]) != (1ull << (c + 1)))) return -1;
    for (int i = 0; i < recvs; ++i)
    {
        const int src = (int)GetTrackSendInfo_Value(tr, -1, i, "I_SRCCHAN");
        if (src >= 0 && ((int)GetTrackSendInfo_Value(tr, -1, i, "I_DSTCHAN") & 1023) == c) return c;   // src < 0 : MIDI seul
    }
    return -1;
}

// Paire libre pour la side-chain de fx (canal pair >= 2)
int FreePair(MediaTrack* tr, int fx)
{
    unsigned long long used = 0;
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
    {
        if (i != fx)
            if (const int c = Channel(tr, i); c >= 0) used |= 3ull << c;   // paire d'un autre plugin
        used |= UsedChannels(tr, i);
    }
    for (int c = 2; c < 62; c += 2)
        if (!(used & (3ull << c))) return c;
    return 2;
}

// Autre plugin qui écrit sur la paire c (ses sorties) : il écraserait la side-chain
bool WritesPair(MediaTrack* tr, int i, int c)
{
    int ins = 0, outs = 0;
    TrackFX_GetIOSize(tr, i, &ins, &outs);
    for (int p = 0; p < outs; ++p)
        if (Mask(tr, i, 1, p) & (3ull << c)) return true;
    return false;
}

// Plugin en taille de bus automatique, ouvert en multicanal (VST3 « Auto » sur une piste à plus
// de 2 canaux : Pro-Q 4 passe en 5.1 et traite les canaux 3 à 6)
bool AutoMultichannel(MediaTrack* tr, int i)
{
    int ins = 0, outs = 0;
    TrackFX_GetIOSize(tr, i, &ins, &outs);
    if (outs <= 2) return false;
    char v[64] = {};
    if (!TrackFX_GetNamedConfigParm(tr, i, "channel_config", v, sizeof(v))) return false;
    return std::atoi(v) == 0;   // 0 = nombre de canaux automatique (VST3)
}

// Canaux de la piste et broches : la paire c pour la side-chain de fx ; les autres plugins ne la
// lisent ni ne l'écrivent plus. keepListeners : side-chain faite sans notre fenêtre, les autres plugins
// qui écoutent déjà la paire la gardent (ils peuvent se la partager exprès).
void ConnectPins(MediaTrack* tr, int fx, int c, bool keepListeners = false)
{
    // Assez de canaux ; l'envoi au parent / master s'arrête sous la paire de side-chain (sinon le
    // kick sortirait sur les canaux 3/4 du parent, et le vu-mètre montrerait tous les canaux)
    if ((int)GetMediaTrackInfo_Value(tr, "I_NCHAN") < c + 2) SetMediaTrackInfo_Value(tr, "I_NCHAN", c + 2);
    if (GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH") == 0.0) SetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH", c);

    const unsigned long long pair = 3ull << c;
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
    {
        if (i == fx || NotedChannel(tr, i) == c) continue;
        // Ouvert en multicanal par « Auto » : retour en stéréo (la piste sort en stéréo)
        if (AutoMultichannel(tr, i) && (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH") <= 2)
            TrackFX_SetNamedConfigParm(tr, i, "channel_config", "2");
        // Sinon / en plus : ni lecture de sa side-chain, ni écriture sur la paire
        if (!(keepListeners && Channel(tr, i) == c)) for (int p : AuxPins(tr, i))
            if (Mask(tr, i, 0, p) & pair) SetMask(tr, i, 0, p, Mask(tr, i, 0, p) & ~pair);
        int ins = 0, outs = 0;
        TrackFX_GetIOSize(tr, i, &ins, &outs);
        for (int p = 0; p < outs; ++p)
            if (const unsigned long long m = Mask(tr, i, 1, p); m & pair) SetMask(tr, i, 1, p, m & ~pair);
    }

    // Entrées side-chain du plugin sur la paire
    const std::vector<int> aux = AuxPins(tr, fx);
    if (!aux.empty()) SetMask(tr, fx, 0, aux[0], 1ull << c);
    if (aux.size() > 1) SetMask(tr, fx, 0, aux[1], 1ull << (c + 1));
}

} // namespace

std::string FxGuid(MediaTrack* tr, int fx) { return guid::FxGuid(tr, fx); }
int FindFx(MediaTrack* tr, const std::string& g) { return guid::FxIndex(tr, g); }

int AuxInputs(MediaTrack* tr, int fx) { return (int)AuxPins(tr, fx).size(); }

int Channel(MediaTrack* tr, int fx)
{
    const int c = NotedChannel(tr, fx);
    return c >= 0 ? c : DetectedChannel(tr, fx);
}

int RoutingStamp()
{
    static unsigned long s_tick = 0;
    static unsigned long long s_hash = 0;
    static int s_stamp = 0;
    const unsigned long now = GetTickCount();
    if (s_stamp && now - s_tick < 250) return s_stamp;
    s_tick = now;
    unsigned long long h = 1469598103934665603ull;
    auto mix = [&h](unsigned long long v) { h = (h ^ v) * 1099511628211ull; };
    for (int t = 0, nt = CountTracks(nullptr); t < nt; ++t)
    {
        MediaTrack* tr = GetTrack(nullptr, t);
        const int n = GetTrackNumSends(tr, -1);
        if (n <= 0) continue;
        mix((unsigned long long)(uintptr_t)tr);
        mix((unsigned long long)GetMediaTrackInfo_Value(tr, "I_NCHAN"));
        for (int i = 0; i < n; ++i) mix((unsigned long long)(long long)GetTrackSendInfo_Value(tr, -1, i, "I_DSTCHAN"));
    }
    if (!s_stamp || h != s_hash) { s_hash = h; ++s_stamp; }
    return s_stamp;
}

std::vector<Source> Sources(MediaTrack* tr, int fx)
{
    std::vector<Source> out;
    const int c = Channel(tr, fx);
    if (c < 0) return out;
    for (int i = 0, n = GetTrackNumSends(tr, -1); i < n; ++i)
    {
        if (((int)GetTrackSendInfo_Value(tr, -1, i, "I_DSTCHAN") & 1023) != c) continue;
        Source s;
        s.recv  = i;
        s.track = (MediaTrack*)(INT_PTR)GetTrackSendInfo_Value(tr, -1, i, "P_SRCTRACK");
        s.muted = GetTrackSendInfo_Value(tr, -1, i, "B_MUTE") != 0.0;
        s.vol   = GetTrackSendInfo_Value(tr, -1, i, "D_VOL");
        s.mode  = (int)GetTrackSendInfo_Value(tr, -1, i, "I_SENDMODE");
        out.push_back(s);
    }
    return out;
}

int State(MediaTrack* tr, int fx)
{
    if (AuxInputs(tr, fx) <= 0) return -1;
    const int c = Channel(tr, fx);
    if (c < 0) return 0;
    for (int i = 0, n = GetTrackNumSends(tr, -1); i < n; ++i)
        if (((int)GetTrackSendInfo_Value(tr, -1, i, "I_DSTCHAN") & 1023) == c) return 1;
    return 0;
}

unsigned long long PinMask(MediaTrack* tr, int fx, int pin) { return Mask(tr, fx, 0, pin); }

std::string Problem(MediaTrack* tr, int fx)
{
    const int c = Channel(tr, fx);
    const std::vector<int> aux = AuxPins(tr, fx);
    if (c < 0 || aux.empty()) return {};
    if ((int)GetMediaTrackInfo_Value(tr, "I_NCHAN") < c + 2) return "the track has too few channels";
    if (GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH") == 0.0) return "the side-chain also goes to the parent";
    if (Mask(tr, fx, 0, aux[0]) != (1ull << c) || (aux.size() > 1 && Mask(tr, fx, 0, aux[1]) != (1ull << (c + 1))))
        return "the side-chain pins were changed";
    char fxName[128];
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
        if (i != fx && NotedChannel(tr, i) != c && WritesPair(tr, i, c))
        {
            fxName[0] = 0;
            TrackFX_GetFXName(tr, i, fxName, sizeof(fxName));
            std::string s = fxName;
            if (const size_t k = s.find(": "); k != std::string::npos && k <= 6) s = s.substr(k + 2);
            if (const size_t k = s.rfind(" ("); k != std::string::npos && s.back() == ')') s = s.substr(0, k);
            return s + " [" + std::to_string(i + 1) + "] overwrites these channels";
        }
    return {};
}

bool PinsOk(MediaTrack* tr, int fx) { return Channel(tr, fx) >= 0 && Problem(tr, fx).empty(); }

void Repair(MediaTrack* tr, int fx)
{
    const int c = Channel(tr, fx);
    if (!tr || c < 0 || AuxInputs(tr, fx) <= 0) return;
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    PersistIndex(tr);
    ConnectPins(tr, fx, c, NotedChannel(tr, fx) < 0);
    PreventUIRefresh(-1);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: repair side-chain", -1);
}

bool KeepPairs(MediaTrack* tr)
{
    if (!tr) return false;
    std::vector<std::pair<int, int>> sc;   // (plugin, paire)
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
        if (const int c = NotedChannel(tr, i); c >= 0 && AuxInputs(tr, i) > 0) sc.emplace_back(i, c);
    if (sc.empty()) return false;
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    PersistIndex(tr);
    for (const auto& [fx, c] : sc) ConnectPins(tr, fx, c);
    PreventUIRefresh(-1);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: keep side-chain channels", -1);
    crash::Note("SideChain: keep pairs (%d side-chains)", (int)sc.size());
    return true;
}

void AddSource(MediaTrack* tr, int fx, MediaTrack* src)
{
    if (!tr || !src || tr == src || fx < 0) return;
    const int aux = AuxInputs(tr, fx);
    if (aux <= 0) return;
    crash::Note("side-chain source on fx %d", fx);
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);

    // Paire de la side-chain : celle déjà choisie, sinon une paire libre
    PersistIndex(tr);   // piste dupliquée : paires retrouvées notées sous les nouveaux GUID
    int c = Channel(tr, fx);
    // Paire déjà utilisée sans notre fenêtre (par un autre plugin...) : la source s'y ajoute, sans rien noter ni débrancher
    const bool adopted = c >= 0 && NotedChannel(tr, fx) < 0;
    if (c < 0)
    {
        c = FreePair(tr, fx);
        char v[16];
        std::snprintf(v, sizeof(v), "%d", c);
        GetSetMediaTrackInfo_String(tr, ExtKey(tr, fx).c_str(), v, true);
        PersistIndex(tr);   // index de secours à jour (GUID|paire|nom)
    }
    ConnectPins(tr, fx, c, adopted);

    // L'envoi : stéréo 1/2 de la source vers la paire (mixé en mono si le plugin n'a qu'une entrée)
    const int snd = CreateTrackSend(src, tr);
    if (snd >= 0)
    {
        SetTrackSendInfo_Value(src, 0, snd, "I_SRCCHAN", 0.0);
        SetTrackSendInfo_Value(src, 0, snd, "I_DSTCHAN", aux > 1 ? (double)c : (double)(c | 1024));
        SetTrackSendInfo_Value(src, 0, snd, "I_SENDMODE", 3.0);     // pré-fader : indépendant du fader de la source
        SetTrackSendInfo_Value(src, 0, snd, "D_VOL", 1.0);
        SetTrackSendInfo_Value(src, 0, snd, "I_MIDIFLAGS", 31.0);   // pas de MIDI
    }
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: add side-chain source", -1);
}

void RemoveSource(MediaTrack* tr, int recv)
{
    if (!tr || recv < 0 || recv >= GetTrackNumSends(tr, -1)) return;
    Undo_BeginBlock2(nullptr);
    RemoveTrackSend(tr, -1, recv);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove side-chain source", -1);
}

} // namespace rvf::sidechain
