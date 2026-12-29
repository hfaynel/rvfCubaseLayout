#pragma once
// Side-chain d'un plugin, façon Cubase, avec le routage de REAPER (pas de plugin ajouté) :
//   - la piste du plugin passe à assez de canaux ;
//   - les entrées auxiliaires du plugin (broches 3/4) sont branchées sur une paire libre de la
//     piste (3/4, puis 5/6... si un autre plugin de la piste a déjà la sienne) ;
//   - chaque source est un envoi (receive) d'une autre piste vers cette paire.
// La paire choisie est notée sur la piste : P_EXT:rvf_sc_<GUID du FX> = canal (0-based).
// Les autres plugins à side-chain de la piste qui écoutaient cette paire par défaut sont débranchés
// (sinon ils recevraient la side-chain d'un autre).

#include <string>
#include <vector>

class MediaTrack;   // REAPER

namespace rvf::sidechain {

int AuxInputs(MediaTrack* tr, int fx);   // entrées auxiliaires du plugin (0 = pas de side-chain)
// Canal de la paire side-chain (0-based), -1 = aucune : celle notée par notre fenêtre, sinon celle que
// le plugin lit vraiment et où arrive un envoi (side-chain faite par un autre plugin ou à la main dans REAPER)
int Channel(MediaTrack* tr, int fx);

// Change quand un envoi apparaît, disparaît ou change de canal, même sans point d'annulation (un plugin crée
// ses envois par l'API : GetProjectStateChangeCount peut ne pas bouger). Relu 4 fois par seconde au plus.
int RoutingStamp();

// État pour le bouton du slot : -1 = pas de side-chain possible, 0 = aucune source, 1 = sources
int State(MediaTrack* tr, int fx);

struct Source
{
    int         recv = -1;        // index de réception sur la piste du plugin (catégorie -1)
    MediaTrack* track = nullptr;  // piste source
    bool        muted = false;
    double      vol = 1.0;
    int         mode = 0;         // I_SENDMODE : 0 post-fader, 3 pré-fader (post-FX), 1 pré-FX
};
std::vector<Source> Sources(MediaTrack* tr, int fx);

// Broches auxiliaires du plugin bien branchées sur sa paire (et assez de canaux sur la piste)
bool PinsOk(MediaTrack* tr, int fx);
// Ce qui empêche la side-chain de marcher (texte affiché), vide si tout va bien : canaux, broches,
// envoi au parent, ou un autre plugin qui écrit sur la paire (Pro-Q ouvert en 5.1 par « Auto »...)
std::string Problem(MediaTrack* tr, int fx);
unsigned long long PinMask(MediaTrack* tr, int fx, int pin);   // canaux (bits) d'une broche d'entrée

// Hors du dessin ImGui (deferred::Post) : modifie le routage
void Repair(MediaTrack* tr, int fx);   // rebrancher les broches sur la paire
// Plugin ajouté sur une piste qui a des side-chains : il reste en stéréo (un VST3 en « Auto » s'ouvrait
// en 5.1 sur la piste à 6 canaux, Pro-Q 4...) et ne touche pas aux paires des side-chains.
// Rien à faire (pas de side-chain sur la piste) : false.
bool KeepPairs(MediaTrack* tr);
void AddSource(MediaTrack* tr, int fx, MediaTrack* src);
void RemoveSource(MediaTrack* tr, int recv);

// FX par GUID (l'index change quand on déplace les inserts), -1 = introuvable
int FindFx(MediaTrack* tr, const std::string& guid);
std::string FxGuid(MediaTrack* tr, int fx);

} // namespace rvf::sidechain
