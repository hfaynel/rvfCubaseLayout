#pragma once
// Left Zone façon Cubase, dockée à gauche de REAPER :
//   [ Channel | Inspector ] [ pistes + timeline (ArrangeView, posée sur l'arrange) ]
// Chaque panneau s'affiche ou se masque indépendamment (actions REAPER dédiées).
#include "platform/DockWindow.h"
#include "views/ChannelPane.h"
#include "views/InspectorPane.h"
#include "views/VisibilityPane.h"

namespace rvf {

class LeftZoneView : public View
{
public:
    enum Pane { Channel, Inspector, PaneCount };

    LeftZoneView();
    const char* Title() const override { return "rvf Left Zone"; }
    const char* Ident() const override { return "rvfStudio_LeftZone"; }
    void  Draw(float scale) override;
    bool  IsAnimating() const override;
    bool  NeedsRender() override;
    float Padding() const override { return 0.f; }
    int   PreferredDockSide() const override { return 1; }   // à gauche, comme dans Cubase

    bool Shown(Pane p) const { return m_show[p]; }
    void SetShown(Pane p, bool v);
    int  ShownCount() const { return (int)m_show[0] + (int)m_show[1]; }

private:
    void Save();
    bool Splitter(const char* id, float* width, float sign, float height);
    void Tabs();   // onglets Inspector | Visibility (comme Cubase)

    ChannelPane   m_channel;
    InspectorPane m_inspector;
    VisibilityPane m_visibility;
    int           m_tab = 0;   // 0 = Inspector, 1 = Visibility
    bool          m_show[PaneCount] = { true, true };
    float         m_channelWidth   = 112.f;   // à 100 %
    unsigned      m_inspGen = 0;              // dernière bascule item <-> piste de l'Inspector vue
    int   m_routing = -1;   // sidechain::RoutingStamp au dernier dessin
    uint64_t      m_variSig = 0;              // VariAudio : analyse / sélection vues (redessin)
};

} // namespace rvf
