#pragma once
// Hitpoints façon Cubase (détection des attaques d'un item audio), en C++ (reprise de l'ancien script
// rvf_Hitpoints.lua). Les hitpoints sont des take markers nommés « HP » : visibles dans REAPER,
// sauvegardés avec le projet, déplaçables à la main dans le rvf Editor.
//
// Analyse (une fois par prise, mise en cache) : fonction d'attaque = montée d'énergie (large bande +
// dérivée pour accentuer les aigus) par rapport aux trames précédentes, maxima locaux, puis affinage à
// l'échantillon près (premier dépassement de bruit + 25 % de l'écart crête - bruit, recul jusqu'au
// passage par zéro). Filtrage instantané : Threshold, Intensity, Min Length, Beats.
//
// Toute fonction qui écrit (marqueurs, items...) modifie le projet : à appeler hors du dessin ImGui
// (deferred::Post).
#include "core/ReaperApi.h"
#include <cstdint>
#include <vector>

namespace rvf::hp {

constexpr const char* kName = "HP";        // hitpoint détecté (réécrit par les réglages)
constexpr const char* kManualName = "HPm"; // hitpoint ajouté / déplacé à la main : jamais touché par la détection

struct Params
{
    bool  active    = false;  // détection activée pour cette prise (section Hitpoints utilisée)
    float threshold = 0.f;    // % : 0 = Off (aucun hitpoint détecté, rien dans la vue projet), sinon crête minimale de 0 dB à -60 dB (100 % = détecte le plus)
    float intensity = 20.f;   // % : force relative minimale de l'attaque (20 % par défaut)
    int   minLenMs  = 20;     // écart minimal entre deux hitpoints
    int   beats     = 0;      // 0 = All, 1 = 1/4, 2 = 1/8, 3 = 1/16, 4 = 1/32
    bool  edit      = false;  // (ancien mode Edit Hitpoints, ignoré : l'édition est active quand la section est ouverte)
    int   note      = 36;     // note MIDI (Groove, MIDI Notes)
};

const char* const* BeatLabels(int* count);

Params Get(MediaItem_Take* take);              // réglages de la prise (en direct s'il y en a, sinon P_EXT)
void   Set(MediaItem_Take* take, const Params& p);

// Réglages « en direct » pendant un glisser (Threshold...) : gardés en mémoire seulement, sans rien
// écrire dans le projet (réécrire des centaines de marqueurs à chaque mouvement était très lent).
// L'aperçu (lignes, hitpoints) suit instantanément ; Commit écrit réglages + marqueurs au relâchement.
void   SetLive(MediaItem_Take* take, const Params& p);   // sans danger pendant le dessin
bool   IsLive(MediaItem_Take* take);
std::vector<double> Preview(MediaItem_Take* take);       // hitpoints détectés, filtrés avec les réglages en direct
void   Commit(MediaItem_Take* take);                     // écrit les réglages en direct + Refresh
uint64_t Signature(MediaItem_Take* take);                // change avec les réglages (redessin des vues)
float  ThresholdDb(const Params& p);            // -60 .. 0 dB

// Hitpoints présents sur la prise (take markers « HP »), en temps relatif au début de l'item
struct Marker { int index; double t; bool manual; };
std::vector<Marker> Markers(MediaItem_Take* take);
int    Count(MediaItem_Take* take);

void   Refresh(MediaItem_Take* take);           // analyse si besoin, puis réécrit les marqueurs (sauf mode Edit)
void   ReAnalyze(MediaItem_Take* take);         // oublie l'analyse en cache puis Refresh
void   RemoveAll(MediaItem_Take* take);         // efface tous les hitpoints (détectés et manuels)

// L'analyse tourne en arrière-plan (copie de la source) : Refresh attend son résultat, Poll (timer,
// hors dessin) le range et refait les Refresh en attente. Shutdown : à la fermeture de REAPER.
void   Poll();
void   Shutdown();

// Édition à la main (rvf Editor), t = temps relatif au début de l'item. Un hitpoint ajouté ou déplacé
// devient manuel (« HPm ») : la détection ne le touche plus.
void   Add(MediaItem_Take* take, double t);
void   Move(MediaItem_Take* take, int markerIndex, double t);
void   Remove(MediaItem_Take* take, int markerIndex);

// Options MIDI (barre d'outils du rvf Editor en mode hitpoints), mémorisées (ExtState hp_midi)
struct MidiOptions
{
    int velocityMode = 0;   // 0 = vélocité par hitpoint (force de l'attaque ou réglée à la main), 1 = fixe
    int velocity     = 127; // vélocité fixe
    int pitch        = 38;  // note (38 = D1, notation Cubase : C3 = 60)
    int length       = 3;   // 0 = 1/4, 1 = 1/8, 2 = 1/16, 3 = 1/32, 4 = 1/64, 5 = jusqu'au hitpoint suivant
    int destination  = 0;   // 0 = New MIDI Track, 1 = First Selected Track
};
MidiOptions GetMidiOptions();
void        SetMidiOptions(const MidiOptions& o);
const char* const* MidiLengthLabels(int* count);
const char* const* MidiDestinationLabels(int* count);

// Vélocité de chaque hitpoint (lane de vélocité du rvf Editor) : réglée à la main (P_EXT:rvf_hp_vel
// de la prise, par position) ou, sinon, déduite de la force de l'attaque.
struct VelOverride { double t; int v; };
std::vector<VelOverride> VelocityOverrides(MediaItem_Take* take);
int  DynamicVelocity(MediaItem_Take* take, double t);            // force de l'attaque la plus proche -> 20..127
int  HitVelocity(MediaItem_Take* take, double t, const MidiOptions& o, const std::vector<VelOverride>& ov);
void SetVelocity(MediaItem_Take* take, double t, int v);        // écrit dans le projet (hors dessin)
void        NoteName(int pitch, char* buf, int size);   // notation Cubase (C3 = 60)

// Create (boutons de la section, comme Cubase) : utilisent les marqueurs « HP » présents
enum class Create { Slices, Groove, Markers, Regions, Events, WarpMarkers, MidiNotes };
const char* CreateLabel(Create c);
const char* CreateTip(Create c);
int  RunCreate(MediaItem* item, Create c);      // renvoie le nombre de hitpoints utilisés

} // namespace rvf::hp
