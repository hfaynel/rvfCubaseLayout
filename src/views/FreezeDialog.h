#pragma once
// Fenêtre « Freeze Channel Options » façon Cubase : longueur de queue (Tail Size), puis gel de la
// piste (gel natif de REAPER, trk::Freeze). Fenêtre indépendante, au-dessus de REAPER.
#include "platform/DockWindow.h"

#include <string>

class MediaTrack;   // REAPER

namespace rvf {

namespace freezedialog {
void Open(MediaTrack* tr);
void Shutdown();   // à la fermeture de l'extension
}

class FreezeDialog : public View
{
public:
    const char* Title() const override { return "Freeze Channel Options"; }
    const char* Ident() const override { return "rvfStudio_FreezeOptions"; }
    bool  IsStandalone() const override { return true; }
    void  DefaultSize(int* w, int* h) const override { *w = 380; *h = 150; }
    float Padding() const override { return 0.f; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE || vk == VK_RETURN; }
    void  Draw(float scale) override;

    void Target(MediaTrack* tr);

private:
    std::string m_trackGuid;
    int m_tailSec = 0;
};

} // namespace rvf
