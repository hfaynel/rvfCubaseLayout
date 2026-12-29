#include "core/SlotLogic.h"
#include <algorithm>
#include <climits>
#include <cstdlib>

namespace rvf::slots {

SlotMap Parse(const std::string& text)
{
    SlotMap map;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find(';', pos);
        if (end == std::string::npos) end = text.size();
        const std::string item = text.substr(pos, end - pos);
        const size_t eq = item.rfind('=');
        if (eq != std::string::npos && eq > 0)
        {
            const int slot = std::atoi(item.c_str() + eq + 1);
            if (slot > 0) map[item.substr(0, eq)] = slot;
        }
        pos = end + 1;
    }
    return map;
}

std::string Serialize(const std::vector<Entry>& entries)
{
    std::string out;
    for (const Entry& e : entries)
        if (e.slot > 0 && e.slot < kPinnedPost) out += e.guid + "=" + std::to_string(e.slot) + ";";
    return out;
}

std::vector<Entry> Assign(const SlotMap& stored, const std::vector<std::string>& chainGuids, bool* changed,
                          const std::string& pinned)
{
    const int n = (int)chainGuids.size();
    const auto isPinned = [&](int i) { return !pinned.empty() && chainGuids[i] == pinned; };

    // Slot mémorisé de chaque plugin (0 = inconnu : ajouté hors de rvfCubaseLayout)
    std::vector<int> want(n, 0);
    for (int i = 0; i < n; ++i)
        if (const auto it = stored.find(chainGuids[i]); it != stored.end() && !isPinned(i)) want[i] = it->second;

    // Plus longue sous-suite strictement croissante des slots mémorisés : ces plugins
    // gardent leur slot. Les autres (réordonnés dans REAPER, ou nouveaux) se glissent
    // entre eux. Ainsi un déplacement natif ne renumérote pas toute la chaîne.
    std::vector<int> len(n, 0), prev(n, -1);
    int best = -1;
    for (int i = 0; i < n; ++i)
    {
        if (!want[i]) continue;
        len[i] = 1;
        for (int j = 0; j < i; ++j)
            if (want[j] && want[j] < want[i] && len[j] + 1 > len[i]) { len[i] = len[j] + 1; prev[i] = j; }
        if (best < 0 || len[i] > len[best]) best = i;
    }
    std::vector<bool> keep(n, false);
    for (int i = best; i >= 0; i = prev[i]) keep[i] = true;

    std::vector<Entry> result;
    result.reserve((size_t)n);
    int pinnedCount = 0;
    for (int i = 0; i < n; ++i) if (isPinned(i)) ++pinnedCount;
    bool diff = (int)stored.size() != n - pinnedCount;   // GUIDs obsolètes (plugin supprimé)
    int last = 0;
    for (int i = 0; i < n; ++i)
    {
        if (isPinned(i)) { result.push_back({ chainGuids[i], i == 0 ? 0 : kPinnedPost }); continue; }   // hors des slots, non mémorisé
        int nextKept = INT_MAX;   // prochain slot conservé après ce plugin
        for (int j = i + 1; j < n; ++j) if (keep[j] && !isPinned(j)) { nextKept = want[j]; break; }

        int slot;
        if (keep[i])
            slot = want[i] > last ? want[i] : last + 1;          // décalé seulement si on manque de place
        else if (want[i] > last && want[i] < nextKept)
            slot = want[i];                                      // son ancien slot tient encore
        else
            slot = last + 1;                                     // premier slot libre après le précédent

        if (slot != want[i]) diff = true;
        result.push_back({ chainGuids[i], slot });
        last = slot;
    }
    if (changed) *changed = diff;
    return result;
}

int DisplayCount(const std::vector<Entry>& entries)
{
    int maxSlot = 0;
    for (const Entry& e : entries) if (e.slot < kPinnedPost) maxSlot = std::max(maxSlot, e.slot);
    return std::max(kSlotCount, maxSlot);
}

std::vector<Entry> PlanMove(std::vector<Entry> entries, int fx, int targetSlot)
{
    if (fx < 0 || fx >= (int)entries.size() || targetSlot < 1) return entries;
    const int from = entries[fx].slot;
    if (from == targetSlot) return entries;

    const int occupant = FxAtSlot(entries, targetSlot);
    entries[fx].slot = targetSlot;
    if (occupant >= 0) entries[occupant].slot = from;   // échange

    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry& a, const Entry& b) { return a.slot < b.slot; });
    return entries;
}

int InsertPosition(const std::vector<Entry>& entries, int slot)
{
    int pos = 0;
    for (const Entry& e : entries) if (e.slot < slot) ++pos;
    return pos;
}

int FxAtSlot(const std::vector<Entry>& entries, int slot)
{
    for (int i = 0; i < (int)entries.size(); ++i)
        if (entries[i].slot == slot) return i;
    return -1;
}

} // namespace rvf::slots
