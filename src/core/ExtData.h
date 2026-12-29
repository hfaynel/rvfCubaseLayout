#pragma once
// Lecture des données d'extension (P_EXT:...) des pistes et des prises, sans tampon de taille fixe.
//
// GetSetMediaTrackInfo_String(..., false) copie la valeur dans le tampon fourni sans connaître sa
// taille : une valeur plus longue que prévu (autre script, projet modifié à la main) déborde et fait
// planter REAPER (0xC0000409). Ici on demande à REAPER un pointeur vers sa propre chaîne
// (GetSetMediaTrackInfo / GetSetMediaItemTakeInfo, sans _String) et on la copie : aucune limite.

#include <string>

class MediaTrack;
class MediaItem_Take;

namespace ext {

// Valeur de la clé (« P_EXT:rvf_xxx »), "" si absente
std::string Get(MediaTrack* tr, const char* key);
std::string Get(MediaItem_Take* take, const char* key);

// Vrai si la valeur commence par '1' (drapeaux « 1 » / "")
bool Flag(MediaTrack* tr, const char* key);

// Écrit la valeur ("" efface la clé)
void Set(MediaTrack* tr, const char* key, const std::string& v);
void Set(MediaItem_Take* take, const char* key, const std::string& v);

} // namespace ext
