#include "core/ClipLatch.h"
#include "core/ReaperApi.h"
#include <algorithm>
#include <unordered_set>

namespace rvf::clip {

namespace {
std::unordered_set<MediaTrack*> g_clipped;

bool CheckTrack(MediaTrack* tr)
{
    if (!tr || g_clipped.count(tr)) return false;
    const int nch = std::clamp((int)GetMediaTrackInfo_Value(tr, "I_NCHAN"), 2, 64);
    for (int ch = 0; ch < nch; ++ch)
        if (Track_GetPeakInfo(tr, ch) > 1.0)   // au-dessus de 0 dBFS
        {
            g_clipped.insert(tr);
            return true;
        }
    return false;
}
} // namespace

bool Poll()
{
    bool added = CheckTrack(GetMasterTrack(nullptr));
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        added |= CheckTrack(GetTrack(nullptr, i));
    // Pistes supprimées : on oublie leur pointeur
    if (!g_clipped.empty())
        for (auto it = g_clipped.begin(); it != g_clipped.end();)
            it = ValidatePtr2(nullptr, *it, "MediaTrack*") ? std::next(it) : g_clipped.erase(it);
    return added;
}

bool Clipped(MediaTrack* tr) { return tr && g_clipped.count(tr) != 0; }
void Reset(MediaTrack* tr)   { g_clipped.erase(tr); }
void ResetAll()              { g_clipped.clear(); }

void ResetFromClick(MediaTrack* tr, bool alt)
{
    if (alt) ResetAll();
    else Reset(tr);
}

} // namespace rvf::clip
