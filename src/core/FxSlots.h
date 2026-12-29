#pragma once
// Slots d'inserts virtuels appliqués à une piste REAPER (voir SlotLogic.h pour le principe).
#include "core/ReaperApi.h"
#include "core/SlotLogic.h"

#include <string>
#include <vector>

namespace rvf::slots {

// Lit la chaîne FX et le mapping de la piste ; normalise et réécrit le mapping si besoin.
// entries[i] correspond au plugin d'indice i dans la chaîne.
std::vector<Entry> Resolve(MediaTrack* tr);

// Glisser-déposer : déplace (ou échange) un plugin vers un slot et réordonne la chaîne.
void MoveToSlot(MediaTrack* tr, int fx, int targetSlot);

// Copie le plugin fx de src (même piste ou autre) vers un slot de dst, réglages compris, comme le
// Ctrl+glisser / glisser vers une autre piste de REAPER. Slot occupé : la copie y va, l'ancien
// prend le premier slot libre.
void CopyToSlot(MediaTrack* src, int fx, MediaTrack* dst, int targetSlot);

// Insère un plugin dans un slot libre. Renvoie son indice dans la chaîne, ou -1.
int InsertAtSlot(MediaTrack* tr, const char* fxName, const char* fxIdent, int slot);

// Remplace le plugin d'indice fx en gardant son slot. Renvoie le nouvel indice, ou -1.
int Replace(MediaTrack* tr, int fx, const char* fxName, const char* fxIdent);

// Supprime un plugin (les autres gardent leurs slots).
void Remove(MediaTrack* tr, int fx);

// Plugins installés (cache), pour le sélecteur.
struct InstalledFx
{
    std::string name;    // "VST3: Pro-Q 4 (FabFilter)"
    std::string ident;   // identifiant REAPER (repli si le nom échoue)
    std::string type;    // "VST3", "VST3i", "CLAP", "JS"...
    std::string label;   // nom sans le préfixe de type
    std::string lower;   // pour la recherche (minuscules)
    bool        instrument = false;   // VST3i, CLAPi...
    unsigned    categories = 0;       // bits : index dans Categories()
};
// Plugins installés ; un VST2 n'y est que s'il n'existe ni en VST3 ni en CLAP (ReaLearn...)
const std::vector<InstalledFx>& Installed(bool refresh = false);

// Types d'effets proposés au filtre « Type » : catégories de REAPER (reaper-fxtags.ini) quand le
// plugin en a, sinon déduits de son nom (delay, reverb, comp...)
const char* const* Categories(int* count);

} // namespace rvf::slots
