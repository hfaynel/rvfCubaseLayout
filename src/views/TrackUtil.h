#pragma once
#include <string>
// Fonctions partagées par le Channel et l'Inspector : lecture/écriture de la piste,
// conversions de volume, formats d'affichage.
#include "core/ReaperApi.h"
#include "imgui.h"
#include <cstddef>

#include <string>
#include <vector>

namespace rvf::trk {

constexpr int kUndoTrackCfg = 1;   // UNDO_STATE_TRACKCFG
constexpr int kUndoFx       = 2;   // UNDO_STATE_FX

// Piste affichée : la première sélectionnée (comme Cubase). nullptr si aucune.
// Modes de pan de REAPER (I_PANMODE) : 3 = stereo balance / mono pan, 5 = stereo pan
// (pan + largeur), 6 = dual pan (L et R séparés), 0 = balance REAPER 3.x ; -1 = défaut du projet
// (traité comme 3).
int  PanMode(MediaTrack* tr);
void PanModeMenuItems(MediaTrack* tr);          // à appeler entre BeginPopup / EndPopup
void FormatPanRange(double l, double r, char* buf, size_t n);   // « L80 R20 »

// Nombre de barres de vu-mètre : REAPER ne mesure tous les canaux qu'en mode « multichannel peaks »
// (I_VUMODE) ; sinon il ne donne que 2 canaux.
int MeterChannels(MediaTrack* tr);
bool MultichannelMeter(MediaTrack* tr);
void SetMultichannelMeter(MediaTrack* tr, bool on);
// Réglage « suivre les canaux » actif : met le vu-mètre de chaque piste (et du master) en multicanal
// au-delà de 2 canaux, en stéréo sinon. Rapide ; appelé régulièrement.
void SyncMeterModes();

// Action « View: Toggle track zoom to minimum height » de REAPER (0 si introuvable)
int  MinZoomCommand();
// Si ce mode de REAPER est actif (il impose ses hauteurs), on le coupe
void ExitReaperMinZoom();

// Icône du type de piste, comme Cubase : dossier (ouvert / replié), instrument (plugin
// instrument), MIDI (contient des items MIDI), audio sinon
// Icône du type de piste, comme Cubase, dans cet ordre :
//   instrument (piste créée par « Insert virtual instrument on new track », ou choisie à la main),
//   même si c'est un dossier ; dossier (canal Folder de Cubase, ouvert / fermé) ; MIDI (contient des
//   items MIDI) ; FX / Group (choisis à la main, clic droit sur l'icône) ; audio sinon.
// Les clés « # » viennent de la police Steinberg ; sans elle, FallbackIcon donne l'icône intégrée.
const char* TypeIcon(MediaTrack* tr, bool folder, int compact);
const char* FallbackIcon(const char* icon);

// Sortie de la piste, comme le champ Output de Cubase : Master (ou dossier parent), aucune, ou une
// autre piste. Vers une piste : un send post-fader à 0 dB, tous les canaux, et l'envoi au
// master / parent coupé ; ce send « sortie » est retenu par P_EXT:rvf_out (GUID de la cible).
MediaTrack* OutputTrack(MediaTrack* tr);          // piste cible, ou nullptr
void        OutputLabel(MediaTrack* tr, char* buf, int size);
// Contenu du menu (entre BeginPopup / EndPopup) ; search : champ de recherche gardé par l'appelant
void        OutputMenu(MediaTrack* tr, char* search, int searchSize);
// Sans menu (dialogue Add Track) : vers une piste (nullptr = Master / parent), ou vers un bus de sortie
void        SetOutputTo(MediaTrack* tr, MediaTrack* dest);
void        SetOutputToBus(MediaTrack* tr, int bus);

// Entrée depuis une autre piste (comme Cubase) : une réception (send de la source vers cette piste,
// post-fader, 0 dB, tous les canaux), retenue par P_EXT:rvf_in. src = nullptr : la retire.
MediaTrack* InputTrack(MediaTrack* tr);
void        SetInputTrack(MediaTrack* tr, MediaTrack* src);

// Zone de la tranche dans la MixConsole (comme Cubase) : 0 = gauche (épinglée), 1 = centre (défile,
// par défaut), 2 = droite (épinglée, avant le master). P_EXT:rvf_mixzone.
int  MixZone(MediaTrack* tr);
void SetMixZone(MediaTrack* tr, int zone);

// Bouton S, comme Cubase : clic = solo ; Ctrl+clic = solo exclusif ; Alt+clic = « Defeat » (solo defeat de REAPER : la piste
// reste audible quand d'autres sont en solo), affiché « D » en orange
bool        SoloOn(MediaTrack* tr);          // solo ou defeat (bouton allumé)
const char* SoloLabel(MediaTrack* tr);       // "S" ou "D"
ImU32       SoloColor(MediaTrack* tr);
void        SoloClick(MediaTrack* tr);       // lit Ctrl (solo exclusif) et Alt (defeat)
const char* SoloTip(MediaTrack* tr);

// Type choisi pour la piste (P_EXT:rvf_type) : "" (automatique), "instrument", "fx", "group"
std::string UserType(MediaTrack* tr);
void SetUserType(MediaTrack* tr, const char* type);

// « Insert virtual instrument on new track » de REAPER (trouvée par son nom) ; à son passage, les
// pistes créées ensuite (avec un plugin) sont marquées instrument par WatchNewInstrumentTracks
int  InstrumentInsertCommand();
void ArmNewInstrumentWatch();
void WatchNewInstrumentTracks();   // à appeler régulièrement (timer)
// Piste instrument dont on vient de supprimer le dernier plugin instrument : retour à l'icône
// automatique (audio). Si l'instrument revient (annuler...), la piste redevient instrument.
void SyncInstrumentTypes();        // à appeler régulièrement (timer)
bool HasMidiItems(MediaTrack* tr);   // mis en cache jusqu'au prochain changement du projet

// Pistes créées depuis le layout (hors dessin : deferred::Post). Leur timebase est Time, quel que soit
// le réglage du projet : leurs items ne bougent pas quand le tempo change.
void SetTimeTimebase(MediaTrack* tr);
void AddTrackAtEnd();      // double-clic sous la dernière piste, bouton +
void InsertTrackNative();  // « Track: Insert new track » de REAPER (après la piste touchée en dernier)
// Pistes que REAPER crée lui-même quand on dépose des fichiers audio (Explorateur, Media Explorer,
// Insert > Media file) : Time aussi. À appeler régulièrement (timer, hors chargement de projet).
void WatchDroppedTracks();

MediaTrack* Current();
// Piste sous ce point de l'écran : tranche de la MixConsole, liste de pistes ou timeline (nos vues
// recouvrent celles de REAPER), sinon ce que REAPER y voit. nullptr : aucune.
MediaTrack* TrackAtScreen(POINT pt);

// Point d'undo immédiat (REAPER capture l'état après la modification).
void UndoPoint(const char* desc, int flags = kUndoTrackCfg);

ImU32 Color(MediaTrack* tr);   // couleur de la piste (gris si aucune couleur perso)

// Volume <-> position de fader (courbe de fader de REAPER, 0..1)
float  VolToPos(double vol);
double PosToVol(float pos);
float  DbToPos(float db);     // pour placer les graduations

void FormatDb(double vol, char* buf, size_t n, bool withUnit = true);
void FormatPan(double pan, char* buf, size_t n);
void FormatRecInput(int in, char* buf, size_t n);

// Bypass global des sends (état mémorisé dans la piste pour restaurer les mutes individuels)
int  SendsGlobalState(MediaTrack* tr);   // 1 = actifs, 0 = tous coupés par le bypass global
void ToggleSendsGlobal(MediaTrack* tr);

// Menu des entrées d'enregistrement (à appeler dans un BeginPopup)
void InputMenuItems(MediaTrack* tr);

// Freeze Channel (gel natif de REAPER : rendu pré-fader, items et FX mis de côté dans la piste)
// Un dossier gelé gèle tout son contenu (REAPER rend le sous-mix et met de côté les enfants) :
// IsFrozen est vrai pour la piste gelée et pour toutes les pistes qu'elle contient.
bool IsFrozen(MediaTrack* tr);
MediaTrack* FrozenOwner(MediaTrack* tr);  // la piste gelée elle-même, ou le dossier gelé qui la contient
void Freeze(MediaTrack* tr, bool on);      // à appeler hors du dessin (deferred::Post) ; dégel = FrozenOwner
int* FreezeTailMs();                       // longueur de queue (préférence REAPER), nullptr si absente
// Disable Track (façon Cubase) : plugins hors ligne, piste et sends muets, envoi au parent coupé,
// armement et monitoring coupés ; l'état d'avant est gardé dans la piste (P_EXT:rvf_disabled) pour
// Enable Track. L'envoi au parent coupé garde la piste silencieuse même si un « Unmute all » la démute.
bool IsDisabled(MediaTrack* tr);
// Mute global (barres Cubase) : les pistes désactivées ne comptent pas et restent muettes
bool AnyMuted();
void UnmuteAll();                            // hors du dessin (deferred::Post) ; un point d'annulation
void SetDisabled(MediaTrack* tr, bool on);   // hors du dessin (deferred::Post) ; sans point d'annulation
// Piste (ou toute la sélection si elle en fait partie) : désactiver / réactiver, un point d'annulation
void ToggleDisabled(MediaTrack* tr);
void ToggleDisabledSelected();               // action : désactive si une piste sélectionnée est active
// Calcul anticipatif des FX de la piste (REAPER : I_PERFFLAGS & 2 = « Prevent anticipative FX »).
// Une insertion matérielle (ReaInsert) sur une piste anticipative oblige REAPER à compenser toute son
// avance : énorme latence, démarrage lent. En temps réel seulement, elle ne coûte que son aller-retour.
bool PreventsAnticipative(MediaTrack* tr);
void SetPreventAnticipative(MediaTrack* tr, bool on);   // hors du dessin ; sans point d'annulation
void TogglePreventAnticipative(MediaTrack* tr);         // piste (ou sélection si elle en fait partie), un point d'annulation

// Q-Link (Cubase, barre de la MixConsole) : actif, un réglage fait sur une piste sélectionnée
// (M, S, armement, monitoring, R W, phase, volume, pan) s'applique aussi aux autres pistes
// sélectionnées. Mémorisé dans l'ExtState (mix_qlink).
bool QLink();
void SetQLink(bool on);
// Autres pistes sélectionnées (master exclu) si Q-Link est actif et que tr est sélectionnée ; sinon vide
std::vector<MediaTrack*> QLinked(MediaTrack* tr);
void CopyToQLinked(MediaTrack* tr, const char* key);   // valeur de tr recopiée sur les pistes liées (Q-Link et Link)
// Link de la MixConsole (core/LinkGroups) seulement : mute, solo, armement, monitoring recopiés sur les
// pistes du Link de tr (volume / pan / largeur : suivis par REAPER lui-même)
void CopyToLinked(MediaTrack* tr, const char* key);

// Volume, pan, largeur réglés comme par un vrai contrôle (CSurf_On*ChangeEx) : l'automation est écrite
// en Touch / Latch / Write, et les groupes de REAPER suivent si gang. Autre clé (dual pan...) : valeur
// posée directement. Hold : contrôle tenu (Touch), à appeler à chaque image tant qu'il est tenu.
void SetTrackParam(MediaTrack* tr, const char* key, double v, bool gang = true);

// Gain d'un fondu entrant à x (0..1) pour une forme REAPER (0..6) et une courbure (-1..1) : dessin
float FadeGain(int shape, double curvature, float x);
void Hold(MediaTrack* tr, const char* key);

// Noms des plugins mis de côté par le gel (lus dans l'état de la piste, en cache jusqu'au prochain gel)
const std::vector<std::string>& FrozenFxNames(MediaTrack* tr);

} // namespace rvf::trk
