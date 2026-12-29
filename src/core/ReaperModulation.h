#pragma once
// Modulateurs : traduction du modèle core/Modulators vers REAPER. Seul endroit
// qui connaît les clés « param.X.lfo / acs / mod » et les automation items des formes générées.
//
// REAPER est orienté destination : chaque paramètre de plugin porte au plus un LFO et un suiveur
// d'audio (ACS), additionnés autour de sa « baseline ». Un modulateur à N destinations est donc écrit
// N fois (mêmes réglages), et toute modification le réécrit partout.
//
//   LFO, Random            -> param.X.lfo.*   (volume / pan de piste : automation item généré)
//   Envelope Follower      -> param.X.acs.*   (pas sur le volume / pan : REAPER ne sait pas)
//   Macro Knob             -> valeur de repos écrite par l'extension (baseline, volume, pan)
//   Step, Shaper, Attack Decay, Morph, Wavefold
//                          -> automation item en boucle sur l'enveloppe de la destination
//
// Toutes les fonctions qui écrivent sont à appeler hors du dessin (deferred::Post).
#include "core/Modulators.h"
#include "core/ReaperApi.h"

#include <string>

namespace rvf::modrp {

// Modulateurs de la piste (P_EXT:rvf_mods), vides si aucun
mods::TrackMods Load(MediaTrack* tr);

// Enregistre l'état et l'écrit dans REAPER (modulation native, valeurs des Macro Knobs ; formes
// générées seulement si full). undoDesc : un point d'annulation (fin d'un geste), sinon aucun
// (réglage en cours). Les valeurs de repos inconnues (base < 0) sont relevées au passage.
void Commit(MediaTrack* tr, mods::TrackMods now, const char* undoDesc, bool full = true);

// Réécrit les formes générées de la piste (tempo ou longueur du projet changés)
void Regenerate(MediaTrack* tr);

// --- Destinations -------------------------------------------------------------------------------
int         FxIndex(MediaTrack* tr, const std::string& fxGuid);   // chaîne principale, -1 si absent
std::string FxGuid(MediaTrack* tr, int fx);
std::string TargetName(MediaTrack* tr, const mods::Target& t);    // « ReaEQ - Gain 1 », « Track Volume »
bool        TargetValid(MediaTrack* tr, const mods::Target& t);
// Valeur de repos (0..1) : baseline si le paramètre est modulé, sinon sa valeur ; volume / pan : position
// dans la plage de l'enveloppe
double      RestValue(MediaTrack* tr, const mods::Target& t);
void        SetRestValue(MediaTrack* tr, const mods::Target& t, double v);   // hors du dessin
// Valeur jouée (0..1), modulation comprise (paramètres de plugin seulement ; sinon RestValue)
double      LiveValue(MediaTrack* tr, const mods::Target& t);

// Moteur réellement utilisé pour ce type sur cette destination (un LFO sur le volume : forme générée)
mods::Engine EffectiveEngine(mods::Type type, mods::TargetKind kind);
// Pourquoi cette connexion est impossible ("" : possible). slot : modulateur qui se connecte.
std::string Conflict(const mods::TrackMods& m, int slot, const mods::Target& t);

// --- Liste des paramètres (fenêtre Modulators, sans appel direct à l'API dans la vue) -------------
int         FxCount(MediaTrack* tr);
std::string FxName(MediaTrack* tr, int fx);          // nom court (« ReaEQ »)
int         ParamCount(MediaTrack* tr, int fx);
std::string ParamName(MediaTrack* tr, int fx, int param);
// Paramètres ajoutés par REAPER à la fin de chaque plugin (Bypass, Wet, Delta) : masqués des listes
bool        IsHostParam(MediaTrack* tr, int fx, int param);
std::string FormatValue(MediaTrack* tr, const mods::Target& t, double v01);   // « 2.4 dB », « 45 % »...
// Position de lecture dans un aperçu de « cycles » cycles du modulateur (0..1), < 0 à l'arrêt
double      CyclePos(const mods::Modulator& m, int cycles = 1);
std::string TrackName(MediaTrack* tr);
bool        HasGenerated(const mods::TrackMods& m);

// --- Learn : le prochain paramètre touché dans une fenêtre de plugin ------------------------------
void ArmLearn();
void CancelLearn();
bool LearnArmed();
// Vrai une fois quand un paramètre d'un plugin de cette piste a été touché depuis ArmLearn
bool PollLearn(MediaTrack* tr, mods::Target* out);

// --- Phase 0 : relevé de l'API -------------------------------------------------------------------
// Écrit dans la console toutes les clés param.X.* du dernier paramètre de plugin touché

} // namespace rvf::modrp
