#pragma once
// Bibliothèque de formes : formes d'usine (générées) + formes utilisateur sur le disque.
// Formes utilisateur : <ressources REAPER>/rvfReaperLayout/Shapes/<catégorie>/<nom>.json
// (fichiers à la racine du dossier : catégorie « User »). Les formes d'usine ne sont jamais écrites.

#include "core/ShapeLogic.h"
#include <string>
#include <vector>

namespace rvf::shapes {

std::string Folder();                       // dossier des formes utilisateur (créé si besoin)
const std::vector<Shape>& All();            // usine puis utilisateur (lu au premier appel, puis Reload)
void Reload();                              // relit le dossier (fichiers ajoutés / modifiés ailleurs)
const Shape* Find(const std::string& id);

// Enregistre une forme utilisateur (catégorie vide = « User ») ; renvoie son id, vide en cas d'échec.
// Un nom déjà pris dans la catégorie reçoit un suffixe (« Pump 2 »).
std::string Save(Shape s);
bool        Rename(const std::string& id, const std::string& newName);
std::string Duplicate(const std::string& id);
bool        Remove(const std::string& id);   // formes utilisateur seulement
std::string FilePath(const std::string& id); // fichier d'une forme utilisateur (vide sinon)

} // namespace rvf::shapes
