#pragma once
// Glisser d'une forme de la fenêtre Automation Shapes vers une lane d'automation (phase 2 de
// État partagé entre les deux fenêtres :
//   - ShapesView démarre le geste, suit la souris (capturée par sa fenêtre), dépose au relâchement ;
//   - ArrangeView, à chaque image, cherche la lane sous la souris et y dessine le fantôme : il écrit
//     la cible (enveloppe, position, longueur), que ShapesView utilise au dépôt.
#include "core/ReaperApi.h"
#include <string>

namespace rvf::shapedrag {

struct State
{
    bool        active = false;
    std::string shapeId;
    // Cible trouvée par ArrangeView (valable seulement si valid)
    bool           valid = false;
    TrackEnvelope* env = nullptr;
    double         pos = 0.0, len = 0.0;   // secondes (projet)
    double         cycle = 0.0;            // durée d'un cycle de la forme (= len sans boucle)
    bool           loop = false;
    bool           stretched = false;      // Alt + sélection de temps : étirée à la sélection
    DWORD          tick = 0;               // image d'ArrangeView qui a écrit la cible (trop vieille = pas de cible)
};

inline State& Get() { static State s; return s; }

} // namespace rvf::shapedrag
