// Tests du cœur de l'import Pro Tools (src/ptx), sans REAPER.
//   ptx_tests                        cas synthétiques, fichiers tronqués, octets modifiés ou aléatoires
//   ptx_tests <session> [out.rpp]    affiche ce qui est lu d'une vraie session, écrit le projet REAPER
//   ptx_tests --sample <dossier>     écrit une session synthétique et ses WAV, pour l'essai dans REAPER
#include "ptx/RppWriter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

using namespace ptx;
namespace fs = std::filesystem;

namespace {

int g_failed = 0, g_checks = 0;
void Expect(bool ok, const char* what, int line)
{
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAILED line %d: %s\n", line, what); }
}
#define CHECK(x) Expect((x), #x, __LINE__)

// --- Fabrication de blocs (mêmes conventions que les tests Rust d'OpenPT) -------------------------------

template <typename T> void Le(Bytes& v, T x) { for (size_t i = 0; i < sizeof(T); ++i) v.push_back(uint8_t(uint64_t(x) >> (8 * i))); }
void Add(Bytes& v, const Bytes& x) { v.insert(v.end(), x.begin(), x.end()); }
void Raw(Bytes& v, const char* s) { v.insert(v.end(), s, s + std::strlen(s)); }
Bytes Blk(uint16_t type, const Bytes& content)
{
    Bytes v{ 0x5A, 1, 0 };
    Le<uint32_t>(v, uint32_t(content.size() + 2));
    Le<uint16_t>(v, type);
    Add(v, content);
    return v;
}
Bytes Text(const std::string& s)
{
    Bytes v;
    Le<uint32_t>(v, (uint32_t)s.size());
    v.insert(v.end(), s.begin(), s.end());
    return v;
}
Bytes TrackBlock(uint8_t code, const std::string& name, bool stereo, uint8_t id = 0)
{
    Bytes c{ code, 0 };
    Add(c, Text(name));
    c.push_back(stereo);
    c.resize(c.size() + (id ? 23 : 8), 0);
    if (id) c.resize(c.size() + 16, id);   // identifiant de 16 octets, 24 octets après le nom
    return Blk(0x251A, c);
}
Bytes Header(uint8_t seed)
{
    Bytes v;
    Raw(v, "\x03" "0010111100101011");
    v.push_back(0); v.push_back(5); v.push_back(seed);
    return v;
}
Bytes Format(uint32_t rate)
{
    Bytes c{ 3, 24 };
    Le<uint32_t>(c, rate);
    return Blk(0x1028, c);
}
Bytes Encrypt(Bytes v)
{
    const uint8_t k = uint8_t(v[0x13] * 0x5D);
    for (size_t i = 0x14; i < v.size(); ++i) v[i] ^= uint8_t(uint8_t(i >> 12) * k);
    return v;
}

// Cas de base des tests Rust
Bytes Basic(uint8_t seed)
{
    Bytes p = Header(seed);
    Add(p, Format(48000));
    Bytes list;
    for (int i = 0; i < 2; ++i)
    {
        Add(list, TrackBlock(5, "Master 1", true));
        Add(list, TrackBlock(0, "Kick", false));
        Add(list, TrackBlock(2, "Verb", true));
    }
    Add(p, Blk(0x2519, list));
    p.resize(9000, 0);
    Bytes files = Text("Session");
    for (const char* f : { "Kick_01.wav", "Snare_01.wav" }) { Add(files, Text(f)); Raw(files, "EVAW"); }
    Add(p, Blk(0x103A, files));
    return Encrypt(p);
}

// --- Session complète ---------------------------------------------------------------------------------------

Bytes PathBlock(uint16_t type, const std::string& name)   // chemin nommé : identifiant 2A, puis le nom
{
    Bytes c{ 0x2A, 0, 0, 0 };
    c.resize(12, 0xFF);
    Add(c, Text(name));
    return Blk(type, c);
}
Bytes OutBlock(const std::string& target, double db, double l, double r)
{
    Bytes c, lv(45, 0);
    const auto put = [&](size_t at, double v) { const int32_t x = (int32_t)std::lround(v); std::memcpy(&lv[at], &x, 4); };
    put(1, db * 10); put(13, l); put(41, r);   // dixièmes de dB, pan en %
    Add(c, PathBlock(0x260E, target));
    Add(c, Blk(0x1029, lv));
    return Blk(0x260D, c);
}
struct SendDef { const char* to; double db, pan; };
Bytes Strip(const std::string& name, const std::string& in, const Bytes& out, std::vector<SendDef> sends = {},
            const char* plugin = nullptr)
{
    Bytes c = Blk(0x2619, Text(name));
    if (plugin)
    {
        Bytes i(16, 0);
        Raw(i, "Digi""abcd");
        i.resize(28, 0);
        Raw(i, "<PluginName>"); Raw(i, plugin); Raw(i, "</PluginName>");
        Add(c, Blk(0x1038, i));
    }
    Add(c, out);
    for (const SendDef& s : sends) Add(c, OutBlock(s.to, s.db, s.pan, 0));
    if (!in.empty())
    {
        Add(c, Text(in));
        c.insert(c.end(), { 0, 0, 0, 0, 0x2A });
    }
    c.resize(c.size() + 12, 0xFF);
    return Blk(0x261B, c);
}
Bytes RegionBlock(const std::string& name, uint32_t file, uint32_t offset, uint32_t length)
{
    Bytes c(9, 0);
    Add(c, Text(name));
    c.insert(c.end(), { 0, 0x40, 0x40, 0, 0 });
    Le<uint32_t>(c, offset);
    Le<uint32_t>(c, length);
    Add(c, Blk(0x2628, { 0, 0 }));
    Le<uint32_t>(c, file);
    return Blk(0x2629, c);
}
struct Ev { uint32_t region, start; bool fade = false; };
Bytes Playlist(const std::string& track, std::vector<Ev> evs)
{
    Bytes c = Text(track);
    for (const Ev& e : evs)
    {
        Bytes p{ 0, 0 };
        Le<uint32_t>(p, e.region);
        p.push_back(0);
        Le<uint32_t>(p, e.start);
        p.resize(20, 0);
        Bytes b = Blk(0x104F, p);
        b.resize(44, 0);
        b.push_back(e.fade);
        Add(c, Blk(0x1050, b));
    }
    return Blk(0x1052, c);
}
Bytes Bus1(const std::string& name, uint32_t ch, bool hardware)
{
    Bytes c{ 0, 0 };
    Add(c, Text(name));
    Le<uint32_t>(c, ch);
    if (hardware) Add(c, Blk(0x2600, { 0, 0 }));
    return Blk(0x2602, c);
}
Bytes TempoBlock(std::vector<std::pair<uint64_t, double>> evs)
{
    Bytes c;
    Raw(c, "Tempo");
    for (const auto& e : evs)
    {
        Raw(c, "TMS");
        c.resize(c.size() + 16, 0);
        Le<uint64_t>(c, kTickZero + e.first);
        c.resize(c.size() + 2, 0);
        uint64_t raw;
        std::memcpy(&raw, &e.second, 8);
        Le<uint64_t>(c, raw);
    }
    return Blk(0x2028, c);
}
Bytes MeterBlock(std::vector<Meter> ms)
{
    Bytes c;
    Raw(c, "Meter");
    c.resize(c.size() + 6, 0);
    Le<uint32_t>(c, (uint32_t)ms.size());
    for (const Meter& m : ms)
    {
        Bytes e(8, 0);
        Le<uint32_t>(e, m.bar); Le<uint32_t>(e, m.num); Le<uint32_t>(e, m.den);
        e.resize(36, 0);
        Add(c, e);
    }
    return Blk(0x2029, c);
}
Bytes MarkerBlock(uint16_t number, const std::string& name, uint64_t start, uint64_t end, int16_t color)
{
    Bytes c;
    Le<uint16_t>(c, number);
    c.insert(c.end(), { 0, 3, 1, 0 });
    Add(c, Text(name));
    const size_t after = c.size();
    Le<uint64_t>(c, start);
    Le<uint64_t>(c, end);
    c.resize(after + 163, 0);
    Le<uint16_t>(c, (uint16_t)color);
    c.resize(400, 0);
    return Blk(0x2077, c);
}
constexpr uint64_t kTickFlag = 0x40ull << 56;

Bytes Full()
{
    Bytes p = Header(0xAB);
    Bytes app{ 0 };
    Add(app, Text("Pro Tools (synthetic)"));
    Add(p, Blk(0x0003, app));
    Add(p, Format(48000));
    Bytes t;
    Add(t, TrackBlock(5, "Master 1", true, 1));
    Add(t, TrackBlock(0x0B, "Drums", true, 2));
    Add(t, TrackBlock(0, "Kick", false, 3));
    Add(t, TrackBlock(0, "Overheads", true, 4));
    Add(t, TrackBlock(0, "Bass", false, 5));
    Add(t, TrackBlock(2, "Verb", true, 6));
    Add(t, TrackBlock(9, "VCA 1", false, 7));
    Add(t, TrackBlock(1, "Keys MIDI", false, 8));
    Add(t, TrackBlock(0, "Print", true, 9));
    Add(p, Blk(0x2519, t));
    // Dossier Drums : Kick, Overheads
    Bytes f;
    Le<uint32_t>(f, 1);
    f.push_back(0); f.resize(f.size() + 16, 2);
    Le<uint32_t>(f, 2);
    for (uint8_t id : { uint8_t(3), uint8_t(4) }) { f.push_back(0); f.resize(f.size() + 16, id); }
    Add(p, Blk(0x210C, f));

    Add(p, Strip("Master 1", "", OutBlock("Out 1-2", -6.0, -100, 100), {}, "Limiter & Co"));
    Add(p, Strip("Drums", "Drum Bus", OutBlock("Out 1-2", 0, -100, 100)));
    Add(p, Strip("Kick", "In 1", OutBlock("Drum Bus", -3.0, 0, 0), { { "Verb Bus", -12.0, 25 }, { "Out 3-4", 0, 0 } }, "EQ III"));
    Add(p, Strip("Overheads", "", OutBlock("Drum Bus", 0, -50, 100)));
    Add(p, Strip("Bass", "", OutBlock("Out 1-2", 2.0, -100, 0), { { "Nowhere", 0, 0 } }));
    Add(p, Strip("Verb", "Verb Bus", OutBlock("Out 1-2", 0, -100, 100)));
    Add(p, Strip("Print", "Mix Bus", OutBlock("Lost Bus", 0, -100, 100)));
    for (const char* n : { "Out 1-2", "Out 3-4" }) Add(p, Bus1(n, 2, true));
    for (const char* n : { "Drum Bus", "Verb Bus", "Nowhere", "Mix Bus", "Lost Bus", "Unused" }) Add(p, Bus1(n, 2, false));

    Bytes files = Text("Synthetic");
    for (const char* n : { "Kick_01.wav", "OH_01.L.wav", "OH_01.R.wav", "Bass_01.wav" }) { Add(files, Text(n)); Raw(files, "EVAW"); }
    files.resize(files.size() + 10, 0);
    Add(p, Blk(0x103A, files));
    Bytes r;
    Add(r, RegionBlock("Kick_01-01", 0, 24000, 48000));
    Add(r, RegionBlock("OH_01.L", 1, 0, 96000));
    Add(r, RegionBlock("OH_01.R", 2, 0, 96000));
    Add(r, RegionBlock("Bass_01", 3, 0, 48000));
    Add(p, Blk(0x262A, r));
    Bytes pl;
    Add(pl, Playlist("Kick", { { 0, 48000 }, { 0, 144000 }, { 0, 150000, true }, { 77, 0 } }));
    Add(pl, Playlist("Overheads", { { 1, 48000 } }));
    Add(pl, Playlist("Overheads", { { 2, 48000 } }));
    Add(pl, Playlist("Bass", { { 3, 0 } }));
    Add(p, Blk(0x1054, pl));

    Add(p, TempoBlock({ { 0, 120.0 }, { 8 * kTicksPerQuarter, 60.0 } }));
    Add(p, MeterBlock({ { 1, 4, 4 }, { 3, 3, 4 } }));
    Add(p, MarkerBlock(1, "Verse \"A\"", 48000, 48000, 8));
    Add(p, MarkerBlock(2, "Chorus", kTickFlag | (kTickZero + 9 * kTicksPerQuarter), kTickFlag | (kTickZero + 10 * kTicksPerQuarter), -31));

    Bytes g = Text("VCA grp");
    g.resize(g.size() + 7, 0);
    Le<uint32_t>(g, 2);
    Le<uint16_t>(g, 2); Le<uint16_t>(g, 4);
    Le<uint16_t>(g, 0xFFFE);
    g.resize(g.size() + 8, 0);
    Le<uint16_t>(g, 6);
    Add(p, Blk(0x202A, g));
    return Encrypt(p);
}

// --- Tests ------------------------------------------------------------------------------------------------------

bool Contains(const std::vector<std::string>& v, const char* s)
{
    return std::any_of(v.begin(), v.end(), [&](const std::string& x) { return x.find(s) != std::string::npos; });
}
bool Near(double a, double b) { return std::fabs(a - b) < 1e-6; }

void RustCases()
{
    Bytes d;
    Le<uint64_t>(d, kTickZero + 61440000);
    d[7] = 0x40;
    auto p = PositionAt(d, 0);
    CHECK(p && p->ticks && p->value == 61440000);
    d.clear();
    Le<uint64_t>(d, 630000);
    p = PositionAt(d, 0);
    CHECK(p && !p->ticks && p->value == 630000);
    CHECK(!PositionAt(d, 1));

    Session s;
    CHECK(Read(Basic(0xFE), &s) == Error::None);
    CHECK(s.sampleRate == 48000 && s.bitDepth == 24);
    CHECK(s.tracks.size() == 3);
    CHECK(s.tracks[0].name == "Master 1" && s.tracks[0].kind == TrackKind::Master && s.tracks[0].stereo);
    CHECK(s.tracks[1].name == "Kick" && s.tracks[1].kind == TrackKind::Audio && !s.tracks[1].stereo);
    CHECK(s.tracks[2].name == "Verb" && s.tracks[2].kind == TrackKind::Aux && s.tracks[2].stereo);
    CHECK(s.audioFiles.size() == 2 && s.audioFiles[0].name == "Kick_01.wav" && s.audioFiles[1].name == "Snare_01.wav");
    CHECK(s.audioFiles[0].folder == "Session");

    Bytes m = MarkerBlock(1, "Verse", 502740, 502740, 13);
    Add(m, MarkerBlock(2, "Verse", 837900, 502740, -31));
    size_t budget = 100;
    const auto found = Blocks(m, 0, m.size(), 0, budget);
    std::vector<const Block*> all;
    for (const Block& b : found) all.push_back(&b);
    Session t;
    ReadTimeline(m, all, t);
    CHECK(t.markers.size() == 2 && t.markers[0].color == 13 && t.markers[1].color == -1);
    for (const Marker& x : t.markers) CHECK(!x.start.ticks && x.start.value == 502740);

    for (const auto& [seed, key] : { std::pair<int, int>{ 0xFE, 0x46 }, { 0xAB, 0x1F }, { 0x4D, 0xF9 } })
        CHECK(uint8_t(seed * 0x5D) == key);
    const char* bad = "not a session";
    CHECK(Read(Bytes(bad, bad + std::strlen(bad)), &s) == Error::NotPtx);
    CHECK(Read(Bytes(), &s) == Error::NotPtx);
    Bytes shortHeader = Header(1);
    shortHeader.pop_back();
    CHECK(Read(shortHeader, &s) == Error::Truncated);
}

void FullSession()
{
    Session s;
    CHECK(Read(Full(), &s) == Error::None);
    CHECK(s.app == "Pro Tools (synthetic)" && s.tracks.size() == 9);
    CHECK(s.regions.size() == 4 && s.placements.size() == 6 && s.skippedEvents == 1);
    CHECK(s.tracks[2].folder == "Drums" && s.tracks[3].folder == "Drums" && s.tracks[4].folder.empty());
    CHECK(s.tracks[2].output == "Drum Bus" && s.tracks[2].input == "In 1" && Near(s.tracks[2].volumeDb, -3));
    CHECK(s.tracks[2].sends.size() == 2 && Near(s.tracks[2].sends[0].levelDb, -12) && Near(s.tracks[2].sends[0].pan, 0.25));
    CHECK(s.tracks[2].inserts.size() == 1 && s.tracks[2].inserts[0].name == "EQ III" && s.tracks[2].inserts[0].manufacturer == "Digi");
    CHECK(s.busses.size() == 5);   // « Unused » n'est pas utilisé
    CHECK(s.groups.size() == 1 && s.groups[0].vca && *s.groups[0].vca == 6);
    CHECK(s.tempos.size() == 2 && s.meters.size() == 2);

    const Arrangement a = Arrange(s, "Z:/nowhere/Synthetic.ptx");
    CHECK(a.tracks.size() == 8);   // le master n'a pas de piste
    const auto at = [&](const char* n) -> const OutTrack& {
        for (const OutTrack& t : a.tracks) if (s.tracks[t.source].name == n) return t;
        std::printf("missing track %s\n", n);
        std::exit(1);
    };
    CHECK(Near(a.masterGain, std::pow(10, -6.0 / 20)));
    CHECK(at("Drums").folderOpen == 1 && at("Overheads").folderClose == 1);
    CHECK(at("Kick").toParent && at("Drums").receives.empty());   // le bus du dossier = son parent
    CHECK(at("Verb").receives.size() == 1 && Near(at("Verb").receives[0].gain, std::pow(10, -12.0 / 20)));
    CHECK(at("Kick").panCompensated && !at("Overheads").panCompensated);
    CHECK(Near(at("Bass").panL, -1));
    CHECK(Near(at("Overheads").panL, -0.5) && Near(at("Overheads").panR, 1));
    CHECK(!at("Print").toParent);
    CHECK(at("Kick").clips.size() == 2 && Near(at("Kick").clips[0].start, 1) && Near(at("Kick").clips[0].offset, 0.5) && Near(at("Kick").clips[0].length, 1));
    const auto& oh = at("Overheads").clips;
    CHECK(oh.size() == 2 && oh[0].side == -1 && oh[1].side == 1 && oh[0].pair == oh[1].pair && oh[0].pair > 0 && oh[0].name == "OH_01");
    CHECK(at("VCA 1").vcaLead == 1 && at("Kick").vcaFollow == 1 && at("Bass").vcaFollow == 1);
    // 8 noires à 120 = 4 s ; la mesure 3 y commence aussi ; ensuite une noire dure 1 s
    CHECK(a.tempo.size() == 2 && Near(a.tempo[1].time, 4) && Near(a.tempo[1].bpm, 60) && a.tempo[1].num == 3);
    CHECK(a.markers.size() == 2 && Near(a.markers[0].start, 1) && a.markers[0].rgb == 0xF63232);
    CHECK(Near(a.markers[1].start, 5) && Near(a.markers[1].end, 6));
    CHECK(a.report.missing.size() == 4);
    CHECK(Contains(a.report.plugins, "Kick: EQ III"));
    CHECK(Contains(a.report.check, "Print (Lost Bus)") && Contains(a.report.check, "Kick > Out 3-4") && Contains(a.report.check, "Bass > Nowhere"));
    CHECK(Contains(a.report.check, "special event") && Contains(a.report.check, "1 clip has no readable"));

    const auto rpp = WriteRpp(a, s);
    CHECK(Contains(rpp, "'Verse \"A\"'") && Contains(rpp, "FREEMODE 1") && Contains(rpp, "GROUP_FLAGS"));
    int depth = 0;
    for (const std::string& l : rpp)
    {
        const size_t i = l.find_first_not_of(' ');
        depth += l[i] == '<' ? 1 : l[i] == '>' ? -1 : 0;
        CHECK(l.find('\n') == std::string::npos);
    }
    CHECK(depth == 0);
}

// Noms du fichier : jamais un autre dossier ni un partage réseau
void HostileNames()
{
    Session s;
    s.sampleRate = 48000;
    Track t;
    t.name = "\"'`<>\n%s%n";
    s.tracks.push_back(t);
    s.regions.push_back({ "r", 0u, 0, 48000 });
    s.placements.push_back({ 0, 0, 0, 0, false });
    s.audioFiles.push_back({ "\\\\evil\\share\\a.wav", "..\\.." });
    const Arrangement a = Arrange(s, "Z:/nowhere/S.ptx");
    CHECK(a.media.size() == 1 && a.media[0].path.find("evil") == std::string::npos && a.media[0].path.find("a.wav") != std::string::npos);
    for (const std::string& l : WriteRpp(a, s)) CHECK(l.find('\n') == std::string::npos);

    // Dossiers en boucle : toutes les pistes restent là, une seule fois
    Session c;
    for (const char* n : { "A", "B", "C" }) { Track f; f.name = n; f.kind = TrackKind::Folder; c.tracks.push_back(f); }
    c.tracks[0].folder = "B"; c.tracks[1].folder = "A"; c.tracks[2].folder = "C";
    CHECK(Arrange(c, "Z:/nowhere/S.ptx").tracks.size() == 3);
}

void Digest(const Bytes& b)   // ne doit ni planter ni sortir des bornes
{
    Session s;
    if (Read(b, &s) == Error::None) WriteRpp(Arrange(s, "Z:/nowhere/S.ptx"), s);
}

void Damaged()
{
    std::mt19937 rng(1234);
    const Bytes full = Full(), basic = Basic(0xFE);
    for (size_t n = 0; n <= full.size(); ++n) Digest(Bytes(full.begin(), full.begin() + n));
    for (size_t n = 0; n <= basic.size(); n += 7) Digest(Bytes(basic.begin(), basic.begin() + n));
    // Octets modifiés après déchiffrement : la structure reste assez bonne pour aller loin
    Bytes plain;
    CHECK(Decrypt(full, &plain) == Error::None);
    static const uint8_t kEdge[] = { 0, 1, 2, 0x5A, 0x7F, 0x80, 0xFE, 0xFF };
    for (int i = 0; i < 20000; ++i)
    {
        Bytes x = plain;
        const int n = 1 + int(rng() % 12);
        for (int k = 0; k < n; ++k) x[0x14 + rng() % (x.size() - 0x14)] = rng() % 2 ? kEdge[rng() % 8] : uint8_t(rng());
        Digest(Encrypt(x));
    }
    // Octets aléatoires après un en-tête valable, avec beaucoup de débuts de blocs
    for (int i = 0; i < 2000; ++i)
    {
        Bytes x = Header(uint8_t(rng()));
        const size_t n = rng() % 6000;
        while (x.size() < n) x.push_back(rng() % 4 ? uint8_t(rng() % 4 ? 0 : rng()) : uint8_t(0x5A));
        Digest(Encrypt(x));
        Bytes y(n);
        for (uint8_t& c : y) c = uint8_t(rng());
        Digest(y);
    }
    // Plus de blocs que permis : lecture partielle signalée, mémoire bornée
    Bytes many = Header(0);
    const Bytes tiny = Blk(0x1111, {});
    while (many.size() < 40u << 20) Add(many, tiny);
    Session s;
    CHECK(Read(many, &s) == Error::None && s.limited);
}

// --- Outils ----------------------------------------------------------------------------------------------------------

void WriteWav(const fs::path& p, double seconds, float value)
{
    const uint32_t n = uint32_t(seconds * 48000);
    Bytes b;
    Raw(b, "RIFF"); Le<uint32_t>(b, 36 + n * 2); Raw(b, "WAVEfmt "); Le<uint32_t>(b, 16);
    Le<uint16_t>(b, 1); Le<uint16_t>(b, 1); Le<uint32_t>(b, 48000); Le<uint32_t>(b, 96000); Le<uint16_t>(b, 2); Le<uint16_t>(b, 16);
    Raw(b, "data"); Le<uint32_t>(b, n * 2);
    for (uint32_t i = 0; i < n; ++i) Le<int16_t>(b, int16_t(value * 32767));
    std::ofstream(p, std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size());
}

int Sample(const char* dir)
{
    const fs::path d = dir;
    fs::create_directories(d / "Audio Files");
    const Bytes b = Full();
    std::ofstream(d / "Synthetic.ptx", std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size());
    WriteWav(d / "Audio Files" / "Kick_01.wav", 2, 0.5f);
    WriteWav(d / "Audio Files" / "OH_01.L.wav", 2, 0.25f);
    WriteWav(d / "Audio Files" / "OH_01.R.wav", 2, 0.125f);
    return 0;   // Bass_01.wav manque exprès
}

int Dump(const char* path, const char* rpp)
{
    std::ifstream f(fs::path(path), std::ios::binary);
    const Bytes b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Session s;
    if (const Error e = Read(b, &s); e != Error::None) { std::printf("%s\n", ErrorText(e)); return 1; }
    static const char* kKinds[] = { "Audio", "Midi", "Aux", "Master", "Vca", "Folder", "Other" };
    for (const Track& t : s.tracks)
    {
        std::printf("%-6s %-6s %s | folder=%s in=%s out=%s vol=%.1f pan=", kKinds[(int)t.kind], t.stereo ? "stereo" : "mono",
                    t.name.c_str(), t.folder.c_str(), t.input.c_str(), t.output.c_str(), t.volumeDb);
        for (double v : t.pan) std::printf("%.2f ", v);
        std::printf("\n");
        for (const Send& x : t.sends) std::printf("         send %c -> %s %.1f dB pan %.2f\n", 'A' + x.slot, x.target.c_str(), x.levelDb, x.pan);
    }
    for (const AudioFile& x : s.audioFiles) std::printf("file %s (in %s)\n", x.name.c_str(), x.folder.c_str());
    for (size_t i = 0; i < std::min<size_t>(s.placements.size(), 60); ++i)
    {
        const Placement& p = s.placements[i];
        std::printf("clip %s ch%d @%llu%s region %u\n", s.tracks[p.track].name.c_str(), p.channel, (unsigned long long)p.start,
                    p.longForm ? " (long)" : "", p.region);
    }
    for (const Tempo& t : s.tempos) std::printf("tempo %llu %.3f\n", (unsigned long long)t.tick, t.bpm);
    for (const Meter& m : s.meters) std::printf("meter bar %u %u/%u\n", m.bar, m.num, m.den);
    const Arrangement a = Arrange(s, fs::absolute(fs::path(path)).u8string());
    std::printf("\n%s", a.report.Text().c_str());
    if (rpp)
    {
        std::ofstream o(fs::path(rpp), std::ios::binary);
        for (const std::string& l : WriteRpp(a, s)) o << l << "\r\n";
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && !std::strcmp(argv[1], "--sample")) return Sample(argv[2]);
    if (argc >= 2) return Dump(argv[1], argc > 2 ? argv[2] : nullptr);
    const auto t0 = std::chrono::steady_clock::now();
    RustCases();
    FullSession();
    HostileNames();
    Damaged();
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%d checks, %d failed, %.1f s\n", g_checks, g_failed, sec);
    return g_failed ? 1 : 0;
}
