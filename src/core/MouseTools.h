#pragma once
// Outils de la souris façon Cubase (Object Selection, Range, Split, Glue, Erase, Zoom, Mute, Draw).
// REAPER n'a pas d'outils : on change ses « mouse modifiers » (clic / glisser sans touche sur un
// item et dans le vide d'une piste). Les réglages de l'utilisateur sont mémorisés en quittant
// Object Selection et rétablis en y revenant (aussi au prochain lancement : ExtState).
// Les clics des outils Split, Glue, Erase, Zoom et Mute lancent nos actions « ... at mouse ».

#include <windows.h>

namespace rvf::tools {

enum Tool { Object, Range, Split, Glue, Erase, Zoom, Mute, Draw, Count };

struct ToolInfo
{
    const char* id;        // suffixe des actions : RVF_STUDIO_TOOL_<id>
    const char* name;      // libellé (anglais)
    const char* icon;      // icône de la toolbar
    const char* fallback;  // texte si l'icône manque
    const char* tip;       // info-bulle
};
const ToolInfo& Info(Tool t);

Tool Current();
void Set(Tool t);   // hors du dessin ImGui (action, deferred::Post...)

// Curseurs des outils au-dessus des pistes (icône Cubase de l'outil) : à appeler une fois au démarrage
void InstallCursors();
// Au lancement de REAPER : toujours Object Selection (1). Si la session précédente s'est fermée sur un
// autre outil, ses réglages de souris sont encore dans REAPER : on rend ceux de l'utilisateur.
void ResetAtStartup();
// Double-clic sur un item : « Edit item » à la place du geste d'origine de REAPER tant que on est vrai, puis
// réglage d'avant rendu. Une action choisie par l'utilisateur dans les mouse modifiers n'est jamais remplacée.
void SyncDoubleClick(bool on);
HCURSOR ToolCursor(Tool t);   // curseur de l'outil (icône Cubase, sinon curseur standard)
void ShutdownCursors();   // déchargement : curseurs libérés, mouse modifiers de l'utilisateur rendus, outil Object

// Actions lancées par les mouse modifiers : agissent sous la souris
void SplitAtMouse();
// Touche S (et Alt+X) : coupe seulement l'item sous la souris, à la position de la souris (grille si
// le magnétisme est actif) ; seule la partie gauche reste sélectionnée. Souris hors de l'arrange ou
// sans item dessous : rien.
void SplitHoveredAtMouse();
void GlueAtMouse();
void EraseAtMouse();
void ZoomAtMouse(bool in);
void MuteAtMouse();

// Diagnostic : ce que REAPER et nous voyons sous la souris (piste, items, fenêtre, mouse modifiers),
// dans la console de REAPER et ajouté à rvfCubaseLayout_diag.txt (dossier de ressources)

} // namespace rvf::tools
