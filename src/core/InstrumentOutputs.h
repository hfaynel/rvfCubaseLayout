#pragma once
// Sorties d'un instrument multi-sorties (« Activate Outputs » de Cubase). Sorties 1/2 = la piste
// instrument elle-même. Activer la paire k (3/4, 5/6...) crée une piste « <nom> 3/4 » juste après
// l'instrument, qui reçoit ces canaux (réception pré-fader, sans MIDI) et se route comme on veut.
// La piste instrument passe à assez de canaux, son plugin envoie la paire sur ces canaux, et son
// envoi au master ne garde que 1/2. Pistes de sortie marquées P_EXT:rvf_outof (GUID de
// l'instrument) et P_EXT:rvf_outpair (k).

class MediaTrack;   // REAPER

namespace rvf::instout {

int  Pairs(MediaTrack* tr);              // paires de sorties du plugin instrument (1 = stéréo seule)
bool Active(MediaTrack* tr, int pair);   // pair >= 1 (0 = 1/2, toujours active)
// Paires actives en un seul passage sur les pistes (bit k = paire k), pour le dessin
unsigned long long ActiveMask(MediaTrack* tr);
// Hors du dessin ImGui (deferred::Post) : crée / supprime des pistes
void SetActive(MediaTrack* tr, int pair, bool on);
void SetAll(MediaTrack* tr, bool on);
bool IsOutputTrack(MediaTrack* tr);      // piste créée pour une sortie
// Instrument supprimé : ses pistes de sortie le sont aussi. À appeler régulièrement (timer, hors
// du dessin). Seules les sorties dont l'instrument existait au passage précédent sont supprimées
// (pas celles importées seules, ni celles qu'une annulation vient de rétablir).
void RemoveOrphanOutputs();

} // namespace rvf::instout
