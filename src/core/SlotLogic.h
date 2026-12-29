#pragma once
// Logique pure des slots d'inserts virtuels (aucune dépendance à REAPER : testable seule).
//
// Principe : REAPER n'a pas de trous dans une chaîne FX. On attribue à chaque plugin un
// numéro de slot (1..N) mémorisé par GUID dans la piste. L'ordre réel de la chaîne suit
// toujours l'ordre croissant des slots ; les slots sans plugin sont des « trous ».

#include <map>
#include <string>
#include <vector>

namespace rvf::slots {

constexpr int kSlotCount = 16;   // comme Cubase
// Slot du plugin réservé (Channel EQ) quand il n'est pas en tête de chaîne (EQ en Post, après les
// inserts) : trié après tous les slots, jamais affiché, jamais mémorisé. En tête : slot 0.
constexpr int kPinnedPost = 1 << 20;

struct Entry
{
    std::string guid;
    int slot = 0;   // 1-based
};

using SlotMap = std::map<std::string, int>;   // GUID -> slot

// Sérialisation du mapping stocké dans P_EXT:rvf_slots ("{guid}=3;{guid}=5;")
SlotMap     Parse(const std::string& text);
std::string Serialize(const std::vector<Entry>& entries);

// Attribue un slot à chaque plugin (guids dans l'ordre réel de la chaîne).
// Le plus grand nombre possible de plugins garde son slot mémorisé ; ceux ajoutés ou
// déplacés hors de rvfCubaseLayout se glissent dans les trous (premier slot libre après le
// précédent), et on ne décale les suivants que s'il n'y a plus de place.
// `changed` passe à true si le résultat diffère du mapping stocké (à réécrire).
// `pinned` : plugin réservé (EQ de voie) : slot 0 en tête de chaîne (Pre), kPinnedPost ailleurs (Post),
// jamais affiché ni renuméroté.
std::vector<Entry> Assign(const SlotMap& stored, const std::vector<std::string>& chainGuids, bool* changed,
                          const std::string& pinned = std::string());

// Nombre de slots à afficher : 16, ou plus si des plugins vont au-delà.
int DisplayCount(const std::vector<Entry>& entries);

// Déplace le plugin d'indice `fx` vers `targetSlot`. Si le slot est occupé, les deux
// plugins échangent leurs slots (comme un glisser-déposer dans Cubase).
// Renvoie les entrées triées par slot = nouvel ordre de chaîne voulu.
std::vector<Entry> PlanMove(std::vector<Entry> entries, int fx, int targetSlot);

// Position dans la chaîne où insérer un nouveau plugin destiné à `slot`.
int InsertPosition(const std::vector<Entry>& entries, int slot);

// Indice du plugin occupant `slot`, ou -1 si le slot est libre.
int FxAtSlot(const std::vector<Entry>& entries, int slot);

} // namespace rvf::slots
