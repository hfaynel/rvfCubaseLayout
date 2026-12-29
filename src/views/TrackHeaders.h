#pragma once
// En-têtes de pistes façon Cubase (colonne de gauche de la vue Pistes + Timeline) :
// bandes de couleur des dossiers, bloc de couleur + icône, M/S, nom, R/W, mini-fader, lanes.
#include "views/TrackLayout.h"
#include "views/TempoMap.h"
#include "core/ReaperApi.h"
#include "imgui.h"

namespace rvf {

class TrackHeaders
{
public:
    // Barre d'outils au-dessus de la liste (ajouter une piste, replier/déplier les dossiers).
    void DrawToolbar(float height, float width);

    // Une piste et ses lanes d'automation. r.y / lane.y : coordonnées dans la fenêtre courante.
    void DrawRow(const TrackRow& r, float width)
    { if (r.master) DrawGlobal(r, width); else DrawTrack(r, width); DrawEnvelopes(r, width); }

    // Un mini-fader est survolé (la molette lui revient au lieu de faire défiler)
    bool OverFader() const { return m_overFader; }
    // Hauteur minimale d'une piste : une ligne [M S] nom + 2 px au-dessus et au-dessous
    static float MinTrackHeight();
    static float NormalTrackHeight();
    static float GlobalTrackMinHeight();   // piste Signature / Tempo (drapeau entier)   // nom + volume + R W visibles
    void BeginFrame() { m_overFader = false; m_metersLive = m_metersMoving; m_metersMoving = false; }
    // Un vu-mètre de piste affiche du signal : il faut continuer à redessiner
    bool MetersActive() const { return m_metersLive; }

private:
    void DrawTrack(const TrackRow& r, float width);
    void DrawGlobal(const TrackRow& r, float width);   // piste master = pistes globales (signature, tempo)
    void DrawEnvelopes(const TrackRow& r, float width);
    void HandleSelection(const TrackRow& r);
    void TrackMenu(const TrackRow& r);

    bool m_overFader = false;
    bool m_metersMoving = false;   // cette frame
    bool m_metersLive = false;     // frame précédente (lu par IsAnimating)

    // Renommage en place
    MediaTrack* m_renameTrack = nullptr;
    int         m_renameState = 0;    // 0 inactif, >0 attente d'activation, -1 actif
    char        m_renameBuf[256] = {};

    MediaTrack* m_lastClicked = nullptr;   // Maj+clic : sélection en plage
    MediaTrack* m_pendingSelect = nullptr; // clic sur une piste déjà sélectionnée : sélection au relâchement
    MediaTrack* m_resizeTrack = nullptr;   // redimensionnement en cours
    float       m_resizeStartH = 0.f;
    float       m_resizeAccum = 0.f;
    TrackEnvelope* m_envResize = nullptr; // hauteur d'une lane d'automation en cours de réglage
    float       m_envStartH = 0.f, m_envAccum = 0.f;
    int         m_envLastH = 0;
    char        m_paramSearch[64] = {};
    tempo::Signature m_newSig;            // « + Signature » : signature à ajouter au curseur  // recherche du menu de paramètres d'automation
};

} // namespace rvf
