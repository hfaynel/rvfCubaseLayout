#pragma once
// VariAudio « maison » (étape 1 : analyse et affichage). Comme le VariAudio de Cubase, on détecte la
// hauteur d'un enregistrement monophonique (voix, basse, instrument solo) et on la découpe en
// segments (notes). Le rendu des corrections passera par REAPER (enveloppe de hauteur de la prise,
// moteur élastique Soloist) : pas de plugin ajouté.
//
// Analyse : lecture de la source (mono, 11025 Hz) sur le thread principal, puis détection YIN dans
// un thread de fond (fonction de différence normalisée, seuil, interpolation parabolique), lissage,
// correction des sauts d'octave, puis découpage en notes (silence / non voisé, changement de
// hauteur durable, nouvelle attaque). Résultat en cache par prise, en temps de la SOURCE (il ne
// dépend donc pas de la position de l'item ni des corrections futures).
#include "core/ReaperApi.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace rvf::vari {

struct Note
{
    double t0 = 0.0, t1 = 0.0;   // temps de la source (secondes)
    float  pitch = 0.f;          // hauteur moyenne (médiane), en notes MIDI fractionnaires (60 = do central)
    float  minP = 0.f, maxP = 0.f;
};

struct Analysis
{
    double start = 0.0;          // temps de la source de la trame 0 (centre)
    double hop = 0.0;            // secondes entre deux trames
    std::vector<float> pitch;    // par trame : note MIDI fractionnaire, < 0 = non voisé
    std::vector<float> rmsDb;    // par trame : niveau (dB)
    std::vector<Note> notes;
};

enum class State { None, Running, Ready, Failed };

// Lance l'analyse de la prise si elle n'existe pas (ou si la source / la plage ont changé).
// À appeler depuis le thread principal (lit la source). Renvoie l'état courant.
State Request(MediaItem_Take* take);
float Progress(MediaItem_Take* take);            // 0..1 pendant l'analyse
std::shared_ptr<const Analysis> Get(MediaItem_Take* take);   // nullptr tant que ce n'est pas prêt
void  Reanalyze(MediaItem_Take* take);
uint64_t Signature(MediaItem_Take* take);        // change avec l'état / la progression (redessin)
void  Shutdown();                                // arrête les analyses en cours (fermeture de l'extension)

// Temps de la source -> temps relatif au début de l'item (et inverse), stretch markers de la prise
// compris (outil Warp : timing des segments)
double SourceToItem(MediaItem_Take* take, double ts);
double ItemToSource(MediaItem_Take* take, double t);

// Nom de note façon Cubase (C3 = 60) et écart en cents par rapport au demi-ton le plus proche
void NoteLabel(float pitch, char* buf, int size, bool withCents);

// --- Étape 2 : édition de la hauteur ------------------------------------------------------------
// Chaque segment peut recevoir : un décalage (shift, demi-tons, glisser dans l'éditeur), une
// correction vers la note juste (quant 0..1, « Correct Pitch »), un aplatissement de la courbe
// (straight 0..1, « Straighten Curve » : vibrato et dérive réduits autour de la hauteur moyenne).
// Rendu : enveloppe de hauteur de la prise (« Pitch », en demi-tons) + algorithme élastique Soloist.
// Réglages enregistrés dans la prise : P_EXT:rvf_vari (par segment, repéré par son début dans la
// source) et P_EXT:rvf_vari_scale (Scale Assistant).
// off : correction du segment désactivée (comparaison), les réglages sont gardés
// amount : dosage du résultat (0..1, « Amount ») : glisser à la main, Correct Pitch et Straighten
// gain : volume du segment en dB (étape 3), rendu par l'enveloppe de volume de la prise
struct Edit
{
    float shift = 0.f, quant = 0.f, straight = 0.f, amount = 1.f;
    bool  off = false;
    float gain = 0.f;
    bool Empty() const { return shift == 0.f && quant == 0.f && straight == 0.f; }   // hauteur
    bool Active() const { return !Empty() && !off && amount > 0.f; }
    bool HasGain() const { return gain > 0.01f || gain < -0.01f; }
    bool Stored() const { return !Empty() || off || amount != 1.f || HasGain(); }   // à écrire dans la prise
};

// Scale Assistant : gamme de l'éditeur (accrochage des hauteurs, Quantize Pitches, repères)
struct Scale { int root = 0; int type = 0; bool snap = false; bool guides = false; };
const char* const* ScaleNames(int* count);       // Chromatic, Major, Minor...
const char* const* RootNames(int* count);        // C, C#...
Scale GetScale(MediaItem_Take* take);
void  SetScale(MediaItem_Take* take, const Scale& sc);   // mémoire ; Commit écrit
bool  InScale(int note, const Scale& sc);
float SnapPitch(float p, const Scale& sc, bool useScale); // demi-ton (ou note de la gamme) le plus proche

Edit  GetEdit(MediaItem_Take* take, const Note& n);
void  SetEdit(MediaItem_Take* take, const Note& n, const Edit& e);   // mémoire seulement (sans danger pendant le dessin)
float NoteOffset(MediaItem_Take* take, const Note& n, const Edit& e, const Scale& sc);   // décalage moyen du segment (0 si désactivé)
float FrameCorrection(float framePitch, MediaItem_Take* take, const Note& n, const Edit& e, const Scale& sc);
int   NoteAtFrame(const Analysis& a, int frame);     // segment qui contient la trame (-1 = aucun)

// Sélection des segments (éditeur et Inspector)
std::vector<char>& Selection(MediaItem_Take* take);

// Comparaison : toutes les corrections de la prise désactivées (enveloppe de hauteur inactive,
// P_EXT:rvf_vari_off), ou seulement certains segments (Edit::off). Mémoire ; Commit ensuite.
bool  Bypassed(MediaItem_Take* take);
void  SetBypassed(MediaItem_Take* take, bool on);
void  ToggleSelectedOff(MediaItem_Take* take);   // segments sélectionnés : off <-> on

// Coupes ajoutées à la main (P_EXT:rvf_vari_cuts, temps de la source) : un segment détecté est
// partagé en deux ; la seconde partie reprend les réglages de la note coupée. Mémoire seulement :
// à appeler hors dessin (deferred), puis Commit.
bool  AddCut(MediaItem_Take* take, double srcT);
// Déplace une coupe manuelle (outil Segments) ; false si la nouvelle place est trop près d'un bord
bool  MoveCut(MediaItem_Take* take, double fromSrc, double toSrc);
bool  RemoveCut(MediaItem_Take* take, double srcT, double tol);   // recoller (coupe la plus proche dans tol)
const std::vector<double>& Cuts(MediaItem_Take* take);

// Outil Warp (timing, étape 3) : le point de la source srcT (bord d'un segment) est placé au temps de
// l'item newItemT par un stretch marker de la prise ; leftSrc / rightSrc (bords voisins) sont fixés par
// deux autres marqueurs, l'audio entre eux est étiré. Hors dessin, puis Commit (enveloppes recalées).
bool  WarpEdge(MediaItem_Take* take, double srcT, double newItemT, double leftSrc, double rightSrc);
// Timing remis à l'origine : stretch markers de la prise retirés
void  ResetWarp(MediaItem_Take* take);
int   WarpMarkerCount(MediaItem_Take* take);

// Écrit les réglages dans la prise et les enveloppes de hauteur et de volume (gain des segments),
// choisit élastique Soloist (hors dessin)
void  Commit(MediaItem_Take* take, const char* undoDesc);
void  ResetEdits(MediaItem_Take* take, bool selectedOnly);   // mémoire ; Commit ensuite
bool  HasEdits(MediaItem_Take* take);

// Plage de l'enveloppe de hauteur des prises (préférence de REAPER, en demi-tons) : au-delà, les
// corrections sont écrêtées
int   PitchEnvRange();
void  SetPitchEnvRange(int semitones);

// Extract MIDI : nouvelle piste MIDI sous la piste de l'item, une note par segment (hauteur corrigée)
void  ExtractMidi(MediaItem_Take* take);

// Vue projet (icône sur l'item) : 0 = pas de correction PitchLab, 1 = corrections, 2 = corrections
// coupées (Bypass All). Léger : relu seulement quand l'état du projet change.
int   CorrectionState(MediaItem_Take* take);

} // namespace rvf::vari
