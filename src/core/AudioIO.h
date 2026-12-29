#pragma once
// Bus d'entrée / de sortie façon « Audio Connections » de Cubase : des noms donnés aux ports de la
// carte son (« Neve 1073 » = entrées 3/4...). REAPER ne permet pas de changer ses propres alias de
// canaux par l'API : ces bus sont à nous (ExtState io_in / io_out) et s'affichent dans nos fenêtres
// (entrée d'enregistrement, sortie de piste). Côté REAPER, un bus d'entrée = une valeur de
// I_RECINPUT (mono : port, stéréo : 1024 | port, multicanal : 2048 | port, sur les canaux de la piste) ;
// un bus de sortie = un envoi matériel de la piste (multicanal : I_SRCCHAN = (canaux / 2) << 10).
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf::audioio {

enum Dir { In, Out };

struct Bus
{
    std::string name;
    int channels = 1;   // 1 = mono, 2 = stéréo, 4 / 6 / 8... = multicanal (ports consécutifs, comme REAPER)
    int port = 0;       // premier port matériel (0 = premier canal de la carte)
};

std::vector<Bus>& Buses(Dir d);   // chargés au premier appel

// Configurations de haut-parleurs proposées, comme Cubase (Mono, Stereo, Quadro, 5.1, 7.1...).
// Au-delà de la stéréo, REAPER ne gère que des nombres de canaux pairs.
extern const int kSpeakerChannels[];
extern const int kSpeakerCount;
const char* SpeakerName(int channels);              // « Stereo », « 5.1 », « 16 Channels »...
std::string ChannelName(int channels, int index);   // « Left », « C », « LFE », « Ch 9 »...
void        Save(Dir d);

// Effet externe (matériel analogique) : envoi vers des sorties de la carte, retour par des entrées,
// comme les External Effects de Cubase. Inséré sur une piste avec ReaInsert (plugin de REAPER).
struct ExtFx
{
    std::string name;
    int    channels = 2;      // 1 = mono, 2 = stéréo (ports consécutifs)
    int    sendPort = 0;      // première sortie de la carte (vers l'appareil)
    int    returnPort = 0;    // première entrée de la carte (retour de l'appareil)
    double delayMs = 0.0;     // aller-retour de l'appareil (compensé par REAPER)
    double sendGainDb = 0.0;
    double returnGainDb = 0.0;
};
std::vector<ExtFx>& Effects();    // ExtState io_fx
void        SaveEffects();
bool        Connected(const ExtFx& fx);         // ports d'envoi et de retour présents sur la carte
// Insère ReaInsert dans la chaîne (slot / remplacement : FxSlots), le règle sur l'appareil et le
// renomme ; renvoie l'index de l'effet, -1 en cas d'échec. replaceFx >= 0 : remplace cet effet.
int         InsertExternalEffect(MediaTrack* tr, const ExtFx& fx, int slot, int replaceFx);
// Délai relevé sur un ReaInsert déjà inséré pour cet appareil (même nom), après son « Ping detect » ;
// false si aucun n'est trouvé dans le projet (pistes et Master)
bool        DelayFromInserted(const ExtFx& fx, double* delayMs);
double      SampleRate();                       // fréquence de la carte (Hz), 48000 par défaut

int         NumPorts(Dir d);                    // canaux de la carte son (pilote actif)
const char* PortName(Dir d, int i);             // nom du pilote (ou alias de REAPER), "" si absent
void        DeviceName(Dir d, char* buf, int n);
bool        Connected(Dir d, const Bus& b);     // tous ses ports existent sur la carte actuelle

// Entrées
int         RecInputOf(const Bus& b);           // valeur I_RECINPUT du bus
// Bus qui correspond à une entrée d'enregistrement. Multicanal : le nombre de canaux est celui de la
// piste (tr), sans piste on prend le premier bus multicanal qui commence à ce port.
const Bus*  InputBusFor(int recInput, MediaTrack* tr = nullptr);
void        SetRecInputBus(MediaTrack* tr, const Bus& b);   // I_RECINPUT, et assez de canaux sur la piste

// Sorties (envoi matériel de la piste)
const Bus*  OutputBusOf(MediaTrack* tr);        // bus de sortie de la piste, ou nullptr
void        SetOutputBus(MediaTrack* tr, const Bus& b);   // envoi matériel vers le bus (remplace celui d'un autre bus)
void        ClearOutputBus(MediaTrack* tr);     // retire les envois matériels vers nos bus
// Master : ses sorties matérielles sont ses envois matériels. Le bus choisi les remplace TOUS
// (sinon la sortie par défaut 1/2 de REAPER resterait active en plus du bus)
void        SetMasterOutputBus(MediaTrack* master, const Bus& b);
void        MasterOutputLabel(MediaTrack* master, char* buf, int n);   // bus, ports bruts, ou « None »

// Écoute rapide du master (vérification d'une oreille, du mono, de la stéréo), sans plugin : les sorties
// matérielles du master recâblées, le mix lui-même (pan, largeur, plugins) intact.
//   Flip : chaque paire de sortie en deux sorties mono croisées (gauche -> port de droite, droite -> port de
//          gauche), au même niveau ;
//   Mid  : (G + D) / 2 sur les deux ports (G et D à -6 dB vers chacun) ;
//   Side : (G - D) / 2 sur les deux ports (D en phase inversée).
// Les sorties d'avant sont gardées (ProjExtState rvfStudio / master_flip) et recréées au retour en Normal.
enum class Listen { Normal, Flip, Mid, Side };
bool        MasterOutputStereo(MediaTrack* master);   // sorties du master toutes en paires stéréo (ni quad, ni 5.1...)
Listen      MasterListen(MediaTrack* master);
void        SetMasterListen(MediaTrack* master, Listen mode);   // hors du dessin ; sans point d'annulation
void        OpenWindow();                       // action « Show/hide Audio Connections » (ouvre la fenêtre)

} // namespace rvf::audioio
