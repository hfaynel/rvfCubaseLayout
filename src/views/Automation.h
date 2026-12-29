#pragma once
// Lanes d'automation façon Cubase, appliquées aux enveloppes de REAPER :
// afficher / masquer, choisir le paramètre d'une lane, ajouter une lane, hauteur.
// La visibilité passe par l'état de l'enveloppe (« VIS v l x ») : via l'API, REAPER efface la
// courbe mais garde la lane.
#include "core/ReaperApi.h"

namespace rvf::autom {

// Affiche / masque les lanes de la piste (flèche du bloc de couleur). expanded = état actuel.
void ToggleLanes(MediaTrack* tr, bool expanded);

// « + » : ajoute une lane avec le prochain paramètre de base pas encore affiché
// (Volume, Pan, Mute...). Renvoie false s'il n'en reste aucun (ouvrir alors le menu).
bool AppendNext(MediaTrack* tr);

// « - » : masque cette lane (l'enveloppe et ses points restent)
void HideLane(TrackEnvelope* env);

// Visibilité d'une enveloppe dans sa propre lane (via l'état de l'enveloppe)
bool IsShown(TrackEnvelope* env);
bool IsShownInLane(TrackEnvelope* env);   // visible dans sa propre lane (pas par-dessus le média)
void SetShown(TrackEnvelope* env, bool on);

// Hauteur d'une lane (pas d'API directe : ligne LANEHEIGHT de l'enveloppe)
void SetLaneHeight(TrackEnvelope* env, int height);

// Contenu du menu de choix du paramètre (à appeler entre BeginPopup / EndPopup).
// current = enveloppe de la lane (remplacée par le choix) ; nullptr = ajouter une lane.
// search : champ de recherche conservé par l'appelant. Renvoie true si un choix a été fait.
bool ParameterMenu(MediaTrack* tr, TrackEnvelope* current, char* search, int searchSize);

} // namespace rvf::autom
