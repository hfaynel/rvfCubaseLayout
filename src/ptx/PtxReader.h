#pragma once
// Lecteur de sessions Pro Tools (.ptx, .ptxt) : cœur pur, sans REAPER, ImGui ni Windows.
// Porté du module Rust « ptx » d'OpenPT (licence MIT, voir LICENSE-OpenPT.txt). Le format n'est pas
// documenté : tout vient de la rétro-ingénierie, plusieurs champs reposent sur des heuristiques.
//
// Le fichier est une donnée non sûre : chaque lecture est bornée, chaque liste est plafonnée.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ptx {

using Bytes = std::vector<uint8_t>;

enum class TrackKind { Audio, Midi, Aux, Master, Vca, Folder, Other };

struct Insert
{
    std::string manufacturer;        // code de 4 caractères
    std::string product;             // idem
    std::string name;                // vide si le fichier ne le donne pas
    size_t stateOffset = 0;          // état du plugin dans les données déchiffrées (non copié)
    size_t stateSize = 0;
};

struct Send
{
    int slot = 0;                    // 0 = A
    std::string target;
    double levelDb = 0;
    double pan = 0;                  // -1 .. 1
};

struct Track
{
    std::string name;
    TrackKind kind = TrackKind::Audio;
    uint8_t code = 0;                // code brut du type (utile pour Other)
    bool stereo = false;
    std::vector<Insert> inserts;
    std::string input, output;       // vides si inconnus
    double volumeDb = 0;
    std::vector<double> pan;         // vide = non lu, 1 valeur (mono) ou 2 (stéréo : gauche, droite)
    std::vector<Send> sends;
    std::string folder;              // nom du dossier parent, vide à la racine
};

struct Region
{
    std::string name;
    std::optional<uint32_t> file;    // index dans audioFiles
    uint64_t offset = 0, length = 0; // échantillons
};

struct Placement
{
    size_t track = 0;                // index dans tracks
    int channel = 0;                 // 0 = gauche ou mono, 1 = droite
    uint32_t region = 0;
    uint64_t start = 0;              // échantillons
    bool longForm = false;           // position écrite sur 48 bits avec un décalage de 10^12
};

struct Position
{
    bool ticks = false;              // true : 960 000 unités par noire ; false : échantillons
    uint64_t value = 0;
};

struct Marker
{
    uint16_t number = 0;
    std::string name;
    Position start, end;
    int color = -1;                  // index de palette, -1 = aucune
};

struct Group
{
    std::string name;
    std::vector<size_t> members;     // index dans tracks
    std::optional<size_t> vca;
};

struct AudioFile { std::string name, folder; };
struct Bus       { std::string name; bool stereo = false; };
struct Tempo     { uint64_t tick = 0; double bpm = 120; };
struct Meter     { uint32_t bar = 1, num = 4, den = 4; };

struct Session
{
    std::string app;
    uint32_t sampleRate = 0;         // 0 = inconnue
    int bitDepth = 0;
    std::vector<Track> tracks;       // noms uniques
    std::vector<AudioFile> audioFiles;
    std::vector<Region> regions;
    std::vector<Placement> placements;
    std::vector<Bus> busses;
    std::vector<std::string> hardware;   // sorties matérielles et leurs sous-chemins utilisés
    std::vector<Tempo> tempos;
    std::vector<Meter> meters;
    std::vector<Marker> markers;
    std::vector<Group> groups;
    size_t skippedEvents = 0;        // événements marqués spéciaux (probablement des fondus)
    bool limited = false;            // un plafond a été atteint : lecture incomplète
};

struct Block
{
    uint16_t type = 0;
    size_t offset = 0, start = 0, end = 0;
    std::vector<Block> children;
};

enum class Error { None, NotPtx, Truncated, TooLarge };
const char* ErrorText(Error e);

constexpr uint64_t kTickZero = 1000000000000ull;
constexpr uint64_t kTicksPerQuarter = 960000;
constexpr size_t   kMaxFileSize = size_t(512) << 20;

bool  IsPtx(const uint8_t* d, size_t n);
Error Decrypt(const Bytes& in, Bytes* out);
// budget : nombre de blocs encore permis (plafond d'allocation), décrémenté
std::vector<Block> Blocks(const Bytes& d, size_t start, size_t end, int depth, size_t& budget);
std::optional<Position> PositionAt(const Bytes& d, size_t at);
void  ReadTimeline(const Bytes& d, const std::vector<const Block*>& all, Session& s);
Error Read(const Bytes& file, Session* out);

} // namespace ptx
