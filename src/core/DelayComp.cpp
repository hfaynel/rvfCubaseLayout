#include "core/DelayComp.h"
#include "core/AudioIO.h"
#include "core/Guids.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace rvf::dcomp {

namespace {

constexpr const char* kSection = "rvfStudio";
constexpr const char* kKeyList = "cdc_fx";          // projet : GUID des plugins bypassés par nous ('|')
constexpr const char* kKeyThreshold = "cdc_threshold_ms";   // global
constexpr double kDefaultThresholdMs = 50.0;

int NamedInt(MediaTrack* tr, int fx, const char* key)
{
    char buf[64] = {};
    if (!TrackFX_GetNamedConfigParm(tr, fx, key, buf, sizeof(buf))) return 0;
    return std::atoi(buf);
}

bool IsHardware(MediaTrack* tr, int fx)
{
    char ident[1024] = {};
    if (!TrackFX_GetNamedConfigParm(tr, fx, "fx_ident", ident, sizeof(ident))) return false;
    std::string s(ident);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s.find("reainsert") != std::string::npos;
}

// Liste du projet courant, relue quand le projet change (repère des slots : appelé à chaque image)
struct Cache { ReaProject* proj = nullptr; int change = -1; std::set<std::string> guids; bool active = false; } g_cache;

const Cache& Load()
{
    ReaProject* proj = EnumProjects(-1, nullptr, 0);
    const int change = GetProjectStateChangeCount(proj);
    if (proj == g_cache.proj && change == g_cache.change) return g_cache;
    g_cache = Cache{};
    g_cache.proj = proj;
    g_cache.change = change;
    std::vector<char> buf(1 << 16);
    GetProjExtState(proj, kSection, kKeyList, buf.data(), (int)buf.size());
    const std::string v(buf.data());
    g_cache.active = !v.empty();
    size_t pos = 0;
    while (pos < v.size())
    {
        size_t end = v.find('|', pos);
        if (end == std::string::npos) end = v.size();
        if (end > pos && v.compare(pos, end - pos, "on") != 0) g_cache.guids.insert(v.substr(pos, end - pos));
        pos = end + 1;
    }
    return g_cache;
}

void Save(ReaProject* proj, const std::set<std::string>& guids, bool active)
{
    std::string v;
    if (active)
    {
        v = "on";   // actif même si aucun plugin n'a été coupé (le bouton reste allumé)
        for (const std::string& g : guids) { v += '|'; v += g; }
    }
    SetProjExtState(proj, kSection, kKeyList, v.c_str());
    g_cache.change = -1;   // relire
}

template <class F> void ForEachTrack(F f)
{
    if (MediaTrack* m = GetMasterTrack(nullptr)) f(m, -1);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) f(GetTrack(nullptr, i), i);
}

} // namespace

double ThresholdMs()
{
    const char* v = GetExtState(kSection, kKeyThreshold);
    const double ms = v && *v ? std::atof(v) : kDefaultThresholdMs;
    return ms > 0.0 ? ms : kDefaultThresholdMs;
}

void SetThresholdMs(double ms)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", std::clamp(ms, 1.0, 5000.0));
    SetExtState(kSection, kKeyThreshold, buf, true);
}

double LatencyMs(MediaTrack* tr, int fx)
{
    const int pdc = NamedInt(tr, fx, "pdc");
    return pdc > 0 ? pdc * 1000.0 / audioio::SampleRate() : 0.0;
}

std::vector<FxInfo> Scan()
{
    const Cache& c = Load();
    const double sr = audioio::SampleRate();
    std::vector<FxInfo> out;
    ForEachTrack([&](MediaTrack* tr, int idx) {
        char tname[256] = {};
        GetTrackName(tr, tname, sizeof(tname));
        char label[300];
        if (idx < 0) std::snprintf(label, sizeof(label), "Master");
        else std::snprintf(label, sizeof(label), "%d: %s", idx + 1, tname);
        for (int fx = 0, n = TrackFX_GetCount(tr); fx < n; ++fx)
        {
            FxInfo f;
            f.tr = tr;
            f.fx = fx;
            f.track = label;
            char name[256] = {};
            TrackFX_GetFXName(tr, fx, name, sizeof(name));
            f.name = name;
            f.guid = guid::FxGuid(tr, fx);
            f.pdcSamples = NamedInt(tr, fx, "pdc");
            f.pdcMs = f.pdcSamples * 1000.0 / sr;
            f.enabled = TrackFX_GetEnabled(tr, fx);
            f.hardware = IsHardware(tr, fx);
            f.constrained = !f.enabled && c.guids.count(f.guid) > 0;
            out.push_back(std::move(f));
        }
    });
    return out;
}

bool IsActive() { return Load().active; }

void SetActive(bool on)
{
    ReaProject* proj = EnumProjects(-1, nullptr, 0);
    const std::set<std::string> before = Load().guids;
    Undo_BeginBlock2(proj);
    if (on)
    {
        // Plugins actifs au-dessus du seuil, sauf le matériel
        const double limit = ThresholdMs();
        std::set<std::string> cut;
        for (const FxInfo& f : Scan())
            if (f.enabled && !f.hardware && f.pdcMs > limit)
            {
                TrackFX_SetEnabled(f.tr, f.fx, false);
                cut.insert(f.guid);
            }
        Save(proj, cut, true);
    }
    else
    {
        // Seulement ceux que nous avons coupés (et qui le sont encore)
        for (const FxInfo& f : Scan())
            if (!f.enabled && before.count(f.guid)) TrackFX_SetEnabled(f.tr, f.fx, true);
        Save(proj, {}, false);
    }
    Undo_EndBlock2(proj, on ? "rvfCubaseLayout: constrain delay compensation" : "rvfCubaseLayout: release delay compensation", -1);
}

bool IsConstrained(MediaTrack* tr, int fx, double* latencyMs)
{
    const Cache& c = Load();
    if (!c.active || c.guids.empty() || TrackFX_GetEnabled(tr, fx)) return false;
    if (!c.guids.count(guid::FxGuid(tr, fx))) return false;
    if (latencyMs) *latencyMs = LatencyMs(tr, fx);
    return true;
}

} // namespace rvf::dcomp
