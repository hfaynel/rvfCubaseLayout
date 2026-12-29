#pragma once
// Fenêtre « Auto Fades » façon Cubase : fondus automatiques des nouveaux items (édition, import,
// enregistrement), longueur et forme des fondus, auto-crossfades, crossfade à la découpe (longueur,
// position, forme). Chaque contrôle pilote un réglage de REAPER (préférences « deffadelen »,
// « deffadeshape », « defsplitxfadelen », « defxfadeshape » et actions à bascule d'Options / Item) :
// réglages globaux de REAPER, pas par projet comme dans Cubase.
#include "platform/DockWindow.h"

namespace rvf {

namespace autofades {
void Toggle();       // action
bool IsOpen();
void Shutdown();     // à la fermeture de l'extension
}

class AutoFadesView : public View
{
public:
    const char* Title() const override { return "Auto Fades"; }
    const char* Ident() const override { return "rvfStudio_AutoFades"; }
    bool  IsStandalone() const override { return true; }
    bool  RestoreAtStartup() const override { return false; }
    void  DefaultSize(int* w, int* h) const override { *w = 640; *h = 640; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }
    bool  NeedsRender() override;
    void  Draw(float scale) override;

private:
    uint64_t m_lastSig = 0;
    float    m_fadeMs = 0.f, m_splitMs = 0.f;   // valeurs affichées (pendant un glisser)
    bool     m_editFade = false, m_editSplit = false;
};

} // namespace rvf
