#pragma once
// Channel façon Cubase : bande verticale avec inserts, sends, boutons, pan et gros fader.
#include "views/FxChainUI.h"

#include <utility>
#include <vector>

namespace rvf {

class ChannelPane
{
public:
    ChannelPane();
    void Draw(MediaTrack* tr);
    bool IsAnimating() const { return m_meterActive; }

    // Morceaux réutilisés par les tranches de la MixConsole (même rendu que le Channel)
    void DrawTitle(MediaTrack* tr);                          // bandeau nom (double-clic = renommer)
    void DrawStateButtons(MediaTrack* tr, bool automation);  // [M S] [● spk] (+ [R W])
    void DrawAutomationButtons(MediaTrack* tr);              // [R W]
    void DrawPan(MediaTrack* tr);                            // pan selon le mode (clic droit = mode)
    void DrawPhase(MediaTrack* tr);                          // bouton Phase 0° / 180°
    // reserveBottom : place laissée sous les lectures (px) ; le fader prend le reste
    void DrawFaderArea(MediaTrack* tr, float reserveBottom = 0.f);
    FxChainUI& Fx() { return m_fx; }

private:
    void Load();
    void Save();

    FxChainUI   m_fx;
    bool        m_open[3]   = { true, true, true };   // inserts, sends, pre
    float       m_height[2] = { 8.5f * 21.f, 4.5f * 21.f };   // à 100 % : ~8 inserts et 4 sends visibles
                                                          // (le reste défile ; double-clic poignée = tout)
    bool        m_meterActive = false;
    MediaTrack* m_peakTrack = nullptr;
    float       m_peakDb = -150.f;              // crête maintenue (clic pour remettre à zéro)
    static constexpr int kMaxMeterCh = 64;
    float       m_hold[kMaxMeterCh] = {};       // crêtes du vu-mètre par canal (retombent après 1,5 s)
    double      m_holdTime[kMaxMeterCh] = {};
    // Saisie du volume au clavier (double-clic sur la lecture sous le fader)
    MediaTrack* m_volEdit = nullptr;
    bool        m_volFocus = false;
    char        m_volBuf[32] = {};
    // Q-Link pendant un glisser (volume, pan...) : valeurs de départ des pistes liées et de la piste touchée
    struct LinkDrag
    {
        bool   active = false;
        double ref = 0.0;
        std::vector<std::pair<MediaTrack*, double>> start;
    };
    LinkDrag    m_linkVol, m_linkPan, m_linkWidth, m_linkPanL, m_linkPanR;
};

} // namespace rvf
