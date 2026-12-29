#pragma once
// Zone basse façon Cubase (« Lower Zone ») : éditeur d'échantillon de l'item audio ouvert, dans sa
// propre fenêtre (LowerZoneView), flottante ou dockée où l'on veut (REAPER mémorise sa place).
//
// Pourquoi pas sous l'arrange automatiquement : REAPER ne permet pas de changer la hauteur d'un
// docker par l'API (« dockheight » n'est lu que dans reaper.ini), et le docker du bas contient déjà
// le Transport (deux fenêtres d'un même docker deviennent des onglets).
#include "platform/DockWindow.h"
#include "imgui.h"
#include <cstdint>

class MediaItem;   // REAPER
class MediaItem_Take;

namespace rvf {

namespace lowerzone {

void       SetItem(MediaItem* item);   // item à éditer (audio ; sinon ignoré)
MediaItem* Item();                     // item édité (nullptr s'il a été supprimé)

// Inspecteur : il montre les sections de l'événement (Hitpoints...) quand on sélectionne ou clique un
// item (vue projet ou éditeur) ; il revient à la piste quand la sélection de pistes change ou
// qu'aucun item n'est plus sélectionné (PollInspectorContext, appelé par le timer).
void       SetWindowOpen(bool open);   // appelé par LowerZoneView
void       SetHost(HWND host);          // fenêtre de l'éditeur (fermée / masquée par REAPER : Inspector rendu à la piste)
void       FocusInspector();            // l'item de l'éditeur devient le contexte de l'inspecteur
void       FocusItem(MediaItem* item);  // l'inspecteur montre cet item
void       PollInspectorContext();      // suit la sélection items / pistes (timer)
void       ReleaseInspector();          // retour à la piste
MediaItem* InspectorItem();             // item à montrer dans l'inspecteur (nullptr = piste)
unsigned   InspectorGeneration();       // change quand l'inspecteur passe item <-> piste (redessin)
// --- Modules de l'éditeur = sections de l'Inspector de l'événement (comme Cubase) ---------------
// Chaque type d'item (audio, MIDI...) a ses propres sections, une seule ouverte à la fois, mémorisée
// par type. L'éditeur n'affiche et n'édite que ce qui appartient à la section ouverte : par exemple
// les hitpoints (traits, threshold, lane de vélocité, barre d'outils) seulement quand Hitpoints est
// ouverte. Pour un nouveau module : l'ajouter à Module, à kModuleNames (LowerZone.cpp), à la table
// des sections du type dans InspectorPane.cpp, puis tester ModuleActive(...) dans l'éditeur.
enum class ItemKind { Audio, Midi, Count };
enum class Module { None, Definition, AudioWarp, Hitpoints, Ranges, Process, VariAudio };   // ordre = kModuleNames
ItemKind   KindOf(MediaItem_Take* take);            // MIDI ou audio
Module     OpenModule(ItemKind kind);               // section ouverte pour ce type (None = toutes fermées)
void       SetOpenModule(ItemKind kind, Module m);  // mémorisé (ExtState) ; l'éditeur se redessine
bool       ModuleActive(Module m);                  // section ouverte pour l'item affiché, éditeur visible
MediaItem* OpenItem();                  // item affiché dans la fenêtre rvf Editor ouverte (sinon nullptr)
bool       ShowsMidi();                 // l'éditeur affiche un item MIDI

// Item à éditer pour l'action « double-clic » : item sous la souris, sinon premier item sélectionné
MediaItem* ItemForAction();

// Dessine l'éditeur dans le rectangle donné ; renvoie true si la croix de fermeture a été cliquée
bool Draw(ImVec2 pos, ImVec2 size);

// Signature de l'état affiché (item, vue, curseur...) : redessiner quand elle change
uint64_t Signature();

} // namespace lowerzone

class LowerZoneView : public View
{
public:
    const char* Title() const override { return "rvf Editor"; }
    const char* Ident() const override { return "rvfStudio_Editor"; }
    float Padding() const override { return 0.f; }
    int   PreferredDockSide() const override { return 4; }   // flottante au premier lancement (docker flottant)
    void  OnOpen() override;
    void  OnClose() override;
    bool  IsAnimating() const override;
    bool  WantsKey(int vk) const override;   // éditeur MIDI : Suppr / Retour arrière, Ctrl+C / X / V / D / A
    bool  NeedsRender() override;
    void  Draw(float scale) override;

private:
    uint64_t m_lastSig = 0;
    bool     m_sized = false;
    bool     m_focused = false;   // la fenêtre avait le focus clavier à la frame précédente
    bool     m_mouseWasDown = false;   // bouton de souris enfoncé au tick précédent (clics hors de la fenêtre)   // taille de départ du docker flottant déjà vérifiée
};

} // namespace rvf
