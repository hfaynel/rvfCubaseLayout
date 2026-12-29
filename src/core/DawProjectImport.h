#pragma once
// Import d'un fichier .dawproject (export Cubase 14/15, Bitwig, Studio One...) dans REAPER.
// Portage en C++ du script rvf_ImportDAWproject.lua.
//
//  Importé : pistes, dossiers et groupes (hiérarchie Cubase), noms, couleurs ; volume, pan, mute, solo ;
//  routage (sortie vers le dossier parent, sinon envoi vers la voie de destination) ; envois ; voies FX /
//  groupes hors dossier et voie Master ; plugins VST3 avec leurs réglages (.vstpreset -> état REAPER) ;
//  clips audio et MIDI ; tempo, signatures, marqueurs ; automation de volume et de pan des voies ;
//  fichier MIDI à côté (Cubase n'exporte pas les pistes MIDI dans le DAWproject).
//
//  Le .dawproject (un zip) est décompressé à côté de lui, dans « <nom>_REAPER\ », et le projet REAPER y
//  est enregistré (les médias restent relatifs à ce dossier).

namespace rvf::dawproject {

// Demande le fichier, importe, enregistre et affiche le rapport. Boîtes de dialogue modales :
// à lancer depuis une action (pas pendant le dessin ImGui).
void ImportInteractive();

// Sans boîte de dialogue (scripts, tests) : dossier déjà décompressé réutilisé, nouvel onglet si le projet
// courant n'est pas vide, fichier MIDI importé seulement s'il est à côté. Rapport dans la console.
bool ImportFile(const char* path);

} // namespace rvf::dawproject
