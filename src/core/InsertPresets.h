#pragma once
// Presets d'inserts d'une piste (comme les FX Chain Presets de Cubase) : clic droit sur le bouton
// d'activation global de la section Inserts. Un preset = une chaîne REAPER (.RfxChain, lisible aussi
// par REAPER : FX browser > FX Chains) + un fichier .rvfslots à côté (numéro de slot de chaque plugin,
// pour garder les trous : EQ toujours au slot 5...). Dossier : <ressources>/FXChains/rvfReaperLayout/.
// Le Channel EQ (ReaEQ réservé, hors des slots) n'est jamais sauvé ni remplacé.
// Tout se fait hors du dessin (deferred::Post) ; un point d'annulation par chargement.
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf::fxpresets {

std::string              Folder();          // dossier des presets (UTF-8), créé au besoin
std::vector<std::string> List();            // noms des presets (sans extension), triés
// Sauve les inserts de la piste (sans le Channel EQ). Nom vide ou piste sans insert : false.
// Un preset du même nom est remplacé.
bool Save(MediaTrack* tr, const std::string& name);
// Charge un preset : append = ajoute après les inserts existants, sinon les remplace (le Channel EQ
// reste à sa place). false si le fichier est illisible ou vide.
bool Load(MediaTrack* tr, const std::string& name, bool append);
void OpenFolder();                          // ouvre le dossier dans l'Explorateur

} // namespace rvf::fxpresets
