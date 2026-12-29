// Lecteur de sessions Pro Tools. Porté du module Rust « ptx » d'OpenPT :
// Copyright (c) 2026 BourrinAudio and the OpenPT contributors — licence MIT (LICENSE-OpenPT.txt).
#include "ptx/PtxReader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ptx {

namespace {

constexpr char   kMagic[] = "\x03" "0010111100101011";
constexpr size_t kMagicLen = sizeof(kMagic) - 1;
constexpr size_t kHeader = 0x14;
constexpr int    kPageShift = 12;
constexpr int    kDepth = 14;

// Plafonds d'allocation : très au-dessus d'une vraie session, atteints seulement par un fichier abîmé
constexpr size_t kMaxBlocks = 4000000;
constexpr size_t kMaxTracks = 8192;
constexpr size_t kMaxInserts = 32;         // par piste
constexpr size_t kMaxFiles = 500000;
constexpr size_t kMaxRegions = 1000000;
constexpr size_t kMaxPlacements = 1000000;
constexpr size_t kMaxTempos = 100000;
constexpr size_t kMaxMeters = 10000;
constexpr size_t kMaxMarkers = 32768;
constexpr size_t kMaxGroups = 1024;
constexpr size_t kMaxPaths = 65536;

using All = std::vector<const Block*>;

// --- Lectures bornées (écrites sans « at + n », qui pourrait déborder) ----------------------------

bool Has(const Bytes& d, size_t at, size_t n) { return at <= d.size() && n <= d.size() - at; }

std::optional<uint64_t> UintAt(const Bytes& d, size_t at, size_t n)
{
    n = std::min<size_t>(n, 8);
    if (!Has(d, at, n)) return std::nullopt;
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | d[at + i];
    return v;
}

std::optional<uint16_t> U16(const Bytes& d, size_t at)
{
    const auto v = UintAt(d, at, 2);
    return v ? std::optional<uint16_t>((uint16_t)*v) : std::nullopt;
}

std::optional<uint32_t> U32(const Bytes& d, size_t at)
{
    const auto v = UintAt(d, at, 4);
    return v ? std::optional<uint32_t>((uint32_t)*v) : std::nullopt;
}

bool Match(const Bytes& d, size_t at, const void* p, size_t n)
{
    return Has(d, at, n) && std::memcmp(d.data() + at, p, n) == 0;
}

std::string_view View(const Bytes& d, size_t at, size_t n)
{
    return { reinterpret_cast<const char*>(d.data()) + at, n };
}

// UTF-8 garanti valide : un octet invalide devient U+FFFD
std::string Lossy(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();)
    {
        const uint8_t c = (uint8_t)s[i];
        size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        bool ok = n > 0 && i + n <= s.size();
        for (size_t k = 1; ok && k < n; ++k) ok = ((uint8_t)s[i + k] & 0xC0) == 0x80;
        if (ok && n >= 3)
        {
            const uint8_t c1 = (uint8_t)s[i + 1];
            ok = !(c == 0xE0 && c1 < 0xA0) && !(c == 0xED && c1 > 0x9F) && !(c == 0xF0 && c1 < 0x90) &&
                 !(c == 0xF4 && c1 > 0x8F);
        }
        if (ok) { o.append(s.substr(i, n)); i += n; }
        else    { o += "\xEF\xBF\xBD"; ++i; }
    }
    return o;
}

struct Str { std::string text; size_t after = 0; };

std::optional<Str> StringAt(const Bytes& d, size_t at)
{
    const auto n = U32(d, at);
    if (!n || *n == 0 || *n > 1024 || !Has(d, at + 4, *n)) return std::nullopt;
    return Str{ Lossy(View(d, at + 4, *n)), at + 4 + *n };
}

bool Printable(std::string_view s)
{
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= 0x20 && c < 0x7F; });
}

bool HasControl(const std::string& s)
{
    for (size_t i = 0; i < s.size(); ++i)
    {
        const uint8_t c = (uint8_t)s[i];
        if (c < 0x20 || c == 0x7F) return true;
        if (c == 0xC2 && i + 1 < s.size() && (uint8_t)s[i + 1] < 0xA0) return true;   // C1
    }
    return false;
}

bool EndsWith(const std::string& s, std::string_view e)
{
    return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}

void Walk(const std::vector<Block>& list, All& out)
{
    for (const Block& b : list) { out.push_back(&b); Walk(b.children, out); }
}

const Block* FindType(const All& all, uint16_t type)
{
    for (const Block* b : all) if (b->type == type) return b;
    return nullptr;
}

const Block* ChildOf(const Block& b, uint16_t type)
{
    for (const Block& c : b.children) if (c.type == type) return &c;
    return nullptr;
}

// --- Pistes et dossiers ---------------------------------------------------------------------------

using Ref = std::array<uint8_t, 16>;

// Dossier parent de chaque piste : le plus petit dossier qui la contient
void ReadFolders(const Bytes& d, const Block& b, const std::vector<Ref>& refs, Session& s)
{
    std::unordered_map<std::string_view, size_t> full, half;   // première piste de chaque identifiant
    for (size_t i = 0; i < refs.size(); ++i)
    {
        const char* p = reinterpret_cast<const char*>(refs[i].data());
        full.emplace(std::string_view(p, 16), i);
        half.emplace(std::string_view(p + 8, 8), i);
    }
    const auto find = [&](size_t at) -> std::optional<size_t> {
        const std::string_view r = View(d, at, 16);
        if (std::all_of(r.begin(), r.end(), [](char c) { return c == 0; })) return std::nullopt;
        static const uint8_t kId[4] = { 0x2A, 0, 0, 0 };
        const bool partial = Match(d, at + 4, kId, 4);
        const auto& m = partial ? half : full;
        const auto it = m.find(partial ? r.substr(8) : r);
        return it == m.end() ? std::nullopt : std::optional<size_t>(it->second);
    };

    const auto n = U32(d, b.start);
    if (!n) return;
    struct Best { size_t folder = 0; uint32_t count = 0; bool set = false; };
    std::vector<Best> best(s.tracks.size());
    size_t at = b.start + 4;
    bool ok = true;
    for (uint32_t i = 0; ok && i < std::min<uint32_t>(*n, 4096); ++i)
    {
        const auto count = U32(d, at + 17);
        if (!count || *count > 100000) return;
        const auto folder = find(at + 1);
        at += 21;
        for (uint32_t k = 0; k < *count; ++k, at += 17)
        {
            if (!Has(d, at + 1, 16)) return;
            const auto t = folder ? find(at + 1) : std::nullopt;
            if (t && *t != *folder && (!best[*t].set || *count < best[*t].count)) best[*t] = { *folder, *count, true };
        }
    }
    for (size_t i = 0; i < best.size(); ++i)
        if (best[i].set) s.tracks[i].folder = s.tracks[best[i].folder].name;
}

std::optional<Insert> InsertAt(const Bytes& d, const Block& b)
{
    const size_t at = b.start + 16;
    if (!Has(d, at, 8) || !Printable(View(d, at, 8))) return std::nullopt;
    Insert i;
    i.manufacturer = std::string(View(d, at, 4));
    i.product = std::string(View(d, at + 4, 4));
    if (b.start + 28 <= b.end)
    {
        i.stateOffset = b.start + 28;
        i.stateSize = b.end - i.stateOffset;
        const std::string_view text = View(d, i.stateOffset, i.stateSize);
        constexpr std::string_view open = "<PluginName>", close = "</PluginName>";
        const size_t a = text.find(open);
        const size_t z = a == std::string_view::npos ? a : text.find(close, a + open.size());
        if (z != std::string_view::npos && z - a - open.size() <= 1024)
            i.name = Lossy(text.substr(a + open.size(), z - a - open.size()));
    }
    return i;
}

// --- Noms de chemins d'entrée / sortie (heuristiques d'OpenPT) --------------------------------------

std::string LastString(const Bytes& d, size_t start, size_t end)
{
    if (end < 5) return {};
    for (size_t k = end - 5; k-- > start;)
    {
        const auto n = U32(d, k);
        if (!n || *n == 0 || *n >= 256) continue;
        const size_t stop = k + 4 + *n;
        if ((stop == end || stop + 1 == end) && Has(d, k + 4, *n) && Printable(View(d, k + 4, *n)))
            return std::string(View(d, k + 4, *n));
    }
    return {};
}

std::string PathName(const Bytes& d, size_t start, size_t end)
{
    static const uint8_t kId[4] = { 0x2A, 0, 0, 0 };
    size_t id = start;
    while (id + 4 < end && !Match(d, id, kId, 4)) ++id;
    if (id + 4 >= end) return {};
    for (size_t k = id + 12; k + 4 < end; ++k)
    {
        const auto n = U32(d, k);
        if (n && *n > 0 && *n < 256 && k + 4 + *n <= end && Has(d, k + 4, *n) && Printable(View(d, k + 4, *n)))
            return std::string(View(d, k + 4, *n));
    }
    return {};
}

std::string PathRef(const Bytes& d, size_t start, size_t end)
{
    static const uint8_t kTail[5] = { 0, 0, 0, 0, 0x2A };
    for (size_t k = start; k + 9 < end; ++k)
    {
        const auto n = U32(d, k);
        if (n && *n > 0 && *n < 256 && Match(d, k + 4 + *n, kTail, 5) && Printable(View(d, k + 4, *n)))
            return std::string(View(d, k + 4, *n));
    }
    return {};
}

// --- Tranches de console ----------------------------------------------------------------------------

struct Levels { double db = 0, panL = 0, panR = 0; };

std::optional<Levels> LevelsOf(const Bytes& d, const Block& out)
{
    const Block* b = ChildOf(out, 0x1029);
    if (!b) return std::nullopt;
    const auto v = U32(d, b->start + 1), l = U32(d, b->start + 13), r = U32(d, b->start + 41);
    if (!v || !l || !r) return std::nullopt;
    return Levels{ (int32_t)*v / 10.0, (int32_t)*l / 100.0, (int32_t)*r / 100.0 };
}

std::string TargetOf(const Bytes& d, const Block& out)
{
    const Block* b = ChildOf(out, 0x260E);
    if (!b) return {};
    std::string s = PathName(d, b->start, b->end);
    return s.empty() ? LastString(d, b->start, b->end) : s;
}

using NameIndex = std::unordered_map<std::string, size_t>;

void ReadStrips(const Bytes& d, const All& all, const NameIndex& byName, Session& s)
{
    static const std::unordered_set<std::string> kRulers = { "Tempo", "Meter", "Key Signature", "Chord Symbols", "Markers" };
    size_t next = 0;
    for (const Block* ch : all)
    {
        if (ch->type != 0x261B) continue;
        All inner;
        Walk(ch->children, inner);
        const Block* head = FindType(inner, 0x2619);
        if (!head) continue;
        const auto str = StringAt(d, head->start);
        const std::string name = str ? str->text : std::string();
        if (kRulers.count(name)) continue;

        size_t at = next;
        if (!name.empty())
        {
            const auto it = byName.find(name);
            if (it == byName.end()) continue;
            at = it->second;
        }
        if (at >= s.tracks.size()) continue;
        Track& t = s.tracks[at];
        if (!t.output.empty() || !t.inserts.empty()) continue;   // déjà lue (copies dans le fichier)

        for (const Block* b : inner)
            if (b->type == 0x1038 && t.inserts.size() < kMaxInserts)
                if (auto i = InsertAt(d, *b)) t.inserts.push_back(std::move(*i));
        std::vector<const Block*> outs;
        for (const Block& b : ch->children) if (b.type == 0x260D) outs.push_back(&b);
        t.input.clear();
        t.sends.clear();
        if (!outs.empty())
        {
            t.output = TargetOf(d, *outs.front());
            t.input = PathRef(d, outs.back()->end, ch->end);
            if (const auto l = LevelsOf(d, *outs.front()))
            {
                t.volumeDb = l->db;
                t.pan = t.stereo ? std::vector<double>{ l->panL, l->panR } : std::vector<double>{ l->panL };
            }
        }
        for (size_t k = 1; k < outs.size() && k <= 10; ++k)
        {
            Send x;
            x.slot = (int)k - 1;
            x.target = TargetOf(d, *outs[k]);
            if (x.target.empty()) continue;
            const Levels l = LevelsOf(d, *outs[k]).value_or(Levels{});
            x.levelDb = std::max(l.db, -144.0);
            x.pan = l.panL;
            t.sends.push_back(std::move(x));
        }
        next = at + 1;
    }
}

// --- Bus et sorties matérielles -----------------------------------------------------------------------

void ReadPaths(const Bytes& d, const All& all, Session& s)
{
    std::vector<std::string> paths;
    std::unordered_map<std::string, uint32_t> channels;
    std::unordered_set<std::string> known, hardware;
    for (const Block* b : all)
    {
        if (b->type != 0x2602) continue;
        const auto str = StringAt(d, b->start + 2);
        if (!str) continue;
        if (paths.size() >= kMaxPaths) { s.limited = true; break; }
        if (known.insert(str->text).second) paths.push_back(str->text);
        const auto c = U32(d, str->after);
        if (c && *c >= 1 && *c <= 64) channels[str->text] = *c;
        All inner;
        Walk(b->children, inner);
        if (FindType(inner, 0x2600) && hardware.insert(str->text).second) s.hardware.push_back(str->text);
    }
    // Préfixes des sorties matérielles (« Out 1-2 » -> « Out ») : reconnaît leurs sous-chemins
    std::unordered_set<std::string> prefixes;
    for (const std::string& h : s.hardware)
    {
        size_t n = h.size();
        while (n > 0 && ((h[n - 1] >= '0' && h[n - 1] <= '9') || h[n - 1] == '-')) --n;
        if (n > 0) prefixes.insert(h.substr(0, n));
    }
    std::unordered_set<std::string> used;
    for (const Track& t : s.tracks)
    {
        used.insert(t.input);
        used.insert(t.output);
        for (const Send& x : t.sends) used.insert(x.target);
    }
    for (const std::string& p : paths)
    {
        if (!used.count(p) || hardware.count(p)) continue;
        bool sub = false;
        for (size_t n = 1; !sub && n <= p.size(); ++n) sub = prefixes.count(p.substr(0, n)) > 0;
        if (sub) { s.hardware.push_back(p); continue; }
        if (EndsWith(p, ".L") || EndsWith(p, ".R")) continue;
        const auto c = channels.find(p);
        s.busses.push_back({ p, c != channels.end() ? c->second >= 2 : known.count(p + ".L") > 0 });
    }
}

// --- Fichiers audio, régions, placements ----------------------------------------------------------------

void ReadAudioFiles(const Bytes& d, const All& all, Session& s)
{
    for (const Block* b : all)
    {
        if (b->type != 0x103A) continue;
        std::string folder;
        for (size_t at = b->start; at + 8 < b->end;)
        {
            const auto str = StringAt(d, at);
            if (!str || HasControl(str->text)) { ++at; continue; }
            const bool file = str->after + 4 <= b->end &&
                              (Match(d, str->after, "EVAW", 4) || Match(d, str->after, "FFIA", 4));
            if (file)
            {
                if (s.audioFiles.size() >= kMaxFiles) { s.limited = true; return; }
                s.audioFiles.push_back({ str->text, folder });
                at = str->after + 4;
            }
            else if (str->text.back() != '\\' && str->text.back() != ':') { folder = str->text; at = str->after; }
            else ++at;
        }
    }
}

// Offset et longueur d'une région : trois entiers de taille variable (0 à 5 octets)
bool ThreePoint(const Bytes& d, size_t at, uint64_t* offset, uint64_t* length)
{
    if (!Has(d, at, 5)) return false;
    const size_t no = d[at + 1] >> 4, nl = d[at + 2] >> 4, ns = d[at + 3] >> 4;
    if (no > 5 || nl > 5 || ns > 5) return false;
    const auto o = UintAt(d, at + 5, no), l = UintAt(d, at + 5 + no, nl), st = UintAt(d, at + 5 + no + nl, ns);
    if (!o || !l || !st) return false;
    *offset = *o;
    *length = *l;
    return true;
}

void ReadRegions(const Bytes& d, const All& all, const NameIndex& byName, Session& s)
{
    for (const Block* list : all)
    {
        if (list->type != 0x262A) continue;
        for (const Block& r : list->children)
        {
            if (r.type != 0x2629) continue;
            const auto str = StringAt(d, r.start + 9);
            Region g;
            if (!str || !ThreePoint(d, str->after, &g.offset, &g.length)) continue;
            if (s.regions.size() >= kMaxRegions) { s.limited = true; break; }
            g.name = str->text;
            if (!r.children.empty()) g.file = U32(d, r.children.front().end);
            s.regions.push_back(std::move(g));
        }
    }

    // Canal du fichier -> (piste, canal de la piste), pour les listes sans nom
    std::unordered_map<size_t, std::pair<std::string, int>> channels;
    for (const Block* list : all)
    {
        if (list->type != 0x1015) continue;
        for (const Block& t : list->children)
        {
            if (t.type != 0x1014) continue;
            const auto str = StringAt(d, t.start);
            const auto n = str ? U32(d, str->after + 1) : std::nullopt;
            if (!n) continue;
            int pos = 0;
            for (uint32_t k = 0; k < std::min<uint32_t>(*n, 16); ++k)
                if (const auto c = U16(d, str->after + 5 + 2 * size_t(k))) channels.emplace(*c, std::make_pair(str->text, pos++));
        }
    }

    std::unordered_map<size_t, int> seen;
    for (const Block* map : all)
    {
        if (map->type != 0x1054) continue;
        size_t index = 0;
        for (const Block& t : map->children)
        {
            if (t.type != 0x1052) continue;
            const size_t here = index++;
            size_t track = 0;
            int channel = 0;
            if (const auto label = StringAt(d, t.start))
            {
                const auto it = byName.find(label->text);
                if (it == byName.end()) continue;
                track = it->second;
                const int k = seen[track]++;
                channel = s.tracks[track].stereo ? k : 0;
            }
            else
            {
                const auto c = channels.find(here);
                const auto it = c == channels.end() ? byName.end() : byName.find(c->second.first);
                if (it == byName.end()) continue;
                track = it->second;
                channel = c->second.second;
            }
            for (const Block& e : t.children)
            {
                if (e.type != 0x1050) continue;
                if (Has(d, e.start + 44, 1) && d[e.start + 44] == 1) { ++s.skippedEvents; continue; }
                for (const Block& p : e.children)
                {
                    if (p.type != 0x104F) continue;
                    const auto region = U32(d, p.start + 2), start = U32(d, p.start + 7);
                    if (!region || !start) continue;
                    if (s.placements.size() >= kMaxPlacements) { s.limited = true; return; }
                    const uint64_t wide = UintAt(d, p.start + 7, 6).value_or(0);
                    Placement x;
                    x.track = track;
                    x.channel = channel;
                    x.region = *region;
                    x.longForm = wide >= kTickZero;
                    x.start = x.longForm ? wide - kTickZero : *start;
                    s.placements.push_back(x);
                }
            }
        }
    }
}

// --- Groupes ----------------------------------------------------------------------------------------------

void ReadGroups(const Bytes& d, const All& all, Session& s)
{
    std::unordered_set<std::string> names;
    for (const Block* b : all)
    {
        if (b->type != 0x202A) continue;
        const auto str = StringAt(d, b->start);
        const auto n = str ? U32(d, str->after + 7) : std::nullopt;
        if (!n || *n > 4096) continue;
        const size_t list = str->after + 11, tail = list + 2 * size_t(*n);
        if (str->text == "<ALL>" || names.count(str->text) || U16(d, tail) != uint16_t(0xFFFE) || tail + 12 > b->end) continue;
        if (s.groups.size() >= kMaxGroups) { s.limited = true; return; }
        Group g;
        g.name = str->text;
        for (size_t k = 0; k < *n; ++k)
            if (const auto i = U16(d, list + 2 * k); i && *i < s.tracks.size()) g.members.push_back(*i);
        if (const auto v = U16(d, tail + 10); v && *v != 0xFFFF && *v < s.tracks.size()) g.vca = *v;
        names.insert(g.name);
        s.groups.push_back(std::move(g));
    }
}

void ReadTracks(const Bytes& d, const All& all, NameIndex& byName, Session& s)
{
    std::vector<Ref> refs;
    for (const Block* b : all)
    {
        if (b->type != 0x251A || !Has(d, b->start, 1)) continue;
        const auto str = StringAt(d, b->start + 2);
        if (!str || byName.count(str->text)) continue;
        if (s.tracks.size() >= kMaxTracks) { s.limited = true; break; }
        Ref ref{};
        if (Has(d, str->after + 24, 16)) std::memcpy(ref.data(), d.data() + str->after + 24, 16);
        refs.push_back(ref);
        Track t;
        t.name = str->text;
        t.code = d[b->start];
        switch (t.code)
        {
            case 0x00: t.kind = TrackKind::Audio; break;
            case 0x01: t.kind = TrackKind::Midi; break;
            case 0x02: t.kind = TrackKind::Aux; break;
            case 0x05: t.kind = TrackKind::Master; break;
            case 0x09: t.kind = TrackKind::Vca; break;
            case 0x0B: t.kind = TrackKind::Folder; break;
            default:   t.kind = TrackKind::Other; break;
        }
        t.stereo = Has(d, str->after, 1) && d[str->after] == 1;
        byName.emplace(t.name, s.tracks.size());
        s.tracks.push_back(std::move(t));
    }
    if (const Block* b = FindType(all, 0x210C)) ReadFolders(d, *b, refs, s);
}

} // namespace

const char* ErrorText(Error e)
{
    switch (e)
    {
        case Error::NotPtx:    return "This is not a Pro Tools session (.ptx, Pro Tools 10 or later).";
        case Error::Truncated: return "The session file is truncated.";
        case Error::TooLarge:  return "The session file is too large.";
        default:               return "";
    }
}

bool IsPtx(const uint8_t* d, size_t n) { return n >= kMagicLen && std::memcmp(d, kMagic, kMagicLen) == 0; }

Error Decrypt(const Bytes& in, Bytes* out)
{
    if (!IsPtx(in.data(), in.size())) return Error::NotPtx;
    if (in.size() < kHeader) return Error::Truncated;
    if (in.size() > kMaxFileSize) return Error::TooLarge;
    const uint8_t key = uint8_t(in[0x13] * 0x5D);
    *out = in;
    for (size_t i = kHeader; i < in.size(); ++i) (*out)[i] = uint8_t(in[i] ^ uint8_t(uint8_t(i >> kPageShift) * key));
    return Error::None;
}

std::vector<Block> Blocks(const Bytes& d, size_t start, size_t end, int depth, size_t& budget)
{
    end = std::min(end, d.size());
    std::vector<Block> out;
    size_t pos = start;
    while (pos + 9 <= end && budget > 0)
    {
        if (d[pos] != 0x5A) { ++pos; continue; }
        const uint64_t size = *U32(d, pos + 3);
        if (size < 2 || size > end - pos - 7) { ++pos; continue; }
        --budget;
        Block b;
        b.type = *U16(d, pos + 7);
        b.offset = pos;
        b.start = pos + 9;
        b.end = pos + 7 + (size_t)size;
        if (depth > 0) b.children = Blocks(d, b.start, b.end, depth - 1, budget);
        pos = b.end;
        out.push_back(std::move(b));
    }
    return out;
}

std::optional<Position> PositionAt(const Bytes& d, size_t at)
{
    const auto raw = UintAt(d, at, 8);
    if (!raw || !Has(d, at, 8)) return std::nullopt;
    const uint64_t low = *raw & 0xFFFFFFFFFFFFull;
    if ((*raw >> 56) & 0x40) return Position{ true, low > kTickZero ? low - kTickZero : 0 };
    return Position{ false, low };
}

void ReadTimeline(const Bytes& d, const std::vector<const Block*>& all, Session& s)
{
    for (const Block* b : all)
    {
        if (b->type != 0x2028 || !Match(d, b->start, "Tempo", 5)) continue;
        const std::string_view text = View(d, 0, b->end);
        for (size_t k = text.find("TMS", b->start); k != std::string_view::npos; k = text.find("TMS", k + 3))
        {
            const auto pos = UintAt(d, k + 19, 8), raw = UintAt(d, k + 29, 8);
            if (!pos || !raw) continue;
            double bpm = 0;
            std::memcpy(&bpm, &*raw, sizeof(bpm));
            if (!std::isfinite(bpm) || bpm < 5.0 || bpm > 1000.0) continue;
            if (s.tempos.size() >= kMaxTempos) { s.limited = true; break; }
            s.tempos.push_back({ *pos > kTickZero ? *pos - kTickZero : 0, bpm });
        }
        break;
    }
    for (const Block* b : all)
    {
        if (b->type != 0x2029 || !Match(d, b->start, "Meter", 5)) continue;
        const size_t after = b->start + 5;
        const size_t n = std::min<size_t>(U32(d, after + 6).value_or(0), kMaxMeters);
        for (size_t k = 0; k < n; ++k)
        {
            const size_t e = after + 10 + 36 * k;
            if (e + 36 > b->end) break;
            s.meters.push_back({ *U32(d, e + 8), *U32(d, e + 12), *U32(d, e + 16) });
        }
        break;
    }
    constexpr size_t kColor = 163;
    std::unordered_set<uint16_t> numbers;
    for (const Block* b : all)
    {
        if (b->type != 0x2077) continue;
        const auto str = StringAt(d, b->start + 6);
        const auto number = U16(d, b->start);
        if (!str || !number) continue;
        auto start = PositionAt(d, str->after);
        const auto end = PositionAt(d, str->after + 8);
        if (!start || !end || s.markers.size() >= kMaxMarkers || !numbers.insert(*number).second) continue;
        if (start->ticks == end->ticks && end->value < start->value) start = end;   // début périmé
        Marker m;
        m.number = *number;
        m.name = str->text;
        m.start = *start;
        m.end = *end;
        const auto c = U16(d, str->after + kColor);
        if (c && *c <= 255 && str->after + kColor + 2 <= b->end) m.color = *c;
        s.markers.push_back(std::move(m));
    }
}

Error Read(const Bytes& file, Session* out)
{
    Bytes d;
    if (const Error e = Decrypt(file, &d); e != Error::None) return e;
    size_t budget = kMaxBlocks;
    const std::vector<Block> tree = Blocks(d, kHeader, d.size(), kDepth, budget);
    All all;
    Walk(tree, all);

    Session s;
    s.limited = budget == 0;
    if (const Block* b = FindType(all, 0x0003))
        if (auto str = StringAt(d, b->start + 1)) s.app = str->text;
    if (const Block* b = FindType(all, 0x1028))
    {
        s.bitDepth = (int)UintAt(d, b->start + 1, 1).value_or(0);
        const uint32_t r = U32(d, b->start + 2).value_or(0);
        s.sampleRate = r >= 8000 && r <= 384000 ? r : 0;
    }
    NameIndex byName;
    ReadTracks(d, all, byName, s);
    ReadStrips(d, all, byName, s);
    ReadPaths(d, all, s);
    ReadAudioFiles(d, all, s);
    ReadRegions(d, all, byName, s);
    ReadTimeline(d, all, s);
    ReadGroups(d, all, s);
    *out = std::move(s);
    return Error::None;
}

} // namespace ptx
