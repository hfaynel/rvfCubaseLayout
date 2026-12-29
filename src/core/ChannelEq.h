#pragma once
// EQ de voie façon Cubase (vue EQ du Channel, fenêtre Channel EQ), sur un ReaEQ d'origine de REAPER
// placé en tête de chaîne : « Channel EQ », repéré par P_EXT:rvf_eq (GUID du plugin), slot d'insert 0
// (jamais affiché dans les slots 1..16). Six bandes : LO, LMF, HMF, HI (EQ 4 bandes de Cubase), puis
// HP et LP à 12 dB/oct (section Pre de Cubase) ; Global Gain de ReaEQ = Gain du Pre.
// État lu exactement dans l'état du plugin (vst_chunk) ; écrit par les paramètres (sans clic audio).
// Le plugin n'est créé qu'au premier réglage. Toute écriture se fait hors du dessin (deferred::Post).
#include "core/ReaperApi.h"

#include <string>

namespace rvf::ceq {

enum Band { Lo = 0, Lmf, Hmf, Hi, Hp, Lp, BandCount };

// Types de bande de ReaEQ (BANDTYPEx)
enum Type { LowShelf = 0, HighShelf = 1, LowPass = 3, HighPass = 4, Peak = 8 };

struct BandState
{
    bool   on = true;
    int    type = Peak;
    double freq = 1000.0;   // Hz
    double gain = 0.0;      // dB
    double q = 1.0;         // Q (ReaEQ travaille en octaves : converti)
};

struct State
{
    bool      exists = false;    // le ReaEQ est sur la piste
    bool      enabled = true;    // plugin actif (pas bypassé)
    bool      eqBypassed = false;   // bandes 1-4 coupées par le bypass de l'EQ (le Pre reste actif)
    bool      bypassedOn[4] = {};   // eqBypassed : bandes 1-4 allumées avant le bypass (courbe montrée voilée)
    bool      preBypassed = false;  // HP, LP et Gain coupés par le bypass du Pre
    double    srate = 48000.0;   // fréquence d'échantillonnage (courbes : réponse réelle du filtre numérique)
    double    preGain = 0.0;     // dB (Global Gain)
    BandState band[BandCount];
};

// Limites de l'interface (ReaEQ : gain de bande de -inf à +12 dB par paramètre)
constexpr double kMinFreq = 20.0, kMaxFreq = 20000.0;
constexpr double kMinGain = -24.0, kMaxGain = 12.0;
constexpr double kMinQ = 0.5, kMaxQ = 12.0;

const char* BandName(int b);     // "1 LO", "2 LMF", ... "HP", "LP"
State       Defaults();          // réglages de départ (ceux de Cubase), plats

int   FindFx(MediaTrack* tr);                // indice du Channel EQ, -1 s'il n'y en a pas
bool  IsChannelEq(MediaTrack* tr, int fx);
std::string FxGuid(MediaTrack* tr);          // GUID du Channel EQ (pour les slots), vide sinon
State Read(MediaTrack* tr);                  // état courant (Defaults() si absent), mis en cache
void  ForgetTrack(MediaTrack* tr);            // oublie l'état en cache de la piste
bool  IsFlat(const State& s);                // aucune bande active n'agit

// Écritures (hors du dessin). Créent le ReaEQ s'il n'existe pas encore.
void SetBandOn(MediaTrack* tr, int band, bool on);
void SetBandType(MediaTrack* tr, int band, int type);
void SetFreq(MediaTrack* tr, int band, double hz);
void SetGain(MediaTrack* tr, int band, double db);
void SetQ(MediaTrack* tr, int band, double q);
void SetPreGain(MediaTrack* tr, double db);
// Bypass de l'EQ comme Cubase : coupe les bandes 1-4 (leur état est gardé dans P_EXT:rvf_eqbyp) et
// laisse le Pre (HP, LP, Gain) actif ; rallumer une bande annule le bypass.
void SetEqBypassed(MediaTrack* tr, bool bypassed);
// Bypass du Pre : HP / LP coupés et Gain à 0 dB, rétablis à la sortie (P_EXT:rvf_prebyp) ; toucher un
// réglage du Pre annule le bypass.
void SetPreBypassed(MediaTrack* tr, bool bypassed);
void Reset(MediaTrack* tr);                  // tout à plat (réglages de départ)
// Position du Channel EQ dans la chaîne : Pre = en tête (avant les inserts, par défaut), Post = après le
// dernier insert. Une seule ReaEQ : en Post, le Pre (HP, LP, Gain) passe lui aussi après les inserts.
// Mémorisé dans P_EXT:rvf_eqpos (« post »), même avant la création du ReaEQ.
bool IsPost(MediaTrack* tr);
void SetPost(MediaTrack* tr, bool post);     // hors du dessin ; un point d'annulation
// « Drag to Copy » de Cubase (poignée de la vignette EQ) : coupures HP / LP (sans le Gain du Pre) et
// bandes 1-4 (avec le bypass de l'EQ) de src recopiées sur dst (crée le Channel EQ de dst si besoin).
// Sans point d'annulation.
void CopyCuts(MediaTrack* src, MediaTrack* dst);
void CopyEq(MediaTrack* src, MediaTrack* dst);
void UndoPoint();                            // fin d'un geste : un point d'annulation

// Réponse en dB à la fréquence hz (formules RBJ à la fréquence d'échantillonnage : près de Nyquist, un
// passe-bas tombe plus vite, comme dans Cubase)
double Response(const State& s, double hz);       // tout (Gain, bandes, HP / LP)
double EqResponse(const State& s, double hz);     // bandes 1-4 (courbe bleue)
double CutResponse(const State& s, double hz);    // HP + LP (zones rouges)
double BandResponse(const BandState& b, double hz, double srate);

} // namespace rvf::ceq
