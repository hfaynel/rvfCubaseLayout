#pragma once
// Enregistreur de crash : si REAPER plante, on écrit dans le dossier de ressources de REAPER
//   rvfCubaseLayout_crash.dmp  (minidump : pile d'appels, à ouvrir dans Visual Studio avec le .pdb)
//   rvfCubaseLayout_crash.log  (code d'erreur, module + décalage, phase en cours, dernières actions)
// Les fichiers du crash précédent sont gardés en *.prev.*.
namespace rvf::crash {

void Install();     // au chargement de l'extension (après l'API REAPER)
void Uninstall();

// Journal des dernières actions (mémoire circulaire, écrit seulement en cas de crash)
void Note(const char* fmt, ...);

// Détecteur de gel : appelé à chaque passage du timer de fond (thread principal). Le premier appel
// démarre un thread de surveillance : si le thread principal ne repasse plus ici pendant plus de
// 0,7 s, sa pile d'appels est relevée plusieurs fois, puis écrite dans <nom>_freeze.log (dossier de
// ressources de REAPER) : on voit quelle fonction tournait pendant le gel.
void Heartbeat();

// Phase en cours (ex. « ArrangeView: items ») : une simple chaîne statique, sans coût
struct Phase
{
    explicit Phase(const char* name);
    ~Phase();
    const char* prev;
};

} // namespace rvf::crash
