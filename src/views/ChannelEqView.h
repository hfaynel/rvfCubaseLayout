#pragma once
// Fenêtre « Channel EQ » façon Cubase (core/ChannelEq) : grande courbe avec les points des bandes à
// glisser, section PRE (HP, LP, Gain, Phase) et quatre bandes (on / off, gain, fréquence, Q), plus la
// vignette EQ en haut du Channel (clic = ouvrir la fenêtre pour cette piste). Comme Cubase, la fenêtre
// s'ouvre en flottant, coin haut-gauche sur la vignette, et se ferme quand la souris en sort.
#include "platform/DockWindow.h"
#include "core/ReaperApi.h"
#include "imgui.h"

#include <string>

namespace rvf {

namespace ceqview {
// Ouvre pour cette piste ; anchor (écran) : coin haut-gauche de la vignette, sinon sous la souris
void Open(MediaTrack* tr, const RECT* anchor = nullptr);
bool IsOpen();
void Shutdown();
// Vignette : courbe de l'EQ de la piste dans un rectangle de largeur w, hauteur h (curseur ImGui)
void DrawThumb(MediaTrack* tr, float w, float h);
// Section Pre du Channel (High-Cut, Low-Cut, Gain, Phase), comme celle de Cubase
void DrawPreSection(MediaTrack* tr);
}

class ChannelEqView : public View
{
public:
    const char* Title() const override { return "Channel EQ"; }
    const char* Ident() const override { return "rvfStudio_ChannelEq"; }
    bool  IsFloatingPopup() const override { return true; }
    bool  PopupRect(RECT* out) const override { *out = m_rect; return true; }
    bool  RestoreAtStartup() const override { return false; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }
    bool  IsAnimating() const override;
    bool  NeedsRender() override;
    POINT m_lastCursor{ -1, -1 };
    void  Draw(float scale) override;

    void SetTrack(MediaTrack* tr);
    void Place(RECT r) { m_rect = r; m_wasInside = false; }

private:
    MediaTrack* Track() const;
    void DrawGraph(MediaTrack* tr, ImVec2 a, ImVec2 b);
    void DrawPre(MediaTrack* tr, float w);
    void DrawBand(MediaTrack* tr, int band, float w);

    std::string m_guid;          // piste affichée (GUID)
    int   m_drag = -1;           // point de bande glissé dans la courbe
    int   m_field = -1;          // champ glissé (identifiant interne)
    bool  m_edited = false;      // un geste a modifié l'EQ : point d'annulation au relâchement
    RECT  m_rect{};              // position (écran) et taille à 100 %
    bool  m_wasInside = false;   // la souris est passée dans la fenêtre (fermeture quand elle en sort)
};

} // namespace rvf
