#pragma once
// Fenêtre Settings : taille de l'interface, hauteurs (en-têtes, titres, champs) et couleurs du
// thème. Tout s'applique immédiatement à toutes les fenêtres rvfCubaseLayout et se mémorise.
#include "platform/DockWindow.h"
#include <string>

namespace rvf {

class SettingsView : public View
{
public:
    const char* Title() const override { return "rvf Settings"; }
    const char* Ident() const override { return "rvfStudio_Settings"; }
    bool        IsStandalone() const override { return true; }   // fenêtre flottante, jamais dockée
    void        Draw(float scale) override;

private:
    bool m_dirty = false;   // modifié, à sauvegarder une fois la souris relâchée
};

} // namespace rvf
