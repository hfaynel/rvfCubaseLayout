#pragma once
// « Constrain Delay Compensation » façon Cubase : met en bypass les plugins dont la latence dépasse un
// seuil (on joue et on écoute sans retard), puis les réactive. REAPER ne compense plus un plugin
// bypassé (chain_pdc_reporting retombe), le bypass suffit. Les plugins coupés par nous sont notés dans
// le projet (GUID, ExtState de projet) : seuls eux sont réactivés, ceux bypassés à la main restent.
// Les insertions matérielles (ReaInsert) ne sont jamais coupées : leur latence est un vrai retard.
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf::dcomp {

struct FxInfo
{
    MediaTrack* tr = nullptr;
    int         fx = -1;
    std::string track;        // « 115: MASTER Bus », « Master »
    std::string name;         // nom affiché du plugin
    std::string guid;
    int         pdcSamples = 0;
    double      pdcMs = 0.0;
    bool        enabled = true;
    bool        constrained = false;   // bypassé par la contrainte (et toujours bypassé)
    bool        hardware = false;      // ReaInsert : jamais contraint
};

std::vector<FxInfo> Scan();          // tous les plugins des pistes (master compris), dans l'ordre du projet
bool   IsActive();                   // contrainte en cours dans le projet courant
void   SetActive(bool on);           // à appeler hors du dessin (deferred::Post)
double ThresholdMs();                // seuil (réglage global)
void   SetThresholdMs(double ms);
// Plugin bypassé par la contrainte ? (repère dans les slots d'inserts) ; latency en ms si non nul
bool   IsConstrained(MediaTrack* tr, int fx, double* latencyMs = nullptr);
double LatencyMs(MediaTrack* tr, int fx);   // latence annoncée par le plugin (0 si aucune)
void   OpenWindow();                 // fenêtre « Delay Compensation »

} // namespace rvf::dcomp
