#include "core/Modulators.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace rvf::mods {

namespace {

constexpr double kPi = 3.14159265358979323846;

double Frac(double x) { return x - std::floor(x); }

// Valeur pseudo-aléatoire stable -1..1 (cycle n, graine du modulateur)
double Hash(int n, int seed)
{
    unsigned h = (unsigned)n * 2654435761u ^ (unsigned)seed * 40503u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return (double)(h & 0xFFFFFF) / (double)0xFFFFFF * 2.0 - 1.0;
}

double WaveAt(Wave w, double p, int cycle)
{
    switch (w)
    {
    case Wave::Sine:     return std::sin(2.0 * kPi * p);
    case Wave::Square:   return p < 0.5 ? 1.0 : -1.0;
    case Wave::SawDown:  return 1.0 - 2.0 * p;
    case Wave::SawUp:    return 2.0 * p - 1.0;
    case Wave::Triangle: return p < 0.5 ? 4.0 * p - 1.0 : 3.0 - 4.0 * p;
    case Wave::Random:   return Hash(cycle, 17);
    default:             return 0.0;
    }
}

// Courbe d'un segment : c -1..1 (0 = droit), t 0..1
double Curve(double t, double c)
{
    if (std::fabs(c) < 1e-6) return t;
    const double k = std::pow(2.0, c * 4.0);   // c > 0 : départ lent, c < 0 : départ rapide
    return std::pow(t, k);
}

std::string Fmt(double v)
{
    char b[32];
    std::snprintf(b, sizeof(b), "%.6g", v);
    return b;
}

// Espaces et caractères de séparation échappés (%XX) pour tenir sur une ligne de jetons
std::string Escape(const std::string& s)
{
    std::string o;
    for (unsigned char ch : s)
    {
        if (ch <= ' ' || ch == '%' || ch == '=')
        {
            char b[4];
            std::snprintf(b, sizeof(b), "%%%02X", ch);
            o += b;
        }
        else o += (char)ch;
    }
    return o;
}

std::string Unescape(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '%' && i + 2 < s.size())
        {
            o += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        }
        else o += s[i];
    }
    return o;
}

} // namespace

bool TrackMods::Empty() const
{
    for (const Modulator& m : slot) if (m.used) return false;
    return true;
}

// --- Types --------------------------------------------------------------------------------------

const char* TypeName(Type t)
{
    switch (t)
    {
    case Type::LFO:              return "LFO";
    case Type::EnvelopeFollower: return "Envelope Follower";
    case Type::Random:           return "Random";
    case Type::MacroKnob:        return "Macro Knob";
    case Type::Step:             return "Step Modulator";
    case Type::Shaper:           return "Shaper";
    case Type::AttackDecay:      return "Attack Decay";
    case Type::MorphLFO:         return "Morph LFO";
    case Type::WavefoldLFO:      return "Wavefold LFO";
    default:                     return "?";
    }
}

const char* TypeKey(Type t)
{
    switch (t)
    {
    case Type::LFO:              return "lfo";
    case Type::EnvelopeFollower: return "envfollow";
    case Type::Random:           return "random";
    case Type::MacroKnob:        return "macro";
    case Type::Step:             return "step";
    case Type::Shaper:           return "shaper";
    case Type::AttackDecay:      return "attackdecay";
    case Type::MorphLFO:         return "morphlfo";
    case Type::WavefoldLFO:      return "wavefold";
    default:                     return "lfo";
    }
}

Type TypeFromKey(const std::string& key, bool* ok)
{
    for (int i = 0; i < (int)Type::Count; ++i)
        if (key == TypeKey((Type)i)) { if (ok) *ok = true; return (Type)i; }
    if (ok) *ok = false;
    return Type::LFO;
}

Engine EngineOf(Type t)
{
    switch (t)
    {
    case Type::LFO:
    case Type::Random:           return Engine::NativeLFO;
    case Type::EnvelopeFollower: return Engine::NativeACS;
    case Type::MacroKnob:        return Engine::Macro;
    default:                     return Engine::Generated;
    }
}

bool HasRate(Type t) { return t != Type::EnvelopeFollower && t != Type::MacroKnob; }

const char* WaveName(Wave w)
{
    switch (w)
    {
    case Wave::Sine:     return "Sine";
    case Wave::Square:   return "Square";
    case Wave::SawDown:  return "Saw Down";
    case Wave::SawUp:    return "Saw Up";
    case Wave::Triangle: return "Triangle";
    case Wave::Random:   return "Random";
    default:             return "?";
    }
}

// Ordre de la fenêtre Parameter Modulation de REAPER : sine, square, saw L, saw R, triangle, random
// 
int ToReaperShape(Wave w) { return (int)w; }

Modulator MakeDefault(Type t)
{
    Modulator m;
    m.used = true;
    m.type = t;
    switch (t)
    {
    case Type::Random:
        m.wave = Wave::Random;
        m.rateQN = 1.0;
        break;
    case Type::Step:
        m.rateQN = 4.0;
        for (int i = 0; i < kMaxSteps; ++i) m.steps[(size_t)i] = (i % 4 == 0) ? 1.f : (i % 2 == 0 ? 0.2f : -0.4f);
        break;
    case Type::Shaper:
        m.nodes = { { 0.f, 0.f, 0.f }, { 0.1f, 1.f, 0.4f }, { 1.f, 0.f, 0.f } };   // « Swell » inversé : une montée, une descente
        break;
    case Type::AttackDecay:
        m.rateQN = 1.0;
        break;
    case Type::MorphLFO:
        m.wave = Wave::Sine;
        m.wave2 = Wave::Square;
        break;
    default: break;
    }
    return m;
}

// --- Forme -------------------------------------------------------------------------------------

double Evaluate(const Modulator& m, double x, int cycle)
{
    const double p = Frac(x + (HasRate(m.type) ? m.phase : 0.0));
    switch (m.type)
    {
    case Type::LFO:    return WaveAt(m.wave, p, cycle);
    case Type::Random: return Hash(cycle, 17);
    case Type::EnvelopeFollower:
    {
        // Exemple : un coup au début du cycle, attaque puis relâchement
        const double t = x * 1000.0;   // un cycle d'exemple = 1 s
        const double a = std::max(1.0, m.attackMs), r = std::max(1.0, m.releaseMs);
        const double env = t < a ? t / a : std::exp(-(t - a) / r * 3.0);
        return env * 2.0 - 1.0;
    }
    case Type::MacroKnob: return m.macro * 2.0 - 1.0;
    case Type::Step:
    {
        const int n = std::clamp(m.numSteps, 1, kMaxSteps);
        const double pos = p * n;
        const int i = std::min(n - 1, (int)pos);
        const double cur = m.steps[(size_t)i], next = m.steps[(size_t)((i + 1) % n)];
        const double f = pos - i;
        if (m.slope > 0.0 && f > 1.0 - m.slope)
            return cur + (next - cur) * ((f - (1.0 - m.slope)) / m.slope);
        return cur;
    }
    case Type::Shaper:
    {
        if (m.nodes.empty()) return 0.0;
        if (p <= m.nodes.front().t) return m.nodes.front().v * 2.0 - 1.0;
        for (size_t i = 0; i + 1 < m.nodes.size(); ++i)
        {
            const ShaperNode& a = m.nodes[i];
            const ShaperNode& b = m.nodes[i + 1];
            if (p <= b.t)
            {
                const double span = std::max(1e-9, (double)(b.t - a.t));
                const double v = a.v + (b.v - a.v) * Curve((p - a.t) / span, a.curve);
                return v * 2.0 - 1.0;
            }
        }
        return m.nodes.back().v * 2.0 - 1.0;
    }
    case Type::AttackDecay:
    {
        const double s = std::clamp(m.skew, 0.01, 0.99);
        const double v = p < s ? Curve(p / s, -m.curve) : 1.0 - Curve((p - s) / (1.0 - s), m.curve);
        return v * 2.0 - 1.0;
    }
    case Type::MorphLFO:
    {
        const double k = std::clamp(m.morph, 0.0, 1.0);
        return WaveAt(m.wave, p, cycle) * (1.0 - k) + WaveAt(m.wave2, p, cycle) * k;
    }
    case Type::WavefoldLFO:
    {
        const double base = std::sin(2.0 * kPi * p) * (1.0 - m.shape) + WaveAt(Wave::Triangle, p, cycle) * m.shape;
        const double y = base * std::clamp(m.fold, 1.0, 8.0);
        return std::asin(std::sin(y * kPi / 2.0)) * 2.0 / kPi;   // repli en triangle dans -1..1
    }
    default: return 0.0;
    }
}

double Apply(const Connection& c, double out)
{
    const double base = c.base >= 0.f ? c.base : 0.5;
    const double v = c.bipolar ? base + c.depth * out * 0.5 : base + c.depth * (out + 1.0) * 0.5;
    return std::clamp(v, 0.0, 1.0);
}

int GeneratedPoints(const Modulator& m)
{
    if (m.type == Type::Step) return std::clamp(m.numSteps, 1, kMaxSteps) * (m.slope > 0.0 ? 4 : 1);
    return 64;
}

bool GeneratedSquare(const Modulator& m) { return m.type == Type::Step && m.slope <= 0.0; }

// --- Enregistrement ----------------------------------------------------------------------------

std::string Serialize(const TrackMods& t)
{
    std::string s = "rvfmods 1\n";
    for (int i = 0; i < kSlots; ++i)
    {
        const Modulator& m = t.slot[(size_t)i];
        if (!m.used) continue;
        s += "mod " + std::to_string(i) + " type=" + TypeKey(m.type);
        s += " enabled=" + std::string(m.enabled ? "1" : "0");
        if (!m.name.empty()) s += " name=" + Escape(m.name);
        s += " sync=" + std::string(m.sync ? "1" : "0") + " rateHz=" + Fmt(m.rateHz) + " rateQN=" + Fmt(m.rateQN);
        s += " phase=" + Fmt(m.phase) + " retrig=" + std::to_string((int)m.retrigger);
        s += " wave=" + std::to_string((int)m.wave) + " wave2=" + std::to_string((int)m.wave2);
        s += " attack=" + Fmt(m.attackMs) + " release=" + Fmt(m.releaseMs) + " floor=" + Fmt(m.floorDb);
        s += " ceiling=" + Fmt(m.ceilingDb) + " sc=" + std::string(m.sidechain ? "1" : "0");
        s += " macro=" + Fmt(m.macro) + " numSteps=" + std::to_string(m.numSteps) + " slope=" + Fmt(m.slope);
        s += " skew=" + Fmt(m.skew) + " curve=" + Fmt(m.curve) + " morph=" + Fmt(m.morph);
        s += " fold=" + Fmt(m.fold) + " shape=" + Fmt(m.shape);
        s += " steps=";
        for (int k = 0; k < kMaxSteps; ++k) s += (k ? "," : "") + Fmt(m.steps[(size_t)k]);
        if (!m.nodes.empty())
        {
            s += " nodes=";
            for (size_t k = 0; k < m.nodes.size(); ++k)
                s += (k ? ";" : "") + Fmt(m.nodes[k].t) + ":" + Fmt(m.nodes[k].v) + ":" + Fmt(m.nodes[k].curve);
        }
        s += "\n";
        for (const Connection& c : m.conns)
        {
            s += "conn " + std::to_string(i) + " kind=";
            s += c.target.kind == TargetKind::TrackVolume ? "vol" : c.target.kind == TargetKind::TrackPan ? "pan" : "fx";
            if (c.target.kind == TargetKind::FxParam)
                s += " fx=" + Escape(c.target.fxGuid) + " param=" + std::to_string(c.target.param);
            s += " depth=" + Fmt(c.depth) + " bip=" + std::string(c.bipolar ? "1" : "0");
            s += " byp=" + std::string(c.bypass ? "1" : "0") + " base=" + Fmt(c.base) + "\n";
        }
    }
    return s;
}

bool Parse(const std::string& text, TrackMods* out)
{
    *out = TrackMods{};
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line.rfind("rvfmods", 0) != 0) return false;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string kind;
        int slot = -1;
        if (!(ls >> kind >> slot) || slot < 0 || slot >= kSlots) continue;
        std::vector<std::pair<std::string, std::string>> kv;
        std::string tok;
        while (ls >> tok)
        {
            const size_t eq = tok.find('=');
            if (eq != std::string::npos) kv.emplace_back(tok.substr(0, eq), tok.substr(eq + 1));
        }
        auto num = [&](const char* k, double def) {
            for (auto& p : kv) if (p.first == k) return std::atof(p.second.c_str());
            return def;
        };
        auto str = [&](const char* k) -> std::string {
            for (auto& p : kv) if (p.first == k) return p.second;
            return {};
        };
        Modulator& m = out->slot[(size_t)slot];
        if (kind == "mod")
        {
            bool ok = false;
            const Type t = TypeFromKey(str("type"), &ok);
            if (!ok) continue;
            m = MakeDefault(t);
            m.enabled   = num("enabled", 1) != 0;
            m.name      = Unescape(str("name"));
            m.sync      = num("sync", 1) != 0;
            m.rateHz    = num("rateHz", m.rateHz);
            m.rateQN    = num("rateQN", m.rateQN);
            m.phase     = num("phase", m.phase);
            m.retrigger = (Retrigger)std::clamp((int)num("retrig", 0), 0, 1);
            m.wave      = (Wave)std::clamp((int)num("wave", (int)m.wave), 0, (int)Wave::Count - 1);
            m.wave2     = (Wave)std::clamp((int)num("wave2", (int)m.wave2), 0, (int)Wave::Count - 1);
            m.attackMs  = num("attack", m.attackMs);
            m.releaseMs = num("release", m.releaseMs);
            m.floorDb   = num("floor", m.floorDb);
            m.ceilingDb = num("ceiling", m.ceilingDb);
            m.sidechain = num("sc", 0) != 0;
            m.macro     = num("macro", m.macro);
            m.numSteps  = std::clamp((int)num("numSteps", m.numSteps), 1, kMaxSteps);
            m.slope     = num("slope", m.slope);
            m.skew      = num("skew", m.skew);
            m.curve     = num("curve", m.curve);
            m.morph     = num("morph", m.morph);
            m.fold      = num("fold", m.fold);
            m.shape     = num("shape", m.shape);
            if (const std::string st = str("steps"); !st.empty())
            {
                std::istringstream ss(st);
                std::string v;
                for (int k = 0; k < kMaxSteps && std::getline(ss, v, ','); ++k) m.steps[(size_t)k] = (float)std::atof(v.c_str());
            }
            if (const std::string nd = str("nodes"); !nd.empty())
            {
                m.nodes.clear();
                std::istringstream ss(nd);
                std::string n;
                while (std::getline(ss, n, ';'))
                {
                    ShaperNode node;
                    if (std::sscanf(n.c_str(), "%f:%f:%f", &node.t, &node.v, &node.curve) >= 2) m.nodes.push_back(node);
                }
            }
        }
        else if (kind == "conn" && m.used)
        {
            Connection c;
            const std::string k = str("kind");
            c.target.kind = k == "vol" ? TargetKind::TrackVolume : k == "pan" ? TargetKind::TrackPan : TargetKind::FxParam;
            c.target.fxGuid = Unescape(str("fx"));
            c.target.param  = (int)num("param", -1);
            c.depth   = (float)num("depth", 0.5);
            c.bipolar = num("bip", 1) != 0;
            c.bypass  = num("byp", 0) != 0;
            c.base    = (float)num("base", -1);
            if (c.target.kind == TargetKind::FxParam && (c.target.fxGuid.empty() || c.target.param < 0)) continue;
            m.conns.push_back(c);
        }
    }
    return true;
}

const std::vector<std::pair<double, const char*>>& NoteRates()
{
    static const std::vector<std::pair<double, const char*>> r = {
        { 16.0, "4 bars" }, { 8.0, "2 bars" }, { 4.0, "1 bar" },
        { 3.0, "1/2 D" }, { 2.0, "1/2" }, { 4.0 / 3.0, "1/2 T" },
        { 1.5, "1/4 D" }, { 1.0, "1/4" }, { 2.0 / 3.0, "1/4 T" },
        { 0.75, "1/8 D" }, { 0.5, "1/8" }, { 1.0 / 3.0, "1/8 T" },
        { 0.375, "1/16 D" }, { 0.25, "1/16" }, { 1.0 / 6.0, "1/16 T" },
        { 0.125, "1/32" },
    };
    return r;
}

std::string RateQNLabel(double qn)
{
    for (const auto& r : NoteRates())
        if (std::fabs(r.first - qn) < 1e-4) return r.second;
    return Fmt(qn) + " QN";
}

} // namespace rvf::mods
