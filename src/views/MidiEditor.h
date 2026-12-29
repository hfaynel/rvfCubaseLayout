#pragma once
// Éditeur MIDI du rvf Editor (items MIDI), inspiré du Key Editor de Cubase : clavier à gauche,
// grille de notes (rangées des touches noires plus sombres, mesures / temps), règle, notes colorées
// selon la vélocité, lane Velocity en bas (barres modifiables à la souris, séparation réglable).
// Outils (barre du rvf Editor) : sélection (clic, cadre, déplacer, redimensionner), crayon, gomme,
// mute, grille (Snap + Q), transposition.
// REAPER reste le modèle : les notes sont lues et écrites par l'API MIDI (MIDI_GetNote / MIDI_SetNote...),
// toujours après la frame (deferred) et avec un point d'annulation.
#include "imgui.h"
#include "ui/EditorToolbar.h"

class MediaItem;        // REAPER
class MediaItem_Take;

namespace rvf::midied {

// Dessine l'éditeur dans le rectangle [a, b] (sous la barre du rvf Editor)
void Draw(MediaItem* item, MediaItem_Take* take, ImVec2 a, ImVec2 b);
void RequestFit();   // bouton Fit : recadrer temps et hauteurs
bool WantsFrames();
// Touche de chiffre (0..9) : outil de l'éditeur numéroté comme ceux de la vue projet. Appelé par le
// filtre des touches (main.cpp) quand la souris est sur l'éditeur MIDI. false : pas d'outil (2 = Range).
bool ToolKey(int digit);  // une écoute attend la fin du délai du double-clic : continuer à dessiner

// Barre d'outils, dans la barre du rvf Editor (barre générique des éditeurs, posée de droite à gauche)
void DrawToolbar(ui::EditorToolbar& tb);

} // namespace rvf::midied
