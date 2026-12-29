#include "core/ReaperModulation.h"
#include "core/AutoItems.h"
#include "core/CrashLog.h"
#include "core/ExtData.h"
#include "core/Guids.h"
#include "core/ShapeLogic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <vector>

namespace rvf::modrp {

using namespace rvf::mods;

namespace {

constexpr const char* kKey = "P_EXT:rvf_mods";
constexpr const char* kGenKey = "P_EXT:rvf_mods_gen";   // état à la dernière écriture des formes générées
// LFO de REAPER en tempo sync : cycle de 0,25 noire au plus court (relevé le 19/11/2026)
constexpr double kMinNativeQN = 0.25;
constexpr const char* kPoolPrefix = "rvf mod ";   // nom des automation items générés (les nôtres)

// --- Clés de modulation native ----------------------------------------------------------------
std::string GetCfg(MediaTrack* tr, int fx, int param, const char* key)
{
    char name[96], buf[256] = {};
    std::snprintf(name, sizeof(name), "param.%d.%s", param, key);
    if (!TrackFX_GetNamedConfigParm(tr, fx, name, buf, (int)sizeof(buf))) return {};
    return buf;
}

double GetCfgD(MediaTrack* tr, int fx, int param, const char* key, double def = 0.0)
{
    const std::string v = GetCfg(tr, fx, param, key);
    return v.empty() ? def : std::atof(v.c_str());
}

void SetCfg(MediaTrack* tr, int fx, int param, const char* key, double v)
{
    char name[96], buf[64];
    std::snprintf(name, sizeof(name), "param.%d.%s", param, key);
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    TrackFX_SetNamedConfigParm(tr, fx, name, buf);
}

bool ModActive(MediaTrack* tr, int fx, int param) { return GetCfgD(tr, fx, param, "mod.active") != 0.0; }

// --- Enveloppes des destinations -----------------------------------------------------------------
// Enveloppe de la destination ; create : la crée si besoin (volume / pan : action native sur la piste
// sélectionnée seule, sélection rendue ensuite)
TrackEnvelope* EnvelopeOf(MediaTrack* tr, const Target& t, bool create)
{
    if (t.kind == TargetKind::FxParam)
    {
        const int fx = FxIndex(tr, t.fxGuid);
        return fx >= 0 ? GetFXEnvelope(tr, fx, t.param, create) : nullptr;
    }
    const char* name = t.kind == TargetKind::TrackVolume ? "Volume" : "Pan";
    TrackEnvelope* env = GetTrackEnvelopeByName(tr, name);
    if (env || !create) return env;
    std::vector<MediaTrack*> sel;
    for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i) sel.push_back(GetSelectedTrack(nullptr, i));
    SetOnlyTrackSelected(tr);
    Main_OnCommand(t.kind == TargetKind::TrackVolume ? 40406 : 40407, 0);   // Track: Toggle track volume / pan envelope visible
    SetTrackSelected(tr, false);
    for (MediaTrack* s : sel) SetTrackSelected(s, true);
    return GetTrackEnvelopeByName(tr, name);
}

// Valeur de repos d'une destination volume / pan, en position 0..1 dans la plage de l'enveloppe
double TrackRest(MediaTrack* tr, const Target& t, TrackEnvelope* env)
{
    double minV = 0.0, maxV = 1.0;
    if (env) autoitems::Range(env, &minV, &maxV);
    double v = 0.0;
    if (t.kind == TargetKind::TrackVolume)
    {
        const double vol = GetMediaTrackInfo_Value(tr, "D_VOL");
        v = env ? ScaleToEnvelopeMode(GetEnvelopeScalingMode(env), vol) : vol;
    }
    else v = GetMediaTrackInfo_Value(tr, "D_PAN");
    return maxV > minV ? std::clamp((v - minV) / (maxV - minV), 0.0, 1.0) : 0.5;
}

// Retire de l'enveloppe nos automation items générés (nom « rvf mod ... ») ; renvoie leur nombre
int RemoveGenerated(TrackEnvelope* env)
{
    if (!env) return 0;
    std::set<int> pools;
    for (int i = 0, n = CountAutomationItems(env); i < n; ++i)
    {
        char name[256] = {};
        GetSetAutomationItemInfo_String(env, i, "P_POOL_NAME", name, false);
        if (std::strncmp(name, kPoolPrefix, std::strlen(kPoolPrefix)) == 0)
            pools.insert((int)GetSetAutomationItemInfo(env, i, "D_POOL_ID", 0.0, false));
    }
    if (pools.empty()) return 0;
    // Pas de fonction de l'API pour supprimer un automation item : on retire ses lignes POOLEDENVINST
    // de l'état de l'enveloppe
    std::vector<char> buf(4 * 1024 * 1024);
    if (!GetEnvelopeStateChunk(env, buf.data(), (int)buf.size(), false)) return 0;
    std::string in(buf.data()), out;
    out.reserve(in.size());
    int removed = 0;
    size_t pos = 0;
    while (pos < in.size())
    {
        size_t end = in.find('\n', pos);
        if (end == std::string::npos) end = in.size(); else ++end;
        const std::string line = in.substr(pos, end - pos);
        size_t k = line.find_first_not_of(" \t");
        bool drop = false;
        if (k != std::string::npos && line.compare(k, 14, "POOLEDENVINST ") == 0)
            drop = pools.count(std::atoi(line.c_str() + k + 14)) != 0;
        if (drop) ++removed; else out += line;
        pos = end;
    }
    if (removed) SetEnvelopeStateChunk(env, out.c_str(), false);
    return removed;
}

// Une connexion active (modulateur en service, connexion non bypassée) ?
bool Live(const Modulator& m, const Connection& c) { return m.used && m.enabled && !c.bypass; }

// Écrit la forme générée d'une connexion dans un automation item couvrant tout le projet
void WriteGenerated(MediaTrack* tr, const Modulator& m, int slot, const Connection& c)
{
    TrackEnvelope* env = EnvelopeOf(tr, c.target, true);
    if (!env) return;
    // Durée d'un cycle (REAPER boucle la source en noires : un changement de tempo est suivi)
    double cycle = 0.0;
    if (m.sync) cycle = TimeMap2_QNToTime(nullptr, std::max(0.03125, m.rateQN)) - TimeMap2_QNToTime(nullptr, 0.0);
    else cycle = 1.0 / std::clamp(m.rateHz, 0.01, 50.0);
    if (cycle <= 0.0) return;
    const double len = std::max(30.0, GetProjectLength(nullptr) + 4.0 * cycle);

    shapes::Shape s;
    s.name = std::string(kPoolPrefix) + std::to_string(slot + 1) + " " + TypeName(m.type);
    s.loop = true;
    const int n = GeneratedPoints(m);
    const bool square = GeneratedSquare(m);
    for (int i = 0; i <= n; ++i)
    {
        const double x = (double)i / n;
        shapes::ShapePoint p;
        p.t = x;
        p.v = mods::Apply(c, Evaluate(m, std::min(x, 0.999999)));
        p.shape = square ? shapes::Square : shapes::Linear;
        s.pts.push_back(p);
    }
    autoitems::InsertShape(env, s, 0.0, len, cycle, true);
}

// Clé d'une destination de plugin (ensemble des destinations gérées)
std::string KeyOf(const Target& t)
{
    return std::to_string((int)t.kind) + "|" + t.fxGuid + "|" + std::to_string(t.param);
}

// État voulu d'un paramètre de plugin
struct ParamPlan
{
    Target target;
    const Modulator*  lfo = nullptr;  const Connection* lfoConn = nullptr;
    const Modulator*  acs = nullptr;  const Connection* acsConn = nullptr;
    std::vector<std::pair<const Modulator*, const Connection*>> macros;
    bool generated = false;   // une forme générée la pilote
};

// Somme des Macro Knobs autour de la valeur de repos de la première connexion
double MacroValue(const ParamPlan& p, double rest)
{
    if (p.macros.empty()) return rest;
    double v = p.macros.front().second->base >= 0.f ? p.macros.front().second->base : rest;
    for (const auto& mc : p.macros)
    {
        const Connection& c = *mc.second;
        const double out = mc.first->macro * 2.0 - 1.0;
        v += c.bipolar ? c.depth * out * 0.5 : c.depth * mc.first->macro;
    }
    return std::clamp(v, 0.0, 1.0);
}

// Écrit l'état d'un paramètre de plugin (wasManaged : nous l'avions modulé avant)
void WriteParam(MediaTrack* tr, const ParamPlan& p, bool wasLfo, bool wasAcs)
{
    const int fx = FxIndex(tr, p.target.fxGuid);
    if (fx < 0) return;
    const int pi = p.target.param;
    const bool active = ModActive(tr, fx, pi);
    const double rest = active ? GetCfgD(tr, fx, pi, "mod.baseline", TrackFX_GetParamNormalized(tr, fx, pi))
                               : TrackFX_GetParamNormalized(tr, fx, pi);

    if (p.lfo)
    {
        const Modulator& m = *p.lfo;
        const Connection& c = *p.lfoConn;
        SetCfg(tr, fx, pi, "lfo.active", 1);
        SetCfg(tr, fx, pi, "lfo.shape", m.type == Type::Random ? ToReaperShape(Wave::Random) : ToReaperShape(m.wave));
        SetCfg(tr, fx, pi, "lfo.temposync", m.sync ? 1 : 0);
        SetCfg(tr, fx, pi, "lfo.speed", m.sync ? std::max(kMinNativeQN, m.rateQN) : m.rateHz);   // sync : durée du cycle en noires
        SetCfg(tr, fx, pi, "lfo.strength", std::fabs(c.depth));
        SetCfg(tr, fx, pi, "lfo.dir", c.bipolar ? 0 : (c.depth >= 0.f ? 1 : -1));
        SetCfg(tr, fx, pi, "lfo.phase", m.phase);
        SetCfg(tr, fx, pi, "lfo.free", m.retrigger == Retrigger::Free ? 1 : 0);
    }
    else if (wasLfo) SetCfg(tr, fx, pi, "lfo.active", 0);

    if (p.acs)
    {
        const Modulator& m = *p.acs;
        const Connection& c = *p.acsConn;
        SetCfg(tr, fx, pi, "acs.active", 1);
        SetCfg(tr, fx, pi, "acs.attack", m.attackMs);
        SetCfg(tr, fx, pi, "acs.release", m.releaseMs);
        SetCfg(tr, fx, pi, "acs.dblo", m.floorDb);
        SetCfg(tr, fx, pi, "acs.dbhi", std::max(m.ceilingDb, m.floorDb + 1.0));
        SetCfg(tr, fx, pi, "acs.strength", std::fabs(c.depth));
        SetCfg(tr, fx, pi, "acs.dir", c.bipolar ? 0 : (c.depth >= 0.f ? 1 : -1));
        SetCfg(tr, fx, pi, "acs.chan", m.sidechain ? 2 : 0);   // premier canal de la paire (0 = 1/2, 2 = 3/4)
        SetCfg(tr, fx, pi, "acs.stereo", 1);
    }
    else if (wasAcs) SetCfg(tr, fx, pi, "acs.active", 0);

    const double value = MacroValue(p, rest);
    const bool native = p.lfo || p.acs;
    if (native)
    {
        if (!active) SetCfg(tr, fx, pi, "mod.active", 1);
        SetCfg(tr, fx, pi, "mod.baseline", value);
    }
    else
    {
        // Plus de modulation native à nous : la modulation de REAPER est coupée si nous l'avions mise,
        // le paramètre reprend sa valeur de repos
        const bool otherLfo = !wasLfo && GetCfgD(tr, fx, pi, "lfo.active") != 0.0;
        const bool otherAcs = !wasAcs && GetCfgD(tr, fx, pi, "acs.active") != 0.0;
        const bool otherLink = GetCfgD(tr, fx, pi, "plink.active") != 0.0;
        if (active && (wasLfo || wasAcs) && !otherLfo && !otherAcs && !otherLink)
        {
            SetCfg(tr, fx, pi, "mod.active", 0);
            TrackFX_SetParamNormalized(tr, fx, pi, value);
        }
        else if (active) SetCfg(tr, fx, pi, "mod.baseline", value);
        else if (!p.macros.empty()) TrackFX_SetParamNormalized(tr, fx, pi, value);
    }
}

// Macro Knob sur le volume / pan de piste : valeur écrite directement
void WriteTrackMacro(MediaTrack* tr, const Target& t, const ParamPlan& p)
{
    TrackEnvelope* env = EnvelopeOf(tr, t, false);
    const double rest = TrackRest(tr, t, env);
    const double v = MacroValue(p, rest);
    if (t.kind == TargetKind::TrackPan) { SetMediaTrackInfo_Value(tr, "D_PAN", v * 2.0 - 1.0); return; }
    // Volume : position dans la plage de l'enveloppe de volume (sans enveloppe : 0..1 = -inf..0 dB environ)
    double minV = 0.0, maxV = 1.0;
    if (env) autoitems::Range(env, &minV, &maxV);
    const double ev = minV + v * (maxV - minV);
    const double vol = env ? ScaleFromEnvelopeMode(GetEnvelopeScalingMode(env), ev) : ev;
    SetMediaTrackInfo_Value(tr, "D_VOL", std::max(0.0, vol));
}

// Ensemble des plans de la piste pour cet état
std::vector<ParamPlan> Plans(const TrackMods& t)
{
    std::vector<ParamPlan> plans;
    auto planFor = [&](const Target& tg) -> ParamPlan& {
        for (ParamPlan& p : plans) if (p.target == tg) return p;
        plans.push_back({});
        plans.back().target = tg;
        return plans.back();
    };
    for (const Modulator& m : t.slot)
    {
        if (!m.used) continue;
        for (const Connection& c : m.conns)
        {
            ParamPlan& p = planFor(c.target);
            if (!Live(m, c)) continue;
            switch (EffectiveEngine(m.type, c.target.kind))
            {
            case Engine::NativeLFO: if (!p.lfo) { p.lfo = &m; p.lfoConn = &c; } break;
            case Engine::NativeACS: if (!p.acs) { p.acs = &m; p.acsConn = &c; } break;
            case Engine::Macro:     p.macros.emplace_back(&m, &c); break;
            case Engine::Generated: p.generated = true; break;
            }
        }
    }
    return plans;
}

// Signature des formes générées d'une destination (pour ne réécrire que ce qui a changé)
std::string GeneratedSig(const TrackMods& t, const Target& tg)
{
    std::string sig;
    for (int i = 0; i < kSlots; ++i)
    {
        const Modulator& m = t.slot[(size_t)i];
        if (!m.used) continue;
        for (const Connection& c : m.conns)
        {
            if (!(c.target == tg) || !Live(m, c) || EffectiveEngine(m.type, tg.kind) != Engine::Generated) continue;
            TrackMods one;
            one.slot[(size_t)i] = m;
            one.slot[(size_t)i].conns = { c };
            sig += Serialize(one);
        }
    }
    return sig;
}

// Learn
bool s_learn = false;
int  s_learnTrack = -2, s_learnFx = -1, s_learnParam = -1;

} // namespace

// =============================================================================================

TrackMods Load(MediaTrack* tr)
{
    TrackMods m;
    if (!tr) return m;
    const std::string s = ext::Get(tr, kKey);
    if (!s.empty()) Parse(s, &m);
    return m;
}

Engine EffectiveEngine(Type type, TargetKind kind)
{
    const Engine e = EngineOf(type);
    if (kind != TargetKind::FxParam && e == Engine::NativeLFO) return Engine::Generated;
    return e;
}

std::string Conflict(const TrackMods& m, int slot, const Target& t)
{
    const Modulator& me = m.slot[(size_t)slot];
    const Engine mine = EffectiveEngine(me.type, t.kind);
    if (t.kind != TargetKind::FxParam && mine == Engine::NativeACS)
        return "REAPER can't modulate track volume or pan with an Envelope Follower";
    for (int i = 0; i < kSlots; ++i)
    {
        const Modulator& o = m.slot[(size_t)i];
        if (!o.used) continue;
        for (const Connection& c : o.conns)
        {
            if (!(c.target == t)) continue;
            if (i == slot) return "Already connected to this parameter";
            const Engine theirs = EffectiveEngine(o.type, t.kind);
            char buf[160];
            if (mine == Engine::Macro || theirs == Engine::Macro) continue;   // les Macro Knobs s'ajoutent à tout
            if (mine == theirs && mine != Engine::Generated)
            {
                std::snprintf(buf, sizeof(buf), "REAPER allows one %s per parameter: slot %d already uses it",
                              mine == Engine::NativeLFO ? "LFO" : "Envelope Follower", i + 1);
                return buf;
            }
            if (mine == Engine::Generated || theirs == Engine::Generated)
            {
                std::snprintf(buf, sizeof(buf), "Slot %d already drives this parameter with an automation item", i + 1);
                return buf;
            }
        }
    }
    return {};
}

void Commit(MediaTrack* tr, TrackMods now, const char* undoDesc, bool full)
{
    if (!tr || !ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
    const TrackMods prev = Load(tr);
    // État des formes générées à leur dernière écriture (un réglage en cours ne les réécrit pas)
    TrackMods prevGen;
    if (const std::string g = ext::Get(tr, kGenKey); !g.empty()) Parse(g, &prevGen);
    if (undoDesc) Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);

    // Valeurs de repos inconnues : relevées maintenant (avant d'écrire quoi que ce soit)
    // (volume / pan piloté par une forme générée : son enveloppe d'abord, la valeur se lit dans sa plage)
    for (Modulator& m : now.slot)
        for (Connection& c : m.conns)
        {
            if (c.base >= 0.f || !TargetValid(tr, c.target)) continue;
            if (c.target.kind != TargetKind::FxParam && EffectiveEngine(m.type, c.target.kind) == Engine::Generated)
                EnvelopeOf(tr, c.target, true);
            c.base = (float)RestValue(tr, c.target);
        }

    const std::string text = now.Empty() ? std::string() : Serialize(now);
    ext::Set(tr, kKey, text);

    // Destinations d'avant et de maintenant
    const std::vector<ParamPlan> oldPlans = Plans(prev), newPlans = Plans(now), genPlans = Plans(prevGen);
    std::set<std::string> seen;
    auto planIn = [](const std::vector<ParamPlan>& v, const Target& t) -> const ParamPlan* {
        for (const ParamPlan& p : v) if (p.target == t) return &p;
        return nullptr;
    };
    auto handle = [&](const ParamPlan& p) {
        if (!seen.insert(KeyOf(p.target)).second) return;
        const ParamPlan* o = planIn(oldPlans, p.target);
        if (p.target.kind == TargetKind::FxParam)
            WriteParam(tr, p, o && o->lfo, o && o->acs);
        else if (!p.macros.empty()) WriteTrackMacro(tr, p.target, p);
        // Plus de Macro Knob : la destination reprend sa valeur d'avant la macro
        if (o && !o->macros.empty() && p.macros.empty() && o->macros.front().second->base >= 0.f)
            SetRestValue(tr, p.target, o->macros.front().second->base);
        // Formes générées : réécrites si elles ont changé depuis leur dernière écriture
        if (full && GeneratedSig(prevGen, p.target) != GeneratedSig(now, p.target))
        {
            RemoveGenerated(EnvelopeOf(tr, p.target, false));
            for (int i = 0; i < kSlots; ++i)
            {
                const Modulator& m = now.slot[(size_t)i];
                if (!m.used) continue;
                for (const Connection& c : m.conns)
                    if (c.target == p.target && Live(m, c) && EffectiveEngine(m.type, c.target.kind) == Engine::Generated)
                        WriteGenerated(tr, m, i, c);
            }
        }
    };
    for (const ParamPlan& p : newPlans) handle(p);
    for (const std::vector<ParamPlan>* list : { &oldPlans, &genPlans })
        for (const ParamPlan& p : *list)
        {
            if (seen.count(KeyOf(p.target))) continue;
            ParamPlan gone;   // plus aucune connexion : on défait ce que nous avions mis
            gone.target = p.target;
            handle(gone);
        }
    if (full) ext::Set(tr, kGenKey, text);

    PreventUIRefresh(-1);
    if (undoDesc) Undo_EndBlock2(nullptr, undoDesc, -1);
    else MarkProjectDirty(nullptr);
    crash::Note("modulators: commit (%s)", undoDesc ? undoDesc : "live");
}

void Regenerate(MediaTrack* tr)
{
    if (!tr) return;
    const TrackMods m = Load(tr);
    Undo_BeginBlock2(nullptr);
    std::set<std::string> done;
    for (int i = 0; i < kSlots; ++i)
        for (const Connection& c : m.slot[(size_t)i].conns)
            if (done.insert(KeyOf(c.target)).second) RemoveGenerated(EnvelopeOf(tr, c.target, false));
    for (int i = 0; i < kSlots; ++i)
    {
        const Modulator& mod = m.slot[(size_t)i];
        if (!mod.used) continue;
        for (const Connection& c : mod.conns)
            if (Live(mod, c) && EffectiveEngine(mod.type, c.target.kind) == Engine::Generated) WriteGenerated(tr, mod, i, c);
    }
    ext::Set(tr, kGenKey, m.Empty() ? std::string() : Serialize(m));
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: regenerate modulator shapes", -1);
}

// --- Destinations -------------------------------------------------------------------------------

std::string FxGuid(MediaTrack* tr, int fx) { return guid::FxGuid(tr, fx); }
int FxIndex(MediaTrack* tr, const std::string& g) { return guid::FxIndex(tr, g); }

bool TargetValid(MediaTrack* tr, const Target& t)
{
    if (!tr) return false;
    if (t.kind != TargetKind::FxParam) return true;
    const int fx = FxIndex(tr, t.fxGuid);
    return fx >= 0 && t.param >= 0 && t.param < TrackFX_GetNumParams(tr, fx);
}

std::string TargetName(MediaTrack* tr, const Target& t)
{
    if (t.kind == TargetKind::TrackVolume) return "Track Volume";
    if (t.kind == TargetKind::TrackPan) return "Track Pan";
    const int fx = FxIndex(tr, t.fxGuid);
    if (fx < 0) return "(missing plug-in)";
    char fxName[256] = {}, pName[256] = {};
    TrackFX_GetFXName(tr, fx, fxName, (int)sizeof(fxName));
    TrackFX_GetParamName(tr, fx, t.param, pName, (int)sizeof(pName));
    // « VST3: ReaEQ (Cockos) » -> « ReaEQ »
    std::string f = fxName;
    if (const size_t c = f.find(": "); c != std::string::npos && c < 8) f = f.substr(c + 2);
    if (const size_t p = f.rfind(" ("); p != std::string::npos && p > 0) f = f.substr(0, p);
    return f + " - " + pName;
}

double RestValue(MediaTrack* tr, const Target& t)
{
    if (t.kind != TargetKind::FxParam) return TrackRest(tr, t, EnvelopeOf(tr, t, false));
    const int fx = FxIndex(tr, t.fxGuid);
    if (fx < 0) return 0.5;
    const double v = TrackFX_GetParamNormalized(tr, fx, t.param);
    return ModActive(tr, fx, t.param) ? GetCfgD(tr, fx, t.param, "mod.baseline", v) : v;
}

void SetRestValue(MediaTrack* tr, const Target& t, double v)
{
    v = std::clamp(v, 0.0, 1.0);
    if (t.kind != TargetKind::FxParam)
    {
        TrackEnvelope* env = EnvelopeOf(tr, t, false);
        if (t.kind == TargetKind::TrackPan) { SetMediaTrackInfo_Value(tr, "D_PAN", v * 2.0 - 1.0); return; }
        double minV = 0.0, maxV = 1.0;
        if (env) autoitems::Range(env, &minV, &maxV);
        const double ev = minV + v * (maxV - minV);
        SetMediaTrackInfo_Value(tr, "D_VOL", std::max(0.0, env ? ScaleFromEnvelopeMode(GetEnvelopeScalingMode(env), ev) : ev));
        return;
    }
    const int fx = FxIndex(tr, t.fxGuid);
    if (fx < 0) return;
    if (ModActive(tr, fx, t.param)) SetCfg(tr, fx, t.param, "mod.baseline", v);
    else TrackFX_SetParamNormalized(tr, fx, t.param, v);
}

double LiveValue(MediaTrack* tr, const Target& t)
{
    if (t.kind != TargetKind::FxParam) return RestValue(tr, t);
    const int fx = FxIndex(tr, t.fxGuid);
    return fx >= 0 ? TrackFX_GetParamNormalized(tr, fx, t.param) : 0.5;
}

// --- Liste des paramètres -------------------------------------------------------------------------

int FxCount(MediaTrack* tr) { return tr ? TrackFX_GetCount(tr) : 0; }

std::string FxName(MediaTrack* tr, int fx)
{
    char buf[256] = {};
    TrackFX_GetFXName(tr, fx, buf, (int)sizeof(buf));
    std::string f = buf;
    if (const size_t c = f.find(": "); c != std::string::npos && c < 8) f = f.substr(c + 2);
    if (const size_t p = f.rfind(" ("); p != std::string::npos && p > 0) f = f.substr(0, p);
    return f;
}

int ParamCount(MediaTrack* tr, int fx) { return tr ? TrackFX_GetNumParams(tr, fx) : 0; }

std::string ParamName(MediaTrack* tr, int fx, int param)
{
    char buf[256] = {};
    TrackFX_GetParamName(tr, fx, param, buf, (int)sizeof(buf));
    return buf;
}

bool IsHostParam(MediaTrack* tr, int fx, int param)
{
    if (param < ParamCount(tr, fx) - 3) return false;   // toujours les trois derniers
    const std::string n = ParamName(tr, fx, param);
    return n == "Bypass" || n == "Wet" || n == "Delta";
}

std::string FormatValue(MediaTrack* tr, const Target& t, double v01)
{
    char buf[128] = {};
    if (t.kind == TargetKind::TrackPan)
    {
        const double pan = v01 * 2.0 - 1.0;
        if (std::fabs(pan) < 0.005) return "C";
        std::snprintf(buf, sizeof(buf), "%s%.0f", pan < 0 ? "L" : "R", std::fabs(pan) * 100.0);
        return buf;
    }
    if (t.kind == TargetKind::FxParam)
    {
        const int fx = FxIndex(tr, t.fxGuid);
        if (fx >= 0 && TrackFX_FormatParamValueNormalized(tr, fx, t.param, v01, buf, (int)sizeof(buf)) && buf[0]) return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.0f %%", v01 * 100.0);
    return buf;
}

double CyclePos(const Modulator& m, int cycles)
{
    if (!(GetPlayState() & 1)) return -1.0;
    const double t = GetPlayPosition();
    double x = 0.0;   // cycles écoulés depuis le début du projet
    if (m.sync) x = TimeMap2_timeToQN(nullptr, t) / std::max(0.03125, m.rateQN);
    else x = t * m.rateHz;
    x /= std::max(1, cycles);   // l'aperçu montre plusieurs cycles : le curseur les parcourt tous
    return x - std::floor(x);
}

std::string TrackName(MediaTrack* tr)
{
    if (!tr) return {};
    char buf[256] = {};
    GetTrackName(tr, buf, (int)sizeof(buf));
    return buf;
}

bool HasGenerated(const TrackMods& m)
{
    for (const Modulator& mod : m.slot)
        if (mod.used)
            for (const Connection& c : mod.conns)
                if (EffectiveEngine(mod.type, c.target.kind) == Engine::Generated) return true;
    return false;
}

// --- Learn --------------------------------------------------------------------------------------

void ArmLearn()
{
    s_learn = true;
    int item = -1, take = -1;
    s_learnTrack = -2; s_learnFx = -1; s_learnParam = -1;
    GetTouchedOrFocusedFX(0, &s_learnTrack, &item, &take, &s_learnFx, &s_learnParam);
}

void CancelLearn() { s_learn = false; }
bool LearnArmed() { return s_learn; }

bool PollLearn(MediaTrack* tr, Target* out)
{
    if (!s_learn || !tr) return false;
    int track = -2, item = -1, take = -1, fx = -1, param = -1;
    if (!GetTouchedOrFocusedFX(0, &track, &item, &take, &fx, &param)) return false;
    if (track == s_learnTrack && fx == s_learnFx && param == s_learnParam) return false;   // rien de nouveau
    s_learnTrack = track; s_learnFx = fx; s_learnParam = param;
    if (item >= 0 || (fx & 0x3000000) != 0) return false;   // FX d'item, de container ou d'entrée : pas géré
    const int mine = (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER");   // 1.. ; -1 = master
    if (track != (mine == -1 ? -1 : mine - 1)) return false;
    out->kind = TargetKind::FxParam;
    out->fxGuid = FxGuid(tr, fx);
    out->param = param;
    s_learn = false;
    return !out->fxGuid.empty();
}

} // namespace rvf::modrp
