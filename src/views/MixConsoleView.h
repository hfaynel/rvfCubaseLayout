#pragma once
// MixConsole façon Cubase : une tranche par piste (celles affichées dans le mixer de REAPER),
// master épinglé à droite. Remplace le mixer de REAPER (masqué à l'ouverture, rétabli à la
// fermeture). Chaque tranche reprend les morceaux du Channel ; les sections (Routing, Phase,
// Inserts, Sends, Notepad) sont repliées / affichées pour toutes les tranches à la fois, donc
// alignées d'une tranche à l'autre.
#include "platform/DockWindow.h"
#include "views/ChannelPane.h"
#include "views/VisibilityPane.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace rvf {

namespace mixconsole {
// Piste de la tranche sous ce point (écran), nullptr si aucune / MixConsole fermée
MediaTrack* TrackAtScreen(POINT pt);
}

class MixConsoleView : public View
{
public:
    MixConsoleView();
    const char* Title() const override { return "rvf MixConsole"; }
    const char* Ident() const override { return "rvfStudio_MixConsole"; }
    float Padding() const override { return 0.f; }
    float ScaleFactor() const override;   // réglage « Mixer size » (0.75 par défaut)
    int   PreferredDockSide() const override { return 0; }   // en bas, comme le mixer de REAPER
    void  OnOpen() override;
    void  OnClose() override;
    bool  IsAnimating() const override { return m_animating; }
    bool  NeedsRender() override;   // projet modifié (visibilité des pistes...) : redessiner tout de suite
    void  Draw(float scale) override;

private:
    // Eq (vignette du Channel EQ) ajoutée en dernier : les masques
    // enregistrés (bits) restent valables
    enum Section { Routing, Phase, Inserts, Sends, Notepad, Eq, SectionCount };

    struct Strip
    {
        std::unique_ptr<ChannelPane> pane;
        std::string notes;
        std::string guid;   // piste de cette tranche (une autre piste à la même adresse : état neuf)
        int psc = -1;
        int  lastFrame = 0;
    };

    void   Toolbar(float w);
    void   ZoneControls(float xRight, float y, float bh);   // curseurs : largeur des tranches de chaque zone
    void   DrawStrip(MediaTrack* tr, bool master, float w, float h);
    void   DrawNotes(MediaTrack* tr, Strip& st);
    void   Footer(MediaTrack* tr, bool master, bool selected);
    void   Select(MediaTrack* tr, bool master);
    Strip& StripFor(MediaTrack* tr);
    void   Load();
    void   Save();

    std::unordered_map<MediaTrack*, Strip> m_strips;
    std::vector<MediaTrack*> m_order;   // tranches affichées (hors master), dans l'ordre du projet
    bool   m_show[SectionCount] = { true, true, true, true, false, true };
    bool   m_open[SectionCount] = { true, true, true, true, true, true };
    float  m_height[2] = { 6.5f * 21.f, 4.5f * 21.f };   // corps des Inserts / Sends à 100 %
    // Largeurs réglées aux curseurs de la barre d'outils (px à 100 %) : tranches de chaque zone
    // (gauche, centre, droite) et zones épinglées gauche / droite (< 0 : automatique, toutes leurs tranches)
    float  m_zoneStripW[3] = { 96.f, 96.f, 96.f };
    float  m_zoneW[2] = { -1.f, -1.f };
    bool   m_zoneHas[3] = { false, true, false };   // la zone a des pistes (curseur actif)
    // États globaux de la barre d'outils (M S R W, pistes masquées) : relevés dans le même passage sur
    // les pistes que les tranches (Draw), au lieu d'un passage par bouton. Relus à chaque image (pas de cache).
    struct Globals { bool mute = false, solo = false, read = false, write = false; int hidden = 0; };
    Globals m_glob;
    float  m_masterW = 124.f;            // largeur du master (px à 100 %), indépendante des tranches
    bool   m_animating = false;
    bool   m_hidReaperMixer = false;
    float  m_rackH = 0.f;                // hauteur visible du rack (sections), commune à toutes les tranches
    float  m_rackContentH = 0.f;         // hauteur de son contenu (frame précédente)
    float  m_rackContentNext = 0.f;
    float  m_rackScroll = 0.f;
    float  m_rackUser = 0.f;             // hauteur du rack réglée au séparateur (px à 100 %, 0 = automatique)
    float  m_rackMax = 0.f;              // hauteur maximale (zone fader minimale gardée)           // défilement vertical commun
    float  m_rackWheel = 0.f;
    float  m_wheel = 0.f;                // molette sur le fond des tranches -> défilement horizontal
    MediaTrack* m_anchor = nullptr;      // Shift+clic : sélection d'une plage
    // Follow (bouton de la barre) : une piste sélectionnée ailleurs (liste de pistes...) est centrée
    // dans la zone du centre. Sélection faite dans la MixConsole : pas de défilement.
    bool   m_follow = false;
    std::vector<MediaTrack*> m_prevSel;  // sélection vue au dernier passage
    MediaTrack* m_followTarget = nullptr;
    int    m_followFrames = 0;           // images à redessiner pour appliquer le défilement
    DWORD  m_selfSelectTick = 0;         // clic de sélection dans la MixConsole (GetTickCount)
    bool   FollowSelection();            // sélection changée : piste à centrer
    int    m_frame = 0;
    int    m_lastState = -1;
    int   m_lastRouting = -1;   // sidechain::RoutingStamp au dernier dessin
    // Panneau de gauche (comme Cubase) : onglets Visibility (pistes de la MixConsole) / Zones
    bool   m_showPanel = false;
    int    m_panelTab = 0;
    float  m_panelW = 230.f;             // px à 100 %
    VisibilityPane m_visMixer{ VisibilityPane::Mode::Mixer };
    VisibilityPane m_visZones{ VisibilityPane::Mode::Zones };
    void   Panel(float w, float h);
    // Link façon Cubase (core/LinkGroups) : fenêtre « Link Channels » (nouveau Link ou réglages d'un Link)
    void   OpenLinkDialog(int editId);        // 0 : lier les pistes sélectionnées
    void   LinkDialog();
    void   LinkBadge(MediaTrack* tr);         // pastille du Link sur le nom de la tranche
    bool   m_linkOpen = false;                // ouvrir la fenêtre à l'image suivante (hors des tranches)
    int    m_linkEdit = 0;                    // Link réglé (0 : nouveau)
    char   m_linkName[64] = {};
    unsigned m_linkParams = 0;
};

} // namespace rvf
