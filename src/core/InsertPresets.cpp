#include "core/InsertPresets.h"
#include "core/PathUtil.h"
#include "core/ChannelEq.h"
#include "core/ExtData.h"
#include "core/SlotLogic.h"
#include "core/ChunkUtil.h"
#include "core/Guids.h"

#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace rvf::fxpresets {

namespace {

constexpr const char* kSlotsKey = "P_EXT:rvf_slots";

fs::path PathOf(const std::string& utf8) { return fs::u8path(path::Native(utf8)); }

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

bool StartsWith(const std::string& s, const char* p) { return s.compare(0, std::strlen(p), p) == 0; }

std::vector<std::string> Lines(const std::string& text)
{
    std::vector<std::string> out;
    size_t a = 0;
    while (a < text.size())
    {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        std::string l = text.substr(a, b - a);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(std::move(l));
        a = b + 1;
    }
    return out;
}

std::string Join(const std::vector<std::string>& lines)
{
    std::string out;
    for (const std::string& l : lines) { out += l; out += '\n'; }
    return out;
}

using chunk::GetTrackChunk;   // chunk de la piste, quelle que soit sa taille

// Un plugin de la chaîne : ses lignes, de « BYPASS » jusqu'avant le « BYPASS » suivant (FXID, WAK...)
struct FxGroup
{
    std::vector<std::string> lines;
    std::string guid;   // valeur de la ligne FXID
};

// Découpe une suite de lignes de chaîne FX (contenu d'un bloc FXCHAIN, ou fichier .RfxChain) en plugins.
// head reçoit les lignes d'en-tête (avant le premier BYPASS : WNDRECT, SHOW, LASTSEL, DOCKED).
// Seules les lignes de profondeur 0 (hors des blocs <...>) délimitent les plugins.
std::vector<FxGroup> SplitGroups(const std::vector<std::string>& lines, std::vector<std::string>* head)
{
    std::vector<FxGroup> groups;
    int depth = 0;
    for (const std::string& raw : lines)
    {
        const std::string t = Trim(raw);
        if (depth == 0 && StartsWith(t, "BYPASS")) groups.push_back(FxGroup{});
        if (groups.empty()) { if (head && !t.empty()) head->push_back(raw); }
        else
        {
            FxGroup& g = groups.back();
            g.lines.push_back(raw);
            if (depth == 0 && StartsWith(t, "FXID ")) g.guid = Trim(t.substr(5));
        }
        if (!t.empty() && t[0] == '<') ++depth;
        else if (t == ">" && depth > 0) --depth;
    }
    return groups;
}

// Bloc FXCHAIN dans le chunk de la piste : indices de la ligne « <FXCHAIN » et de sa ligne « > »
bool FindChain(const std::vector<std::string>& lines, size_t* open, size_t* close)
{
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const std::string t = Trim(lines[i]);
        // FXCHAIN_REC = Input FX : pas les inserts
        if (!(t == "<FXCHAIN" || StartsWith(t, "<FXCHAIN ") || t == "<MASTERFXLIST" || StartsWith(t, "<MASTERFXLIST "))) continue;
        int depth = 0;
        for (size_t k = i; k < lines.size(); ++k)
        {
            const std::string u = Trim(lines[k]);
            if (!u.empty() && u[0] == '<') ++depth;
            else if (u == ">" && --depth == 0) { *open = i; *close = k; return true; }
        }
        return false;
    }
    return false;
}

std::string NewGuid()
{
    GUID g{};
    genGuid(&g);
    char buf[64] = {};
    guidToString(&g, buf);
    return buf;
}

// Nouveaux GUID pour chaque plugin chargé (toutes les lignes FXID, celles des plugins d'un container
// comprises), sinon doublons avec la piste d'où vient le preset. g->guid = celui du plugin (profondeur 0).
void RenewGuids(FxGroup* g)
{
    int depth = 0;
    bool top = false;
    for (std::string& l : g->lines)
    {
        const std::string t = Trim(l);
        if (StartsWith(t, "FXID "))
        {
            const std::string guid = NewGuid();
            l = l.substr(0, l.find("FXID")) + "FXID " + guid;
            if (depth == 0) { g->guid = guid; top = true; }
        }
        if (!t.empty() && t[0] == '<') ++depth;
        else if (t == ">" && depth > 0) --depth;
    }
    // Pas de FXID au niveau du plugin (fichier écrit à la main) : on en ajoute un, après son bloc
    if (!top)
    {
        g->guid = NewGuid();
        g->lines.push_back("FXID " + g->guid);
    }
}

bool ReadFile(const fs::path& p, std::string* out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

bool WriteFile(const fs::path& p, const std::string& text)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << text;
    return (bool)f;
}

// Nom de fichier sûr : caractères interdits par Windows remplacés par « _ »
std::string SafeName(std::string n)
{
    n = Trim(n);
    for (char& c : n)
        if (std::strchr("<>:\"/\\|?*", c) || (unsigned char)c < 32) c = '_';
    while (!n.empty() && (n.back() == '.' || n.back() == ' ')) n.pop_back();
    return n;
}

} // namespace

std::string Folder()
{
    // Dossier : garde l'ancien nom de l'extension (sinon les fichiers de l'utilisateur seraient perdus de vue)
    const std::string dir = path::Native(std::string(GetResourcePath()) + "\\FXChains\\rvfReaperLayout");
    RecursiveCreateDirectory(dir.c_str(), 0);
    return dir;
}

std::vector<std::string> List()
{
    // Sous-dossiers compris : nom = chemin relatif sans extension.
    std::vector<std::string> names;
    std::error_code ec;
    const fs::path root = PathOf(Folder());
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec))
    {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        std::string ext = it->path().extension().u8string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (ext != ".rfxchain") continue;
        fs::path rel = it->path().lexically_relative(root);
        rel.replace_extension();
        names.push_back(rel.u8string());
    }
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; });
    return names;
}

// --- Fichiers : chemin de base UTF-8 sans extension (« ...\nom » -> nom.RfxChain + nom.rvfslots) ---------

static bool SaveFile(MediaTrack* tr, const std::string& basePath)
{
    if (!tr || basePath.empty()) return false;
    std::string chunk;
    if (!GetTrackChunk(tr, &chunk)) return false;
    const std::vector<std::string> lines = Lines(chunk);
    size_t open = 0, close = 0;
    if (!FindChain(lines, &open, &close)) return false;

    const std::vector<std::string> inner(lines.begin() + (std::ptrdiff_t)open + 1, lines.begin() + (std::ptrdiff_t)close);
    const std::vector<FxGroup> groups = SplitGroups(inner, nullptr);

    // Slots mémorisés (GUID -> slot) ; le Channel EQ est laissé de côté
    const slots::SlotMap map = slots::Parse(ext::Get(tr, kSlotsKey));
    const std::string eq = ceq::FxGuid(tr);
    std::string chainText, slotText;
    int count = 0;
    for (const FxGroup& g : groups)
    {
        if (!eq.empty() && g.guid == eq) continue;
        for (const std::string& l : g.lines) { chainText += l; chainText += '\n'; }
        const auto it = map.find(g.guid);
        slotText += std::to_string(it != map.end() ? it->second : 0) + "\n";   // 0 : slot inconnu
        ++count;
    }
    if (count == 0) return false;

    const fs::path base = PathOf(basePath);
    std::error_code ec;
    fs::create_directories(base.parent_path(), ec);
    fs::path chainPath = base, slotsPath = base;
    chainPath += ".RfxChain";
    slotsPath += ".rvfslots";
    if (!WriteFile(chainPath, chainText)) return false;
    return WriteFile(slotsPath, slotText);
}

namespace {

// Lit un preset (.RfxChain + .rvfslots éventuel) : plugins avec de nouveaux GUID, slots voulus
bool ReadPreset(const std::string& basePath, std::vector<FxGroup>* preset, std::vector<int>* wanted)
{
    const fs::path base = PathOf(basePath);
    fs::path chainPath = base, slotsPath = base;
    chainPath += ".RfxChain";
    slotsPath += ".rvfslots";
    std::string text;
    if (!ReadFile(chainPath, &text)) return false;
    *preset = SplitGroups(Lines(text), nullptr);
    if (preset->empty()) return false;
    for (FxGroup& g : *preset) RenewGuids(&g);
    wanted->clear();
    std::string st;
    if (ReadFile(slotsPath, &st))
        for (const std::string& l : Lines(st)) if (!Trim(l).empty()) wanted->push_back(std::atoi(Trim(l).c_str()));
    wanted->resize(preset->size(), 0);
    return true;
}

// Remplace la chaîne de la piste. build reçoit les plugins actuels (hors plugin temporaire) et l'ancienne
// carte des slots ; il renvoie la nouvelle chaîne (dans l'ordre) et la nouvelle carte.
template <class Build>
bool RewriteChain(MediaTrack* tr, const char* undo, Build build)
{
    Undo_BeginBlock2(nullptr);
    // Piste sans chaîne FX : REAPER n'écrit pas de bloc FXCHAIN ; un plugin temporaire le crée
    std::string tempGuid;
    if (TrackFX_GetCount(tr) == 0)
    {
        const int t = TrackFX_AddByName(tr, "ReaEQ (Cockos)", false, -1);
        if (t >= 0) tempGuid = guid::FxGuid(tr, t);
    }
    bool ok = false;
    std::string chunk;
    if (GetTrackChunk(tr, &chunk))
    {
        std::vector<std::string> lines = Lines(chunk);
        size_t open = 0, close = 0;
        if (FindChain(lines, &open, &close))
        {
            const std::vector<std::string> inner(lines.begin() + (std::ptrdiff_t)open + 1, lines.begin() + (std::ptrdiff_t)close);
            std::vector<std::string> head;
            std::vector<FxGroup> cur = SplitGroups(inner, &head);
            cur.erase(std::remove_if(cur.begin(), cur.end(), [&](const FxGroup& g) { return !tempGuid.empty() && g.guid == tempGuid; }), cur.end());
            std::vector<FxGroup> chain;
            std::vector<slots::Entry> entries;
            if (build(cur, slots::Parse(ext::Get(tr, kSlotsKey)), &chain, &entries))
            {
                std::vector<std::string> out(lines.begin(), lines.begin() + (std::ptrdiff_t)open + 1);
                out.insert(out.end(), head.begin(), head.end());
                for (const FxGroup& g : chain) out.insert(out.end(), g.lines.begin(), g.lines.end());
                out.insert(out.end(), lines.begin() + (std::ptrdiff_t)close, lines.end());
                ok = SetTrackStateChunk(tr, Join(out).c_str(), false);
                // La carte des slots après le chunk (il contient les P_EXT de la piste et les remplacerait)
                if (ok) ext::Set(tr, kSlotsKey, slots::Serialize(entries));
            }
        }
    }
    // Échec : le plugin temporaire ne doit pas rester
    if (!ok && !tempGuid.empty())
        for (int i = TrackFX_GetCount(tr) - 1; i >= 0; --i)
            if (guid::FxGuid(tr, i) == tempGuid) { TrackFX_Delete(tr, i); break; }
    ceq::ForgetTrack(tr);
    Undo_EndBlock2(nullptr, undo, -1);
    return ok;
}

} // namespace

static bool LoadFile(MediaTrack* tr, const std::string& basePath, bool append)
{
    if (!tr) return false;
    std::vector<FxGroup> preset;
    std::vector<int> wanted;
    if (!ReadPreset(basePath, &preset, &wanted)) return false;
    const std::string eq = ceq::FxGuid(tr);
    const bool eqPost = ceq::IsPost(tr);
    return RewriteChain(tr, append ? "rvfCubaseLayout: add inserts preset" : "rvfCubaseLayout: load inserts preset",
        [&](std::vector<FxGroup>& cur, const slots::SlotMap& old, std::vector<FxGroup>* chain, std::vector<slots::Entry>* entries) {
            // Plugins gardés : le Channel EQ toujours ; les autres inserts seulement en mode append
            std::vector<FxGroup> eqGroup, kept;
            for (FxGroup& g : cur)
            {
                if (!eq.empty() && g.guid == eq) eqGroup.push_back(std::move(g));
                else if (append) kept.push_back(std::move(g));
            }
            // Slots : inserts gardés puis ceux du preset, toujours croissants dans l'ordre de la chaîne
            int last = 0;
            for (const FxGroup& g : kept)
            {
                const auto it = old.find(g.guid);
                const int s = it != old.end() && it->second > last ? it->second : last + 1;
                entries->push_back({ g.guid, s });
                last = s;
            }
            for (size_t i = 0; i < preset.size(); ++i)
            {
                const int s = wanted[i] > last ? wanted[i] : last + 1;
                entries->push_back({ preset[i].guid, s });
                last = s;
            }
            // Nouvelle chaîne : [EQ Pre] inserts gardés, preset [EQ Post]
            if (!eqPost) chain->insert(chain->end(), eqGroup.begin(), eqGroup.end());
            chain->insert(chain->end(), kept.begin(), kept.end());
            chain->insert(chain->end(), preset.begin(), preset.end());
            if (eqPost) chain->insert(chain->end(), eqGroup.begin(), eqGroup.end());
            return true;
        });
}

// --- Presets d'inserts (menu du bouton d'activation global) : dossier rvfReaperLayout ---------------

bool Save(MediaTrack* tr, const std::string& rawName)
{
    const std::string name = SafeName(rawName);
    return !name.empty() && SaveFile(tr, Folder() + "\\" + name);
}

bool Load(MediaTrack* tr, const std::string& name, bool append)
{
    return !name.empty() && LoadFile(tr, Folder() + "\\" + name, append);
}

void OpenFolder()
{
    const std::wstring w = PathOf(Folder()).wstring();
    ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace rvf::fxpresets
