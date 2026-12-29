#pragma once
// Fenêtre « Side-Chain Routing » façon Cubase : sources de la side-chain d'un plugin (une ligne par
// source : activation, nom, type d'envoi, niveau, aller à la piste, supprimer) et « Add Side-Chain
// Source » (liste des pistes avec recherche). Routage fait par core/SideChain.
#include "platform/DockWindow.h"

#include <string>

class MediaTrack;   // REAPER

namespace rvf {

namespace sidechainview {
void Open(MediaTrack* tr, int fx);
void Shutdown();   // à la fermeture de l'extension
}

class SideChainView : public View
{
public:
    const char* Title() const override { return "Side-Chain Routing"; }
    const char* Ident() const override { return "rvfStudio_SideChain"; }
    bool  IsStandalone() const override { return true; }
    void  DefaultSize(int* w, int* h) const override { *w = 600; *h = 340; }
    float Padding() const override { return 0.f; }
    bool  NeedsRender() override;
    bool  IsAnimating() const override { return true; }   // signal envoyé (vu-mètre)
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }   // Échap = fermer
    void  Draw(float scale) override;

    void Target(MediaTrack* tr, int fx);

private:
    void SourceList(MediaTrack* tr, int fx);

    std::string m_trackGuid, m_fxGuid;
    char m_search[64] = {};
    int  m_lastState = -1;
    int   m_lastRouting = -1;   // sidechain::RoutingStamp au dernier dessin
    bool m_levelDragged = false;
    int  m_editRecv = -1;          // niveau en cours de saisie (index de réception)
    char m_editBuf[32] = {};
};

} // namespace rvf
