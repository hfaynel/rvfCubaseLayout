#include "core/FxSlots.h"
#include "core/ExtData.h"
#include "core/ChannelEq.h"
#include "core/Deferred.h"
#include "core/Guids.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace rvf::slots {

namespace {
constexpr const char* kExtKey = "P_EXT:rvf_slots";
constexpr int kUndoFx = 2;   // UNDO_STATE_FX

using guid::FxGuid;

std::vector<std::string> ChainGuids(MediaTrack* tr)
{
    std::vector<std::string> guids;
    const int n = TrackFX_GetCount(tr);
    guids.reserve((size_t)n);
    for (int i = 0; i < n; ++i) guids.push_back(FxGuid(tr, i));
    return guids;
}

SlotMap ReadMap(MediaTrack* tr)
{
    return Parse(ext::Get(tr, kExtKey));
}

void WriteMap(MediaTrack* tr, const std::vector<Entry>& entries)
{
    std::string text = Serialize(entries);
    GetSetMediaTrackInfo_String(tr, kExtKey, text.data(), true);
}

int AddFx(MediaTrack* tr, const char* name, const char* ident, int pos)
{
    int idx = TrackFX_AddByName(tr, name, false, -1000 - pos);
    if (idx < 0 && ident && *ident) idx = TrackFX_AddByName(tr, ident, false, -1000 - pos);
    return idx;
}
} // namespace

namespace {
// Piste dupliquée ou créée d'un modèle : tous les plugins ont reçu un nouveau GUID, la carte copiée
// ne correspond plus à rien (tous les slots seraient renumérotés 1, 2, 3...). Si AUCUN GUID mémorisé
// n'existe dans la chaîne et que le nombre de plugins est le même, la chaîne est la copie de celle
// mémorisée : l'ordre de la chaîne suit les slots croissants, on reporte les slots dans cet ordre.
bool RemapCopiedChain(SlotMap& stored, const std::vector<std::string>& guids, const std::string& pinned)
{
    if (stored.empty()) return false;
    std::vector<std::string> inserts;
    for (const std::string& g : guids)
    {
        if (stored.count(g)) return false;   // au moins un plugin reconnu : logique normale
        if (pinned.empty() || g != pinned) inserts.push_back(g);
    }
    if (inserts.size() != stored.size()) return false;
    std::vector<int> slotNums;
    slotNums.reserve(stored.size());
    for (const auto& kv : stored) slotNums.push_back(kv.second);
    std::sort(slotNums.begin(), slotNums.end());
    SlotMap remapped;
    for (size_t i = 0; i < inserts.size(); ++i) remapped[inserts[i]] = slotNums[i];
    stored.swap(remapped);
    return true;
}

std::vector<Entry> Compute(MediaTrack* tr, bool* changed)
{
    // EQ de voie (ReaEQ « Channel EQ » en tête de chaîne) : hors des slots d'inserts
    const std::string pinned = ceq::FxGuid(tr);
    const std::vector<std::string> guids = ChainGuids(tr);
    SlotMap stored = ReadMap(tr);
    const bool remapped = RemapCopiedChain(stored, guids, pinned);
    std::vector<Entry> entries = Assign(stored, guids, changed, pinned);
    if (remapped && changed) *changed = true;   // carte à réécrire avec les nouveaux GUID
    return entries;
}

std::unordered_set<MediaTrack*> s_pendingWrite;   // pistes dont la carte des slots sera réécrite
} // namespace

std::vector<Entry> Resolve(MediaTrack* tr)
{
    bool changed = false;
    std::vector<Entry> entries = Compute(tr, &changed);
    // Resolve est appelé pendant le dessin : la carte n'est pas écrite tout de suite (on ne modifie pas
    // le projet pendant une frame) mais après, recalculée sur l'état d'alors (après un Ctrl+Z, la chaîne
    // et la carte annulées ensemble sont de nouveau cohérentes : rien n'est écrit)
    if (changed && s_pendingWrite.insert(tr).second)
        deferred::Post([tr] {
            s_pendingWrite.erase(tr);
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            bool again = false;
            const std::vector<Entry> now = Compute(tr, &again);
            if (again) WriteMap(tr, now);
        });
    return entries;
}

void MoveToSlot(MediaTrack* tr, int fx, int targetSlot)
{
    const std::vector<Entry> planned = PlanMove(Resolve(tr), fx, targetSlot);

    Undo_BeginBlock2(nullptr);
    // Réordonne la chaîne pour qu'elle suive l'ordre des slots
    for (int k = 0; k < (int)planned.size(); ++k)
    {
        const int cur = guid::FxIndex(tr, planned[k].guid);
        if (cur >= 0 && cur != k) TrackFX_CopyToTrack(tr, cur, tr, k, true);
    }
    WriteMap(tr, planned);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: move insert", kUndoFx);
}

void CopyToSlot(MediaTrack* src, int fx, MediaTrack* dst, int targetSlot)
{
    if (!src || !dst || fx < 0 || fx >= TrackFX_GetCount(src)) return;
    Undo_BeginBlock2(nullptr);
    const int at = TrackFX_GetCount(dst);
    TrackFX_CopyToTrack(src, fx, dst, at, false);   // copie en fin de chaîne (nouveau GUID)
    if (TrackFX_GetCount(dst) > at)
    {
        Resolve(dst);                               // la copie reçoit un slot libre...
        MoveToSlot(dst, at, targetSlot);            // ...puis va dans le slot visé
    }
    Undo_EndBlock2(nullptr, src == dst ? "rvfCubaseLayout: copy insert" : "rvfCubaseLayout: copy insert to track", kUndoFx);
}

int InsertAtSlot(MediaTrack* tr, const char* fxName, const char* fxIdent, int slot)
{
    std::vector<Entry> entries = Resolve(tr);
    if (FxAtSlot(entries, slot) >= 0) return -1;   // slot déjà occupé
    const int pos = InsertPosition(entries, slot);

    Undo_BeginBlock2(nullptr);
    const int idx = AddFx(tr, fxName, fxIdent, pos);
    if (idx >= 0)
    {
        entries.insert(entries.begin() + std::min(idx, (int)entries.size()), Entry{ FxGuid(tr, idx), slot });
        WriteMap(tr, entries);
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: add insert", kUndoFx);
    return idx;
}

int Replace(MediaTrack* tr, int fx, const char* fxName, const char* fxIdent)
{
    std::vector<Entry> entries = Resolve(tr);
    if (fx < 0 || fx >= (int)entries.size()) return -1;
    const int slot = entries[fx].slot;

    Undo_BeginBlock2(nullptr);
    const int idx = AddFx(tr, fxName, fxIdent, fx);   // le nouveau se place juste avant l'ancien...
    if (idx >= 0)
    {
        TrackFX_Delete(tr, idx + 1);                   // ...puis l'ancien disparaît
        entries[fx] = Entry{ FxGuid(tr, idx), slot };
        WriteMap(tr, entries);
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: replace insert", kUndoFx);
    return idx;
}

void Remove(MediaTrack* tr, int fx)
{
    Undo_BeginBlock2(nullptr);
    TrackFX_Delete(tr, fx);
    // Retire le GUID obsolète tout de suite (dans le bloc d'annulation), les autres slots ne bougent pas
    bool changed = false;
    const std::vector<Entry> entries = Compute(tr, &changed);
    if (changed) WriteMap(tr, entries);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove insert", kUndoFx);
}

namespace {
// Types d'effets et mots-clés (cherchés dans le nom du plugin et dans ses catégories REAPER)
struct Category { const char* name; const char* keys[16]; };
const Category kCategories[] = {
    { "Delay",        { "delay", "echo", nullptr } },
    { "Reverb",       { "reverb", "verb", "room", "hall", "plate", "chamber", "convol", "ambien", nullptr } },
    { "EQ",           { "eq", "equaliz", "pultec", "tilt", nullptr } },
    { "Dynamics",     { "comp", "limit", "gate", "expander", "transient", "de-ess", "deess", "dynamic",
                        "leveler", "maximiz", "clipper", "1176", "la-2a", "la2a", "bus", nullptr } },
    { "Distortion",   { "distort", "satur", "drive", "tube", "fuzz", "crush", "decimat", "tape", "amp", "cab", nullptr } },
    { "Modulation",   { "chorus", "flang", "phaser", "tremolo", "vibrato", "rotary", "ensemble", "modulat", nullptr } },
    { "Filter",       { "filter", "wah", nullptr } },
    { "Pitch",        { "pitch", "tune", "harmoni", "shift", "octav", nullptr } },
    { "Spatial",      { "stereo", "width", "imager", "panner", "surround", "binaural", "spatial", "3d", nullptr } },
    { "Analyzer",     { "analy", "meter", "scope", "spectr", "loudness", "tuner", nullptr } },
    { "Utility",      { "gain", "util", "trim", "polarity", "router", "volume", nullptr } },
};
constexpr int kCategoryCount = (int)(sizeof(kCategories) / sizeof(kCategories[0]));

std::string Lower(std::string t)
{
    for (char& c : t) c = (char)std::tolower((unsigned char)c);
    return t;
}

// Clé de fichier : nom du fichier sans chemin ni suffixe « <... » (comme dans reaper-fxtags.ini)
std::string FileKey(const std::string& ident)
{
    std::string k = ident.substr(0, ident.find('<'));
    const size_t slash = k.find_last_of("/\\");
    if (slash != std::string::npos) k = k.substr(slash + 1);
    return Lower(k);
}

// Section [category] de reaper-fxtags.ini : fichier du plugin -> catégories (« A|B »)
std::unordered_map<std::string, std::string> ReadReaperCategories()
{
    std::unordered_map<std::string, std::string> map;
    const char* res = GetResourcePath();
    if (!res) return map;
    std::ifstream f(std::string(res) + "/reaper-fxtags.ini");
    std::string line;
    bool inCat = false;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '[') { inCat = Lower(line) == "[category]"; continue; }
        const size_t eq = line.find('=');
        if (!inCat || eq == std::string::npos) continue;
        map[FileKey(line.substr(0, eq))] = Lower(line.substr(eq + 1));
    }
    return map;
}

unsigned CategoriesOf(const std::string& text)
{
    unsigned bits = 0;
    for (int c = 0; c < kCategoryCount; ++c)
        for (const char* const* k = kCategories[c].keys; *k; ++k)
            if (text.find(*k) != std::string::npos) { bits |= 1u << c; break; }
    return bits;
}
} // namespace

const char* const* Categories(int* count)
{
    static const char* names[kCategoryCount];
    for (int c = 0; c < kCategoryCount; ++c) names[c] = kCategories[c].name;
    if (count) *count = kCategoryCount;
    return names;
}

const std::vector<InstalledFx>& Installed(bool refresh)
{
    static std::vector<InstalledFx> cache;
    if (!cache.empty() && !refresh) return cache;
    cache.clear();

    const auto reaperCats = ReadReaperCategories();
    const char* name = nullptr;
    const char* ident = nullptr;
    for (int i = 0; EnumInstalledFX(i, &name, &ident); ++i)
    {
        if (!name || !*name) continue;
        InstalledFx fx;
        fx.name  = name;
        fx.ident = ident ? ident : "";
        const char* colon = std::strchr(name, ':');
        if (colon && colon - name <= 6)
        {
            fx.type  = std::string(name, colon);
            fx.label = colon + 1;
            while (!fx.label.empty() && fx.label.front() == ' ') fx.label.erase(fx.label.begin());
        }
        else fx.label = name;
        fx.lower = fx.label;
        std::transform(fx.lower.begin(), fx.lower.end(), fx.lower.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        fx.instrument = !fx.type.empty() && fx.type.back() == 'i';
        // Type : catégories de REAPER si le plugin en a, sinon le nom (sans le fabricant entre parenthèses)
        std::string text = fx.lower.substr(0, fx.lower.rfind(" ("));
        const auto cat = reaperCats.find(FileKey(fx.ident));
        if (cat != reaperCats.end()) text += " " + cat->second;
        fx.categories = CategoriesOf(text);
        cache.push_back(std::move(fx));
    }
    // VST2 : seulement si le plugin n'existe ni en VST3 ni en CLAP (ReaLearn...), sinon doublon
    auto key = [](const InstalledFx& f) {
        std::string k = f.lower;
        std::string maker;
        if (const size_t open = k.rfind(" ("); open != std::string::npos)
        {
            const size_t close = k.find(')', open);
            maker = k.substr(open + 2, close == std::string::npos ? std::string::npos : close - open - 2);
            k = k.substr(0, open);
        }
        if (!maker.empty() && k.rfind(maker + " ", 0) == 0) k = k.substr(maker.size() + 1);   // « FabFilter Pro-Q 4 »
        for (const char* suffix : { " x64", " (x64)", " 64" })
        {
            const size_t n = std::strlen(suffix);
            if (k.size() > n && k.compare(k.size() - n, n, suffix) == 0) k.resize(k.size() - n);
        }
        return k;
    };
    std::unordered_map<std::string, bool> modern;
    for (const InstalledFx& f : cache)
        if (f.type != "VST" && f.type != "VSTi") modern[key(f)] = true;
    cache.erase(std::remove_if(cache.begin(), cache.end(), [&](const InstalledFx& f) {
                    return (f.type == "VST" || f.type == "VSTi") && modern.count(key(f));
                }), cache.end());
    std::sort(cache.begin(), cache.end(),
              [](const InstalledFx& a, const InstalledFx& b) { return a.lower < b.lower; });
    return cache;
}

} // namespace rvf::slots
