#include "core/ChunkUtil.h"
#include "core/ReaperApi.h"

#include <cstring>

namespace rvf::chunk {

namespace {
constexpr const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
}

std::string Base64Encode(const void* data, size_t size)
{
    const unsigned char* d = (const unsigned char*)data;
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    for (size_t i = 0; i < size; i += 3)
    {
        const uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < size ? (uint32_t)d[i + 1] << 8 : 0u) | (i + 2 < size ? (uint32_t)d[i + 2] : 0u);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += i + 1 < size ? kB64[(v >> 6) & 63] : '=';
        out += i + 2 < size ? kB64[v & 63] : '=';
    }
    return out;
}

std::vector<uint8_t> Base64Decode(std::string_view s)
{
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (const char c : s)
    {
        const char* p = c ? std::strchr(kB64, c) : nullptr;
        if (!p) continue;   // '=', espaces, fins de ligne
        acc = acc << 6 | (uint32_t)(p - kB64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(acc >> bits)); }
    }
    return out;
}

bool GetTrackChunk(MediaTrack* tr, std::string* out)
{
    for (int sz = 1 << 20; sz <= (1 << 28); sz <<= 2)
    {
        std::vector<char> buf((size_t)sz);
        if (!GetTrackStateChunk(tr, buf.data(), sz, false)) return false;
        const size_t len = strnlen(buf.data(), (size_t)sz);
        if (len + 1 < (size_t)sz) { out->assign(buf.data(), len); return true; }
    }
    return false;
}

} // namespace rvf::chunk
