#pragma once
// Formes d'automation : logique pure, aucune
// dépendance à REAPER (testable seule, comme SlotLogic).
//
// Une forme = des points normalisés (t et v entre 0 et 1) sur un cycle de lengthQN noires. Déposée sur
// une lane, elle devient un automation item de REAPER : t est étalé sur la longueur de l'item, v sur
// la plage de l'enveloppe (l'échelle propre de l'enveloppe, fader par exemple, est appliquée par
// l'appelant avec ScaleToEnvelopeMode).

#include <string>
#include <vector>

namespace rvf::shapes {

// Formes de segment de REAPER (point -> point suivant)
enum SegShape { Linear = 0, Square = 1, SlowStartEnd = 2, FastStart = 3, FastEnd = 4, Bezier = 5 };

struct ShapePoint
{
    double t = 0.0, v = 0.0;   // normalisés 0..1
    int    shape = Linear;     // forme du segment qui part de ce point
    double tension = 0.0;      // segments Bézier : -1..1
};

struct Shape
{
    std::string id;            // « factory:pump-1-4 » ou « user:<catégorie>/<nom> »
    std::string name, category;
    double lengthQN = 4.0;     // durée d'un cycle, en noires
    bool   loop = false;       // l'item boucle sur ce cycle (D_LOOPSRC)
    bool   factory = false;    // forme d'usine (générée, jamais écrite sur le disque)
    std::vector<ShapePoint> pts;   // triés par t
};

// Point d'enveloppe en temps projet (secondes) et valeur dans [minV, maxV]
struct EnvPoint
{
    double time = 0.0, value = 0.0;
    int    shape = Linear;
    double tension = 0.0;
};

// Catégories, dans l'ordre d'affichage (« User » : formes enregistrées sans catégorie)
const std::vector<std::string>& Categories();

// Formes d'usine (générées en code, mêmes valeurs à chaque lancement)
const std::vector<Shape>& FactoryShapes();

// Valeur de la forme en t (0..1), selon la forme de chaque segment (vignettes, aperçus)
double Evaluate(const Shape& s, double t);
// n valeurs régulièrement espacées de t = 0 à t = 1 (n >= 2)
std::vector<double> Resample(const Shape& s, int n);

// Points de la forme sur [pos, pos + lenSec], valeurs étalées sur [minV, maxV]
std::vector<EnvPoint> ToEnvelope(const Shape& s, double pos, double lenSec, double minV, double maxV);
// Inverse (« Save to Shapes ») : points d'enveloppe -> points normalisés sur [t0, t0 + len] et
// [minV, maxV], triés, bornés à 0..1
std::vector<ShapePoint> FromEnvelope(const std::vector<EnvPoint>& pts, double t0, double len, double minV, double maxV);

// Fichier .json d'une forme utilisateur :
//   { "name": "...", "category": "...", "lengthQN": 4, "loop": true,
//     "points": [ [t, v, shape, tension], ... ] }
std::string ToJson(const Shape& s);
bool        FromJson(const std::string& text, Shape* out, std::string* error = nullptr);

// Nom de fichier sûr (caractères interdits par Windows remplacés)
std::string SafeFileName(const std::string& name);

} // namespace rvf::shapes
