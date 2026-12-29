#pragma once
// Fenêtre Automation Shapes : bibliothèque de formes d'automation.
// Fenêtre indépendante (jamais dockée, ne se ferme pas en perdant le focus : on y prendra les formes
// pour les glisser sur une lane), ouverte / fermée par le bouton de la Toolbar ou l'action
// RVF_STUDIO_SHAPES. Recherche multi-mots, pastilles de catégories, grille de vignettes ; clic droit
// sur une forme : Rename, Duplicate, Delete, Show in Explorer.
#include "platform/DockWindow.h"

#include <map>
#include <string>

namespace rvf {

namespace shapes { struct Shape; }

class ShapesView : public View
{
public:
    const char* Title() const override { return "Automation Shapes"; }
    const char* Ident() const override { return "rvfStudio_Shapes"; }
    bool        IsStandalone() const override { return true; }   // flottante, jamais dockée
    void        DefaultSize(int* w, int* h) const override { *w = 320; *h = 640; }
    void        OnOpen() override;
    bool        IsAnimating() const override;   // pendant un glisser : suit la souris
    void        Draw(float scale) override;

    const std::string& Selected() const { return m_selId; }   // id de la forme sélectionnée

private:
    void Chips(float w);
    bool Visible(const shapes::Shape& s) const;
    void Tile(const shapes::Shape& s, float w, float h);
    void ContextMenu();
    void HandleDrag();   // glisser vers une lane d'automation (phase 2)
    void ItemPanel(float w);   // réglages de l'automation item sélectionné (phase 5)
    void SaveBar(float w);     // « Save to Shapes » : nom et catégorie, sans boîte de dialogue

    char m_filter[128] = {};
    std::map<std::string, bool> m_catOff;   // catégories masquées (pastille éteinte)
    std::string m_selId;
    std::string m_menuId;                   // forme du menu clic droit
    char m_rename[128] = {};
    bool m_renameOpen = false, m_deleteOpen = false;
    std::string m_status;                   // message en bas (erreur d'écriture...)
    float m_panelH = 0.f;                   // hauteur du bas de la fenêtre (panneau + zone), image précédente
    bool  m_panelOpen = true;
    int   m_saveMode = 0;                   // 1 = item sélectionné, 2 = points sélectionnés
    char  m_saveName[128] = {}, m_saveCat[64] = {};
};

} // namespace rvf
