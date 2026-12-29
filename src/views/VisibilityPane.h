#pragma once
// Onglet « Visibility » de l'Inspector, comme Cubase : arbre de toutes les pistes (dossiers
// dépliables dans la liste), une coche par piste pour l'afficher / la masquer dans la liste de
// pistes (ou la MixConsole, ou sa zone : voir Mode). Clic sur le nom = sélectionner la piste et la
// faire défiler à l'écran.
#include "core/ReaperApi.h"

#include <unordered_set>

namespace rvf {

class VisibilityPane
{
public:
    // TrackList : coche = liste de pistes (B_SHOWINTCP) — onglet de l'Inspector
    // Mixer     : coche = MixConsole (B_SHOWINMIXER) — panneau de la MixConsole
    // Zones     : trois pastilles = zone de la tranche dans la MixConsole (gauche / centre / droite)
    enum class Mode { TrackList, Mixer, Zones };
    explicit VisibilityPane(Mode mode = Mode::TrackList) : m_mode(mode) {}
    void Draw();

private:
    Mode m_mode;
    std::unordered_set<MediaTrack*> m_collapsed;   // dossiers repliés dans cet arbre seulement
};

} // namespace rvf
