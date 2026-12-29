#include "views/PeaksCache.h"
#include <algorithm>
#include <cmath>

namespace rvf {

bool PeaksCache::SampleLevel(MediaItem_Take* take, double pps)
{
    PCM_source* src = take ? GetMediaItemTake_Source(take) : nullptr;
    const double sr = src ? GetMediaSourceSampleRate(src) : 0.0;
    const double rate = take ? std::fabs(GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")) : 1.0;
    return sr > 0.0 && pps * 2.0 >= sr * std::max(1e-6, rate);
}

const PeaksCache::Peaks* PeaksCache::Get(MediaItem_Take* take, double t0, double t1, double pps, double vol, double now)
{
    if (!take || t1 <= t0 || pps <= 0.0) return nullptr;
    Entry& e = m_cache[take];
    e.lastUsed = now;
    if (e.firstSeen < 0.0) e.firstSeen = now;
    Peaks& p = e.peaks;

    // Item déplacé (même contenu) : les pics sont décalés avec lui, sans recalcul. Avant, ils restaient
    // à leur ancienne place tant que la zone demandée tenait dedans (zoom proche : l'onde semblait
    // immobile dans l'item qu'on déplaçait).
    MediaItem* item = GetMediaItemTake_Item(take);
    const double itemPos = item ? GetMediaItemInfo_Value(item, "D_POSITION") : 0.0;
    const double offs = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
    const double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
    if (p.count > 0 && p.itemPos != itemPos) { p.start += itemPos - p.itemPos; p.itemPos = itemPos; }
    PCM_source* const source = GetMediaItemTake_Source(take);
    if (p.count > 0 && p.src != source) { p = Peaks{}; e.failedAt = -1.0; }   // autre source : rien d'ancien à montrer
    const bool sameContent = std::fabs(p.offs - offs) < 1e-9 && std::fabs(p.rate - rate) < 1e-9;

    // Nombre de canaux affichés : tous ceux de la source (multicanal compris), sauf si le mode de
    // canaux de la prise en garde un seul (mono, un canal) ou une paire (stéréo d'une paire)
    int nch = source ? GetMediaSourceNumChannels(source) : 1;
    const int chanMode = (int)GetMediaItemTakeInfo_Value(take, "I_CHANMODE");
    if (chanMode >= 2 && chanMode <= 66) nch = 1;   // downmix mono, gauche, droite, canal N
    else if (chanMode >= 67) nch = 2;               // paire stéréo
    nch = std::clamp(nch, 1, 64);

    const double end = p.start + p.count / std::max(1e-9, p.pps);
    const bool fits = p.count > 0 && sameContent && p.channels == nch && std::fabs(p.pps - pps) < 1e-6 * pps &&
                      t0 >= p.start - 0.5 / pps && t1 <= end + 0.5 / pps &&
                      std::fabs(p.vol - vol) <= 1e-6 * std::max(1e-9, vol);
    // Prise récente : relue une fois par seconde (crêtes peut-être encore incomplètes), sinon gardée
    const bool refresh = now - e.firstSeen < kYoungSec && now - e.computedAt > 1.0;
    if (fits && !(refresh && m_budget > 0)) return &p;
    // Pas de nouveau calcul possible tout de suite (pics en cours de construction par REAPER,
    // budget de la frame épuisé pendant un zoom) : on garde l'ancienne forme d'onde, redessinée à
    // la nouvelle échelle, plutôt que de la faire disparaître.
    const Peaks* stale = p.count > 0 && p.channels == nch ? &p : nullptr;
    if (e.failedAt >= 0.0 && now - e.failedAt < 0.25) return stale;
    if (m_budget <= 0) return stale;
    --m_budget;

    // Mémoire bornée en multicanal (~400 000 pics par appel, tous canaux confondus)
    const int count = std::clamp((int)std::ceil((t1 - t0) * pps) + 1, 1, std::max(1, 400000 / nch));
    Peaks np;
    np.start = t0;
    np.pps = pps;
    np.channels = nch;
    np.stride = count;
    np.vol = vol;
    np.itemPos = itemPos;
    np.offs = offs;
    np.rate = rate;
    np.src = source;
    np.buf.assign((size_t)count * nch * 2, 0.0);
    const int ret = GetMediaItemTake_Peaks(take, pps, t0, nch, count, 0, np.buf.data());
    np.count = ret & 0xFFFFF;
    if (np.count <= 0) { e.failedAt = now; return stale; }   // pics pas encore prêts : on réessaiera
    e.failedAt = -1.0;
    e.computedAt = now;
    e.peaks = std::move(np);
    return &e.peaks;
}

} // namespace rvf
