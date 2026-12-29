#pragma once
// Pistes globales façon Cubase (Signature + Tempo), posées sur la piste master de REAPER :
// le tempo et les signatures de REAPER vivent dans la carte de tempo du projet (marqueurs de
// tempo / signature, enveloppe « Tempo map » de la master).
#include "core/ReaperApi.h"
#include <vector>

namespace rvf::tempo {

struct Signature
{
    double time = 0.0;
    int    num = 4, den = 4;
    int    marker = -1;   // index du marqueur de tempo (-1 : signature du projet, sans marqueur)
};

// Changements de signature, dans l'ordre (le premier est toujours au début du projet)
std::vector<Signature> Signatures();

double BpmAt(double time);
void   SignatureAt(double time, int* num, int* den);

// Contenu de menu : choisir une signature (à appeler entre BeginPopup / EndPopup).
// sig.marker = -1 et time > 0 : nouvelle signature à cet instant.
void SignatureMenu(const Signature& sig, bool canRemove);

// Déplace un changement de signature au début d'une mesure (index de mesure REAPER, 0 = première)
void MoveToMeasure(const Signature& sig, int measure);

// Contenu de menu : modifier un point de tempo (BPM, forme, suppression), double-clic dans la lane
void TempoPointMenu(int marker);

// Lane de l'enveloppe de tempo (sous la piste master)
bool TempoLaneShown();
void ToggleTempoLane();

} // namespace rvf::tempo
