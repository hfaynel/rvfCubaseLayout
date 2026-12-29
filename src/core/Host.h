#pragma once
// Extension hôte du code commun (bibliothèque rvf_ui : fenêtres dockables, thème, widgets, journal de
// crash). L'extension déclare au chargement son nom
// et sa section de réglages, avant d'ouvrir une fenêtre.
#include <cstdint>

namespace rvf::host {

struct Config
{
    const char* name = "rvfCubaseLayout";   // journaux, fichiers de crash, classe de fenêtre
    const char* section = "rvfStudio";      // section ExtState (fenêtres ouvertes, positions, thème)
    float (*uiScale)() = nullptr;           // taille de l'interface (Settings) ; 1 si absente
    uint64_t (*generation)() = nullptr;     // compteur d'état global (redessin des vues) ; 0 si absent
};

void Set(const Config& c);
const Config& Get();

inline const char* Name() { return Get().name; }
inline const char* Section() { return Get().section; }
float    UiScale();
uint64_t Generation();

} // namespace rvf::host
