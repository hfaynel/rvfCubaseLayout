#pragma once
// Toolbar du projet façon Cubase, dockée en haut : annuler / rétablir, indicateurs Mute / Solo,
// automation globale (Read / Write), Snap et valeur de grille (Q), et à droite les fenêtres de
// rvfCubaseLayout (Left Zone, rvf Editor, MixConsole, Transport, Audio Connections, Settings).
// Tout pilote REAPER (actions, grille du projet, override d'automation).
#include "platform/DockWindow.h"

#include <cstdint>

namespace rvf {

class ToolbarView : public View
{
public:
    const char* Title() const override { return "rvf Toolbar"; }
    const char* Ident() const override { return "rvfStudio_Toolbar"; }
    float Padding() const override { return 0.f; }
    int   PreferredDockSide() const override { return 2; }   // en haut
    bool  NeedsRender() override;
    void  Draw(float scale) override;

private:
    uint64_t Signature() const;
    uint64_t m_lastSig = 0;
    // Bloc du milieu (M ... palette), centré : largeur mesurée à l'image précédente ; si elle change, une
    // image de plus pour le recentrer
    float    m_centerW = 0.f;
    bool     m_relayout = false;
};

} // namespace rvf
