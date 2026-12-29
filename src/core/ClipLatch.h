#pragma once
// Indicateur de clip mémorisé par piste (comme Cubase) : dès qu'un canal d'une piste dépasse 0 dB,
// son vu-mètre garde une zone rouge allumée jusqu'à ce qu'on clique dessus. Permet de repérer un
// problème de volume après coup. Surveillance de toutes les pistes (visibles ou non) et du master,
// depuis ControlSurface::Run (appelé par REAPER ~30 fois par seconde).

class MediaTrack;   // REAPER

namespace rvf::clip {

// Relit les crêtes de toutes les pistes ; true si un nouveau clip vient d'être mémorisé
bool Poll();

bool Clipped(MediaTrack* tr);
void Reset(MediaTrack* tr);
void ResetAll();

// Clic sur un vu-mètre : réinitialise la piste (Alt+clic : toutes les pistes)
void ResetFromClick(MediaTrack* tr, bool alt);

} // namespace rvf::clip
