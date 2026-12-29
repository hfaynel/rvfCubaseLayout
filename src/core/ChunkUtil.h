#pragma once
// État des pistes (chunk) et Base64 (états des plugins : vst_chunk, lignes des blocs <VST ...>).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class MediaTrack;

namespace rvf::chunk {

// Base64 standard (A-Z a-z 0-9 + /, complété par '=')
std::string Base64Encode(const void* data, size_t size);
inline std::string Base64Encode(const std::vector<uint8_t>& d) { return Base64Encode(d.data(), d.size()); }
// Les caractères hors alphabet ('=', espaces, fins de ligne...) sont ignorés
std::vector<uint8_t> Base64Decode(std::string_view s);

// Chunk complet de la piste, quelle que soit sa taille (tampon agrandi jusqu'à 256 Mo) ; faux si
// REAPER refuse ou si l'état est plus grand
bool GetTrackChunk(MediaTrack* tr, std::string* out);

} // namespace rvf::chunk
