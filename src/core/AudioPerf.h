#pragma once
// Performance audio façon « Audio Performance » de Cubase :
//  - charge temps réel : temps passé par REAPER à calculer chaque bloc audio, rapporté à la durée du
//    bloc (hook audio : appelé juste avant et juste après le calcul). Au-delà de 100 % : dropout.
//  - charge moyenne : temps CPU des threads de calcul de REAPER (thread audio et FX anticipatifs,
//    reconnus à leur priorité), rapporté à la capacité de la machine (tous les cœurs).
//  - dropouts : relevés par REAPER (GetUnderrunTime), audio (carte son) et média (disque).

namespace rvf::perf {

struct State
{
    float realtime = 0.f;     // pic récent (1.0 = 100 % de la durée d'un bloc), avec retombée lente
    float average = 0.f;      // 0..1
    double blockMs = 0.0;     // durée d'un bloc (ms)
    int   audioDropouts = 0;  // depuis la dernière remise à zéro
    int   mediaDropouts = 0;
    bool  recentDropout = false;   // dans les 3 dernières secondes : voyant allumé
};

void Start();             // branche le hook audio (au chargement de l'extension)
void Stop();
bool Poll();              // met à jour l'état (appelé par l'interface) ; true si l'affichage change
const State& Get();
void ResetDropouts();

} // namespace rvf::perf
