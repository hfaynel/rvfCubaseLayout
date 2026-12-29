#pragma once
// Fenêtre « Delay Compensation » : latence de chaque plugin du projet, seuil, et l'interrupteur
// Constrain Delay Compensation façon Cubase (core/DelayComp). Fenêtre indépendante, au-dessus de REAPER.
#include "platform/DockWindow.h"
#include "core/DelayComp.h"

#include <vector>

namespace rvf {

namespace dcompview {
void Toggle();       // bouton de la Toolbar, action
bool IsOpen();
void Shutdown();     // à la fermeture de l'extension
}

class DelayCompView : public View
{
public:
    const char* Title() const override { return "Delay Compensation"; }
    const char* Ident() const override { return "rvfStudio_DelayComp"; }
    bool  IsStandalone() const override { return true; }
    bool  RestoreAtStartup() const override { return false; }   // jamais rouverte au lancement
    void  DefaultSize(int* w, int* h) const override { *w = 720; *h = 520; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }
    bool  NeedsRender() override;
    void  Draw(float scale) override;

private:
    std::vector<dcomp::FxInfo> m_list;
    double m_lastScan = -1.0;
    bool   m_showAll = false;
    float  m_threshold = 0.f;
    bool   m_editing = false;
};

} // namespace rvf
