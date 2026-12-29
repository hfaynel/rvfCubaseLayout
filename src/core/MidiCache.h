#pragma once
// Notes MIDI d'une prise, lues une fois et gardées tant que la prise ne change pas (MIDI_GetHash)
// et que le projet n'a pas changé (tempo, position de l'item : GetProjectStateChangeCount).
// Évite de relire chaque note (et de convertir ses positions) à chaque image.

#include <vector>

class MediaItem_Take;

namespace rvf::midicache {

struct Note { double t0, t1; int pitch; bool muted; };   // temps du projet (secondes)

struct Data
{
    std::vector<Note> notes;
    int lo = 127, hi = 0;   // plus basse / plus haute note (lo > hi : aucune note)
};

// Notes de la prise (référence valable jusqu'au prochain appel pour cette prise)
const Data& Notes(MediaItem_Take* take);

// Oublie les prises non lues depuis un moment (à appeler de temps en temps)
void Prune();

} // namespace rvf::midicache
