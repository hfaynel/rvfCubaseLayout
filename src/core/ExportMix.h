#pragma once
// « Export Audio Mixdown » façon Cubase, sur le moteur de rendu de REAPER : réglages du projet
// (GetSetProjectInfo RENDER_*), puis « File: Render project, using the most recent render settings ».
// La vitesse (rendu temps réel = « Online render ») n'est pas dans l'API : on la règle dans la fenêtre
// Render de REAPER (menu de vitesse + « Save settings »), ouverte et refermée aussitôt.
// Constrain Delay Compensation est relâché pendant l'export et rétabli ensuite.
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf::exportmix {

enum Range { Locators = 0, CycleMarkers = 1, EntireProject = 2 };
enum After { DoNothing = 0, OpenFolder = 1, AddToProject = 2 };

struct Settings;
enum FileType { Wav = 0, Mp3 = 1 };
enum Mp3Mode  { Mp3Cbr = 0, Mp3Vbr = 1 };
const char* FileExtension(const Settings& s);   // ".wav" / ".mp3"

struct Settings
{
    bool includeMaster = true;
    std::vector<std::string> trackGuids;   // pistes exportées (stems)
    int  range = Locators;
    std::string name, path;
    bool uniqueNames = false;              // Conflicts : créer un nom unique au lieu d'écraser
    int  sampleRate = 0;                   // 0 = celle du projet
    int  bitDepth = 24;                    // 16, 24, 32 (virgule flottante)
    int  channels = 2;
    int  fileType = Wav;                   // Wav ou Mp3
    int  mp3Mode = Mp3Cbr;                 // Mp3Cbr ou Mp3Vbr
    int  mp3Bitrate = 320;                 // CBR : kb/s
    int  mp3Quality = 9;                   // VBR : 0..9 = 10 % .. 100 % (fenêtre Render de REAPER)
    bool mp3Best = false;                  // « Maximum bitrate/quality » de LAME (320 kb/s, meilleur encodage)
    bool realtime = false;
    bool releaseConstrain = true;          // couper Constrain Delay Compensation pendant l'export
    int  after = DoNothing;
};

bool        HasHardwareInserts();          // ReaInsert actif : export temps réel obligatoire
bool        Busy();
const std::string& LastMessage();          // résultat du dernier export (affiché dans la fenêtre)
// Fichier(s) qui seraient écrits (Preview) : nom final, avec le nom unique si demandé
std::string PreviewName(const Settings& s);
// Lance l'export (à appeler hors du dessin : deferred::Post). onDone : appelé à la fin (true = réussi).
void        Start(const Settings& s, void (*onDone)(bool ok) = nullptr);

} // namespace rvf::exportmix
