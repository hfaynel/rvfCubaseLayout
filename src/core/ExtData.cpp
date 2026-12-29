#include "core/ExtData.h"
#include "core/ReaperApi.h"

namespace ext {

std::string Get(MediaTrack* tr, const char* key)
{
    if (!tr || !key) return {};
    // Pointeur vers la chaîne gardée par REAPER (ne pas y écrire)
    const char* p = (const char*)GetSetMediaTrackInfo(tr, key, nullptr);
    return p ? std::string(p) : std::string();
}

std::string Get(MediaItem_Take* take, const char* key)
{
    if (!take || !key) return {};
    const char* p = (const char*)GetSetMediaItemTakeInfo(take, key, nullptr);
    return p ? std::string(p) : std::string();
}

bool Flag(MediaTrack* tr, const char* key)
{
    if (!tr || !key) return false;
    const char* p = (const char*)GetSetMediaTrackInfo(tr, key, nullptr);
    return p && p[0] == '1';
}

void Set(MediaTrack* tr, const char* key, const std::string& v)
{
    if (!tr || !key) return;
    GetSetMediaTrackInfo_String(tr, key, const_cast<char*>(v.c_str()), true);
}

void Set(MediaItem_Take* take, const char* key, const std::string& v)
{
    if (!take || !key) return;
    GetSetMediaItemTakeInfo_String(take, key, const_cast<char*>(v.c_str()), true);
}

} // namespace ext
