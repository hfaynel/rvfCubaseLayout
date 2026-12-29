#pragma once
#ifdef _WIN32
#include "platform/D3D.h"
#else
#include "platform/mac/Metal.h"   // macOS : rendu Metal, fenêtres SWELL
#endif
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ImGuiContext;

namespace rvf {

// Une « vue » rvfCubaseLayout : Inspector, Channel strip, liste de pistes...
// Elle ne sait rien de Win32 ni de D3D, elle dessine juste en ImGui.
class View
{
public:
    virtual ~View() = default;
    virtual const char* Title() const = 0;       // titre de l'onglet du docker
    virtual const char* Ident() const = 0;       // identifiant stable (position de dock mémorisée par REAPER)
    virtual void        Draw(float scale) = 0;   // appelée à chaque frame
    virtual bool        IsAnimating() const { return false; } // vu-mètres, etc. : force le rendu continu
    virtual bool        NeedsRender() { return false; }       // état externe changé (vue, projet...) : redessiner
    virtual float       Padding() const { return 6.f; }       // marge intérieure de la fenêtre (px à 100 %)
    virtual float       ScaleFactor() const { return 1.f; }   // taille propre à la vue (× taille de l'interface)
    virtual void        OnClose() {}                          // la fenêtre se ferme
    virtual int         PreferredDockSide() const { return -1; } // 1 = gauche (cf. DockGetPosition), -1 = aucun
    virtual void        OnOpen() {}                           // la fenêtre vient d'être créée
    virtual bool        RestoreAtStartup() const { return true; } // false : toujours fermée au lancement de REAPER

    // Mode « overlay » : au lieu d'être dockée, la fenêtre est un enfant de la fenêtre principale
    // de REAPER, posé sur le rectangle donné (coordonnées clientes de la fenêtre principale).
    virtual bool        IsOverlay() const { return false; }
    virtual bool        OverlayRect(RECT*) const { return false; }
    // Zone « transparente » à la souris : les clics/molette y traversent notre fenêtre et
    // arrivent à la fenêtre native de REAPER située dessous (pt en coordonnées clientes).
    virtual bool        PassThrough(POINT) const { return false; }
    // Curseur imposé par la vue à ce point (coordonnées clientes), nullptr = celui d'ImGui
    virtual HCURSOR     CustomCursor(POINT) const { return nullptr; }
    // Fenêtre native qui doit recevoir la molette et le bouton du milieu à ce point (coordonnées
    // clientes), nullptr = la vue les garde (ex. : zone des pistes -> arrange de REAPER)
    virtual HWND        MouseWheelTarget(POINT) const { return nullptr; }
    // Overlay : zones « trouées » (coordonnées clientes). La fenêtre n'y existe plus du tout :
    // REAPER, dessous, y est visible et reçoit la souris (lanes d'automation natives...).
    virtual const std::vector<RECT>* Holes() const { return nullptr; }
    // Zones gardées même au milieu d'un trou (menus ouverts par-dessus la règle ou une lane)
    virtual const std::vector<RECT>* Solids() const { return nullptr; }

    // Fenêtre flottante (sélecteur de plugins...) : petite fenêtre sans docker, au-dessus de
    // REAPER, posée sur PopupRect (coordonnées écran) ; fermée quand elle perd le focus.
    virtual bool        IsFloatingPopup() const { return false; }
    // Fenêtre indépendante, jamais dockée (Settings) : sa propre fenêtre au-dessus de REAPER, avec
    // titre, redimensionnable ; position et taille mémorisées (ExtState <Ident>_rect).
    virtual bool        IsStandalone() const { return false; }
    virtual void        DefaultSize(int* w, int* h) const { *w = 560; *h = 640; }   // fenêtre indépendante, à 100 %
    // Fenêtre indépendante qui reste devant nos vues : quand une fenêtre qui en contient une (docker
    // flottant du MixConsole...) passe au premier plan, celle-ci est remise devant elle, sans prendre
    // le focus
    virtual bool        StaysAboveViews() const { return false; }
    virtual bool        PopupRect(RECT*) const { return false; }
    // Toutes les touches pour la vue (pas seulement pendant une saisie) : Échap, flèches...
    virtual bool        WantsAllKeys() const { return false; }
    // Certaines touches seulement pour la vue (ex. Suppr dans l'éditeur MIDI), les autres restent
    // des raccourcis de REAPER. vk = code de touche virtuelle Windows.
    virtual bool        WantsKey(int /*vk*/) const { return false; }
    // Fermeture demandée par la vue, faite après la frame
    void RequestClose() { m_closeReq = true; }
    bool TakeCloseRequest() { const bool r = m_closeReq; m_closeReq = false; return r; }

    // Fenêtre hôte + demande de rendu immédiat (vues qui suivent d'autres fenêtres de REAPER)
    void Attach(HWND host, std::function<void()> renderNow, std::function<void()> renderIfNeeded = {})
    { m_host = host; m_renderNow = std::move(renderNow); m_renderIfNeeded = std::move(renderIfNeeded); }

    // Plein écran : la vue le demande (bouton), DockWindow sort la fenêtre du docker et l'étend à
    // l'écran où elle se trouve, puis l'y remet. Fait après la frame.
    void RequestFullscreen(bool on) { m_fullReq = on ? 1 : 2; }
    bool IsFullscreen() const { return m_fullscreen; }
    int  TakeFullscreenRequest() { const int r = m_fullReq; m_fullReq = 0; return r; }
    void SetFullscreenState(bool on) { m_fullscreen = on; }

protected:
    HWND                  m_host = nullptr;
    std::function<void()> m_renderNow;
    std::function<void()> m_renderIfNeeded;   // rendu seulement si la vue a changé (NeedsRender...)
    int                   m_fullReq = 0;
    bool                  m_closeReq = false;
    bool                  m_fullscreen = false;
};

// Fenêtre Win32 enregistrée dans le docker REAPER, rendue par D3D11 + Dear ImGui
// (macOS : fenêtre SWELL rendue par Metal, voir docs/MAC.md).
class DockWindow
{
public:
    explicit DockWindow(std::unique_ptr<View> view);
    ~DockWindow();

    bool Open();
    // persist=false à la fermeture de REAPER : on garde « ouverte » pour la prochaine session.
    void Close(bool persist = true);
    void SaveStandaloneRect();   // position d'une fenêtre autonome (ExtState <Ident>_rect)
    bool IsOpen() const { return m_hwnd != nullptr; }
    // Ouverte ET visible : la croix d'un docker flottant masque le docker sans fermer la fenêtre,
    // et un onglet en arrière-plan n'est pas visible non plus
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    HWND Hwnd() const   { return m_hwnd; }
    View& GetView()     { return *m_view; }

    // ImGui est-il en train de saisir du texte ? (sinon les raccourcis REAPER restent actifs)
    bool WantsTextInput() const;

    // Rendu immédiat (sans attendre le timer), protégé contre la ré-entrée
    void RenderNow();

    // Pour le hook clavier : la fenêtre (ou un enfant) contient-elle ce HWND ?
    bool Owns(HWND h) const { return m_hwnd && (h == m_hwnd || IsChild(m_hwnd, h)); }

    static void RegisterWindowClass(HINSTANCE inst);
    static void UnregisterWindowClass(HINSTANCE inst);
    static const std::vector<DockWindow*>& All() { return s_all; }

    // GPU perdu (pilote réinstallé ou plantée, veille, bureau à distance) : device D3D recréé et
    // ressources de toutes les fenêtres refaites, au lieu de fenêtres noires jusqu'au redémarrage
    static void RecoverDevice();

    // Mesure du coût du rendu (temps CPU de Render : dessin ImGui + envoi au GPU), depuis ResetStats
    struct Stats { unsigned frames = 0; double totalMs = 0.0, maxMs = 0.0; DWORD since = 0; };
    const Stats& GetStats() const { return m_stats; }
    void ResetStats() { m_stats = Stats{}; m_stats.since = GetTickCount(); }

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
#ifndef _WIN32
    static INT_PTR MacDlgProc(HWND, UINT, WPARAM, LPARAM);   // fenêtre SWELL (dialogue sans ressource)
    bool MacInput(UINT msg, WPARAM wp, LPARAM lp);            // messages SWELL -> ImGui
    void MacNewFrame();                                       // taille, temps, souris, curseur
    double m_macTime = 0.0;
    float  m_macBacking = 0.f;   // facteur Retina des polices chargées
#endif
    LRESULT HandleMessage(UINT, WPARAM, LPARAM);
    void Render(bool force);
    static void PaceAll();   // à chaque image de l'écran, tant qu'une vue est animée
    void ApplyScale(float scale);
    void ResyncLostInput();
    void UpdateOverlayPosition();
    void DestroyResources();

    std::unique_ptr<View> m_view;
    HWND           m_hwnd = nullptr;
    ImGuiContext*  m_ctx  = nullptr;
#ifdef _WIN32
    d3d::Surface   m_surface;
#else
    metal::Surface m_surface;
#endif
    float          m_scale = 0.f;
    unsigned       m_themeGen = 0;
    unsigned long long m_lastGeneration = 0;
    DWORD          m_lastInputTick  = 0;
    DWORD          m_lastRenderTick = 0;
    double         m_nextAnimMs = 0.0;   // prochaine image d'une animation, tant que la cadence de l'écran ne tourne pas
    double         m_lastDrawMs = 0.0;   // dernier dessin (temps précis)
    bool           m_closing = false;
    bool           m_fullscreen = false;   // hors du docker, à la taille de l'écran
    bool           m_wasIconic = false;    // REAPER était réduit (au retour : fenêtre plein écran remise devant)
    bool           m_fullscreenRestored = false;   // écran mémorisé déjà utilisé (une fois, à la réouverture)
    void           SetFullscreen(bool on);
    bool           m_inRender = false;
    bool           m_dx11 = false;        // backend ImGui DX11 initialisé (jamais arrêté deux fois)
    bool           m_loadNoted = false;
    bool           m_forceNext = false;   // redessiner au prochain tick (après des actions différées)   // pause pendant un chargement de projet déjà notée
    std::vector<RECT> m_holes;   // trous appliqués (SetWindowRgn)
    std::vector<RECT> m_solids;  // zones pleines appliquées par-dessus les trous
#ifdef _WIN32
    int            m_rgnW = -1, m_rgnH = -1;   // taille de la fenêtre lors de la dernière région
#endif
    void ApplyHoles();

    Stats          m_stats;
    static inline std::vector<DockWindow*> s_all;
    static inline int   s_renderDepth = 0;      // rendus en cours (> 1 : fenêtre ouverte pendant le dessin d'une autre)
    static inline bool  s_deviceLost = false;   // device D3D à recréer (dernière tentative ratée)
    static inline DWORD s_lastRecoverTry = 0;
    static inline HINSTANCE s_inst = nullptr;
};

} // namespace rvf
