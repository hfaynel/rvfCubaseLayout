#include "core/Guids.h"
#include "core/ReaperApi.h"

namespace rvf::guid {

std::string FxGuid(MediaTrack* tr, int fx)
{
    char buf[64] = {};
    if (const GUID* g = TrackFX_GetFXGUID(tr, fx)) guidToString(g, buf);
    return buf;
}

int FxIndex(MediaTrack* tr, const std::string& guid)
{
    if (!tr || guid.empty()) return -1;
    for (int i = 0, n = TrackFX_GetCount(tr); i < n; ++i)
        if (FxGuid(tr, i) == guid) return i;
    return -1;
}

std::string TrackGuid(MediaTrack* tr)
{
    char g[64] = {};
    if (tr) GetSetMediaTrackInfo_String(tr, "GUID", g, false);
    return g;
}

MediaTrack* TrackByGuid(const std::string& guid)
{
    if (guid.empty()) return nullptr;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); TrackGuid(t) == guid) return t;
    return nullptr;
}

} // namespace rvf::guid
