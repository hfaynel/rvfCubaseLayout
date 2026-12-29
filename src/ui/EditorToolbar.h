#pragma once
// Barre d'outils des éditeurs du rvf Editor (MIDI, Hitpoints, PitchLab...), comme dans Cubase :
// posée de droite à gauche dans la barre du haut, boutons carrés à icône rangés en catégories
// encadrées. Chaque éditeur y ajoute ses groupes ; la barre dessine les cadres à la fin.
//
//   ui::EditorToolbar tb(right, y, h);
//   if (tb.Tool("##id", "#snap", on, "Tooltip", "S")) ...;   // icône Steinberg (#...) ou glyphe Lucide
//   tb.Place(w); ImGui::Combo(...);                          // n'importe quel widget de largeur w
//   tb.Group();                                              // ferme la catégorie (cadre)
//   right = tb.End();                                        // bord gauche de la barre
#include "imgui.h"
#include <functional>
#include <vector>

namespace rvf::ui {

// Glyphe (icône Lucide ou caractère) centré sur c d'après son dessin réel, et non sa ligne de texte
// (les icônes Lucide ne sont pas centrées dans la hauteur de ligne de la police)
void DrawGlyphCentered(ImDrawList* dl, ImVec2 c, ImU32 color, const char* utf8, float size = 0.f);

class EditorToolbar
{
public:
    EditorToolbar(float right, float y, float h);
    ~EditorToolbar();

    float H() const { return m_h; }
    // Taille des icônes de la barre : la même pour toutes, comme la Toolbar du projet (ToolbarView :
    // icônes 4 px plus grandes que le texte à 100 %, dessinées à 0,9 x cette taille)
    static float IconSize();
    static float IconScale();   // échelle des icônes externes (ExternalIcon), même rendu
    // Hauteur des boutons : celle de la Toolbar du projet (24 px à 100 %)
    static float ButtonSize();
    float Y() const { return m_y; }

    // Réserve w pixels à gauche de ce qui est posé et y place le curseur ImGui
    void Place(float w);

    // Bouton carré : icon = clé d'icône externe (« #snap ») ou glyphe UTF-8 (Lucide, ICON_...) ;
    // fallback = texte si la police externe manque. on = enfoncé (fond clair, ou onBg s'il est donné).
    // disabled : grisé, sans effet (le clic renvoie false, l'info-bulle reste).
    bool Tool(const char* id, const char* icon, bool on, const char* tip, const char* fallback = "?",
              ImU32 onBg = 0, bool disabled = false);

    // Même bouton, contenu dessiné par draw(dl, centre, encre)
    bool ToolCustom(const char* id, bool on, const char* tip, ImU32 onBg, bool disabled,
                    const std::function<void(ImDrawList*, ImVec2, ImU32)>& draw);

    void  Group();   // ferme la catégorie en cours (si elle contient quelque chose)
    float End();     // dessine les cadres ; renvoie le bord gauche (appelé par le destructeur sinon)

private:
    float m_x, m_y, m_h, m_groupRight;
    bool  m_ended = false;
    std::vector<std::pair<float, float>> m_groups;
};

} // namespace rvf::ui
