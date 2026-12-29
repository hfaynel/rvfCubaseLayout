#include "core/MidiCache.h"
#include "core/ReaperApi.h"

#include <algorithm>
#include <string>
#include <unordered_map>

namespace rvf::midicache {

namespace {
struct Entry
{
    std::string hash;
    int psc = -1;
    unsigned lastUse = 0;
    Data data;
};
std::unordered_map<MediaItem_Take*, Entry> g_cache;
unsigned g_tick = 0;   // compteur d'appels (pour Prune)
} // namespace

const Data& Notes(MediaItem_Take* take)
{
    static const Data empty;
    if (!take) return empty;
    char hash[64] = {};
    MIDI_GetHash(take, true, hash, (int)sizeof(hash));   // notes seulement
    const int psc = GetProjectStateChangeCount(nullptr);
    Entry& e = g_cache[take];
    e.lastUse = ++g_tick;
    if (e.psc == psc && e.hash == hash) return e.data;
    // Prise nouvelle ou modifiée : relue
    e.hash = hash;
    e.psc = psc;
    e.data = Data{};
    int count = 0;
    MIDI_CountEvts(take, &count, nullptr, nullptr);
    e.data.notes.reserve((size_t)std::max(0, count));
    for (int k = 0; k < count; ++k)
    {
        double sp = 0.0, ep = 0.0;
        int pitch = 0;
        bool muted = false;
        if (!MIDI_GetNote(take, k, nullptr, &muted, &sp, &ep, nullptr, &pitch, nullptr)) continue;
        e.data.notes.push_back(Note{ MIDI_GetProjTimeFromPPQPos(take, sp), MIDI_GetProjTimeFromPPQPos(take, ep), pitch, muted });
        e.data.lo = std::min(e.data.lo, pitch);
        e.data.hi = std::max(e.data.hi, pitch);
    }
    return e.data;
}

void Prune()
{
    // Prises non lues depuis ~20 000 appels (éditées, supprimées, hors de la vue depuis longtemps)
    for (auto it = g_cache.begin(); it != g_cache.end();)
        if (g_tick - it->second.lastUse > 20000) it = g_cache.erase(it);
        else ++it;
}

} // namespace rvf::midicache
