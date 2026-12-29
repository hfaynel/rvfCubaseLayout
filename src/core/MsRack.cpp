#include "core/MsRack.h"
#include "core/FxSlots.h"
#include "core/Guids.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rvf::msrack {

namespace {
constexpr int kUndoFx = 2;   // UNDO_STATE_FX
constexpr int kAddr   = 0x2000000;

// Encodeur / décodeur M/S livrés avec REAPER (Cockos) : par fichier, puis par nom en repli
const char* const kEncoder[] = { "JS:utility/KanakaMSEncoder1", "JS: Mid/Side Encoder" };
const char* const kDecoder[] = { "JS:utility/KanakaMS5", "JS: Mid/Side Decoder" };

using guid::FxGuid;

// Valeur entière d'un réglage nommé (container_count, container_item.X...), ou -1
int NamedInt(MediaTrack* tr, int fx, const char* key)
{
    char buf[64] = {};
    if (!TrackFX_GetNamedConfigParm(tr, fx, key, buf, sizeof(buf)) || !buf[0]) return -1;
    return std::atoi(buf);
}

int ItemAddr(MediaTrack* tr, int container, int i)
{
    char key[32];
    std::snprintf(key, sizeof(key), "container_item.%d", i);
    return NamedInt(tr, container, key);
}

// Adresse d'une position (0-based, peut être la fin) dans le rack (indice c de la chaîne principale)
int RackPos(MediaTrack* tr, int c, int pos)
{
    return kAddr + (pos + 1) * (TrackFX_GetCount(tr) + 1) + (c + 1);
}

// Adresse d'une position dans la voie lanePos (1 = Mid, 2 = Side) du rack c : la base de calcul de
// chaque niveau est multipliée par (nombre d'éléments du niveau au-dessus + 1)
int LanePos(MediaTrack* tr, int c, int lanePos, int pos)
{
    const int n1 = TrackFX_GetCount(tr) + 1;
    const int k1 = NamedInt(tr, c, "container_count") + 1;
    return kAddr + (pos + 1) * n1 * k1 + (lanePos + 1) * n1 + (c + 1);
}

int AddAt(MediaTrack* tr, const char* const* names, int count, int addr)
{
    for (int i = 0; i < count; ++i)
        if (const int r = TrackFX_AddByName(tr, names[i], false, -1000 - addr); r >= 0) return r;
    return -1;
}

void Rename(MediaTrack* tr, int fx, const char* name)
{
    TrackFX_SetNamedConfigParm(tr, fx, "renamed_name", name);
}

// Voie : les deux entrées du container lisent le canal ch (1 = Mid, 2 = Side), sa sortie 1 l'y
// réécrit ; la sortie 2 n'est branchée nulle part (l'autre canal traverse sans changement)
void RouteLane(MediaTrack* tr, int laneAddr, int ch)
{
    const int bit = 1 << (ch - 1);
    TrackFX_SetPinMappings(tr, laneAddr, 0, 0, bit, 0);
    TrackFX_SetPinMappings(tr, laneAddr, 0, 1, bit, 0);
    TrackFX_SetPinMappings(tr, laneAddr, 1, 0, bit, 0);
    TrackFX_SetPinMappings(tr, laneAddr, 1, 1, 0, 0);
}

bool IsEncoder(MediaTrack* tr, int addr)
{
    char buf[512] = {};
    if (TrackFX_GetNamedConfigParm(tr, addr, "fx_ident", buf, sizeof(buf)) && std::strstr(buf, "KanakaMSEncoder"))
        return true;
    buf[0] = 0;
    TrackFX_GetNamedConfigParm(tr, addr, "original_name", buf, sizeof(buf));
    return std::strstr(buf, "Mid/Side Encoder") != nullptr;
}
} // namespace

int Insert(MediaTrack* tr, int slot)
{
    Undo_BeginBlock2(nullptr);
    const int c = slots::InsertAtSlot(tr, "Container", "", slot);
    bool ok = c >= 0;
    if (ok)
    {
        Rename(tr, c, "M/S Inserts");
        ok = AddAt(tr, kEncoder, 2, RackPos(tr, c, 0)) >= 0 &&
             TrackFX_AddByName(tr, "Container", false, -1000 - RackPos(tr, c, 1)) >= 0 &&
             TrackFX_AddByName(tr, "Container", false, -1000 - RackPos(tr, c, 2)) >= 0 &&
             AddAt(tr, kDecoder, 2, RackPos(tr, c, 3)) >= 0;
        const int mid = ok ? ItemAddr(tr, c, 1) : -1, side = ok ? ItemAddr(tr, c, 2) : -1;
        ok = ok && mid >= 0 && side >= 0;
        if (ok)
        {
            Rename(tr, mid, "Mid");
            Rename(tr, side, "Side");
            RouteLane(tr, mid, 1);
            RouteLane(tr, side, 2);
        }
        else
        {
            Log("rvfCubaseLayout: could not build the M/S Inserts (REAPER 7 and the stock JS Mid/Side Encoder / Decoder are needed)\n");
            slots::Remove(tr, c);
        }
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: add M/S Inserts", kUndoFx);
    return ok ? c : -1;
}

Info Read(MediaTrack* tr, int fx)
{
    Info info;
    if (NamedInt(tr, fx, "container_count") < 4) return info;
    const int enc = ItemAddr(tr, fx, 0);
    if (enc < 0 || !IsEncoder(tr, enc)) return info;
    char name[256];
    for (int l = 0; l < 2; ++l)
    {
        Lane& lane = info.lane[l];
        lane.addr = ItemAddr(tr, fx, 1 + l);
        const int n = lane.addr >= 0 ? NamedInt(tr, lane.addr, "container_count") : -1;
        if (n < 0) return Info{};   // la voie n'est plus un container : ce n'est plus notre rack
        for (int i = 0; i < n; ++i)
        {
            const int a = ItemAddr(tr, lane.addr, i);
            if (a < 0) continue;
            name[0] = 0;
            TrackFX_GetFXName(tr, a, name, sizeof(name));
            lane.fx.push_back(a);
            lane.names.push_back(name);
            lane.guids.push_back(FxGuid(tr, a));
        }
    }
    info.rack = true;
    return info;
}

int FindByGuid(MediaTrack* tr, const std::string& g) { return guid::FxIndex(tr, g); }

int LaneAddr(MediaTrack* tr, const std::string& rackGuid, int lane)
{
    const int c = FindByGuid(tr, rackGuid);
    if (c < 0 || lane < 0 || lane > 1) return -1;
    const Info info = Read(tr, c);
    return info.rack ? info.lane[lane].addr : -1;
}

int LaneFx(MediaTrack* tr, const std::string& rackGuid, int lane, int i)
{
    const int c = FindByGuid(tr, rackGuid);
    if (c < 0 || lane < 0 || lane > 1) return -1;
    const Info info = Read(tr, c);
    if (!info.rack || i < 0 || i >= (int)info.lane[lane].fx.size()) return -1;
    return info.lane[lane].fx[(size_t)i];
}

int AddToLane(MediaTrack* tr, const std::string& rackGuid, int lane, const char* fxName, const char* fxIdent)
{
    const int c = FindByGuid(tr, rackGuid);
    if (c < 0 || lane < 0 || lane > 1) return -1;
    const Info info = Read(tr, c);
    if (!info.rack) return -1;
    const int addr = LanePos(tr, c, 1 + lane, (int)info.lane[lane].fx.size());
    Undo_BeginBlock2(nullptr);
    int r = TrackFX_AddByName(tr, fxName, false, -1000 - addr);
    if (r < 0 && fxIdent && *fxIdent) r = TrackFX_AddByName(tr, fxIdent, false, -1000 - addr);
    Undo_EndBlock2(nullptr, lane == 0 ? "rvfCubaseLayout: add plug-in to M/S Inserts (Mid)" : "rvfCubaseLayout: add plug-in to M/S Inserts (Side)", kUndoFx);
    return r;
}

namespace {
// Remet les voies dans l'ordre voulu (GUID par voie) : position par position, le plugin attendu y est
// déplacé s'il n'y est pas. Il vient toujours d'une position pas encore placée (plus loin dans la même
// voie, ou de l'autre voie) : les indices déjà placés ne bougent pas.
bool Arrange(MediaTrack* tr, int c, const std::vector<std::string> (&want)[2])
{
    for (int guard = 0; guard < 64; ++guard)
    {
        const Info info = Read(tr, c);
        if (!info.rack) return false;
        int lane = -1, pos = -1;
        for (int l = 0; l < 2 && lane < 0; ++l)
            for (int k = 0; k < (int)want[l].size(); ++k)
                if (k >= (int)info.lane[l].guids.size() || info.lane[l].guids[(size_t)k] != want[l][(size_t)k])
                {
                    lane = l;
                    pos = k;
                    break;
                }
        if (lane < 0) return true;   // tout est en place
        // Où est le plugin attendu ?
        int src = -1;
        for (int l = 0; l < 2 && src < 0; ++l)
            for (size_t k = 0; k < info.lane[l].guids.size(); ++k)
                if (info.lane[l].guids[k] == want[lane][(size_t)pos]) { src = info.lane[l].fx[k]; break; }
        if (src < 0) return false;
        TrackFX_CopyToTrack(tr, src, tr, LanePos(tr, c, 1 + lane, pos), true);
    }
    Log("rvfCubaseLayout: M/S Inserts: could not reorder the plug-ins\n");
    return false;
}

bool Reorder(MediaTrack* tr, const std::string& rackGuid, int la, int ia, int lb, int ib, bool swap)
{
    const int c = FindByGuid(tr, rackGuid);
    if (c < 0 || la < 0 || la > 1 || lb < 0 || lb > 1) return false;
    const Info info = Read(tr, c);
    if (!info.rack) return false;
    std::vector<std::string> want[2] = { info.lane[0].guids, info.lane[1].guids };
    if (ia < 0 || ia >= (int)want[la].size()) return false;
    if (swap)
    {
        if (ib < 0 || ib >= (int)want[lb].size() || (la == lb && ia == ib)) return false;
        std::swap(want[la][(size_t)ia], want[lb][(size_t)ib]);
    }
    else
    {
        const std::string g = want[la][(size_t)ia];
        want[la].erase(want[la].begin() + ia);
        if (la == lb && ib > ia) --ib;   // la place visée a reculé d'un cran
        ib = std::clamp(ib, 0, (int)want[lb].size());
        want[lb].insert(want[lb].begin() + ib, g);
    }
    Undo_BeginBlock2(nullptr);
    const bool ok = Arrange(tr, c, want);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: move plug-in in M/S Inserts", kUndoFx);
    return ok;
}
} // namespace

bool Move(MediaTrack* tr, const std::string& rackGuid, int srcLane, int srcIdx, int dstLane, int dstIdx)
{
    return Reorder(tr, rackGuid, srcLane, srcIdx, dstLane, dstIdx, false);
}

bool Swap(MediaTrack* tr, const std::string& rackGuid, int laneA, int idxA, int laneB, int idxB)
{
    return Reorder(tr, rackGuid, laneA, idxA, laneB, idxB, true);
}

} // namespace rvf::msrack
