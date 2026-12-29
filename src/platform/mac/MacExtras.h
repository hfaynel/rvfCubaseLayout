#pragma once
// macOS seulement : services système sans équivalent dans SWELL, utilisés par le code commun sous #ifndef _WIN32.
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace rvf::mac {

// Lance un programme (chemin complet puis arguments, en UTF-8) et attend sa fin ; tick appelé toutes les 200 ms,
// qui renvoie false pour l'arrêter. Code de sortie, -1 si le programme n'a pas démarré.
int RunProcess(const std::vector<std::string>& args, const std::function<bool()>& tick = {});

// Curseur depuis un glyphe d'une police en mémoire : blanc, contour noir. Taille en points ; hx, hy (0..1) : point actif
// depuis le coin haut gauche. nullptr sans le glyphe. À rendre par FreeCursor.
HCURSOR GlyphCursor(const void* font, size_t fontSize, unsigned cp, int size, float hx, float hy);
void    FreeCursor(HCURSOR c);

// Pipette du système (loupe, sans permission « Enregistrement de l'écran »). done est appelé plus tard sur le fil
// principal ; ok = false si l'utilisateur annule.
void SampleScreenColor(std::function<void(bool ok, int r, int g, int b)> done);

// Montre un fichier dans le Finder
void RevealInFinder(const std::string& path);

} // namespace rvf::mac
