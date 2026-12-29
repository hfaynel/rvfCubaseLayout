#pragma once
// Met une session Pro Tools lue par PtxReader en forme pour un DAW : ordre et dossiers, routage par
// pistes au lieu de bus, clips stéréo regroupés, fichiers audio trouvés, positions en secondes.
// Toujours sans REAPER : un autre moteur peut partir de cette structure (RppWriter est le seul à
// connaître le format de REAPER).
#include "ptx/PtxReader.h"

namespace ptx {

struct Media
{
    std::string path;        // trouvé, ou emplacement attendu
    bool found = false;
};

struct Clip
{
    std::string name;
    size_t media = 0;        // index dans Arrangement::media
    double start = 0, offset = 0, length = 0;   // secondes
    int side = 0;            // -1 = moitié gauche, +1 = moitié droite, 0 = fichier entier
    int pair = 0;            // même numéro (> 0) pour les deux moitiés d'un clip stéréo
};

struct Receive { size_t from = 0; double gain = 1, pan = 0; };

struct OutTrack
{
    size_t source = 0;       // index dans Session::tracks
    int folderOpen = 0;      // 1 = ouvre un dossier
    int folderClose = 0;     // nombre de dossiers fermés après cette piste
    double gain = 1;
    bool panCompensated = false;   // piste mono vers un bus stéréo : -3 dB au centre
    double panL = 0, panR = 0;     // mono : panL seul
    bool toParent = true;    // vers le dossier parent, ou le master à la racine
    std::vector<Receive> receives;
    std::vector<Clip> clips;
    uint32_t vcaLead = 0, vcaFollow = 0;   // masques de groupes
};

struct TempoPoint { double time = 0, bpm = 120; int num = 0, den = 0; };   // num = 0 : pas de signature
struct OutMarker  { int number = 0; std::string name; double start = 0, end = 0; int rgb = -1; };

struct Report
{
    std::string session, app;
    std::vector<std::string> counts, missing, plugins, check;
    std::string Text() const;   // en anglais, une ligne par élément
};

struct Arrangement
{
    uint32_t sampleRate = 48000;
    double masterGain = 1;
    std::vector<OutTrack> tracks;
    std::vector<Media> media;
    std::vector<TempoPoint> tempo;   // au moins un point, à 0, avec signature
    std::vector<OutMarker> markers;
    Report report;
};

// sessionPath (UTF-8) sert à trouver les fichiers audio
Arrangement Arrange(const Session& s, const std::string& sessionPath);

} // namespace ptx
