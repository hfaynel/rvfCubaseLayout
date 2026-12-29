#pragma once
// MIDI Map de l'éditeur MIDI (inspirée des Drum Maps de Cubase), réglée par piste dans l'Inspector
// (section MIDI Map) : avec une map, la colonne de gauche est la liste des sons (M | Pitch | Name | Snap)
// au lieu du clavier. La forme des notes (losanges / longueurs) est un réglage à part, dans la barre.
//
// REAPER reste le modèle :
// - les noms des sons sont les noms de notes de la piste de REAPER (GetTrackMIDINoteNameEx), aussi vus
//   par l'éditeur MIDI natif ; sans nom, la table GM sert par défaut (affichée seulement) ;
// - le Snap par son (Q par hauteur) n'existe pas dans REAPER : c'est un réglage d'édition à nous,
//   gardé dans la piste (P_EXT:rvf_drumq), sans effet sur la lecture ;
// - pas de remap de notes en lecture (I-Note -> O-Note de Cubase) : il faudrait un plugin.
#include <string>

class MediaTrack;   // REAPER

namespace rvf::drum {

constexpr int kQCount = 10;   // valeurs Q de l'éditeur MIDI (1/1 .. 1/16 T)

struct Settings
{
    bool drum = false;        // MIDI Map active : liste des sons (sinon clavier)
    bool gm = true;           // GM Map (noms GM pour les hauteurs sans nom de piste), sinon Track names
    bool namedOnly = false;   // rangées : seulement les sons nommés (et ceux qui ont des notes)
    signed char q[128];       // Q par hauteur (index des valeurs Q de l'éditeur), -1 = Q de l'éditeur
    Settings() { for (signed char& v : q) v = -1; }
};

// Réglages de la piste (mis en cache pendant la frame)
Settings Get(MediaTrack* tr);
// Écrit les réglages (après la frame, avec annulation)
void Set(MediaTrack* tr, const Settings& st, const char* undo);

const char* GmName(int pitch);                       // nom GM (35..81), nullptr sinon
std::string TrackName(MediaTrack* tr, int pitch);    // nom de note de la piste dans REAPER ("" si aucun)
std::string Name(MediaTrack* tr, int pitch, bool gm);   // nom de la piste, sinon GM si gm

// Menus partagés par l'Inspector (section MIDI Map) et l'éditeur MIDI (en bas à gauche, comme Cubase) :
// à appeler entre BeginPopup et EndPopup
const char* MapLabel(const Settings& st);   // « No MIDI Map », « GM Map », « Track names »
void MapMenuItems(MediaTrack* tr);          // choix de la map, fichiers (.txt / .drm), noms GM, effacer
void RowsMenuItems(MediaTrack* tr);         // All notes / Named sounds

// Noms de notes de la piste dans REAPER (après la frame, avec annulation)
void ApplyGmNames(MediaTrack* tr);   // écrit les noms GM (35..81)
void ClearNames(MediaTrack* tr);     // efface les noms des 128 notes
void SetName(MediaTrack* tr, int pitch, const std::string& name);   // un nom ("" = l'effacer)
void LoadNamesFile(MediaTrack* tr);  // fichier de noms de REAPER (.txt : « 36 Kick » par ligne)
// Drum Map de Cubase (.drm, XML) : noms des sons (par I-Note) -> noms de notes de la piste, Snap des sons
// qui n'utilisent pas le premier quantize de la map, map = Track names. O-Note (remap), Mute, ordre,
// canal / sortie : ignorés (pas d'équivalent natif en lecture).
void ImportDrm(MediaTrack* tr);
// Exports (noms affichés : GM compris avec GM Map), proposés dans <ressources REAPER>/MIDINoteNames
void SaveNamesFile(MediaTrack* tr);  // fichier de noms de REAPER (.txt)
void ExportDrm(MediaTrack* tr);      // Drum Map de Cubase (.drm) : noms + Snap des sons, sans remap

} // namespace rvf::drum
