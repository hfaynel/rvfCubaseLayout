// Mise en forme d'une session Pro Tools. Le principe du mapping (bus -> piste aux qui l'écoute, paires
// gauche / droite, recherche des fichiers, couleurs des marqueurs) suit l'import d'OpenPT :
// Copyright (c) 2026 BourrinAudio and the OpenPT contributors — licence MIT (LICENSE-OpenPT.txt).
#include "ptx/Arrange.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace ptx {

namespace fs = std::filesystem;

namespace {

constexpr size_t kNone = size_t(-1);
constexpr size_t kMaxReceives = 65536;
constexpr int    kMaxFolderDepth = 64;
constexpr double kMaxSeconds = 7 * 86400.0;      // au-delà, position aberrante

double Gain(double db) { return db <= -144.0 ? 0.0 : std::pow(10.0, std::min(db, 24.0) / 20.0); }

std::string Fmt(const char* f, double v)
{
    char b[64];
    std::snprintf(b, sizeof(b), f, v);
    return b;
}

std::string Count(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

bool Ends(const std::string& s, const char* e)
{
    const std::string x = e;
    return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
}

std::string Side(const std::string& s) { return Ends(s, ".L") || Ends(s, ".R") ? s.substr(0, s.size() - 2) : s; }

// --- Fichiers audio -----------------------------------------------------------------------------------

// Dernier élément seulement : le nom vient du fichier, il ne doit pas pouvoir désigner un autre dossier
// ni un partage réseau
std::string Leaf(const std::string& s)
{
    const size_t i = s.find_last_of("\\/:");
    std::string n = i == std::string::npos ? s : s.substr(i + 1);
    return n == "." || n == ".." ? std::string() : n;
}

class AudioFinder
{
public:
    explicit AudioFinder(const std::string& session) : m_dir(fs::u8path(session).parent_path().make_preferred()) {}

    Media Find(const AudioFile& f)
    {
        const std::string name = Leaf(f.name);
        const fs::path expected = m_dir / "Audio Files" / fs::u8path(name);
        if (name.empty()) return { m_dir.u8string(), false };
        for (const fs::path& d : Folders(Leaf(f.folder)))
            if (IsFile(d / fs::u8path(name))) return { (d / fs::u8path(name)).u8string(), true };
        // Dernier recours : n'importe où sous le dossier de la session
        IndexSession();
        const auto it = m_index.find(Key(fs::u8path(name)));
        if (it != m_index.end()) return { it->second.u8string(), true };
        return { expected.u8string(), false };
    }

private:
    static bool IsFile(const fs::path& p) { std::error_code e; return fs::is_regular_file(p, e); }
    static bool IsDir(const fs::path& p) { std::error_code e; return fs::is_directory(p, e); }
    static std::wstring Key(const fs::path& p)
    {
        std::wstring s = p.wstring();
        for (wchar_t& c : s) c = (wchar_t)std::towlower(c);
        return s;
    }
    static std::vector<fs::path> SubDirs(const fs::path& p)
    {
        std::vector<fs::path> out;
        std::error_code e;
        for (fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, e), end;
             !e && it != end && out.size() < 2000; it.increment(e))
        {
            std::error_code e2;
            if (it->is_directory(e2)) out.push_back(it->path());
        }
        return out;
    }

    // Dossiers où chercher : celui que le fichier nomme (près de la session), puis ceux de la session
    const std::vector<fs::path>& Folders(const std::string& folder)
    {
        const auto found = m_folders.find(folder);
        if (found != m_folders.end()) return found->second;
        std::vector<fs::path> dirs;
        if (!folder.empty())
        {
            const fs::path f = fs::u8path(folder);
            fs::path hit;
            for (const fs::path& root : { m_dir, m_dir.parent_path() })
            {
                if (IsDir(root / f)) { hit = root / f; break; }
                for (const fs::path& sub : SubDirs(root))
                    if (IsDir(sub / f)) { hit = sub / f; break; }
                if (!hit.empty()) break;
            }
            if (!hit.empty())
            {
                dirs.push_back(hit);
                for (fs::path& p : SubDirs(hit)) dirs.push_back(std::move(p));
            }
        }
        dirs.push_back(m_dir / "Audio Files");
        dirs.push_back(m_dir);
        return m_folders.emplace(folder, std::move(dirs)).first->second;
    }

    void IndexSession()
    {
        if (m_indexed) return;
        m_indexed = true;
        std::error_code e;
        size_t n = 0;
        for (fs::recursive_directory_iterator it(m_dir, fs::directory_options::skip_permission_denied, e), end;
             !e && it != end && ++n < 50000; it.increment(e))
        {
            if (it.depth() >= 3) it.disable_recursion_pending();
            std::error_code e2;
            if (it->is_regular_file(e2)) m_index.emplace(Key(it->path().filename()), it->path());
        }
    }

    fs::path m_dir;
    std::unordered_map<std::string, std::vector<fs::path>> m_folders;
    std::unordered_map<std::wstring, fs::path> m_index;
    bool m_indexed = false;
};

// --- Mise en forme ------------------------------------------------------------------------------------

constexpr int kMarkerColors[24] = {
    0x2832FF, 0x4614FF, 0x6600FF, 0x9302DE, 0xD746DC, 0xFF7CD6, 0xFB358E, 0xFA2D5F,
    0xF63232, 0xFA5F23, 0xFA9114, 0xF2BC00, 0xE0E000, 0x8EE802, 0x5AE40F, 0x28DE28,
    0x19DE5A, 0x19E18C, 0x23E4BE, 0x2CE6E4, 0x34C3F5, 0x3F9AFF, 0x376EFF, 0x304EFF
};

class Builder
{
public:
    Builder(const Session& s, const std::string& path) : m_s(s), m_path(path) {}

    Arrangement Run()
    {
        m_a.sampleRate = m_s.sampleRate ? m_s.sampleRate : 48000;
        if (!m_s.sampleRate) Check("The sample rate could not be read: 48000 Hz is assumed.");
        if (m_s.limited) Check("The file holds more data than expected (it may be damaged): only a part was read.");
        Order();
        Masters();
        Levels();
        Routing();
        Clips();
        Vcas();
        TempoMap();
        Markers();
        Summary();
        return std::move(m_a);
    }

private:
    const Track& Src(size_t out) const { return m_s.tracks[m_a.tracks[out].source]; }
    void Check(const std::string& s) { m_a.report.check.push_back(s); }

    // Liste courte dans une seule ligne du rapport
    void CheckList(const std::string& title, const std::vector<std::string>& items)
    {
        if (items.empty()) return;
        std::string s = title + " ";
        const size_t n = std::min<size_t>(items.size(), 12);
        for (size_t i = 0; i < n; ++i) s += (i ? ", " : "") + items[i];
        if (items.size() > n) s += ", and " + std::to_string(items.size() - n) + " more";
        Check(s + ".");
    }

    // Ordre des pistes : celui de la session, chaque dossier suivi de son contenu. Les masters n'ont
    // pas de piste.
    void Order()
    {
        const size_t n = m_s.tracks.size();
        std::unordered_map<std::string, size_t> byName;
        for (size_t i = 0; i < n; ++i) byName.emplace(m_s.tracks[i].name, i);
        std::vector<std::vector<size_t>> children(n);
        std::vector<size_t> roots;
        for (size_t i = 0; i < n; ++i)
        {
            if (m_s.tracks[i].kind == TrackKind::Master) continue;
            const auto it = m_s.tracks[i].folder.empty() ? byName.end() : byName.find(m_s.tracks[i].folder);
            if (it != byName.end() && it->second != i && m_s.tracks[it->second].kind == TrackKind::Folder)
                children[it->second].push_back(i);
            else roots.push_back(i);
        }
        m_out.assign(n, kNone);
        const std::function<void(size_t, size_t, int)> emit = [&](size_t i, size_t parent, int depth) {
            if (m_out[i] != kNone) return;
            const size_t me = m_a.tracks.size();
            m_out[i] = me;
            OutTrack t;
            t.source = i;
            m_a.tracks.push_back(t);
            m_parent.push_back(parent);
            if (children[i].empty() || depth >= kMaxFolderDepth) return;
            for (size_t c : children[i]) emit(c, me, depth + 1);
            if (m_a.tracks.size() > me + 1)
            {
                m_a.tracks[me].folderOpen = 1;
                ++m_a.tracks.back().folderClose;
            }
        };
        for (size_t i : roots) emit(i, kNone, 0);
        // Dossiers en boucle ou trop profonds (fichier abîmé) : à la racine
        for (size_t i = 0; i < n; ++i)
            if (m_s.tracks[i].kind != TrackKind::Master && m_out[i] == kNone) emit(i, kNone, 0);
    }

    void Plugins(const Track& t)
    {
        if (t.inserts.empty()) return;
        std::string s = t.name + ": ";
        for (size_t i = 0; i < t.inserts.size(); ++i)
        {
            const Insert& x = t.inserts[i];
            s += (i ? ", " : "") + (x.name.empty() ? "[" + x.manufacturer + "/" + x.product + "]" : x.name);
        }
        m_a.report.plugins.push_back(s);
    }

    bool Hardware(const std::string& n) const { return m_hardware.count(n) > 0 || m_hardware.count(Side(n)) > 0; }

    void Masters()
    {
        m_hardware.insert(m_s.hardware.begin(), m_s.hardware.end());
        std::map<std::string, size_t> outputs;
        for (const Track& t : m_s.tracks)
        {
            Plugins(t);
            if (t.kind != TrackKind::Master)
            {
                if (Hardware(t.output)) ++outputs[Side(t.output)];
                continue;
            }
            if (t.output.empty() || Hardware(t.output))
            {
                if (m_mainOut.empty() && !m_mainMaster.size())
                {
                    m_mainMaster = t.name;
                    m_mainOut = Side(t.output);
                    m_a.masterGain = Gain(t.volumeDb);
                }
                else Check("Master fader \"" + t.name + "\" (" + t.output + ", " + Fmt("%.1f", t.volumeDb) +
                           " dB) is not imported: REAPER has one master track, already set from \"" + m_mainMaster + "\".");
            }
            else m_busGain[Side(t.output)] = { t.name, t.volumeDb };
        }
        if (m_mainOut.empty())
        {
            size_t best = 0;
            for (const auto& o : outputs) if (o.second > best) { best = o.second; m_mainOut = o.first; }
        }
    }

    void Levels()
    {
        // Tous les pans stéréo à 0 / 0 : valeur sans doute mal lue (tout deviendrait mono)
        bool any = false, panRead = false;
        for (const Track& t : m_s.tracks)
            if (t.pan.size() == 2) { any = true; panRead = panRead || t.pan[0] != 0 || t.pan[1] != 0; }
        if (any && !panRead) Check("Stereo pan positions look unreadable in this file: left at full width.");
        for (OutTrack& t : m_a.tracks)
        {
            const Track& s = m_s.tracks[t.source];
            t.gain = Gain(s.volumeDb);
            const auto clamp = [](double v) { return std::clamp(v, -1.0, 1.0); };
            if (Wide(s))
            {
                t.panL = s.pan.size() == 2 && panRead ? clamp(s.pan[0]) : -1;
                t.panR = s.pan.size() == 2 && panRead ? clamp(s.pan[1]) : 1;
            }
            else if (s.pan.size() == 1) t.panL = clamp(s.pan[0]);
        }
    }

    static bool Wide(const Track& t) { return t.stereo || t.kind == TrackKind::Folder || t.kind == TrackKind::Vca; }

    void Routing()
    {
        // Pistes qui écoutent chaque bus. Une piste audio l'enregistre : elle ne le fait pas entendre ici.
        std::unordered_map<std::string, std::vector<size_t>> listeners;
        std::unordered_map<std::string, std::string> printed;
        for (size_t i = 0; i < m_a.tracks.size(); ++i)
        {
            const Track& t = Src(i);
            if (t.input.empty() || Hardware(t.input)) continue;
            if (t.kind == TrackKind::Audio) printed.emplace(Side(t.input), t.name);
            else if (t.kind != TrackKind::Midi && t.kind != TrackKind::Vca) listeners[Side(t.input)].push_back(i);
        }
        std::unordered_map<std::string, bool> stereo;
        for (const Bus& b : m_s.busses) stereo[Side(b.name)] = b.stereo;

        std::vector<std::string> silent, prints, noOutput, otherOut, lostSends, hwSends;
        std::set<std::string> gainOnParent;
        for (size_t i = 0; i < m_a.tracks.size(); ++i)
        {
            OutTrack& t = m_a.tracks[i];
            const Track& s = Src(i);
            const std::string bus = Side(s.output);
            const bool sounding = s.kind == TrackKind::Audio || s.kind == TrackKind::Aux || s.kind == TrackKind::Other;
            const auto bs = stereo.find(bus);
            t.panCompensated = sounding && !s.stereo && (bs == stereo.end() || bs->second);
            if (bs != stereo.end() && !bs->second && !s.stereo) t.panL = 0;   // vers un bus mono : pas de pan

            if (s.output.empty()) { if (sounding) noOutput.push_back(s.name); }
            else if (Hardware(s.output)) { if (bus != m_mainOut) otherOut.push_back(s.name + " (" + s.output + ")"); }
            else
            {
                const auto l = listeners.find(bus);
                if (l == listeners.end())
                {
                    const auto p = printed.find(bus);
                    if (p != printed.end()) prints.push_back(s.name + " (" + bus + ")");
                    else if (listeners.empty()) otherOut.push_back(s.name + " (" + s.output + ")");
                    else { t.toParent = false; silent.push_back(s.name + " (" + s.output + ")"); }
                }
                else
                {
                    const size_t route = RoutingFolder(i);
                    t.toParent = false;
                    for (size_t to : l->second)
                    {
                        if (to == i) continue;
                        if (to == route) { t.toParent = true; if (m_busGain.count(bus)) gainOnParent.insert(bus); }
                        else AddReceive(to, i, BusGain(bus), 0);
                    }
                }
            }
            for (const Send& x : s.sends)
            {
                const std::string target = Side(x.target);
                const std::string label = s.name + " > " + x.target;
                if (Hardware(x.target)) { hwSends.push_back(label); continue; }
                const auto l = listeners.find(target);
                if (l == listeners.end()) { lostSends.push_back(label); continue; }
                for (size_t to : l->second)
                    if (to != i && AddReceive(to, i, Gain(x.levelDb) * BusGain(target), s.stereo ? 0 : std::clamp(x.pan, -1.0, 1.0)))
                        ++m_sends;
            }
        }
        CheckList("No output found for these tracks, sent to the master:", noOutput);
        CheckList("Output other than the main one, sent to the master:", otherOut);
        CheckList("Output to a bus recorded by an audio track (print), sent to the master:", prints);
        CheckList("Output to a bus that no aux track listens to, so not sent anywhere (as in Pro Tools):", silent);
        CheckList("Sends to a bus that no aux track listens to, not imported:", lostSends);
        CheckList("Sends to a hardware output, not imported:", hwSends);
        for (const auto& b : m_busGain)
        {
            char v[32];
            std::snprintf(v, sizeof(v), "%.1f dB", b.second.second);
            Check("Master fader \"" + b.second.first + "\" (" + b.first + ", " + v + ") has no track: " +
                  (gainOnParent.count(b.first) ? "set this level by hand on the folder that receives the bus."
                                               : "its level is applied to the sends into the bus."));
        }
        if (m_receivesFull) Check("Too many sends: some were dropped.");
    }

    // Dossier de routage (qui écoute un bus) par lequel passe la sortie « parent » de la piste
    size_t RoutingFolder(size_t i) const
    {
        for (size_t p = m_parent[i]; p != kNone; p = m_parent[p])
            if (!Src(p).input.empty()) return p;
        return kNone;
    }

    double BusGain(const std::string& bus) const
    {
        const auto it = m_busGain.find(bus);
        return it == m_busGain.end() ? 1.0 : Gain(it->second.second);
    }

    bool AddReceive(size_t to, size_t from, double gain, double pan)
    {
        if (m_receives >= kMaxReceives) { m_receivesFull = true; return false; }
        ++m_receives;
        m_a.tracks[to].receives.push_back({ from, gain, pan });
        return true;
    }

    // --- Clips ---

    size_t MediaOf(uint32_t file)
    {
        const auto it = m_mediaOf.find(file);
        if (it != m_mediaOf.end()) return it->second;
        const size_t id = m_a.media.size();
        m_a.media.push_back(m_finder.Find(m_s.audioFiles[file]));
        if (!m_a.media.back().found) m_a.report.missing.push_back(m_a.media.back().path);
        m_mediaOf.emplace(file, id);
        return id;
    }

    void AddClip(OutTrack& t, const Placement& p, int side, int pair)
    {
        const Region& r = m_s.regions[p.region];
        const double sr = m_a.sampleRate;
        Clip c;
        c.name = pair || side ? Side(r.name) : r.name;
        c.media = MediaOf(*r.file);
        c.start = (double)p.start / sr;
        c.offset = (double)r.offset / sr;
        c.length = (double)r.length / sr;
        c.side = side;
        c.pair = pair;
        t.clips.push_back(std::move(c));
    }

    void Clips()
    {
        std::vector<std::vector<Placement>> placed(m_a.tracks.size());
        std::vector<std::set<std::tuple<uint64_t, int, uint32_t>>> seen(m_a.tracks.size());
        size_t broken = 0, extra = 0, longForm = 0;
        const double limit = kMaxSeconds * m_a.sampleRate;
        for (const Placement& p : m_s.placements)
        {
            const size_t out = m_out[p.track];
            if (out == kNone) continue;
            const Region* r = p.region < m_s.regions.size() ? &m_s.regions[p.region] : nullptr;
            if (!r || !r->file || *r->file >= m_s.audioFiles.size() || r->length == 0 ||
                (double)p.start + (double)r->length > limit) { ++broken; continue; }
            if (p.channel > 1) { ++extra; continue; }
            if (!seen[out].insert({ p.start, p.channel, p.region }).second) continue;   // liste en double
            if (p.longForm) ++longForm;
            placed[out].push_back(p);
        }
        const auto name = [&](const Placement& p) -> const std::string& { return m_s.regions[p.region].name; };
        for (size_t i = 0; i < placed.size(); ++i)
        {
            auto& list = placed[i];
            std::stable_sort(list.begin(), list.end(), [](const Placement& a, const Placement& b) {
                return std::tie(a.start, a.channel) < std::tie(b.start, b.channel); });
            OutTrack& t = m_a.tracks[i];
            for (size_t a = 0; a < list.size();)
            {
                // Clips qui commencent au même endroit : gauches [a, m), droites [m, z)
                size_t z = a, m = a;
                while (z < list.size() && list[z].start == list[a].start) { if (list[z].channel == 0) m = z + 1; ++z; }
                for (size_t k = 0; k < std::max(m - a, z - m); ++k)
                {
                    const Placement* l = a + k < m ? &list[a + k] : nullptr;
                    const Placement* r = m + k < z ? &list[m + k] : nullptr;
                    if (l && r && *m_s.regions[l->region].file != *m_s.regions[r->region].file)
                    {
                        ++m_pairs;
                        AddClip(t, *l, -1, m_pairs);
                        AddClip(t, *r, 1, m_pairs);
                    }
                    else if (l) AddClip(t, *l, Src(i).stereo && !r && Ends(name(*l), ".L") ? -1 : 0, 0);
                    else AddClip(t, *r, Ends(name(*r), ".R") ? 1 : 0, 0);
                }
                a = z;
            }
            m_clips += t.clips.size();
        }
        std::sort(m_a.report.missing.begin(), m_a.report.missing.end());
        m_a.report.missing.erase(std::unique(m_a.report.missing.begin(), m_a.report.missing.end()), m_a.report.missing.end());
        if (broken) Check(Count(broken, "clip has", "clips have") + " no readable audio file or position, not imported.");
        if (extra) Check(Count(extra, "clip belongs", "clips belong") + " to channel 3 and up (surround), not imported.");
        if (longForm) Check(Count(longForm, "clip position uses", "clip positions use") +
                            " a less known form of the file format: compare them with the original session.");
        if (m_s.skippedEvents) Check(Count(m_s.skippedEvents, "special event", "special events") +
                                     " (most likely fades) not imported.");
    }

    // --- VCA, tempo, marqueurs ---

    void Vcas()
    {
        int n = 0;
        size_t dropped = 0;
        std::vector<std::string> plain;
        for (const Group& g : m_s.groups)
        {
            const size_t lead = g.vca && m_s.tracks[*g.vca].kind == TrackKind::Vca ? m_out[*g.vca] : kNone;
            if (lead == kNone) { plain.push_back(g.name); continue; }
            if (n >= 32) { ++dropped; continue; }
            const uint32_t bit = 1u << n++;
            m_a.tracks[lead].vcaLead |= bit;
            for (size_t m : g.members) if (m_out[m] != kNone && m_out[m] != lead) m_a.tracks[m_out[m]].vcaFollow |= bit;
        }
        m_vcas = (size_t)n;
        CheckList("Edit / mix groups, not imported:", plain);
        if (dropped) Check(Count(dropped, "VCA group", "VCA groups") + " over the limit of 32, not imported.");
    }

    void TempoMap()
    {
        struct Event { double bpm = 0; int num = 0, den = 0; };
        std::map<uint64_t, Event> events;
        constexpr uint64_t kMaxTick = 1000000000000000ull;
        std::map<uint32_t, Meter> meters;
        for (const Meter& m : m_s.meters)
        {
            const uint32_t bar = std::max<uint32_t>(m.bar, 1);
            if (bar > 1000000 || m.num < 1 || m.num > 255 || m.den < 1 || m.den > 64 || (m.den & (m.den - 1))) continue;
            meters[bar] = m;
        }
        if (meters.empty() || meters.begin()->first > 1) meters[1] = Meter{};
        uint64_t tick = 0;
        uint32_t bar = 1;
        Meter cur;
        for (const auto& [at, m] : meters)
        {
            tick += uint64_t(at - bar) * cur.num * 4 * kTicksPerQuarter / cur.den;
            if (tick > kMaxTick) break;
            bar = at;
            cur = m;
            events[tick].num = (int)m.num;
            events[tick].den = (int)m.den;
        }
        std::vector<Tempo> tempos = m_s.tempos;
        std::stable_sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
        for (const Tempo& t : tempos) if (t.tick <= kMaxTick) events[t.tick].bpm = t.bpm;
        if (tempos.empty()) Check("No tempo found in the file: 120 BPM is assumed.");

        double bpm = events[0].bpm > 0 ? events[0].bpm : !tempos.empty() ? tempos.front().bpm : 120;
        double time = 0;
        uint64_t last = 0;
        for (const auto& [at, e] : events)
        {
            time += double(at - last) / double(kTicksPerQuarter) * 60.0 / bpm;
            last = at;
            if (e.bpm > 0) bpm = e.bpm;
            m_ticks.push_back(at);
            m_a.tempo.push_back({ time, bpm, e.num, e.den });
        }
    }

    double Seconds(const Position& p) const
    {
        if (!p.ticks) return (double)p.value / m_a.sampleRate;
        const size_t i = size_t(std::upper_bound(m_ticks.begin(), m_ticks.end(), p.value) - m_ticks.begin()) - 1;
        return m_a.tempo[i].time + double(p.value - m_ticks[i]) / double(kTicksPerQuarter) * 60.0 / m_a.tempo[i].bpm;
    }

    void Markers()
    {
        size_t broken = 0;
        for (const Marker& m : m_s.markers)
        {
            OutMarker o;
            o.number = m.number;
            o.name = m.name;
            o.start = Seconds(m.start);
            o.end = std::max(o.start, Seconds(m.end));
            if (m.color >= 0 && m.color < 24) o.rgb = kMarkerColors[m.color];
            if (o.end > kMaxSeconds) { ++broken; continue; }
            m_a.markers.push_back(std::move(o));
        }
        if (broken) Check(Count(broken, "marker has", "markers have") + " an unreadable position, not imported.");
    }

    void Summary()
    {
        Report& r = m_a.report;
        const std::string leaf = Leaf(m_path);
        r.session = leaf;
        r.app = m_s.app;
        size_t kinds[7] = {};
        std::vector<std::string> other;
        for (const Track& t : m_s.tracks)
        {
            ++kinds[(int)t.kind];
            if (t.kind == TrackKind::Other) other.push_back(t.name + " (type " + std::to_string(t.code) + ")");
        }
        CheckList("Tracks of an unknown type, imported as plain tracks:", other);
        const auto add = [&](TrackKind k, const char* one, const char* many) {
            if (kinds[(int)k]) r.counts.push_back(Count(kinds[(int)k], one, many));
        };
        r.counts.push_back(std::to_string(m_a.sampleRate) + " Hz" +
                           (m_s.bitDepth > 0 && m_s.bitDepth <= 64 ? ", " + std::to_string(m_s.bitDepth) + " bit" : ""));
        add(TrackKind::Audio, "audio track", "audio tracks");
        add(TrackKind::Aux, "aux track", "aux tracks");
        add(TrackKind::Midi, "MIDI track (without its notes)", "MIDI tracks (without their notes)");
        add(TrackKind::Folder, "folder", "folders");
        add(TrackKind::Vca, "VCA track", "VCA tracks");
        add(TrackKind::Other, "other track", "other tracks");
        if (!m_mainMaster.empty()) r.counts.push_back("Master level from \"" + m_mainMaster + "\"");
        r.counts.push_back(Count(m_clips - (size_t)m_pairs, "audio clip", "audio clips") +
                           (m_pairs ? " (" + std::to_string(m_pairs) + " stereo, as two grouped mono items)" : ""));
        r.counts.push_back(Count(m_a.media.size(), "audio file used", "audio files used") + ", " +
                           std::to_string(r.missing.size()) + " missing");
        r.counts.push_back(Count(m_sends, "send", "sends"));
        r.counts.push_back(Count(m_s.tempos.size(), "tempo event", "tempo events") + ", " +
                           Count(m_s.meters.size(), "time signature", "time signatures"));
        r.counts.push_back(Count(m_a.markers.size(), "marker", "markers"));
        if (m_vcas) r.counts.push_back(Count(m_vcas, "VCA group", "VCA groups"));
        if (m_s.tracks.empty()) Check("No track could be read from this file.");
        else if (kinds[(int)TrackKind::Audio] && m_clips == 0) Check("No audio clip could be read from this file.");
    }

    const Session& m_s;
    std::string m_path;
    Arrangement m_a;
    AudioFinder m_finder{ m_path };
    std::vector<size_t> m_out, m_parent;     // piste source -> piste créée ; dossier parent
    std::unordered_set<std::string> m_hardware;
    std::string m_mainOut, m_mainMaster;
    std::map<std::string, std::pair<std::string, double>> m_busGain;   // bus -> (master, dB)
    std::unordered_map<uint32_t, size_t> m_mediaOf;
    std::vector<uint64_t> m_ticks;
    size_t m_receives = 0, m_sends = 0, m_clips = 0, m_vcas = 0;
    int m_pairs = 0;
    bool m_receivesFull = false;
};

} // namespace

std::string Report::Text() const
{
    std::string s = "Pro Tools session import: " + session + "\n";
    if (!app.empty()) s += "Created with: " + app + "\n";
    const auto list = [&](const char* title, const std::vector<std::string>& items) {
        if (items.empty()) return;
        s += "\n" + std::string(title) + "\n";
        const size_t n = std::min<size_t>(items.size(), 300);
        for (size_t i = 0; i < n; ++i) s += "  - " + items[i] + "\n";
        if (items.size() > n) s += "  ... and " + std::to_string(items.size() - n) + " more\n";
    };
    list("IMPORTED", counts);
    list("MISSING AUDIO FILES (clips are offline, expected here)", missing);
    list("TO CHECK", check);
    list("ORIGINAL PLUG-INS (not loaded)", plugins);
    s += "\nNEVER IMPORTED BY THIS VERSION\n"
         "  - fades, automation, clip gain, MIDI notes, plug-in settings\n"
         "  - mute, solo and inactive states, muted clips, pre-fader state of sends (all sends are post-fader)\n"
         "  - alternate playlists, Elastic Audio, track colors, surround, video\n";
    return s;
}

Arrangement Arrange(const Session& s, const std::string& sessionPath) { return Builder(s, sessionPath).Run(); }

} // namespace ptx
