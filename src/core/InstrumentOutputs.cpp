#include "core/InstrumentOutputs.h"
#include "core/ExtData.h"
#include "core/ReaperApi.h"
#include "core/CrashLog.h"
#include "core/Guids.h"
#include "views/TrackUtil.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rvf::instout {

namespace {

std::string Ext(MediaTrack* tr, const char* key)
{
    return ext::Get(tr, key);
}

void SetExt(MediaTrack* tr, const char* key, const char* v)
{
    ext::Set(tr, key, v ? v : "");
}

// Paire de sortie de la piste (0 = pas une piste de sortie de cet instrument)
int PairOf(MediaTrack* out, const std::string& instGuid)
{
    if (instGuid.empty() || Ext(out, "P_EXT:rvf_outof") != instGuid) return 0;
    return std::atoi(Ext(out, "P_EXT:rvf_outpair").c_str());
}

MediaTrack* OutputTrackFor(MediaTrack* tr, int pair)
{
    const std::string g = guid::TrackGuid(tr);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); t != tr && PairOf(t, g) == pair) return t;
    return nullptr;
}

int IndexOf(MediaTrack* tr) { return (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER") - 1; }

// Dernière piste du dossier qui commence à idx (idx lui-même si ce n'est pas un dossier)
int FolderEnd(int idx)
{
    if (GetMediaTrackInfo_Value(GetTrack(nullptr, idx), "I_FOLDERDEPTH") < 1.0) return idx;
    int depth = 0;
    for (int j = idx, n = CountTracks(nullptr); j < n; ++j)
    {
        depth += (int)GetMediaTrackInfo_Value(GetTrack(nullptr, j), "I_FOLDERDEPTH");
        if (depth <= 0) return j;
    }
    return CountTracks(nullptr) - 1;
}

std::string TrackLabel(MediaTrack* tr)
{
    char name[256] = {};
    GetSetMediaTrackInfo_String(tr, "P_NAME", name, false);
    if (name[0]) return name;
    const int fx = TrackFX_GetInstrument(tr);
    if (fx >= 0 && TrackFX_GetFXName(tr, fx, name, sizeof(name)))
    {
        std::string s = name;
        if (const size_t c = s.find(": "); c != std::string::npos) s = s.substr(c + 2);   // « VST3i: »
        if (const size_t p = s.rfind(" ("); p != std::string::npos) s = s.substr(0, p);   // « (éditeur) »
        return s;
    }
    return "Instrument";
}

// Envoi « sortie » de la piste vers une autre piste (champ Output) : 1/2 seulement, comme le master
void LimitOutputSendToMain(MediaTrack* tr)
{
    MediaTrack* out = trk::OutputTrack(tr);
    if (!out) return;
    for (int i = 0, n = GetTrackNumSends(tr, 0); i < n; ++i)
        if ((MediaTrack*)(INT_PTR)GetTrackSendInfo_Value(tr, 0, i, "P_DESTTRACK") == out)
            SetTrackSendInfo_Value(tr, 0, i, "I_SRCCHAN", 0.0);
}

void Activate(MediaTrack* tr, int pair)
{
    if (OutputTrackFor(tr, pair)) return;
    SetExt(tr, "P_EXT:rvf_outfold", "");   // sorties dépliées : la nouvelle se voit
    const int fx = TrackFX_GetInstrument(tr);
    if (fx < 0) return;
    int ins = 0, outs = 0;
    TrackFX_GetIOSize(tr, fx, &ins, &outs);

    // Assez de canaux sur la piste, et la paire du plugin sur ces canaux
    const int need = 2 * pair + 2;
    if ((int)GetMediaTrackInfo_Value(tr, "I_NCHAN") < need) SetMediaTrackInfo_Value(tr, "I_NCHAN", need);
    for (int p = 2 * pair; p < std::min(outs, 2 * pair + 2); ++p)
        TrackFX_SetPinMappings(tr, fx, 1, p, p < 32 ? (1 << p) : 0, p >= 32 ? (1 << (p - 32)) : 0);
    // Le master (ou le parent) ne reçoit que 1/2 : les autres paires passent par leurs pistes
    SetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH", 2);
    SetMediaTrackInfo_Value(tr, "C_MAINSEND_OFFS", 0);
    LimitOutputSendToMain(tr);

    // Place : après l'instrument (après son dossier s'il en est un) et ses sorties précédentes
    const std::string g = guid::TrackGuid(tr);
    int pos = FolderEnd(IndexOf(tr)) + 1;
    while (pos < CountTracks(nullptr))
    {
        const int k = PairOf(GetTrack(nullptr, pos), g);
        if (k <= 0 || k > pair) break;
        ++pos;
    }
    InsertTrackAtIndex(pos, true);
    MediaTrack* nt = GetTrack(nullptr, pos);
    if (!nt) return;

    char name[300];
    std::snprintf(name, sizeof(name), "%s %d/%d", TrackLabel(tr).c_str(), 2 * pair + 1, 2 * pair + 2);
    GetSetMediaTrackInfo_String(nt, "P_NAME", name, true);
    SetMediaTrackInfo_Value(nt, "I_CUSTOMCOLOR", GetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR"));
    const int snd = CreateTrackSend(tr, nt);
    if (snd >= 0)
    {
        SetTrackSendInfo_Value(tr, 0, snd, "I_SRCCHAN", 2.0 * pair);   // paire stéréo à partir de ce canal
        SetTrackSendInfo_Value(tr, 0, snd, "I_DSTCHAN", 0.0);
        SetTrackSendInfo_Value(tr, 0, snd, "I_SENDMODE", 3.0);         // post-FX, pré-fader : indépendant du fader de l'instrument
        SetTrackSendInfo_Value(tr, 0, snd, "D_VOL", 1.0);
        SetTrackSendInfo_Value(tr, 0, snd, "I_MIDIFLAGS", 31.0);       // pas de MIDI
    }
    SetExt(nt, "P_EXT:rvf_outof", g.c_str());
    char k[16];
    std::snprintf(k, sizeof(k), "%d", pair);
    SetExt(nt, "P_EXT:rvf_outpair", k);
}

void Deactivate(MediaTrack* tr, int pair)
{
    if (MediaTrack* t = OutputTrackFor(tr, pair)) DeleteTrack(t);
}

} // namespace

int Pairs(MediaTrack* tr)
{
    if (!tr) return 0;
    const int fx = TrackFX_GetInstrument(tr);
    if (fx < 0) return 0;
    int ins = 0, outs = 0;
    TrackFX_GetIOSize(tr, fx, &ins, &outs);
    return std::max(1, (outs + 1) / 2);
}

unsigned long long ActiveMask(MediaTrack* tr)
{
    // Une seule passe sur le projet par état du projet (au lieu d'une par piste instrument et par image) :
    // masque des paires actives de chaque instrument, rangé par GUID de l'instrument
    static ReaProject* proj = nullptr;
    static int psc = -1;
    static std::unordered_map<std::string, unsigned long long> masks;
    ReaProject* p = EnumProjects(-1, nullptr, 0);
    const int now = GetProjectStateChangeCount(nullptr);
    if (p != proj || now != psc)
    {
        proj = p;
        psc = now;
        masks.clear();
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        {
            MediaTrack* t = GetTrack(nullptr, i);
            const std::string of = Ext(t, "P_EXT:rvf_outof");
            if (of.empty()) continue;
            if (const int k = std::atoi(Ext(t, "P_EXT:rvf_outpair").c_str()); k > 0 && k < 64) masks[of] |= 1ull << k;
        }
    }
    const auto it = masks.find(guid::TrackGuid(tr));
    return it == masks.end() ? 0 : it->second;
}

bool Active(MediaTrack* tr, int pair) { return pair <= 0 || OutputTrackFor(tr, pair) != nullptr; }

void SetActive(MediaTrack* tr, int pair, bool on)
{
    if (!tr || !ValidatePtr2(nullptr, tr, "MediaTrack*") || pair < 1 || pair >= Pairs(tr)) return;
    crash::Note("instrument output %d %s", pair, on ? "on" : "off");
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    if (on) Activate(tr, pair); else Deactivate(tr, pair);
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, on ? "rvfCubaseLayout: activate instrument output" : "rvfCubaseLayout: deactivate instrument output", -1);
}

void SetAll(MediaTrack* tr, bool on)
{
    if (!tr || !ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
    const int n = Pairs(tr);
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    for (int k = 1; k < n; ++k) { if (on) Activate(tr, k); else Deactivate(tr, k); }
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, on ? "rvfCubaseLayout: activate instrument outputs" : "rvfCubaseLayout: deactivate instrument outputs", -1);
}

bool IsOutputTrack(MediaTrack* tr) { return tr && !Ext(tr, "P_EXT:rvf_outof").empty(); }

void RemoveOrphanOutputs()
{
    static ReaProject* s_proj = nullptr;
    static int s_state = -1;
    static std::unordered_set<std::string> s_present;   // instruments (avec sorties) présents au passage précédent

    ReaProject* proj = EnumProjects(-1, nullptr, 0);
    if (GetCurrentProjectInLoadSave()) { s_proj = nullptr; return; }
    const int state = GetProjectStateChangeCount(nullptr);
    const bool sameProj = proj == s_proj;
    if (sameProj && state == s_state) return;

    // Un seul passage : GUID de toutes les pistes, et pistes de sortie avec leur instrument
    std::unordered_set<std::string> guids;
    std::vector<std::pair<MediaTrack*, std::string>> outs;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        guids.insert(guid::TrackGuid(t));
        if (std::string of = Ext(t, "P_EXT:rvf_outof"); !of.empty()) outs.emplace_back(t, std::move(of));
    }

    // Changement d'onglet de projet : on mémorise seulement, sans rien supprimer
    std::vector<MediaTrack*> orphans;
    if (sameProj)
        for (const auto& [t, of] : outs)
            if (!guids.count(of) && s_present.count(of)) orphans.push_back(t);

    if (!orphans.empty())
    {
        crash::Note("remove %d orphan instrument outputs", (int)orphans.size());
        // Pas de point d'annulation à part : l'annulation de la suppression de l'instrument
        // rétablit l'état d'avant, sorties comprises
        PreventUIRefresh(1);
        for (MediaTrack* t : orphans)
            if (ValidatePtr2(nullptr, t, "MediaTrack*")) DeleteTrack(t);
        PreventUIRefresh(-1);
        TrackList_AdjustWindows(false);
        MarkProjectDirty(nullptr);
    }

    s_present.clear();
    for (const auto& [t, of] : outs)
        if (guids.count(of)) s_present.insert(of);
    s_proj = proj;
    s_state = GetProjectStateChangeCount(nullptr);
}

} // namespace rvf::instout
