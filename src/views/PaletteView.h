#pragma once
// Palette de couleurs (portage du script rvf_ColorPalette.lua) : boîte flottante ouverte sous le
// bouton palette de la Toolbar. Glisser une couleur sur une piste (liste, MixConsole) ou un item ;
// clic = pistes sélectionnées, Ctrl+clic = items sélectionnés, Alt au dépôt sur une piste = ses items
// aussi. Palettes de 16 couleurs modifiables (clic droit), Default les remet d'origine. Couleur libre
// (roue, pipette sur tout l'écran), Spread / Random.
// Réglages dans la section ExtState « rvf_ColorPalette » (celle du script).
#include "platform/DockWindow.h"
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf {

namespace palette {
void Toggle(RECT button);   // ouvre la boîte sous ce rectangle (écran), ou la ferme
bool IsOpen();
void Shutdown();
}

struct PaletteColor
{
    int r = 0, g = 0, b = 0;
    std::string name;
    bool isDefault = false;   // « Default color » : remet la couleur par défaut
};

class PaletteView : public View
{
public:
    PaletteView();
    const char* Title() const override { return "rvf Color Palette"; }
    const char* Ident() const override { return "rvfStudio_Palette"; }
    float Padding() const override { return 8.f; }
    bool  IsFloatingPopup() const override { return true; }
    bool  PopupRect(RECT* out) const override { *out = m_rect; return true; }
    bool  WantsAllKeys() const override { return true; }
    bool  IsAnimating() const override { return m_drag || m_eyedrop; }
    void  Draw(float scale) override;

    void Place(RECT rect) { m_rect = rect; }

private:
    void Save() const;
    void Swatch(const char* id, PaletteColor& c, int editIdx);
    void Grid(std::vector<PaletteColor>& colors, const char* prefix);
    void Apply(bool items, std::vector<void*> objs, const PaletteColor& c, bool withItems);
    void HandleDrag();
    void HandleEyedrop();
    void FitHeight(float contentBottom);

    RECT m_rect{};
    int  m_pal = 0;
    bool m_shades = true;
    int  m_size = 26;   // pastilles (px à 100 %)
    bool m_wheel = false;
    PaletteColor m_pick;
    bool m_drag = false;
    PaletteColor m_dragColor;
    bool m_dragged = false;
    bool m_eyedrop = false;
#ifdef _WIN32   // macOS : pipette du système
    bool m_eyeWait = false;
    int  m_eye[3] = { 0, 0, 0 };
#endif
    bool m_wheelDirty = false;
    std::string m_status, m_target;
    int  m_editIdx = -1;               // case de la palette en cours de modification (clic droit)
    bool m_editDirty = false;
    float m_lastH = 0.f;
};

} // namespace rvf
