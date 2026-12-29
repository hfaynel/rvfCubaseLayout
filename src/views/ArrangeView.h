#pragma once
// Vue Pistes + Timeline façon Cubase, posée par-dessus la TCP, la règle et l'arrange de REAPER.
// REAPER reste le modèle (pistes, items, enveloppes, marqueurs) et le moteur ; la plage de temps
// affichée est partagée avec REAPER (GetSet_ArrangeView2), le défilement vertical est le nôtre.
#include "platform/DockWindow.h"
#include "views/TrackHeaders.h"
#include "views/TrackLayout.h"
#include "views/PeaksCache.h"
#include "views/TempoMap.h"
#include "imgui.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rvf {

class ArrangeView : public View
{
public:
    ArrangeView();
    const char* Title() const override { return "rvf Arrange"; }
    const char* Ident() const override { return "rvfStudio_Arrange"; }
    bool  IsOverlay() const override { return true; }
    bool  OverlayRect(RECT* out) const override;
    float Padding() const override { return 0.f; }
    void  OnOpen() override;
    void  OnClose() override;
    bool  IsAnimating() const override;
    bool  NeedsRender() override;
    bool  PassThrough(POINT pt) const override;
    HCURSOR CustomCursor(POINT pt) const override;
    bool  WantsKey(int vk) const override;
    HWND  MouseWheelTarget(POINT pt) const override;
    const std::vector<RECT>* Holes() const override { return &m_holes; }
    const std::vector<RECT>* Solids() const override { return &m_solids; }
    void  Draw(float scale) override;

    // Plage de temps affichée : x = x0 + (t - start) * pps
    struct TimeView
    {
        double start = 0.0, pps = 100.0;
        float  x0 = 0.f;
        float  X(double t) const { return x0 + (float)((t - start) * pps); }
        double T(float x) const  { return start + (x - x0) / pps; }
    };

private:
    void SyncFolderVisibility();   // dossiers repliés : enfants masqués (pas « tiny » de REAPER)
    // Zones de la fenêtre (coordonnées clientes = coordonnées ImGui), recopiées des fenêtres
    // natives de REAPER que nous recouvrons : TCP (liste), règle, arrange (timeline).
    struct Geometry
    {
        float listX0, listX1, listY0, listY1;   // TCP
        float tlX0, tlX1, lanesTop, lanesBottom; // zone cliente de l'arrange
        float awX1, awY1;                       // fenêtre de l'arrange (avec barres de défilement)
        float rulerX0, rulerX1, rulerY0, rulerH; // règle (rulerH = bas de la règle)
        float width, height;
    };

    TimeView ReadReaperView(float x0) const;

    void DrawRuler(const Geometry& g, const TimeView& tv);
    void DrawGrid(const Geometry& g, const TimeView& tv);
    void DrawTrackLane(const Geometry& g, const TimeView& tv, const TrackRow& r, float y);
    void DrawFolderSummary(const TimeView& tv, const TrackRow& r, float y, float x0, float x1);
    void DrawItems(const TimeView& tv, MediaTrack* tr, float y, float h, float x0, float x1);
    void DrawEnvelopeLane(const TimeView& tv, TrackEnvelope* env, float y, float h, float x0, float x1);
    void DrawCursors(const Geometry& g, const TimeView& tv);
    void DrawScrollbars(const Geometry& g);
    void DrawMarquee(const Geometry& g, const TimeView& tv);
    void MarqueeAnchor(const Geometry& g, const TimeView& tv);
    void MarqueeSelect(const Geometry& g, const TimeView& tv);
    void DrawItemVolumeIcon(MediaItem* item, ImU32 body, ImU32 ink, float x, float bottom);
    void DrawItemVolumePopup(const Geometry& g);
    // Enveloppe de volume de la prise (Cubase : courbe de volume de l'event, outil Draw)
    void DrawTakeEnvelope(MediaItem* item, MediaItem_Take* take, float ix0, float ix1, float top, float bottom, float x0, float x1);
    void HandleTakeEnvMouse();
    void DrawSignatureLane(const TimeView& tv, float y, float h, float x0, float x1);

    TrackHeaders          m_headers;
    PeaksCache            m_peaks;
    unsigned long         m_youngTick = 0;   // dernier redessin pour les formes d'onde récentes (HasYoung)
    std::vector<TrackRow> m_rows;
    std::vector<RECT>     m_holes;
    std::vector<MediaTrack*> m_minTried;   // pistes déjà remontées à la hauteur minimale
    // SyncFolderVisibility : empreinte des entrées numériques (pistes, dossiers, affichage) du dernier
    // passage complet, heure de ce passage, et fenêtre de relecture forcée après un clic
    uint64_t              m_folderSig = 0;
    unsigned long         m_folderTick = 0;
    double                m_folderForceUntil = 0.0;
    // Items dont REAPER garde une place périmée (I_LASTY / I_LASTH) : hauteur de piste pour laquelle on a
    // déjà fait repeindre l'arrange (une seule fois par item et par hauteur : pas de boucle)
    // Items à la place périmée déjà repeints : hauteur de piste et nombre d'essais à cette hauteur
    struct StaleTry { int h = -1; int tries = 0; };
    std::unordered_map<MediaItem*, StaleTry> m_staleFixed;
    DWORD                 m_staleLastTick = 0;   // dernier repeint (essais espacés)
    bool                  m_staleRepaintPosted = false;
    // Défilement automatique pendant un glisser de pistes (pixels en attente, fraction d'image)
    float                 m_dragScrollAcc = 0.f;
    float                 m_uiS = 1.f;   // ui::S() de la dernière image (rappels hors du contexte ImGui)
    void DragTracksAutoScroll(const Geometry& g);
    std::vector<MediaTrack*> m_compactTried;   // dossiers « petits » déjà repassés en ouvert (une tentative)
    bool                  m_masterFixTried = false;   // hauteur de la master figée (pistes épinglées) : une tentative
    // Glisser d'une forme (fenêtre Automation Shapes) : lanes visibles de l'image, fantôme du dépôt
    struct LaneHit { TrackEnvelope* env; float y0, y1; };
    std::vector<LaneHit>  m_laneHits;
    bool                  m_ghostOn = false;
    RECT                  m_ghostRect{};
    void DragShapeGhost(const Geometry& g, const TimeView& tv);
    // Automation items (phase 3a) : barre de titre à nous en haut de chaque item (zone pleine au milieu
    // du trou de la lane), le corps reste dessiné et édité par REAPER
    struct AiItem { double pos = 0.0, len = 0.0; int pool = 0; bool loop = false; std::string name, shapeId; };   // shapeId : forme de la bibliothèque reconnue
    struct AiCache { int psc = -1; std::vector<AiItem> items; };
    std::unordered_map<TrackEnvelope*, AiCache> m_aiCache;   // par lane, relu quand le projet change
    struct PoolInfo { int count = 0; int letter = 0; };
    std::unordered_map<int, PoolInfo> m_pools;               // id de pool -> copies dans le projet, lettre
    int                   m_poolPsc = -1;
    std::vector<RECT>     m_aiBars;                          // barres de l'image (zones pleines)
    bool                  m_popupSolids = false;             // menus / fader / fantôme posés sur les trous
    void DrawAutoItemBars(const TimeView& tv, TrackEnvelope* env, float ly, float lh, float hy0, float hy1, float x0, float x1);
    // Poignées des automation items (phase 4) : barres et items sélectionnés de l'image, zones de souris
    struct AiHit
    {
        TrackEnvelope* env = nullptr;
        int    idx = 0, pool = 0;
        double pos = 0.0, len = 0.0;
        float  x0 = 0, x1 = 0, ly = 0, lh = 0, by0 = 0, by1 = 0, clipTop = 0, clipBottom = 0;
        bool   sel = false;
        ImVec4 badge{};   // zone du badge du pool (z = 0 : pas de badge)
    };
    std::vector<AiHit>    m_aiHits;
    struct AiZone { ImVec4 r; int cursor; };   // cursor : 0 flèche, 1 déplacer, 2 E-O, 3 N-S, 4 diagonale, 5 main
    std::vector<AiZone>   m_aiZones;           // la souris y arrive chez nous (PassThrough), curseur propre
    struct AiDrag
    {
        int mode = 0;           // 1 déplacer, 2 bord gauche, 3 bord droit, 4 amplitude, 5 ligne de base, 6 coin
        TrackEnvelope* env = nullptr;
        int pool = 0;
        double pos0 = 0, len0 = 0, rate0 = 1, offs0 = 0, amp0 = 1, base0 = 0.5, srcQN = 0;
        double curPos = 0, newPos = 0, newLen = 0;
        float mx0 = 0, my0 = 0, lh = 1, barY0 = 0, barY1 = 0;
        bool ctrl = false, alt = false, moved = false;
        std::string label;
        ImVec2 labelAt{};
    };
    AiDrag                m_aiDrag;
    void HandleAutoItems(const Geometry& g, const TimeView& tv);
    void AutoItemMenu(const AiHit& h);
    bool                  m_drawHoled = true;   // dessiner sous les trous (règle, lanes) : seulement si un menu y est posé
    std::vector<RECT>     m_solids;  // menus ouverts, gardés visibles par-dessus les trous   // lanes d'automation : dessinées et éditées par REAPER lui-même
    Geometry              m_geo{};             // dernière géométrie (pour PassThrough)
    bool                  m_geoValid = false;
    bool                  m_marquee = false;   // sélection au rectangle (clic droit glissé) en cours
    ImVec2                m_marqueeStart{}, m_marqueeEnd{};   // écran ; le départ suit le défilement (MarqueeAnchor)
    ImVec2                m_marqueePress{};    // point cliqué, fixe (seuil de déplacement)
    bool                  m_marqueeMoved = false;    // seuil franchi : c'est un rectangle, plus un clic
    bool                  m_marqueePinned = false;   // départ dans les pistes épinglées (ne défilent pas)
    double                m_marqueeT = 0.0;          // départ en temps, et en piste + décalage vertical
    MediaTrack*           m_marqueeTr = nullptr;     // (comparé seulement, jamais déréférencé)
    float                 m_marqueeDy = 0.f;
    std::vector<MediaItem*> m_marqueeSel;      // sélection façon Cubase, réappliquée après celle de REAPER
    bool                  m_marqueeAdd = false;
    int                   m_marqueeApply = 0;  // images restantes où la réappliquer
    double                m_animUntil = 0.0;
    float                 m_pinEnd = 0.f;      // hauteur de la zone des pistes épinglées (0 = aucune)
    float                 m_pinSep = 0.f;      // séparateur de REAPER sous les épinglées (dernière valeur plausible)
    float                 m_clipTop = 0.f, m_clipBottom = 0.f;   // zone de lanes en cours de dessin (trous)

    // Volume d'item (icône en bas à gauche des items, comme Cubase) : clic = mini-fader vertical
    struct VolIcon { ImVec2 a, b; MediaItem* item; };
    std::vector<VolIcon>  m_volIcons;          // icônes dessinées (zones non transparentes à la souris)
    MediaItem*            m_volItem = nullptr; // item dont le fader est ouvert
    ImVec2                m_volPos{}, m_volSize{};
    bool                  m_volPrevDown = false;
    MediaItem*            m_hoverItem = nullptr;
    // Enveloppes de volume des items : points dessinés et zones de l'outil Draw (refaits à chaque frame)
    struct EnvPt { ImVec2 p; MediaItem* item; int idx; float ix0, ix1, et, eb; };
    struct EnvSeg { ImVec2 a, b; MediaItem* item; int ia, ib; float ix0, ix1, et, eb; };   // ia / ib : -1 = prolongement
    std::vector<EnvSeg>   m_envSegs;
    struct EnvSel { MediaItem* item = nullptr; int idx = -1; double t = 0.0; };   // t : temps du point (repère sûr)
    EnvSel                m_envSel;        // point sélectionné (Suppr l'efface)
    bool SegmentHit(const EnvSeg& g, ImVec2 m) const;
    struct DrawZone { ImVec2 a, b; MediaItem* item; float ix0, ix1, et, eb; };
    std::vector<EnvPt>    m_envPts;
    std::vector<DrawZone> m_drawZones;
    struct EnvDrag
    {
        int mode = 0;                        // 1 = dessin (Draw), 2 = point déplacé, 3 = segment
        MediaItem* item = nullptr;
        int idx = -1, idxB = -1;
        double lastT = 0.0, t0 = 0.0, t1 = 0.0, nA = 0.0, nB = 0.0;
        float lastX = 0.f, startY = 0.f, ix0 = 0, ix1 = 0, et = 0, eb = 0;
    };
    EnvDrag               m_envDrag;
    std::vector<ImVec4>   m_zones;       // autres contrôles posés sur la timeline (drapeaux de signature)
    // Barres de défilement : dessinées et pilotées par nous (celles de REAPER, dessous, n'ont pas la
    // même géométrie : boutons de zoom au bout) ; glisser du curseur avec son point de prise
    int                   m_sbDrag = -1;   // SB_VERT / SB_HORZ en cours de glisser, -1 sinon
    float                 m_sbGrab = 0.f;  // décalage souris / début du curseur au clic
    tempo::Signature      m_sigEdit;     // drapeau cliqué
    // Points de tempo de la lane « Tempo map » (laissée à REAPER) : x, haut, bas, index du marqueur ;
    // un double-clic dessus ouvre notre éditeur (BPM, forme)
    std::vector<ImVec4>   m_tempoPts;
    int                   m_tempoEdit = -1;
    bool                  m_tempoOpen = false;
    ImVec2                m_tempoAt{};
    std::vector<ImVec4>   m_popupZones;  // menus ouverts : ils doivent recevoir la souris même au-dessus de l'arrange
    uint64_t              m_lastSig = 0;
};

} // namespace rvf
