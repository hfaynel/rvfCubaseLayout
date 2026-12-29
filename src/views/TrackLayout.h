#pragma once
// Disposition verticale des pistes de la vue Pistes + Timeline (indépendante de la TCP de
// REAPER : notre propre défilement, hauteurs partagées via I_HEIGHTOVERRIDE).
#include "core/ReaperApi.h"
#include "imgui.h"
#include <vector>

namespace rvf {

struct EnvLane
{
    TrackEnvelope* env = nullptr;
    float          y = 0.f, h = 0.f;   // relatifs au haut du contenu (avant défilement)
};

struct TrackRow
{
    MediaTrack*          tr = nullptr;
    bool                 master = false;
    int                  index = -1;       // index REAPER (0-based), -1 pour le master
    int                  depth = 0;        // niveau d'imbrication dans les dossiers
    std::vector<ImU32>   ancestors;        // couleurs des dossiers parents
    bool                 folder = false;
    int                  compact = 0;      // 0 ouvert, 2 replié
    int                  childFirst = -1, childLast = -1;   // pistes contenues (dossiers)
    bool                 outputOf = false;  // piste de sortie d'un instrument (enfant dessiné, pas un dossier)
    bool                 pinned = false;   // épinglée en haut (B_TCPPIN) : ne défile pas
    float                y = 0.f;          // haut de la piste (contenu, avant défilement)
    float                h = 0.f;          // hauteur de la piste seule
    float                wndH = 0.f;       // piste + lanes d'automation
    std::vector<EnvLane> lanes;
};

// Hauteur par défaut d'une piste sans hauteur personnalisée (px à 100 %)
constexpr float kDefaultTrackHeight = 52.f;
constexpr float kDefaultLaneHeight  = 40.f;
constexpr float kMinTrackHeight     = 22.f;

// Calcule la disposition de toutes les pistes visibles. scale = échelle DPI.
std::vector<TrackRow> BuildTrackLayout(float scale, float* totalHeight);

} // namespace rvf
