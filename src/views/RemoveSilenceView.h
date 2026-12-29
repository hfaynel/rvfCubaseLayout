#pragma once
// Réglages de Remove Silence (clic droit sur son icône de la Toolbar) : petite boîte flottante sous
// l'icône, comme la palette. Seuil, silence et son minimum, pre / post-roll, fondus ; aperçu des zones
// gardées sur le premier item audio sélectionné ; Apply. Réglages mémorisés à chaque changement.
#include "platform/DockWindow.h"
#include "core/RemoveSilence.h"

#include <vector>

namespace rvf {

namespace rmsilview {
void Toggle(RECT button);   // ouvre la boîte sous ce rectangle (écran), ou la ferme
void OpenAtMouse();         // action « settings » : sous la souris
bool IsOpen();
void Shutdown();
}

class RemoveSilenceView : public View
{
public:
    const char* Title() const override { return "Remove Silence"; }
    const char* Ident() const override { return "rvfStudio_RemoveSilence"; }
    float Padding() const override { return 10.f; }
    bool  IsFloatingPopup() const override { return true; }
    bool  PopupRect(RECT* out) const override { *out = m_rect; return true; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }
    bool  NeedsRender() override;
    void  Draw(float scale) override;

    void Place(RECT rect) { m_rect = rect; }

private:
    void Preview(float w, float h);
    void FitHeight(float contentBottom);

    RECT m_rect{};
    rmsil::Settings m_set = rmsil::Load();
    // Aperçu : enveloppe du premier item audio sélectionné, relue quand le projet change
    MediaItem*          m_item = nullptr;
    int                 m_stateCount = -1;
    double              m_len = 0.0;
    std::vector<float>  m_env;
    float               m_lastH = 0.f;
};

} // namespace rvf
