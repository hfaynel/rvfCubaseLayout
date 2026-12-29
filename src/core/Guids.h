#pragma once
// GUID des pistes et des plugins, sous forme de texte « {XXXXXXXX-...} » (identifiants stables :
// les indices changent quand on déplace / supprime une piste ou un plugin).

#include <string>

class MediaTrack;

namespace rvf::guid {

std::string FxGuid(MediaTrack* tr, int fx);                  // "" si le plugin n'existe pas
int         FxIndex(MediaTrack* tr, const std::string& guid);   // -1 si absent (ou guid vide)

std::string TrackGuid(MediaTrack* tr);                       // "" si tr est nul
MediaTrack* TrackByGuid(const std::string& guid);            // pistes du projet courant (pas le master), nullptr si absente

} // namespace rvf::guid
