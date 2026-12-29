#pragma once
// Actions natives de REAPER retrouvées par leur nom, sur une seule table (identifiant, nom, nom en
// minuscules) construite une fois, à la première recherche. Avant, chaque fichier parcourait toute la
// table de REAPER (kbd_getTextFromCmd, de 1 à 65000) pour sa propre recherche.
//
// Pack de langue : les noms sont traduits. Quand l'identifiant numérique est connu, Known() le garde
// (stable, indépendant de la langue) ; le nom anglais ne sert qu'à le confirmer ou à le retrouver si
// une autre version de REAPER l'a changé.

#include <initializer_list>
#include <string>
#include <vector>

namespace rvf::actions {

struct Entry
{
    int id = 0;
    std::string name;    // tel que REAPER l'affiche
    std::string lower;   // en minuscules (recherches insensibles à la casse)
};

// Actions de la section principale qui ont un nom, identifiants 1 à 64999, triées par identifiant
const std::vector<Entry>& Table();

// Identifiant connu : gardé si son nom est l'anglais attendu ; sinon la première action portant
// exactement ce nom anglais ; sinon gardé s'il existe (nom traduit par un pack de langue) ; sinon 0
int Known(int id, const char* english);

// Première action (identifiant dans [lo, hi[) dont le nom en minuscules contient tous les fragments
// (à écrire en minuscules), 0 sinon
int FirstContaining(std::initializer_list<const char*> lowerParts, int lo = 1, int hi = 65000);

} // namespace rvf::actions
