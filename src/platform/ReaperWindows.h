#pragma once
// Accès aux fenêtres natives de REAPER dont la liste de pistes doit suivre la géométrie :
// l'arrange view et la TCP (panneau de contrôle des pistes).
#include <windows.h>
#include <functional>

namespace rvf::rw {

HWND Arrange();   // vue d'arrangement (zone des pistes)
HWND Tcp();       // panneau de contrôle des pistes natif (peut être introuvable selon le thème)
HWND Ruler();     // règle de temps au-dessus de l'arrange

// Rectangle couvrant TCP + règle + arrange (barres de défilement comprises), en coordonnées
// clientes de la fenêtre principale : c'est là que se pose la vue Pistes + Timeline.
bool ArrangeAreaInMain(RECT* out);

// Ajoute (ou retire) WS_CLIPSIBLINGS aux fenêtres natives voisines (arrange, TCP, règle, barre
// d'outils, dockers...), pour qu'elles ne dessinent pas par-dessus notre vue. exclude = notre fenêtre.
// Peut être rappelée à chaque changement de disposition (les fenêtres déjà traitées sont ignorées).
void SetClipSiblings(bool on, HWND exclude = nullptr);
// Repeint toute la zone des pistes de REAPER, même sous notre vue : REAPER ne met à jour la place des
// items (I_LASTY / I_LASTH, qui sert à trouver l'item cliqué) qu'en les dessinant ; avec WS_CLIPSIBLINGS,
// la partie couverte par notre vue n'est jamais repeinte. On retire le découpage le temps d'un repeint,
// réduit à deux pixels à l'écran (pas de clignotement).
void RepaintArrangeUnclipped();

// Haut de la zone des pistes, en coordonnées écran : c'est la référence de I_TCPY.
// On prend la TCP si elle existe (ses lignes commencent exactement là), sinon l'arrange.
// Renvoie false si aucune des deux fenêtres n'est trouvée.
bool TrackAreaScreen(RECT* out, bool* fromTcp = nullptr);

// Appelle onChange dès que l'arrange, la TCP ou la règle changent de taille ou de position
// (sous-classement Win32), pour que notre vue suive sans attendre son timer.
void Watch(std::function<void()> onChange);
// Appelé quand REAPER repeint la règle ou l'arrange (curseur déplacé, défilement...) : permet de
// suivre au même moment au lieu d'attendre notre timer, souvent retardé quand REAPER est occupé
// (molette, contrôleur MIDI qui déplace le curseur)
// Curseur au-dessus de l'arrange : hook() renvoie true s'il a posé son propre curseur (outils)
void SetCursorHook(std::function<bool()> hook);
// Double-clic gauche dans l'arrange de REAPER (point écran) : true = pris par nous, REAPER ne le voit pas
void SetDblClickHook(std::function<bool(POINT)> hook);

void WatchPaint(std::function<void()> onPaint);
void Unwatch();

// Rectangles natifs en coordonnées écran : notre vue dessine exactement par-dessus.
struct NativeRects
{
    RECT tcp{}, ruler{}, arrangeWnd{}, arrangeClient{};   // arrangeWnd inclut les barres de défilement
    bool hasTcp = false, hasRuler = false, hasArrange = false;
};
bool GetNativeRects(NativeRects* out);

// État des barres de défilement natives de l'arrange (pour les redessiner à l'identique)
bool ArrangeScrollInfo(int bar /* SB_HORZ ou SB_VERT */, SCROLLINFO* out);
// Fait défiler l'arrange à cette position (unités de la barre de REAPER, bornées) : la barre de REAPER
// suit, puis l'arrange (message de position du curseur de la barre).
void SetArrangeScroll(int bar, int pos);

// Largeur de la zone cliente de l'arrange (référence de la plage de temps de REAPER)
int ArrangeClientWidth();

// Origine (coin haut-gauche de la zone cliente) d'une de nos fenêtres, en coordonnées écran.
POINT ClientOrigin(HWND host);

// Fait défiler les pistes comme la molette au-dessus de la TCP (delta en crans, + = vers le haut).
void ScrollTracks(float wheel, bool ctrl, bool shift, bool alt);

} // namespace rvf::rw
