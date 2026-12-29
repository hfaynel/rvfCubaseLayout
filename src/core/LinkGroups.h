#pragma once
// Link de la MixConsole façon Cubase (« Link Channels ») : des pistes liées réglées ensemble, avec le
// choix des réglages liés (Volume, Pan, Mute, Solo, Record, Monitor, Selection).
//
// Comportement de REAPER : un Link est un groupe de pistes de REAPER (1 à 32), ses pistes en lead et
// follow pour chaque réglage lié (VOLUME, PAN + WIDTH, MUTE, SOLO, RECARM). Volume et pan suivent donc
// partout (nos faders passent par CSurf_On*ChangeEx avec les groupes, la console et les surfaces de
// REAPER aussi), en relatif. Mute / solo / armement : recopiés par nos boutons (trk::CopyToLinked).
// Monitor et Selection n'existent pas dans les groupes de REAPER : portés par l'extension.
//
// Données : membre = P_EXT:rvf_link (numéro du groupe) ; groupe = ProjExtState rvfStudio / link_<n>
// (« réglages|nom ») et nom du groupe de REAPER (TRACK_GROUP_NAME:n). À appeler hors du dessin
// pour tout ce qui écrit.
#include <string>
#include <vector>

class MediaTrack;
typedef unsigned int ImU32;

namespace rvf::link {

enum Param : unsigned
{
    Volume    = 1u << 0,
    Pan       = 1u << 1,   // pan et largeur
    Mute      = 1u << 2,
    Solo      = 1u << 3,
    Record    = 1u << 4,
    Monitor   = 1u << 5,
    Selection = 1u << 6,
    AllParams = (1u << 7) - 1,
};
constexpr unsigned kDefaultParams = Volume | Mute | Solo | Record | Monitor | Selection;

struct Group
{
    int         id = 0;          // 1..32 (groupe de REAPER)
    std::string name;
    unsigned    params = kDefaultParams;
    std::vector<MediaTrack*> members;
};

int   GroupOf(MediaTrack* tr);                 // 0 : pas liée
bool  Get(int id, Group* out);                 // false : pas de Link de ce numéro
std::vector<Group> All();                      // Links du projet (au moins une piste)
ImU32 Color(int id);                           // pastille du Link sur les tranches

// Lie les pistes (au moins 2) dans un nouveau Link ; renvoie son numéro (0 : plus de groupe libre).
// Une piste déjà liée quitte son ancien Link. Un point d'annulation.
int  Create(const std::vector<MediaTrack*>& tracks, const std::string& name, unsigned params);
void Edit(int id, const std::string& name, unsigned params);   // nom et réglages liés
void Unlink(const std::vector<MediaTrack*>& tracks);           // ces pistes quittent leur Link
std::string NextName();                                        // « Link 1 », « Link 2 »...

// Pistes liées à tr pour ce réglage (clé de GetMediaTrackInfo : D_VOL, B_MUTE, I_SOLO, I_RECARM,
// I_RECMON...) ; vide si pas liée ou réglage non lié
std::vector<MediaTrack*> Followers(MediaTrack* tr, const char* key);
bool Shares(MediaTrack* a, MediaTrack* b, const char* key);    // même Link, ce réglage lié
// Réglage suivi par REAPER lui-même (volume, pan, largeur) : nos recopies ne doivent pas s'y ajouter
bool NativeKey(const char* key);

void Poll();   // timer : Selection (une piste liée sélectionnée sélectionne les autres)

} // namespace rvf::link
