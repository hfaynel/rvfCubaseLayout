#pragma once
// Modulateurs façon Cubase 15 : modèle de données, logique pure, aucune
// dépendance à REAPER (la traduction vers la modulation native est dans core/ReaperModulation).
//
// Orienté source, comme Cubase, Bitwig et Tracktion : un modulateur a N connexions (destinations),
// chacune avec sa profondeur, sa polarité et son bypass. Les noms des réglages reprennent ceux des
// « Modifiers » de Tracktion Engine (LFOModifier.wave, rate, depth, phase, syncType...), pour une
// traduction directe si le moteur change un jour.

#include <array>
#include <string>
#include <vector>

namespace rvf::mods {

constexpr int kSlots    = 8;    // modulateurs par piste (Cubase)
constexpr int kMaxSteps = 32;   // Step Modulator (Cubase : 32 pas)

enum class Type
{
    LFO, EnvelopeFollower, Random, MacroKnob,          // natifs (phase 1)
    Step, Shaper, AttackDecay, MorphLFO, WavefoldLFO,  // générés en automation items (phase 3)
    Count
};

// Comment REAPER rend ce type
enum class Engine
{
    NativeLFO,   // param.X.lfo.* (LFO, Random)
    NativeACS,   // param.X.acs.* (suiveur d'enveloppe)
    Macro,       // valeur écrite par l'extension (baseline)
    Generated,   // forme calculée, écrite dans un automation item en boucle
};

// Formes du LFO : celles que REAPER sait jouer nativement (ordre de lfo.shape, voir ToReaperShape)
enum class Wave { Sine, Square, SawDown, SawUp, Triangle, Random, Count };

enum class Retrigger { SyncToProjectStart, Free };

enum class TargetKind { FxParam, TrackVolume, TrackPan };

struct Target
{
    TargetKind  kind = TargetKind::FxParam;
    std::string fxGuid;      // plugin de la chaîne principale de la piste
    int         param = -1;
    bool operator==(const Target& o) const { return kind == o.kind && param == o.param && fxGuid == o.fxGuid; }
};

struct Connection
{
    Target target;
    float  depth   = 0.5f;   // -1..1 (profondeur ; signe = sens en unipolaire)
    bool   bipolar = true;   // Cubase : Bipolar / Unipolar
    bool   bypass  = false;
    float  base    = -1.f;   // valeur de repos du paramètre (0..1) relevée à la connexion ; < 0 : inconnue
};

struct ShaperNode { float t = 0.f, v = 0.f, curve = 0.f; };   // t, v : 0..1 ; curve -1..1 (segment suivant)

struct Modulator
{
    bool  used    = false;   // case occupée
    Type  type    = Type::LFO;
    bool  enabled = true;
    std::string name;        // vide : nom du type

    // Commun (LFO, Random, Step, Shaper, Attack Decay, Morph, Wavefold)
    bool      sync      = true;    // Sync Mode « Note » (sinon « Freq »)
    double    rateHz    = 1.0;     // Freq
    double    rateQN    = 4.0;     // Note : durée d'un cycle en noires (4 = une mesure en 4/4)
    double    phase     = 0.0;     // 0..1
    Retrigger retrigger = Retrigger::SyncToProjectStart;

    Wave   wave = Wave::Sine;      // LFO

    // Envelope Follower (ACS de REAPER)
    double attackMs   = 10.0;
    double releaseMs  = 300.0;
    double floorDb    = -40.0;     // Threshold : en dessous, sortie nulle (acs.dblo)
    double ceilingDb  = 0.0;       // sortie pleine à ce niveau (acs.dbhi)
    bool   sidechain  = false;     // entrées 3/4 de la piste au lieu de 1/2

    // Macro Knob
    double macro = 0.0;            // 0..1

    // Step Modulator
    int numSteps = 16;
    std::array<float, kMaxSteps> steps{};   // -1..1
    double slope = 0.0;            // 0..1 : part du pas passée à glisser vers le suivant

    // Shaper
    std::vector<ShaperNode> nodes;

    // Attack Decay
    double skew  = 0.25;           // part du cycle en montée
    double curve = 0.0;            // -1..1

    // Morph LFO
    Wave   wave2 = Wave::Triangle;
    double morph = 0.5;            // 0 = forme 1, 1 = forme 2

    // Wavefold LFO
    double fold  = 1.0;            // 1..8
    double shape = 0.0;            // 0 = sinus, 1 = triangle

    std::vector<Connection> conns;
};

struct TrackMods
{
    std::array<Modulator, kSlots> slot{};
    bool Empty() const;
};

// --- Types --------------------------------------------------------------------------------------
const char* TypeName(Type t);         // « LFO », « Envelope Follower »... (interface en anglais)
const char* TypeKey(Type t);          // clé stable pour l'enregistrement (« lfo », « envfollow »...)
Type        TypeFromKey(const std::string& key, bool* ok = nullptr);
Engine      EngineOf(Type t);
bool        HasRate(Type t);          // réglages Freq / Note, Phase, Retrigger
const char* WaveName(Wave w);
int         ToReaperShape(Wave w);    // valeur de param.X.lfo.shape
Modulator   MakeDefault(Type t);      // réglages de départ d'un nouveau modulateur

// --- Forme -------------------------------------------------------------------------------------
// Sortie du modulateur à la position x du cycle (0..1), entre -1 et 1 (bipolaire). Random : suite
// pseudo-aléatoire stable (seed = numéro de cycle). Envelope Follower : courbe d'exemple (attaque,
// relâchement). Macro : la valeur du bouton ramenée à -1..1.
double Evaluate(const Modulator& m, double x, int cycle = 0);

// Valeur d'une destination (0..1) : repos + modulation (sortie -1..1, unipolaire : 0..1)
double Apply(const Connection& c, double out);

// Nombre de points (par cycle) d'une forme générée, et segment carré (Step sans pente)
int  GeneratedPoints(const Modulator& m);
bool GeneratedSquare(const Modulator& m);

// --- Enregistrement (P_EXT de la piste, texte) ----------------------------------------------------
//   rvfmods 1
//   mod <slot> type=lfo enabled=1 sync=1 rateQN=4 ... steps=0.5,-0.2,... nodes=t:v:c;...
//   conn <slot> kind=fx fx={GUID} param=3 depth=0.5 bip=1 byp=0 base=0.42
std::string Serialize(const TrackMods& m);
bool        Parse(const std::string& text, TrackMods* out);

// Libellé court d'une durée de cycle en noires (« 1/4 », « 1 bar », « 1/8 T »...)
std::string RateQNLabel(double qn);
// Durées proposées (Note), en noires, de la plus longue à la plus courte, avec leur libellé
const std::vector<std::pair<double, const char*>>& NoteRates();

} // namespace rvf::mods
