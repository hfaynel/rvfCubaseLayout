#include "core/DawProjectImport.h"
#include "core/ReaperApi.h"
#include "core/ChunkUtil.h"
#include "core/PathUtil.h"
#ifndef _WIN32
#include "platform/mac/MacExtras.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rvf::dawproject {

namespace {

constexpr const char* kTitle = "rvf Import DAWproject";
constexpr bool kIncludeDisabledSends = false;   // true : crée aussi les envois désactivés (muets)

// =================================================================================================
// Utilitaires
// =================================================================================================

using path::Wide;

bool FileExists(const std::string& p)
{
    const DWORD a = GetFileAttributesW(Wide(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ReadAll(const std::string& p, std::string* out)
{
    FILE* f = _wfopen(Wide(p).c_str(), L"rb");
    if (!f) return false;
    out->clear();
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool StartsWith(const std::string& s, const char* p) { return s.compare(0, std::strlen(p), p) == 0; }

bool EndsWithNoCase(const std::string& s, const char* suffix)
{
    const size_t n = std::strlen(suffix);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
}

std::string JoinPath(const std::string& a, std::string b)
{
#ifdef _WIN32
    for (char& c : b) if (c == '/') c = '\\';
    if (!a.empty() && (a.back() == '\\' || a.back() == '/')) return a + b;
    return a + "\\" + b;
#else
    for (char& c : b) if (c == '\\') c = '/';
    return !a.empty() && a.back() == '/' ? a + b : a + "/" + b;
#endif
}

std::string DirOf(const std::string& p)
{
    const size_t i = p.find_last_of("\\/");
    return i == std::string::npos ? std::string() : p.substr(0, i);
}

std::string FileOf(const std::string& p)
{
    const size_t i = p.find_last_of("\\/");
    return i == std::string::npos ? p : p.substr(i + 1);
}

std::string StripExt(const std::string& p)
{
    const size_t sl = p.find_last_of("\\/"), dot = p.find_last_of('.');
    if (dot == std::string::npos || (sl != std::string::npos && dot < sl)) return p;
    return p.substr(0, dot);
}

double Num(const char* v, double def)
{
    if (!v || !*v) return def;
    char* end = nullptr;
    const double d = std::strtod(v, &end);
    return end == v ? def : d;
}

int ColorFromHex(const char* hex)
{
    if (!hex || hex[0] != '#' || std::strlen(hex) < 7) return 0;
    unsigned v = 0;
    for (int i = 1; i <= 6; ++i)
    {
        const char c = hex[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        v = (v << 4) | (unsigned)d;
    }
    return ColorToNative((v >> 16) & 255, (v >> 8) & 255, v & 255) | 0x1000000;
}

std::vector<std::string> g_log;   // points à vérifier (console à la fin)

void Warn(const char* fmt, ...)
{
    char b[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    g_log.emplace_back(b);
}

// Lecture binaire little-endian (bornée)
template <typename T> T Rd(const std::string& d, size_t off)
{
    T v{};
    if (off + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + off, sizeof(T));
    return v;
}
template <typename T> void Wr(std::string& d, T v) { d.append((const char*)&v, sizeof(T)); }

// Gros-boutiste (fichiers MIDI)
uint32_t Be(const std::string& d, size_t off, int bytes)
{
    uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v = (v << 8) | (off + i < d.size() ? (unsigned char)d[off + i] : 0u);
    return v;
}

#ifdef _WIN32
// Chemin complet (entre guillemets) d'un programme de Windows sous System32 : sans lui, CreateProcess
// cherche d'abord dans le dossier de REAPER et le dossier courant (un tar.exe posé là serait lancé)
std::wstring SystemExe(const wchar_t* rel)
{
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    return L"\"" + std::wstring(sys) + L"\\" + rel + L"\"";
}

// Lance une commande sans fenêtre et attend sa fin
void RunHidden(const std::wstring& cmd)
{
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return;
    WaitForSingleObject(pi.hProcess, 10 * 60 * 1000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
#endif

// =================================================================================================
// Base64 (ligne par ligne, comme REAPER)
// =================================================================================================

// données binaires -> lignes base64 de 96 octets (128 caractères), comme REAPER
void B64Lines(const std::string& data, std::vector<std::string>& lines)
{
    for (size_t i = 0; i < data.size(); i += 96)
        lines.push_back(chunk::Base64Encode(data.data() + i, std::min<size_t>(96, data.size() - i)));
}

// =================================================================================================
// Parseur XML minimal (éléments + attributs, le texte est ignoré)
// =================================================================================================

struct Xml
{
    std::string tag;
    std::vector<std::pair<std::string, std::string>> attr;
    std::vector<std::unique_ptr<Xml>> kids;

    const char* A(const char* k) const
    {
        for (const auto& a : attr) if (a.first == k) return a.second.c_str();
        return nullptr;
    }
    bool Is(const char* k, const char* v) const { const char* a = A(k); return a && std::strcmp(a, v) == 0; }
};

const Xml* Child(const Xml* e, const char* tag)
{
    if (!e) return nullptr;
    for (const auto& k : e->kids) if (k->tag == tag) return k.get();
    return nullptr;
}

std::vector<const Xml*> Children(const Xml* e, const char* tag)
{
    std::vector<const Xml*> t;
    if (!e) return t;
    for (const auto& k : e->kids) if (k->tag == tag) t.push_back(k.get());
    return t;
}

void AppendUtf8(std::string& o, unsigned cp)
{
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
    else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 63)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
}

std::string Unescape(const std::string& s)
{
    if (s.find('&') == std::string::npos) return s;
    std::string o;
    for (size_t i = 0; i < s.size();)
    {
        if (s[i] == '&')
        {
            const size_t semi = s.find(';', i);
            if (semi != std::string::npos && semi - i <= 12)
            {
                const std::string ent = s.substr(i + 1, semi - i - 1);
                bool ok = true;
                if (ent == "lt") o += '<';
                else if (ent == "gt") o += '>';
                else if (ent == "amp") o += '&';
                else if (ent == "quot") o += '"';
                else if (ent == "apos") o += '\'';
                else if (ent.size() > 1 && ent[0] == '#')
                {
                    const bool hex = ent[1] == 'x' || ent[1] == 'X';
                    AppendUtf8(o, (unsigned)std::strtoul(ent.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10));
                }
                else ok = false;
                if (ok) { i = semi + 1; continue; }
            }
        }
        o += s[i++];
    }
    return o;
}

bool NameChar(char c) { return std::isalnum((unsigned char)c) || c == '_' || c == ':' || c == '.' || c == '-'; }

std::unique_ptr<Xml> ParseXml(const std::string& s)
{
    auto root = std::make_unique<Xml>();
    root->tag = "#root";
    std::vector<Xml*> stack{ root.get() };
    size_t pos = 0;
    const size_t n = s.size();
    while (true)
    {
        const size_t i = s.find('<', pos);
        if (i == std::string::npos) break;
        if (s.compare(i, 4, "<!--") == 0)
        {
            const size_t j = s.find("-->", i + 4);
            pos = j == std::string::npos ? n : j + 3;
        }
        else if (s.compare(i, 9, "<![CDATA[") == 0)
        {
            const size_t j = s.find("]]>", i + 9);
            pos = j == std::string::npos ? n : j + 3;
        }
        else if (i + 1 < n && (s[i + 1] == '?' || s[i + 1] == '!'))
        {
            const size_t j = s.find('>', i + 1);
            pos = j == std::string::npos ? n : j + 1;
        }
        else if (i + 1 < n && s[i + 1] == '/')
        {
            const size_t j = s.find('>', i);
            if (stack.size() > 1) stack.pop_back();
            pos = j == std::string::npos ? n : j + 1;
        }
        else
        {
            size_t p = i + 1;
            while (p < n && NameChar(s[p])) ++p;
            if (p == i + 1) { pos = i + 1; continue; }
            auto el = std::make_unique<Xml>();
            el->tag = s.substr(i + 1, p - i - 1);
            // Attributs
            while (true)
            {
                size_t q = p;
                while (q < n && std::isspace((unsigned char)s[q])) ++q;
                const size_t k0 = q;
                while (q < n && NameChar(s[q])) ++q;
                if (q == k0) break;
                const size_t k1 = q;
                while (q < n && std::isspace((unsigned char)s[q])) ++q;
                if (q >= n || s[q] != '=') break;
                ++q;
                while (q < n && std::isspace((unsigned char)s[q])) ++q;
                if (q >= n || (s[q] != '"' && s[q] != '\'')) break;
                const char quote = s[q];
                const size_t v0 = q + 1, v1 = s.find(quote, v0);
                if (v1 == std::string::npos) break;
                el->attr.emplace_back(s.substr(k0, k1 - k0), Unescape(s.substr(v0, v1 - v0)));
                p = v1 + 1;
            }
            size_t q = p;
            while (q < n && std::isspace((unsigned char)s[q])) ++q;
            bool selfClose = false;
            size_t np;
            if (q < n && s[q] == '/' && q + 1 < n && s[q + 1] == '>') { selfClose = true; np = q + 2; }
            else if (q < n && s[q] == '>') np = q + 1;
            else   // balise mal formée : on avance
            {
                const size_t j = s.find('>', p);
                np = j == std::string::npos ? n : j + 1;
            }
            Xml* raw = el.get();
            stack.back()->kids.push_back(std::move(el));
            if (!selfClose) stack.push_back(raw);
            pos = np;
        }
    }
    return root;
}

// =================================================================================================
// Plugins VST3
// =================================================================================================

struct Vst3Info { std::string name; bool inst = false; };

std::map<std::string, Vst3Info> LoadVst3ByGuid()
{
    std::map<std::string, Vst3Info> out;
    const std::string res = GetResourcePath();
    for (const char* f : { "reaper-vstplugins64.ini", "reaper-vstplugins_arm64.ini", "reaper-vstplugins.ini" })
    {
        std::string d;
        if (!ReadAll(JoinPath(res, f), &d)) continue;
        size_t a = 0;
        while (a < d.size())
        {
            size_t b = d.find_first_of("\r\n", a);
            if (b == std::string::npos) b = d.size();
            const std::string line = d.substr(a, b - a);
            a = b + 1;
            // "plugin.vst3=..." ou, pour un plugin « shell », "plugin.vst3<uid=..."
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string file = Lower(line.substr(0, eq));
            if (!EndsWithNoCase(file, ".vst3") && file.find(".vst3<") == std::string::npos) continue;
            const std::string rest = line.substr(eq + 1);
            // "<x>,<id>{GUID,Nom"
            const size_t comma = rest.find(','), brace = rest.find('{');
            if (comma == std::string::npos || brace == std::string::npos || brace < comma) continue;
            const size_t c2 = rest.find(',', brace);
            if (c2 == std::string::npos) continue;
            std::string guid = rest.substr(brace + 1, c2 - brace - 1);
            bool hex = !guid.empty();
            for (char& c : guid) { if (!std::isxdigit((unsigned char)c)) hex = false; c = (char)std::toupper((unsigned char)c); }
            if (!hex || out.count(guid)) continue;
            std::string name = rest.substr(c2 + 1);
            Vst3Info info;
            if (const size_t k = name.find("!!!VSTi"); k != std::string::npos) { info.inst = true; name.erase(k, 7); }
            info.name = name;
            out.emplace(guid, info);
        }
    }
    return out;
}

// .vstpreset -> état VST3 au format REAPER : [i4 taille comp][i4 1][comp][i8 taille ctrl][ctrl]
bool VstPresetToReaperState(const std::string& file, std::string* out)
{
    std::string d;
    if (!ReadAll(file, &d) || d.size() < 48 || d.compare(0, 4, "VST3") != 0) return false;
    // Décalage lu dans le fichier : borné sans addition (p + 8 débordait pour une valeur énorme ou négative,
    // puis compare levait std::out_of_range, non attrapée : fin de REAPER sur un .vstpreset corrompu)
    const size_t p = (size_t)Rd<int64_t>(d, 40);
    if (p > d.size() || d.size() - p < 8 || d.compare(p, 4, "List") != 0) return false;
    const int n = Rd<int32_t>(d, p + 4);
    std::string comp, cont;
    for (int k = 0; k < n; ++k)
    {
        const size_t e = p + 8 + (size_t)k * 20;
        if (e + 20 > d.size()) break;
        const std::string id = d.substr(e, 4);
        const size_t off = (size_t)Rd<int64_t>(d, e + 4), size = (size_t)Rd<int64_t>(d, e + 12);
        if (off > d.size()) continue;
        const std::string data = d.substr(off, size);
        if (id == "Comp") comp = data;
        else if (id == "Cont") cont = data;
    }
    out->clear();
    Wr<int32_t>(*out, (int32_t)comp.size());
    Wr<int32_t>(*out, 1);
    *out += comp;
    Wr<int64_t>(*out, (int64_t)cont.size());
    *out += cont;
    return true;
}

// remplace l'état d'un bloc <VST ...> (lignes base64) en gardant l'en-tête de REAPER
bool PatchVstData(std::vector<std::string>& lines, const std::string& body)
{
    std::string raw;
    for (const std::string& l : lines)
    {
        const std::vector<uint8_t> b = chunk::Base64Decode(l);
        raw.append(b.begin(), b.end());
    }
    if (raw.size() < 24) return false;
    size_t p = 8;   // après uid (4) + magic (4)
    const int nin = Rd<int32_t>(raw, p);
    p += 4 + 8 * (size_t)std::max(0, nin);
    const int nout = Rd<int32_t>(raw, p);
    p += 4 + 8 * (size_t)std::max(0, nout);
    if (p + 12 > raw.size()) return false;
    const size_t oldSize = (size_t)std::max(0, Rd<int32_t>(raw, p));
    std::string header = raw.substr(0, p);
    Wr<int32_t>(header, (int32_t)body.size());
    header += raw.substr(p + 4, 8);
    const std::string tail = p + 12 + oldSize < raw.size() ? raw.substr(p + 12 + oldSize) : std::string();
    std::vector<std::string> out;
    B64Lines(header, out);
    B64Lines(body, out);
    if (!tail.empty()) B64Lines(tail, out);
    lines = std::move(out);
    return true;
}

// applique les états (states[index fx] = body) via le chunk de la piste
int ApplyFxStates(MediaTrack* tr, const std::map<int, std::string>& states, const std::string& label)
{
    if (states.empty()) return 0;
    std::string chunk;
    if (!chunk::GetTrackChunk(tr, &chunk)) { Warn("%s: unreadable track state, plug-in settings not transferred", label.c_str()); return 0; }
    std::vector<std::string> lines;
    {
        size_t a = 0;
        while (a <= chunk.size())
        {
            size_t b = chunk.find('\n', a);
            if (b == std::string::npos) b = chunk.size();
            std::string l = chunk.substr(a, b - a);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(std::move(l));
            a = b + 1;
        }
    }
    std::vector<std::string> out;
    int fx = -1, applied = 0;
    for (size_t k = 0; k < lines.size(); ++k)
    {
        const std::string t = Trim(lines[k]);
        if (StartsWith(t, "<VST ") || StartsWith(t, "<JS ") || StartsWith(t, "<CLAP") || StartsWith(t, "<AU ") ||
            StartsWith(t, "<DX ") || StartsWith(t, "<LV2"))
        {
            ++fx;
            out.push_back(lines[k]);
            std::vector<std::string> data;
            ++k;
            while (k < lines.size() && Trim(lines[k]) != ">") data.push_back(Trim(lines[k++]));
            if (auto it = states.find(fx); it != states.end() && StartsWith(t, "<VST "))
                if (PatchVstData(data, it->second)) ++applied;
            for (const std::string& dl : data) out.push_back(dl);
            out.push_back(k < lines.size() ? lines[k] : ">");
        }
        else out.push_back(lines[k]);
    }
    std::string joined;
    for (size_t i = 0; i < out.size(); ++i) { if (i) joined += '\n'; joined += out[i]; }
    SetTrackStateChunk(tr, joined.c_str(), false);
    return applied;
}

// =================================================================================================
// Import
// =================================================================================================

struct Channel
{
    const Xml* node = nullptr;
    MediaTrack* track = nullptr;
    std::string label;
    bool isMaster = false;
};

struct Param { std::string ch, kind; };   // kind : vol / pan / mute

struct Entry
{
    const Xml* node = nullptr;
    const Xml* ch = nullptr;
    int depth = 0;
    std::string parentCh;   // vide = aucun
    std::string label;
    MediaTrack* track = nullptr;
};

struct SmfTrack
{
    std::string name;
    bool hasName = false;
    std::vector<std::pair<uint32_t, std::string>> ev;      // tick, message
    std::vector<std::pair<uint32_t, uint32_t>> tempo;      // tick, µs par noire
};

class Importer
{
public:
    // path vide : demande le fichier ; interactive = faux : aucune boîte de dialogue (scripts, tests)
    bool Run(const std::string& path, bool interactive);

private:
    bool Unpack(const std::string& path);
    void RegisterChannel(const Xml* ch);
    bool HasChannelBelow(const Xml* t) const;
    void WalkTracks(const Xml* parent, int depth, const std::string& parentCh);
    void TempoAndMarkers();
    double ToSec(double v, const std::string& unit) const { return unit == "beats" ? TimeMap2_QNToTime(nullptr, v) : v; }
    void SetMix(MediaTrack* tr, const Xml* ch);
    void AddDevices(MediaTrack* tr, const Xml* ch, const std::string& label);
    void CreateTracks();
    void Routing();
    void AddAudioItem(MediaTrack* tr, double pos, double len, const std::string& src, double offs, double fin,
                      double fout, bool muted, const char* name, int col);
    void AddNotes(MediaTrack* tr, const Xml* notes, double clipPos, double clipLen, double playStart, double innerTime,
                  const std::string& unit, bool muted, const char* name);
    std::string AudioPath(const Xml* audio) const;
    void PlaceClip(MediaTrack* tr, const Xml* c, const std::string& unit, int trackColor);
    TrackEnvelope* GetEnvelope(MediaTrack* tr, const char* which);
    void AddAutomation(const Xml* points, const std::string& unit);
    void WalkLanes(const Xml* lanes, MediaTrack* tr, std::string unit);
    void ImportMidiFile(const std::string& midPath);
    bool MidiTrackToItem(MediaTrack* tr, const SmfTrack& tk, int div, const std::string& name);
    void SaveAndReport();

    // Boîte de dialogue, ou réponse par défaut sans interface
    int Ask(const std::string& msg, int type, int silentAnswer)
    {
        if (m_interactive) return ShowMessageBox(msg.c_str(), kTitle, type);
        if (type == 0) ShowConsoleMsg((std::string(kTitle) + ": " + msg + "\n").c_str());
        return silentAnswer;
    }

    bool m_interactive = true;
    std::string m_path, m_baseDir;
    std::unique_ptr<Xml> m_doc;
    const Xml* m_project = nullptr;
    const Xml* m_structure = nullptr;
    const Xml* m_arrangement = nullptr;

    std::map<std::string, Vst3Info> m_vst3;
    std::map<std::string, Channel> m_channels;
    std::vector<std::string> m_channelOrder;
    std::map<std::string, MediaTrack*> m_trackOfLane;
    std::map<std::string, Param> m_params;
    std::vector<Entry> m_entries;
    std::string m_masterChId;
    MediaTrack* m_master = nullptr;

    std::string m_laneUnit = "seconds";
    double m_baseBpm = 120.0;
    int m_baseNum = 4, m_baseDen = 4;

    int m_nFx = 0, m_nFxState = 0, m_nSends = 0, m_nItems = 0, m_nMidi = 0, m_nEnv = 0, m_nMarkers = 0;
    std::string m_rppPath;
};

bool Importer::Unpack(const std::string& path)
{
    std::string xmlPath;
    if (EndsWithNoCase(path, ".xml"))
    {
        // project.xml d'un dawproject déjà décompressé
        m_baseDir = DirOf(path);
        xmlPath = path;
    }
    else
    {
        m_baseDir = (EndsWithNoCase(path, ".dawproject") ? path.substr(0, path.size() - 11) : StripExt(path)) + "_REAPER";
        xmlPath = JoinPath(m_baseDir, "project.xml");
        if (FileExists(xmlPath))
        {
            const std::string msg = "This DAWproject was already unpacked to:\n" + m_baseDir +
                                    "\n\nYes: unpack again (new export)\nNo: reuse this folder";
            const int a = Ask(msg, 3, 7);   // sans interface : réutiliser le dossier
            if (a == 2) return false;
            if (a == 6) DeleteFileW(Wide(xmlPath).c_str());
        }
        if (!FileExists(xmlPath))
        {
            RecursiveCreateDirectory(m_baseDir.c_str(), 0);
#ifndef _WIN32
            // bsdtar du système, puis unzip en secours
            mac::RunProcess({ "/usr/bin/tar", "-xf", path, "-C", m_baseDir });
            if (!FileExists(xmlPath)) mac::RunProcess({ "/usr/bin/unzip", "-qq", "-o", path, "-d", m_baseDir });
#else
            RunHidden(SystemExe(L"tar.exe") + L" -xf \"" + Wide(path) + L"\" -C \"" + Wide(m_baseDir) + L"\"");
            if (!FileExists(xmlPath))
            {
                // secours : .NET (Expand-Archive refuse l'extension .dawproject)
                auto q = [](std::wstring s) {
                    for (size_t i = 0; (i = s.find(L'\'', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'\'');
                    return s;
                };
                RunHidden(SystemExe(L"WindowsPowerShell\\v1.0\\powershell.exe") + L" -NoProfile -Command \"Add-Type -A System.IO.Compression.FileSystem; "
                          L"[IO.Compression.ZipFile]::ExtractToDirectory('" + q(Wide(path)) + L"','" + q(Wide(m_baseDir)) + L"')\"");
            }
#endif
            if (!FileExists(xmlPath))
            {
                const std::string msg = "Could not unpack:\n" + path + "\n\nto:\n" + m_baseDir;
                Ask(msg, 0, 0);
                return false;
            }
        }
    }

    std::string xml;
    if (!ReadAll(xmlPath, &xml))
    {
        Ask("Could not read: " + xmlPath, 0, 0);
        return false;
    }
    m_doc = ParseXml(xml);
    m_project = Child(m_doc.get(), "Project");
    if (!m_project)
    {
        Ask("This file is not a DAWproject (no <Project>).", 0, 0);
        return false;
    }
    return true;
}

void Importer::RegisterChannel(const Xml* ch)
{
    const char* id = ch->A("id");
    if (!id) return;
    if (!m_channels.count(id)) { m_channels[id].node = ch; m_channelOrder.push_back(id); }
    const std::pair<const char*, const char*> kinds[] = { { "vol", "Volume" }, { "pan", "Pan" }, { "mute", "Mute" } };
    for (const auto& k : kinds)
        if (const Xml* p = Child(ch, k.second); p && p->A("id")) m_params[p->A("id")] = Param{ id, k.first };
}

bool Importer::HasChannelBelow(const Xml* t) const
{
    for (const Xml* k : Children(t, "Track"))
        if (Child(k, "Channel") || HasChannelBelow(k)) return true;
    return false;
}

void Importer::WalkTracks(const Xml* parent, int depth, const std::string& parentCh)
{
    for (const Xml* t : Children(parent, "Track"))
    {
        const char* name = t->A("name");
        if (const Xml* ch = Child(t, "Channel"))
        {
            RegisterChannel(ch);
            m_entries.push_back(Entry{ t, ch, depth, parentCh, name ? name : "?" });
            WalkTracks(t, depth + 1, ch->A("id") ? ch->A("id") : "");
        }
        else if (HasChannelBelow(t))
        {
            // dossier sans voie : simple dossier REAPER
            m_entries.push_back(Entry{ t, nullptr, depth, parentCh, name ? name : "?" });
            WalkTracks(t, depth + 1, parentCh);
        }
    }
}

void Importer::TempoAndMarkers()
{
    if (const Xml* top = Child(m_arrangement, "Lanes"); top && top->A("timeUnit")) m_laneUnit = top->A("timeUnit");
    const Xml* transport = Child(m_project, "Transport");
    if (const Xml* t = Child(transport, "Tempo")) m_baseBpm = Num(t->A("value"), 120.0);
    if (const Xml* ts = Child(transport, "TimeSignature"))
    {
        m_baseNum = (int)Num(ts->A("numerator"), 4);
        m_baseDen = (int)Num(ts->A("denominator"), 4);
    }

    for (int i = CountTempoTimeSigMarkers(nullptr) - 1; i >= 0; --i) DeleteTempoTimeSigMarker(nullptr, i);

    struct TP { double t, bpm; bool lin; };
    struct SP { double t; int n, d; };
    std::vector<TP> tempoPts;
    std::vector<SP> sigPts;
    const Xml* ta = Child(m_arrangement, "TempoAutomation");
    for (const Xml* p : Children(ta, "RealPoint"))
        tempoPts.push_back({ Num(p->A("time"), 0), Num(p->A("value"), m_baseBpm), p->Is("interpolation", "linear") });
    const Xml* sa = Child(m_arrangement, "TimeSignatureAutomation");
    for (const Xml* p : Children(sa, "TimeSignaturePoint"))
        sigPts.push_back({ Num(p->A("time"), 0), (int)Num(p->A("numerator"), 4), (int)Num(p->A("denominator"), 4) });
    if ((ta && ta->Is("unit", "beats")) || (sa && sa->Is("unit", "beats")))
        Warn("Tempo / time signatures expressed in beats: positions are approximate");

    std::vector<double> times{ 0.0 };
    for (const TP& p : tempoPts) times.push_back(p.t);
    for (const SP& p : sigPts) times.push_back(p.t);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    for (const double t : times)
    {
        double bpm = m_baseBpm;
        bool lin = false;
        for (const TP& p : tempoPts) if (p.t <= t + 1e-9) { bpm = p.bpm; lin = p.lin; }
        int n = 0, d = 0;
        for (const SP& p : sigPts) if (std::fabs(p.t - t) < 1e-9) { n = p.n; d = p.d; }
        if (t == 0.0 && n == 0) { n = m_baseNum; d = m_baseDen; }
        SetTempoTimeSigMarker(nullptr, -1, t, -1, -1, bpm, n, d, lin);
    }

    const Xml* mk = Child(m_arrangement, "Markers");
    const std::string unit = (mk && mk->A("timeUnit")) ? mk->A("timeUnit") : m_laneUnit;
    for (const Xml* m : Children(mk, "Marker"))
    {
        AddProjectMarker2(nullptr, false, ToSec(Num(m->A("time"), 0), unit), 0, m->A("name") ? m->A("name") : "", -1,
                          ColorFromHex(m->A("color")));
        ++m_nMarkers;
    }
}

void Importer::SetMix(MediaTrack* tr, const Xml* ch)
{
    if (const Xml* v = Child(ch, "Volume")) SetMediaTrackInfo_Value(tr, "D_VOL", Num(v->A("value"), 1));
    if (const Xml* p = Child(ch, "Pan")) SetMediaTrackInfo_Value(tr, "D_PAN", Num(p->A("value"), 0.5) * 2 - 1);
    if (const Xml* m = Child(ch, "Mute"); m && m->Is("value", "true")) SetMediaTrackInfo_Value(tr, "B_MUTE", 1);
    if (const Xml* s = Child(ch, "Solo"); s && s->Is("value", "true")) SetMediaTrackInfo_Value(tr, "I_SOLO", 2);
}

void Importer::AddDevices(MediaTrack* tr, const Xml* ch, const std::string& label)
{
    const Xml* devices = Child(ch, "Devices");
    if (!devices) return;
    std::map<int, std::string> states;
    const char* lb = label.c_str();
    for (const auto& up : devices->kids)
    {
        const Xml* dev = up.get();
        const std::string dname = dev->A("deviceName") ? dev->A("deviceName") : dev->tag;
        const Xml* enabled = Child(dev, "Enabled");
        const bool isOn = !(enabled && enabled->Is("value", "false"));
        if (dev->tag == "Vst3Plugin")
        {
            std::string guid = dev->A("deviceID") ? dev->A("deviceID") : "";
            for (char& c : guid) c = (char)std::toupper((unsigned char)c);
            // uniquement par le GUID connu de REAPER : une recherche par nom approximatif
            // risquerait de charger un autre plugin
            int idx = -1;
            if (auto it = m_vst3.find(guid); it != m_vst3.end())
            {
                idx = TrackFX_AddByName(tr, ((it->second.inst ? "VST3i:" : "VST3:") + it->second.name).c_str(), false, -1);
                if (idx < 0) idx = TrackFX_AddByName(tr, ("VST3:" + it->second.name).c_str(), false, -1);
            }
            if (idx < 0) Warn("%s: plug-in not installed in REAPER: %s", lb, dname.c_str());
            else
            {
                ++m_nFx;
                if (!isOn) TrackFX_SetEnabled(tr, idx, false);
                if (const Xml* st = Child(dev, "State"); st && st->A("path"))
                {
                    const std::string file = st->Is("external", "true") ? st->A("path") : JoinPath(m_baseDir, st->A("path"));
                    std::string body;
                    if (VstPresetToReaperState(file, &body)) states[idx] = body;
                    else Warn("%s: unreadable state for %s", lb, dname.c_str());
                }
            }
        }
        else if (dev->tag == "Equalizer")
        {
            bool active = false;
            for (const Xml* b : Children(dev, "Band"))
                if (const Xml* e = Child(b, "Enabled"); e && e->Is("value", "true")) active = true;
            if (active && isOn) Warn("%s: Cubase channel EQ active, not converted", lb);
        }
        else if (dev->tag == "Vst2Plugin" || dev->tag == "ClapPlugin" || dev->tag == "AuPlugin")
        {
            const char* prefix = dev->tag == "Vst2Plugin" ? "VST:" : dev->tag == "ClapPlugin" ? "CLAP:" : "AU:";
            int idx = TrackFX_AddByName(tr, (prefix + dname).c_str(), false, -1);
            if (idx < 0) idx = TrackFX_AddByName(tr, dname.c_str(), false, -1);
            if (idx < 0) Warn("%s: plug-in not found: %s", lb, dname.c_str());
            else
            {
                ++m_nFx;
                if (!isOn) TrackFX_SetEnabled(tr, idx, false);
                Warn("%s: %s (%s) added without its settings", lb, dname.c_str(), dev->tag.c_str());
            }
        }
        else Warn("%s: device %s (%s) not converted", lb, dname.c_str(), dev->tag.c_str());
    }
    m_nFxState += ApplyFxStates(tr, states, label);
}

void Importer::CreateTracks()
{
    const int startIdx = CountTracks(nullptr);
    for (size_t i = 0; i < m_entries.size(); ++i)
    {
        Entry& e = m_entries[i];
        const int idx = startIdx + (int)i;
        InsertTrackAtIndex(idx, false);
        MediaTrack* tr = GetTrack(nullptr, idx);
        e.track = tr;
        GetSetMediaTrackInfo_String(tr, "P_NAME", const_cast<char*>(e.label.c_str()), true);
        const char* hex = e.node->A("color");
        if (!hex && e.ch) hex = e.ch->A("color");
        if (const int col = ColorFromHex(hex)) SetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR", col);
        if (e.node->tag == "Track" && e.node->A("id")) m_trackOfLane[e.node->A("id")] = tr;
        if (e.ch && e.ch->A("id"))
        {
            Channel& c = m_channels[e.ch->A("id")];
            c.track = tr;
            c.label = e.label;
            SetMix(tr, e.ch);
            AddDevices(tr, e.ch, e.label);
            // type de piste pour rvfCubaseLayout (icône) : instrument / group / fx, rien pour l'audio
            bool hasInst = false;
            if (const Xml* devs = Child(e.ch, "Devices"))
                for (const auto& d : devs->kids) if (d->Is("deviceRole", "instrument")) hasInst = true;
            const char* type = nullptr;
            if (hasInst || e.node->Is("contentType", "notes")) type = "instrument";
            else if (e.ch->Is("role", "effect")) type = "fx";
            else if (e.ch->Is("role", "master") || e.ch->Is("role", "submix")) type = "group";
            if (type) GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_type", const_cast<char*>(type), true);
        }
    }

    // profondeur des dossiers
    for (size_t i = 0; i < m_entries.size(); ++i)
    {
        const int nextDepth = i + 1 < m_entries.size() ? m_entries[i + 1].depth : 0;
        SetMediaTrackInfo_Value(m_entries[i].track, "I_FOLDERDEPTH", nextDepth - m_entries[i].depth);
    }

    // master
    m_master = GetMasterTrack(nullptr);
    if (!m_masterChId.empty())
    {
        Channel& c = m_channels[m_masterChId];
        c.track = m_master;
        c.label = "MASTER";
        c.isMaster = true;
        SetMix(m_master, c.node);
        AddDevices(m_master, c.node, "MASTER");
    }
}

void Importer::Routing()
{
    for (const Entry& e : m_entries)
    {
        if (!e.ch) continue;
        MediaTrack* tr = e.track;
        const char* dest = e.ch->A("destination");
        if (!dest) SetMediaTrackInfo_Value(tr, "B_MAINSEND", 0);
        else if ((!e.parentCh.empty() && e.parentCh == dest) || (dest == m_masterChId && e.depth == 0))
            SetMediaTrackInfo_Value(tr, "B_MAINSEND", 1);
        else
        {
            auto it = m_channels.find(dest);
            SetMediaTrackInfo_Value(tr, "B_MAINSEND", 0);
            if (it != m_channels.end() && it->second.track && !it->second.isMaster)
            {
                const int si = CreateTrackSend(tr, it->second.track);
                SetTrackSendInfo_Value(tr, 0, si, "I_SENDMODE", 0);
                SetTrackSendInfo_Value(tr, 0, si, "D_VOL", 1);
            }
            else if (it != m_channels.end() && it->second.isMaster)
            {
                SetMediaTrackInfo_Value(tr, "B_MAINSEND", 1);
                Warn("%s: outputs to the master from inside a folder, sent to the parent folder instead", e.label.c_str());
            }
            else Warn("%s: unknown destination %s", e.label.c_str(), dest);
        }
    }

    for (const std::string& id : m_channelOrder)
    {
        const Channel& c = m_channels[id];
        if (!c.track) continue;
        for (const Xml* s : Children(Child(c.node, "Sends"), "Send"))
        {
            const char* destId = s->A("destination");
            auto it = destId ? m_channels.find(destId) : m_channels.end();
            const Xml* en = Child(s, "Enable");
            const bool enabled = !(en && en->Is("value", "false"));
            if (it == m_channels.end() || !it->second.track || it->second.isMaster || !(enabled || kIncludeDisabledSends))
                continue;
            const int si = CreateTrackSend(c.track, it->second.track);
            const Xml* v = Child(s, "Volume");
            SetTrackSendInfo_Value(c.track, 0, si, "D_VOL", Num(v ? v->A("value") : nullptr, 1));
            if (const Xml* pn = Child(s, "Pan")) SetTrackSendInfo_Value(c.track, 0, si, "D_PAN", Num(pn->A("value"), 0.5) * 2 - 1);
            SetTrackSendInfo_Value(c.track, 0, si, "I_SENDMODE", s->Is("type", "post") ? 0 : 3);
            if (!enabled) SetTrackSendInfo_Value(c.track, 0, si, "B_MUTE", 1);
            ++m_nSends;
        }
    }
}

void Importer::AddAudioItem(MediaTrack* tr, double pos, double len, const std::string& src, double offs, double fin,
                            double fout, bool muted, const char* name, int col)
{
    if (len <= 0) return;
    if (!FileExists(src)) { Warn("Missing audio file: %s", src.c_str()); return; }
    MediaItem* item = AddMediaItemToTrack(tr);
    SetMediaItemInfo_Value(item, "D_POSITION", pos);
    SetMediaItemInfo_Value(item, "D_LENGTH", len);
    SetMediaItemInfo_Value(item, "B_LOOPSRC", 0);
    SetMediaItemInfo_Value(item, "D_FADEINLEN", fin);
    SetMediaItemInfo_Value(item, "D_FADEOUTLEN", fout);
    if (muted) SetMediaItemInfo_Value(item, "B_MUTE", 1);
    if (col) SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", col);
    MediaItem_Take* take = AddTakeToMediaItem(item);
    PCM_source* source = PCM_Source_CreateFromFile(src.c_str());
    SetMediaItemTake_Source(take, source);
    SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", offs);
    if (name) GetSetMediaItemTakeInfo_String(take, "P_NAME", const_cast<char*>(name), true);
    ++m_nItems;
}

void Importer::AddNotes(MediaTrack* tr, const Xml* notes, double clipPos, double clipLen, double playStart,
                        double innerTime, const std::string& unit, bool muted, const char* name)
{
    MediaItem* item = CreateNewMIDIItemInProj(tr, clipPos, clipPos + clipLen, nullptr);
    if (!item) return;
    if (muted) SetMediaItemInfo_Value(item, "B_MUTE", 1);
    MediaItem_Take* take = GetActiveTake(item);
    if (name) GetSetMediaItemTakeInfo_String(take, "P_NAME", const_cast<char*>(name), true);
    const double startQN = TimeMap2_timeToQN(nullptr, clipPos);
    const bool noSort = true;
    for (const Xml* n : Children(notes, "Note"))
    {
        const double t0 = innerTime + Num(n->A("time"), 0) - playStart;
        const double t1 = t0 + Num(n->A("duration"), 0);
        const bool visible = t0 >= -1e-9 && (unit == "beats" || t0 < clipLen);
        if (!visible) continue;
        double s, e;
        if (unit == "beats")
        {
            s = MIDI_GetPPQPosFromProjQN(take, startQN + t0);
            e = MIDI_GetPPQPosFromProjQN(take, startQN + t1);
        }
        else
        {
            s = MIDI_GetPPQPosFromProjTime(take, clipPos + t0);
            e = MIDI_GetPPQPosFromProjTime(take, clipPos + t1);
        }
        const int vel = std::clamp((int)std::floor(Num(n->A("vel"), 0.8) * 127 + 0.5), 1, 127);
        MIDI_InsertNote(take, false, false, s, e, (int)std::floor(Num(n->A("channel"), 0)),
                        (int)std::floor(Num(n->A("key"), 60)), vel, &noSort);
    }
    MIDI_Sort(take);
    ++m_nMidi;
}

std::string Importer::AudioPath(const Xml* audio) const
{
    const Xml* f = Child(audio, "File");
    if (!f || !f->A("path")) return {};
    if (f->Is("external", "true")) return f->A("path");
    return JoinPath(m_baseDir, f->A("path"));
}

void Importer::PlaceClip(MediaTrack* tr, const Xml* c, const std::string& unit, int trackColor)
{
    const double time = Num(c->A("time"), 0);
    const double t0 = ToSec(time, unit);
    const double len = ToSec(time + Num(c->A("duration"), 0), unit) - t0;
    const std::string cunit = c->A("contentTimeUnit") ? c->A("contentTimeUnit") : unit;
    const double playStart = Num(c->A("playStart"), 0);
    const std::string fadeUnit = c->A("fadeTimeUnit") ? c->A("fadeTimeUnit") : "seconds";
    double fin = Num(c->A("fadeInTime"), 0), fout = Num(c->A("fadeOutTime"), 0);
    if (fadeUnit == "beats") { fin = fin * 60 / m_baseBpm; fout = fout * 60 / m_baseBpm; }
    const bool muted = c->Is("enable", "false");
    const char* name = c->A("name");
    int col = ColorFromHex(c->A("color"));
    if (col == trackColor) col = 0;
    auto cs = [&](double v) {   // durée dans le contenu -> secondes
        return cunit == "beats" ? v * 60 / TimeMap2_GetDividedBpmAtTime(nullptr, t0) : v;
    };
    if (Child(c, "Warps")) Warn("Clip \"%s\": warps / time-stretch ignored", name ? name : "?");

    if (const Xml* audio = Child(c, "Audio"))
    {
        const std::string p = AudioPath(audio);
        if (!p.empty()) AddAudioItem(tr, t0, len, p, cs(playStart), fin, fout, muted, name, col);
        return;
    }
    if (const Xml* notes = Child(c, "Notes")) { AddNotes(tr, notes, t0, len, playStart, 0, cunit, muted, name); return; }

    const Xml* inner = Child(c, "Clips");
    if (!inner) return;
    // partie visible du contenu, en unités du contenu
    const double visStart = playStart;
    const double visEnd = playStart + (cunit == "beats" ? len / cs(1) : len);
    for (const Xml* ic : Children(inner, "Clip"))
    {
        const double it = Num(ic->A("time"), 0);
        const double iend = it + Num(ic->A("duration"), 0);
        const double ips = Num(ic->A("playStart"), 0);
        const double a = std::max(visStart, it), b = std::min(visEnd, iend);
        if (b <= a) continue;
        const double pos = t0 + cs(a - visStart);
        const double ilen = cs(b - a);
        const Xml* ia = Child(ic, "Audio");
        if (!ia)
            if (const Xml* w = Child(ic, "Warps")) { ia = Child(w, "Audio"); Warn("Clip \"%s\": warps ignored", name ? name : "?"); }
        if (ia)
        {
            const std::string p = AudioPath(ia);
            const bool first = std::fabs(a - visStart) < 1e-6, last = std::fabs(b - visEnd) < 1e-6;
            if (!p.empty()) AddAudioItem(tr, pos, ilen, p, ips + cs(a - it), first ? fin : 0, last ? fout : 0, muted, name, col);
        }
        else if (const Xml* nn = Child(ic, "Notes"))
            AddNotes(tr, nn, t0, len, playStart, it, ic->A("contentTimeUnit") ? ic->A("contentTimeUnit") : cunit, muted, name);
    }
}

TrackEnvelope* Importer::GetEnvelope(MediaTrack* tr, const char* which)
{
    if (TrackEnvelope* env = GetTrackEnvelopeByName(tr, which)) return env;
    if (tr == m_master)
    {
        Main_OnCommand(40297, 0);   // désélectionner les pistes
        SetTrackSelected(m_master, true);
    }
    else SetOnlyTrackSelected(tr);
    Main_OnCommand(std::strcmp(which, "Volume") == 0 ? 40406 : 40407, 0);   // afficher l'enveloppe volume / pan
    return GetTrackEnvelopeByName(tr, which);
}

void Importer::AddAutomation(const Xml* points, const std::string& unit)
{
    const Xml* target = Child(points, "Target");
    const char* pid = target ? target->A("parameter") : nullptr;
    auto pit = pid ? m_params.find(pid) : m_params.end();
    if (pit == m_params.end() || (pit->second.kind != "vol" && pit->second.kind != "pan"))
    {
        Warn("Automation ignored (parameter %s)", pid ? pid : "nil");
        return;
    }
    const bool vol = pit->second.kind == "vol";
    auto cit = m_channels.find(pit->second.ch);
    if (cit == m_channels.end() || !cit->second.track) return;
    MediaTrack* tr = cit->second.track;
    TrackEnvelope* env = GetEnvelope(tr, vol ? "Volume" : "Pan");
    if (!env) { Warn("%s: could not create the envelope", cit->second.label.empty() ? "?" : cit->second.label.c_str()); return; }
    DeleteEnvelopePointRange(env, -1e9, 1e9);
    const int mode = GetEnvelopeScalingMode(env);
    const bool db = points->Is("unit", "decibel");
    bool noSort = true;
    for (const Xml* p : Children(points, "RealPoint"))
    {
        double v = Num(p->A("value"), 0);
        if (vol)
        {
            if (db) v = std::pow(10.0, v / 20.0);
            v = ScaleToEnvelopeMode(mode, v);
        }
        else v = 1 - 2 * v;   // enveloppe de pan REAPER : +1 = gauche
        const int shape = p->Is("interpolation", "hold") ? 1 : 0;
        InsertEnvelopePoint(env, ToSec(Num(p->A("time"), 0), unit), v, shape, 0, false, &noSort);
    }
    Envelope_SortPoints(env);
    if (vol) SetMediaTrackInfo_Value(tr, "D_VOL", 1);   // le fader devient neutre
    ++m_nEnv;
}

void Importer::WalkLanes(const Xml* lanes, MediaTrack* tr, std::string unit)
{
    if (lanes->A("timeUnit")) unit = lanes->A("timeUnit");
    if (const char* t = lanes->A("track"))
    {
        auto it = m_trackOfLane.find(t);
        tr = it == m_trackOfLane.end() ? nullptr : it->second;
    }
    for (const auto& up : lanes->kids)
    {
        const Xml* k = up.get();
        const std::string ku = k->A("timeUnit") ? k->A("timeUnit") : unit;
        if (k->tag == "Lanes") WalkLanes(k, tr, unit);
        else if (k->tag == "Clips" && tr)
        {
            const int tcol = (int)GetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR");
            for (const Xml* c : Children(k, "Clip")) PlaceClip(tr, c, ku, tcol);
        }
        else if (k->tag == "Points") AddAutomation(k, ku);
    }
}

// ---- Fichier MIDI (Cubase n'exporte pas les pistes MIDI dans le DAWproject) ----------------------

uint32_t ReadVarLen(const std::string& d, size_t& p)
{
    uint32_t v = 0;
    while (p < d.size())
    {
        const unsigned char b = (unsigned char)d[p++];
        v = (v << 7) | (b & 0x7F);
        if (b < 0x80) break;
    }
    return v;
}

bool ParseSmf(const std::string& d, int* div, std::vector<SmfTrack>* tracks, std::string* err)
{
    if (d.size() < 14 || d.compare(0, 4, "MThd") != 0) { *err = "not a MIDI file"; return false; }
    const uint32_t hlen = Be(d, 4, 4);
    const int ntrk = (int)Be(d, 10, 2);
    *div = (int16_t)Be(d, 12, 2);
    if (*div <= 0) { *err = "SMPTE time base not supported"; return false; }
    size_t pos = 8 + hlen;
    while (pos + 8 <= d.size() && (int)tracks->size() < ntrk)
    {
        const std::string id = d.substr(pos, 4);
        const uint32_t len = Be(d, pos + 4, 4);
        size_t p = pos + 8;
        const size_t e = std::min<size_t>(pos + 8 + len, d.size());
        if (id == "MTrk")
        {
            SmfTrack tk;
            uint32_t tick = 0;
            unsigned status = 0;
            while (p < e)
            {
                tick += ReadVarLen(d, p);
                if (p >= d.size()) break;
                const unsigned b = (unsigned char)d[p];
                if (b == 0xFF)
                {
                    if (p + 1 >= d.size()) break;
                    const unsigned typ = (unsigned char)d[p + 1];
                    p += 2;
                    const uint32_t l = ReadVarLen(d, p);
                    const std::string data = d.substr(std::min(p, d.size()), l);
                    p += l;
                    status = 0;
                    if (typ == 0x03 && !tk.hasName && !data.empty()) { tk.name = data; tk.hasName = true; }
                    if (typ == 0x51 && l == 3) tk.tempo.emplace_back(tick, Be(data, 0, 3));
                    if (typ == 0x2F) break;
                }
                else if (b == 0xF0 || b == 0xF7)
                {
                    ++p;
                    p += ReadVarLen(d, p);
                    status = 0;
                }
                else
                {
                    if (b >= 0x80) { status = b; ++p; }
                    if (status < 0x80) break;   // octet de donnée sans statut : fichier abîmé
                    const unsigned hi = status & 0xF0;
                    const size_t n = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
                    std::string msg(1, (char)status);
                    msg += d.substr(std::min(p, d.size()), n);
                    tk.ev.emplace_back(tick, msg);
                    p += n;
                }
            }
            tracks->push_back(std::move(tk));
        }
        pos += 8 + len;
    }
    return true;
}

// écrit les événements d'une piste MIDI dans un item couvrant les mesures utilisées
bool Importer::MidiTrackToItem(MediaTrack* tr, const SmfTrack& tk, int div, const std::string& name)
{
    uint32_t first = UINT32_MAX, last = 0;
    for (const auto& e : tk.ev) { first = std::min(first, e.first); last = std::max(last, e.first); }
    double qnStart = 0, qnEnd = 0, dummy = 0;
    TimeMap_QNToMeasures(nullptr, (double)first / div, &qnStart, &dummy);
    TimeMap_QNToMeasures(nullptr, (double)last / div, &dummy, &qnEnd);
    if (qnEnd <= qnStart) qnEnd = qnStart + 4;
    const bool inQn = true;
    MediaItem* item = CreateNewMIDIItemInProj(tr, qnStart, qnEnd, &inQn);
    if (!item) return false;
    MediaItem_Take* take = GetActiveTake(item);
    GetSetMediaItemTakeInfo_String(take, "P_NAME", const_cast<char*>(name.c_str()), true);
    std::string buf;
    long long prev = 0;
    auto put = [&](long long ppq, const std::string& msg) {
        Wr<int32_t>(buf, (int32_t)(ppq - prev));
        buf += (char)0;
        Wr<int32_t>(buf, (int32_t)msg.size());
        buf += msg;
        prev = ppq;
    };
    for (const auto& e : tk.ev)
        put((long long)std::floor(MIDI_GetPPQPosFromProjQN(take, (double)e.first / div) + 0.5), e.second);
    const long long endPpq = (long long)std::floor(MIDI_GetPPQPosFromProjQN(take, qnEnd) + 0.5);
    put(std::max(prev, endPpq), std::string("\xB0\x7B\x00", 3));   // all notes off
    MIDI_SetAllEvts(take, buf.data(), (int)buf.size());
    MIDI_Sort(take);
    ++m_nMidi;
    return true;
}

void Importer::ImportMidiFile(const std::string& midPath)
{
    std::string d, err;
    int div = 0;
    std::vector<SmfTrack> tracks;
    if (!ReadAll(midPath, &d)) { Warn("MIDI %s: unreadable", midPath.c_str()); return; }
    if (!ParseSmf(d, &div, &tracks, &err)) { Warn("MIDI %s: %s", midPath.c_str(), err.c_str()); return; }

    // tempo du fichier vs tempo du projet (Cubase exporte depuis le début du projet)
    for (const SmfTrack& tk : tracks)
        if (!tk.tempo.empty() && tk.tempo[0].first == 0)
        {
            const double bpm = 60000000.0 / tk.tempo[0].second;
            if (std::fabs(bpm - m_baseBpm) > 0.05)
                Warn("MIDI: file tempo (%.3f) differs from the project (%.3f), check positions", bpm, m_baseBpm);
            break;
        }

    // pistes candidates : celles créées par l'import
    auto findTarget = [&](const std::string& mname, bool* exact) -> const Entry* {
        const std::string ln = Lower(mname);
        *exact = false;
        for (const Entry& e : m_entries) if (Lower(e.label) == ln) { *exact = true; return &e; }
        const Entry* best = nullptr;
        size_t bestLen = 0;
        for (const Entry& e : m_entries)
        {
            const std::string le = Lower(e.label);
            if (e.node->Is("contentType", "notes") && le.size() > bestLen &&
                (ln.find(le) != std::string::npos || le.find(ln) != std::string::npos))
            {
                best = &e;
                bestLen = le.size();
            }
        }
        return best;
    };

    struct Pending { const SmfTrack* tk; std::string name; const Entry* target; };
    std::vector<Pending> pending;
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        const SmfTrack& tk = tracks[i];
        if (tk.ev.empty()) continue;
        const std::string name = tk.hasName ? tk.name : "MIDI " + std::to_string(i + 1);
        bool exact = false;
        const Entry* target = findTarget(name, &exact);
        if (exact && target) MidiTrackToItem(target->track, tk, div, name);
        else pending.push_back({ &tk, name, target });
    }
    if (pending.empty()) return;

    // dossier « MIDI (Cubase) » en fin de liste, chaque piste envoie son MIDI à son instrument
    const int n0 = CountTracks(nullptr);
    InsertTrackAtIndex(n0, false);
    MediaTrack* folder = GetTrack(nullptr, n0);
    GetSetMediaTrackInfo_String(folder, "P_NAME", const_cast<char*>("MIDI (Cubase)"), true);
    SetMediaTrackInfo_Value(folder, "I_FOLDERDEPTH", 1);
    SetMediaTrackInfo_Value(folder, "B_MAINSEND", 0);
    for (size_t i = 0; i < pending.size(); ++i)
    {
        const Pending& pm = pending[i];
        InsertTrackAtIndex(n0 + 1 + (int)i, false);
        MediaTrack* tr = GetTrack(nullptr, n0 + 1 + (int)i);
        GetSetMediaTrackInfo_String(tr, "P_NAME", const_cast<char*>(pm.name.c_str()), true);
        SetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH", i + 1 == pending.size() ? -1 : 0);
        MidiTrackToItem(tr, *pm.tk, div, pm.name);
        if (pm.target)
        {
            const int si = CreateTrackSend(tr, pm.target->track);
            SetTrackSendInfo_Value(tr, 0, si, "I_SRCCHAN", -1);   // MIDI seulement
            SetTrackSendInfo_Value(tr, 0, si, "I_MIDIFLAGS", 0);
            Warn("MIDI \"%s\" -> MIDI send to \"%s\" (guessed from the name, check it)", pm.name.c_str(), pm.target->label.c_str());
        }
        else Warn("MIDI \"%s\": unknown instrument, track not routed", pm.name.c_str());
    }
}

void Importer::SaveAndReport()
{
    // enregistrement dans le dossier décompressé : les formes d'onde (peaks) s'écrivent à côté du projet
    // et les chemins des médias restent relatifs à ce dossier ; on n'écrase jamais un .rpp existant
    std::string stem = StripExt(FileOf(m_path));
    if (Lower(stem) == "project") stem = FileOf(m_baseDir);
    m_rppPath = JoinPath(m_baseDir, stem + ".rpp");
    for (int n = 2; FileExists(m_rppPath); ++n) m_rppPath = JoinPath(m_baseDir, stem + " " + std::to_string(n) + ".rpp");
    // &8 : ce fichier devient celui du projet (l'onglet importé n'est plus « sans titre ») ; avec 0,
    // REAPER n'écrivait qu'une copie. Import fusionné dans un projet déjà enregistré : il garde son
    // fichier (copie seulement), on ne le renomme pas dans son dos.
    char curFile[4096] = "";
    EnumProjects(-1, curFile, sizeof(curFile));
    Main_SaveProjectEx(nullptr, m_rppPath.c_str(), curFile[0] ? 0 : 8);
    Main_OnCommand(40047, 0);   // Peaks: Build any missing peaks

    const Xml* app = Child(m_project, "Application");
    char summary[2048];
    std::snprintf(summary, sizeof(summary),
                  "%s %s\n\n%d tracks, %d audio items, %d MIDI items\n%d plug-ins (%d with settings), %d sends\n"
                  "%d envelopes, %d markers\n\nProject saved: %s",
                  app && app->A("name") ? app->A("name") : "?", app && app->A("version") ? app->A("version") : "",
                  (int)m_entries.size(), m_nItems, m_nMidi, m_nFx, m_nFxState, m_nSends, m_nEnv, m_nMarkers,
                  m_rppPath.c_str());
    ClearConsole();
    ShowConsoleMsg(("== " + std::string(kTitle) + " ==\n" + summary + "\n").c_str());
    if (!g_log.empty())
    {
        ShowConsoleMsg(("\nTo check (" + std::to_string(g_log.size()) + "):\n").c_str());
        for (const std::string& l : g_log) ShowConsoleMsg(("  - " + l + "\n").c_str());
    }
    std::string msg = summary;
    if (!g_log.empty()) msg += "\n\n" + std::to_string(g_log.size()) + " items to check: see the console.";
    if (m_interactive) ShowMessageBox(msg.c_str(), kTitle, 0);
}

bool Importer::Run(const std::string& path, bool interactive)
{
    g_log.clear();
    m_interactive = interactive;
    if (path.empty())
    {
        char fn[4096] = {};
        if (!GetUserFileNameForRead(fn, "Import DAWproject", "*.dawproject;*.xml") || !fn[0]) return false;
        m_path = fn;
    }
    else m_path = path;
    if (!Unpack(m_path)) return false;

    m_structure = Child(m_project, "Structure");
    m_arrangement = Child(m_project, "Arrangement");
    m_vst3 = LoadVst3ByGuid();

    WalkTracks(m_structure, 0, "");
    // voies hors pistes (FX, groupes, bus, master)
    for (const Xml* ch : Children(m_structure, "Channel"))
    {
        RegisterChannel(ch);
        if (ch->Is("role", "master") && !ch->A("destination") && m_masterChId.empty() && ch->A("id"))
            m_masterChId = ch->A("id");
        else
            m_entries.push_back(Entry{ ch, ch, 0, "", ch->A("name") ? ch->A("name") : "?" });
    }

    // Projet : nouvel onglet si le projet courant n'est pas vide
    if (CountTracks(nullptr) > 0 || CountMediaItems(nullptr) > 0)
    {
        const int a = Ask("The current project is not empty.\nImport into a new project tab?", 3, 6);
        if (a == 2) return false;
        if (a == 6) Main_OnCommand(40859, 0);   // New project tab
    }

    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    TempoAndMarkers();
    CreateTracks();
    Routing();
    for (const Xml* l : Children(m_arrangement, "Lanes")) WalkLanes(l, nullptr, m_laneUnit);

    // Fichier MIDI à côté du .dawproject
    {
        const std::string guess = StripExt(m_path) + ".mid";
        std::string midPath;
        if (FileExists(guess))
        {
            if (Ask("Also import the MIDI file:\n" + guess + " ?", 4, 6) == 6) midPath = guess;
        }
        else if (Ask("Cubase does not export MIDI tracks in the DAWproject.\n"
                                "Import a MIDI file exported from Cubase (File > Export > MIDI File)?", 4, 7) == 6)
        {
            char mf[4096] = {};
            std::snprintf(mf, sizeof(mf), "%s", DirOf(m_path).c_str());
            if (GetUserFileNameForRead(mf, "Cubase MIDI file", "*.mid") && mf[0]) midPath = mf;
        }
        if (!midPath.empty()) ImportMidiFile(midPath);
    }

    Main_OnCommand(40297, 0);   // désélectionner les pistes
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "Import DAWproject", -1);

    SaveAndReport();
    return true;
}

} // namespace

// Fichier importé = données non sûres : une exception (fichier corrompu, mémoire) ne doit pas sortir vers
// REAPER, qui se fermerait avec tous ses onglets
void ImportInteractive()
{
    try
    {
        Importer imp;
        imp.Run({}, true);
    }
    catch (const std::exception& e)
    {
        ShowMessageBox((std::string("The import failed: ") + e.what()).c_str(), "Import DAWproject", 0);
    }
}

bool ImportFile(const char* path)
{
    if (!path || !*path) return false;
    try
    {
        Importer imp;
        return imp.Run(path, false);
    }
    catch (const std::exception&)
    {
        return false;
    }
}

} // namespace rvf::dawproject
