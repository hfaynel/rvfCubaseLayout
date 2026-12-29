#pragma once
// Écoute d'une note (« Acoustic Feedback » de Cubase) : une petite source MIDI d'une note est jouée en
// aperçu de piste (PlayTrackPreview2Ex), donc à travers les effets / l'instrument de la piste, sans
// l'armer ni modifier le projet.
#include <vector>

class MediaTrack;   // REAPER

namespace rvf::midiprev {

void PlayNote(MediaTrack* track, int pitch, int velocity);   // remplace la note en cours
void Poll();      // arrête l'aperçu terminé (à appeler régulièrement)
void StopAll();   // arrêt immédiat (fermeture)

} // namespace rvf::midiprev
