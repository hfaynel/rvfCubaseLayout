#pragma once
// AQ (Auto-Quantize) façon Cubase : le MIDI enregistré arrive quantifié sur la grille du projet.
//
// REAPER n'a pas d'interrupteur global : chaque piste a son « Input quantize » (Track recording
// settings), ligne INQ de l'état de la piste :
//   INQ <actif 0/1> <position -1/0/1> <note-offs 0/1> <grille en noires (0.5 = croche)> <force %>
//       <swing %> <plage min %> <plage max %>
// AQ allumé (réglage du projet) : les pistes armées reçoivent INQ actif, à la grille du projet de la
// Toolbar ; suivi au fil des armements et des changements de grille. Éteint : on désactive l'Input
// quantize des pistes que nous avions allumées (P_EXT:rvf_aq), sans toucher aux autres.

namespace rvf::aq {

bool IsOn();                 // réglage du projet (ProjExtState)
void SetOn(bool on);         // hors du dessin ; un point d'annulation
void Toggle();               // action (poste le changement hors du dessin)
void Poll();                 // timer : pistes nouvellement armées, grille changée

} // namespace rvf::aq
