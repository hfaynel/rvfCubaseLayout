#pragma once
// Remove Silence (« Detect Silence » de Cubase, « Auto trim/split items » de REAPER sans sa boîte de
// dialogue) : chaque item audio sélectionné est coupé aux silences, les morceaux silencieux sont
// supprimés, les morceaux gardés reçoivent de courts fondus aux coupes. Un clic sur l'icône de la
// Toolbar applique les derniers réglages ; clic droit = fenêtre des réglages (views/RemoveSilenceView).
// Items MIDI ignorés. Un seul point d'annulation. Tout se fait hors du dessin.
#include "core/ReaperApi.h"

#include <utility>
#include <vector>

namespace rvf::rmsil {

struct Settings
{
    double thresholdDb  = -50.0;   // dBFS : en dessous = silence (RMS sur 10 ms)
    double minSilenceMs = 250.0;   // un silence plus court est gardé (pas de coupe)
    double minSoundMs   = 40.0;    // un son plus court est considéré comme silence (clics, bruits)
    double preRollMs    = 10.0;    // gardé avant chaque son
    double postRollMs   = 80.0;    // gardé après chaque son (fin des notes, réverbe)
    double fadeMs       = 5.0;     // fondus aux coupes
};

Settings Load();                     // ExtState rvfStudio / remove_silence
void     Save(const Settings& s);
Settings Defaults();

// Enveloppe RMS d'une prise (dB, une valeur toutes les kHopSec, temps relatifs au début de l'item).
// Vide pour une prise MIDI ou illisible.
constexpr double kHopSec = 0.010;
std::vector<float> Envelope(MediaItem_Take* take, double itemLength);

// Zones gardées (secondes depuis le début de l'item), d'après l'enveloppe et les réglages
std::vector<std::pair<double, double>> Regions(const std::vector<float>& env, double itemLength, const Settings& s);

// Items audio sélectionnés : coupe et suppression des silences. Renvoie le nombre d'items traités.
int Apply(const Settings& s);
int ApplyWithSaved();                // avec les réglages mémorisés (clic sur l'icône, action)

} // namespace rvf::rmsil
