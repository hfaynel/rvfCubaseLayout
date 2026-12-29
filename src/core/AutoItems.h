#pragma once
// Automation items de REAPER : plage des enveloppes, création d'un item à
// partir d'une forme de la bibliothèque. À appeler hors du dessin (deferred::Post).
#include "core/ReaperApi.h"
#include "core/ShapeLogic.h"
#include <string>

namespace rvf::autoitems {

// Plage des valeurs de l'enveloppe, dans ses propres unités (celles d'InsertEnvelopePoint) :
// volume = position de fader (0 à +6 dB), pan / largeur = -1..1, paramètre de plugin = son min..max,
// sinon 0..1. *square : enveloppe à paliers (mute...).
void Range(TrackEnvelope* env, double* minV, double* maxV, bool* square = nullptr);

// Crée un automation item sur [pos, pos + len] avec les points de la forme sur un cycle de « cycle »
// secondes (bouclé si loop), nommé comme la forme. Un seul point d'annulation. Renvoie l'indice de
// l'item, -1 en cas d'échec.
int InsertShape(TrackEnvelope* env, const shapes::Shape& shape, double pos, double len, double cycle, bool loop);

// Item d'un pool à une position (les indices changent quand REAPER retrie les items), -1 sinon
int  Find(TrackEnvelope* env, int pool, double pos);
void Select(TrackEnvelope* env, int idx, bool add);   // seulement lui (add : ajouté / retiré)
void SelectPool(int pool);                            // toutes les copies d'un pool
int  UnpoolAction();                                  // « Un-pool » de REAPER (0 si introuvable)
int  GlueAction();                                    // « Glue automation items » (0 si introuvable)
// Copie d'un item : même pool, ou indépendante (points recopiés)
void Copy(TrackEnvelope* env, int pool, double srcPos, double newPos, bool independent);

// Premier item sélectionné du projet
struct Selected { TrackEnvelope* env = nullptr; int idx = -1, pool = 0; double pos = 0.0; };
bool FindSelected(Selected* out);

// Un cycle de la source de l'item en forme normalisée (aperçu, « Save to Shapes »)
bool ItemShape(TrackEnvelope* env, int i, shapes::Shape* out);
// Enregistre l'item dans la bibliothèque ; renvoie l'id de la forme (vide en cas d'échec)
std::string SaveToShapes(TrackEnvelope* env, int i, const std::string& name = {}, const std::string& category = {});
// Points sélectionnés de l'enveloppe sélectionnée -> forme (count : points trouvés)
std::string SaveSelectedPoints(const std::string& name, const std::string& category, int* count);
// Remplace le contenu de l'item (toutes ses copies) par une forme ; un point d'annulation
void ReplaceShape(TrackEnvelope* env, int i, const shapes::Shape& shape);
// Tension moyenne des segments Bézier de l'item (any : il y en a) ; la règle sur tous
double Tension(TrackEnvelope* env, int i, bool* any);
void   SetTension(TrackEnvelope* env, int i, double tension);

} // namespace rvf::autoitems
