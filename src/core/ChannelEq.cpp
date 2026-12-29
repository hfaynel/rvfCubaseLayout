#include "core/ChannelEq.h"
#include "core/ExtData.h"
#include "core/AudioIO.h"
#include "core/ChunkUtil.h"
#include "core/Guids.h"

#include <unordered_map>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rvf::ceq {

namespace {

constexpr const char* kExtKey   = "P_EXT:rvf_eq";
constexpr const char* kBypKey   = "P_EXT:rvf_eqbyp";   // bandes 1-4 allumées avant le bypass de l'EQ (« 1011 »)
constexpr const char* kPreBypKey = "P_EXT:rvf_prebyp"; // Pre avant son bypass : « HP;LP;gain » (« 1;0;-3.5 »)
constexpr const char* kPosKey   = "P_EXT:rvf_eqpos";   // « post » : après les inserts ; vide : en tête (Pre)
constexpr const char* kFxName   = "Channel EQ";
constexpr int         kUndoFx   = 2;     // UNDO_STATE_FX
constexpr int         kGlobalGainParam = BandCount * 3;   // après les 6 × (fréquence, gain, largeur)
constexpr double      kPi = 3.14159265358979323846;
constexpr double      kLn2 = 0.69314718055994530942;
constexpr double      kButterworthQ = 0.70710678118654752;

// ---- Base64 (état du plugin, vst_chunk) ---------------------------------------------------------
using chunk::Base64Encode;
using chunk::Base64Decode;

// ---- État ReaEQ : version, nombre de bandes, puis 33 octets par bande (type, actif, fréquence,
// gain linéaire, largeur en octaves, 1 octet), puis la fin (réglages globaux) gardée telle quelle ----
constexpr size_t kBandBytes = 33;

struct Chunk { int32_t version = 0; std::vector<BandState> bands; std::vector<double> bw; std::vector<uint8_t> tail; bool ok = false; };

double QToBw(double q) { return std::clamp(2.0 / kLn2 * std::asinh(1.0 / (2.0 * std::max(0.05, q))), 0.0, 4.0); }
double BwToQ(double bw) { return 1.0 / (2.0 * std::sinh(kLn2 / 2.0 * std::max(0.01, bw))); }

Chunk Parse(const std::vector<uint8_t>& d)
{
    Chunk c;
    if (d.size() < 8) return c;
    int32_t n = 0;
    std::memcpy(&c.version, d.data(), 4);
    std::memcpy(&n, d.data() + 4, 4);
    if (n < 0 || n > 64 || d.size() < 8 + (size_t)n * kBandBytes) return c;
    for (int i = 0; i < n; ++i)
    {
        const uint8_t* p = d.data() + 8 + (size_t)i * kBandBytes;
        int32_t type = 0, en = 0;
        double f = 0.0, g = 1.0, bw = 1.0;
        std::memcpy(&type, p, 4);
        std::memcpy(&en, p + 4, 4);
        std::memcpy(&f, p + 8, 8);
        std::memcpy(&g, p + 16, 8);
        std::memcpy(&bw, p + 24, 8);
        BandState b;
        b.type = type;
        b.on = en != 0;
        b.freq = f;
        b.gain = g > 1e-9 ? 20.0 * std::log10(g) : -150.0;
        b.q = BwToQ(bw);
        c.bands.push_back(b);
        c.bw.push_back(bw);
    }
    c.tail.assign(d.begin() + 8 + (ptrdiff_t)n * (ptrdiff_t)kBandBytes, d.end());
    c.ok = true;
    return c;
}

std::vector<uint8_t> Build(int32_t version, const State& s, const std::vector<uint8_t>& tail)
{
    std::vector<uint8_t> d(8 + BandCount * kBandBytes);
    const int32_t n = BandCount;
    std::memcpy(d.data(), &version, 4);
    std::memcpy(d.data() + 4, &n, 4);
    for (int i = 0; i < BandCount; ++i)
    {
        const BandState& b = s.band[i];
        uint8_t* p = d.data() + 8 + (size_t)i * kBandBytes;
        const int32_t type = b.type, en = b.on ? 1 : 0;
        const double f = b.freq, g = std::pow(10.0, b.gain / 20.0), bw = QToBw(b.q);
        std::memcpy(p, &type, 4);
        std::memcpy(p + 4, &en, 4);
        std::memcpy(p + 8, &f, 8);
        std::memcpy(p + 16, &g, 8);
        std::memcpy(p + 24, &bw, 8);
        p[32] = 1;
    }
    d.insert(d.end(), tail.begin(), tail.end());
    return d;
}

Chunk ReadChunk(MediaTrack* tr, int fx)
{
    static char buf[8192];
    buf[0] = 0;
    if (!TrackFX_GetNamedConfigParm(tr, fx, "vst_chunk", buf, sizeof(buf))) return {};
    return Parse(Base64Decode(buf));
}

bool IsReaEq(MediaTrack* tr, int fx)
{
    char id[1024] = {};
    if (!TrackFX_GetNamedConfigParm(tr, fx, "fx_ident", id, sizeof(id))) return false;
    for (char* c = id; *c; ++c) *c = (char)std::tolower((unsigned char)*c);
    return std::strstr(id, "reaeq") != nullptr;
}

// Valeur lue sur le texte du paramètre (« 1160.5 », « -6.0 dB », « -inf »)
double ParamText(MediaTrack* tr, int fx, int p, double norm)
{
    char t[64] = {};
    TrackFX_FormatParamValueNormalized(tr, fx, p, norm, t, sizeof(t));
    if (std::strstr(t, "inf")) return t[0] == '-' ? -1e9 : 1e9;
    return std::atof(t);
}

// Règle un paramètre à une valeur (Hz, dB, octaves) : la courbe normalisée -> valeur de ReaEQ n'est
// pas documentée, on la retrouve par dichotomie sur son texte (croissant).
void SetParamValue(MediaTrack* tr, int fx, int p, double value)
{
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 40; ++i)
    {
        const double mid = 0.5 * (lo + hi);
        if (ParamText(tr, fx, p, mid) < value) lo = mid; else hi = mid;
    }
    // Borne haute : le texte atteint la valeur demandée ; pour 0, le premier texte qui n'est plus négatif
    // (« -0.0 » compte comme négatif)
    if (value == 0.0)
    {
        char t[64] = {};
        lo = 0.0; hi = 1.0;
        for (int i = 0; i < 40; ++i)
        {
            const double mid = 0.5 * (lo + hi);
            TrackFX_FormatParamValueNormalized(tr, fx, p, mid, t, sizeof(t));
            if (t[0] == '-') lo = mid; else hi = mid;
        }
    }
    TrackFX_SetParamNormalized(tr, fx, p, hi);
}

// Crée le Channel EQ (tête de chaîne, 6 bandes, réglages de départ). Renvoie son indice.
int Ensure(MediaTrack* tr)
{
    if (const int fx = FindFx(tr); fx >= 0) return fx;
    Undo_BeginBlock2(nullptr);
    // -1000 - pos : à la position pos (0 = en tête ; nombre de plugins = en fin de chaîne pour l'EQ en Post)
    const int at = -1000 - (IsPost(tr) ? TrackFX_GetCount(tr) : 0);
    int fx = TrackFX_AddByName(tr, "ReaEQ (Cockos)", false, at);
    if (fx < 0) fx = TrackFX_AddByName(tr, "ReaEQ", false, at);
    if (fx >= 0)
    {
        const Chunk c = ReadChunk(tr, fx);
        if (c.ok)
        {
            std::string b64 = Base64Encode(Build(c.version, Defaults(), c.tail));
            TrackFX_SetNamedConfigParm(tr, fx, "vst_chunk", b64.c_str());
        }
        TrackFX_SetNamedConfigParm(tr, fx, "renamed_name", kFxName);
        std::string g = guid::FxGuid(tr, fx);
        GetSetMediaTrackInfo_String(tr, kExtKey, g.data(), true);
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: add channel EQ", -1);
    return fx;
}

// Fréquence du projet (sinon celle de la carte) : celle à laquelle ReaEQ calcule ses filtres
double DisplayRate()
{
    const double r = GetSetProjectInfo(nullptr, "PROJECT_SRATE_USE", 0.0, false) != 0.0 ? GetSetProjectInfo(nullptr, "PROJECT_SRATE", 0.0, false)
                                                                                         : audioio::SampleRate();
    return r >= 8000.0 ? r : 48000.0;
}

std::string BypassMask(MediaTrack* tr)
{
    return ext::Get(tr, kBypKey);
}

void SetBandEnabled(MediaTrack* tr, int fx, int band, bool on)
{
    char k[32];
    std::snprintf(k, sizeof(k), "BANDENABLED%d", band);
    TrackFX_SetNamedConfigParm(tr, fx, k, on ? "1" : "0");
}

// Sortie du bypass de l'EQ : les bandes 1-4 reprennent leur état d'avant
void Unbypass(MediaTrack* tr, int fx)
{
    const std::string m = BypassMask(tr);
    if (m.empty()) return;
    for (int i = 0; i < 4 && i < (int)m.size(); ++i) SetBandEnabled(tr, fx, i, m[(size_t)i] == '1');
    char empty[1] = {};
    GetSetMediaTrackInfo_String(tr, kBypKey, empty, true);
}

std::string PreBypassState(MediaTrack* tr)
{
    return ext::Get(tr, kPreBypKey);
}

// Sortie du bypass du Pre : HP, LP et Gain reprennent leur état d'avant
void PreUnbypass(MediaTrack* tr, int fx)
{
    const std::string st = PreBypassState(tr);
    if (st.empty()) return;
    int hp = 0, lp = 0;
    double g = 0.0;
    if (std::sscanf(st.c_str(), "%d;%d;%lf", &hp, &lp, &g) == 3)
    {
        SetBandEnabled(tr, fx, Hp, hp != 0);
        SetBandEnabled(tr, fx, Lp, lp != 0);
        SetParamValue(tr, fx, kGlobalGainParam, g);
    }
    char empty[1] = {};
    GetSetMediaTrackInfo_String(tr, kPreBypKey, empty, true);
}

// Biquad RBJ (« Audio EQ Cookbook »), réponse en amplitude à la pulsation w
struct Biquad { double b0, b1, b2, a0, a1, a2; };

double Magnitude(const Biquad& c, double w)
{
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
    const std::complex<double> num = c.b0 + c.b1 * z1 + c.b2 * z2;
    const std::complex<double> den = c.a0 + c.a1 * z1 + c.a2 * z2;
    return std::abs(num) / std::max(1e-12, std::abs(den));
}

} // namespace

const char* BandName(int b)
{
    static const char* const k[BandCount] = { "1 LO", "2 LMF", "3 HMF", "4 HI", "HP", "LP" };
    return b >= 0 && b < BandCount ? k[b] : "";
}

State Defaults()
{
    // Valeurs de départ de l'EQ de voie de Cubase : bandes coupées, à 0 dB
    State s;
    s.band[Lo]  = { false, LowShelf,  100.0,   0.0, 1.0 };
    s.band[Lmf] = { false, Peak,      800.0,   0.0, 1.0 };
    s.band[Hmf] = { false, Peak,      2000.0,  0.0, 1.0 };
    s.band[Hi]  = { false, HighShelf, 12000.0, 0.0, 1.0 };
    s.band[Hp]  = { false, HighPass,  20.0,    0.0, kButterworthQ };
    s.band[Lp]  = { false, LowPass,   20000.0, 0.0, kButterworthQ };
    return s;
}

int FindFx(MediaTrack* tr)
{
    if (!tr) return -1;
    const std::string g = ext::Get(tr, kExtKey);
    const int n = TrackFX_GetCount(tr);
    if (!g.empty())
        for (int i = 0; i < n; ++i)
            if (guid::FxGuid(tr, i) == g) return i;
    // Piste dupliquée ou modèle : le plugin a reçu un nouveau GUID ; on le reconnaît à son nom, d'abord
    // en tête de chaîne (Pre) ou en fin de chaîne (Post), puis n'importe où (un insert ajouté après
    // l'EQ en Post dans REAPER) : sinon Ensure créait un second ReaEQ
    auto named = [&](int i) {
        if (i < 0 || i >= n) return false;
        char nm[256] = {};
        return TrackFX_GetNamedConfigParm(tr, i, "renamed_name", nm, sizeof(nm)) && std::strcmp(nm, kFxName) == 0 &&
               IsReaEq(tr, i);
    };
    for (const int i : { 0, n - 1 })
        if (named(i)) return i;
    for (int i = 1; i < n - 1; ++i)
        if (named(i)) return i;
    return -1;
}

bool IsChannelEq(MediaTrack* tr, int fx) { return fx >= 0 && FindFx(tr) == fx; }

std::string FxGuid(MediaTrack* tr)
{
    const int fx = FindFx(tr);
    return fx >= 0 ? guid::FxGuid(tr, fx) : std::string();
}

namespace {
// Lecture complète (état de ReaEQ sérialisé puis décodé) : coûteuse, faite seulement quand l'EQ change
State ReadNow(MediaTrack* tr, int fx);

// Cache par piste : l'état n'est relu que si le projet a changé (types, bandes allumées : point
// d'annulation), si la chaîne a changé, ou si un paramètre a bougé (automation, réglage dans ReaEQ)
struct Cached
{
    int psc = -1, fxCount = -1, fx = -1;
    bool enabled = true;
    double params[kGlobalGainParam + 1] = {};
    std::string pext;   // bypass de l'EQ et du Pre (P_EXT)
    State state;
};
std::unordered_map<MediaTrack*, Cached> g_cache;
} // namespace

State Read(MediaTrack* tr)
{
    if (!tr) return Defaults();
    const int psc = GetProjectStateChangeCount(nullptr);
    const int count = TrackFX_GetCount(tr);
    Cached& c = g_cache[tr];
    if (c.psc != psc || c.fxCount != count)
    {
        c = Cached{};
        c.psc = psc;
        c.fxCount = count;
        c.fx = FindFx(tr);
        if (c.fx < 0) { c.state = Defaults(); c.state.srate = DisplayRate(); return c.state; }
        c.enabled = TrackFX_GetEnabled(tr, c.fx);
        for (int i = 0; i <= kGlobalGainParam; ++i) c.params[i] = TrackFX_GetParamNormalized(tr, c.fx, i);
        c.pext = BypassMask(tr) + "|" + PreBypassState(tr);
        c.state = ReadNow(tr, c.fx);
        return c.state;
    }
    if (c.fx < 0) return c.state;
    // Même projet, même chaîne : relu seulement si un paramètre ou le bypass a bougé
    bool same = TrackFX_GetEnabled(tr, c.fx) == c.enabled;
    for (int i = 0; same && i <= kGlobalGainParam; ++i)
        same = TrackFX_GetParamNormalized(tr, c.fx, i) == c.params[i];
    if (same) same = (BypassMask(tr) + "|" + PreBypassState(tr)) == c.pext;
    if (same) { c.state.srate = DisplayRate(); return c.state; }
    c.enabled = TrackFX_GetEnabled(tr, c.fx);
    for (int i = 0; i <= kGlobalGainParam; ++i) c.params[i] = TrackFX_GetParamNormalized(tr, c.fx, i);
    c.pext = BypassMask(tr) + "|" + PreBypassState(tr);
    c.state = ReadNow(tr, c.fx);
    return c.state;
}

void ForgetTrack(MediaTrack* tr) { g_cache.erase(tr); }

namespace {
State ReadNow(MediaTrack* tr, int fx)
{
    State s = Defaults();
    s.srate = DisplayRate();
    if (fx < 0) return s;
    s.exists = true;
    s.enabled = TrackFX_GetEnabled(tr, fx);
    const std::string byp = BypassMask(tr);
    s.eqBypassed = !byp.empty();
    for (int i = 0; i < 4 && i < (int)byp.size(); ++i) s.bypassedOn[i] = byp[(size_t)i] == '1';
    s.preBypassed = !PreBypassState(tr).empty();
    const Chunk c = ReadChunk(tr, fx);
    if (c.ok)
        for (int i = 0; i < BandCount && i < (int)c.bands.size(); ++i) s.band[i] = c.bands[i];
    char t[64] = {};
    TrackFX_GetFormattedParamValue(tr, fx, kGlobalGainParam, t, sizeof(t));
    s.preGain = std::strstr(t, "inf") ? -150.0 : std::atof(t);
    if (std::fabs(s.preGain) < 0.05) s.preGain = 0.0;   // « -0.0 » de ReaEQ
    return s;
}
} // namespace

bool IsFlat(const State& s)
{
    if (!s.exists) return true;
    if (std::fabs(s.preGain) > 0.05) return false;
    for (const BandState& b : s.band)
        if (b.on && (b.type == HighPass || b.type == LowPass || std::fabs(b.gain) > 0.05)) return false;
    return true;
}

void SetBandOn(MediaTrack* tr, int band, bool on)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0 || band < 0 || band >= BandCount) return;
    if (band < 4 && on) Unbypass(tr, fx);
    if (band >= Hp) PreUnbypass(tr, fx);
    SetBandEnabled(tr, fx, band, on);
}

void SetEqBypassed(MediaTrack* tr, bool bypassed)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = FindFx(tr);
    if (fx < 0 || bypassed == !BypassMask(tr).empty()) return;
    if (!bypassed) { Unbypass(tr, fx); return; }
    std::string m;
    for (int i = 0; i < 4; ++i)
    {
        char k[32], v[8] = {};
        std::snprintf(k, sizeof(k), "BANDENABLED%d", i);
        TrackFX_GetNamedConfigParm(tr, fx, k, v, sizeof(v));
        m += v[0] == '1' ? '1' : '0';
        SetBandEnabled(tr, fx, i, false);
    }
    GetSetMediaTrackInfo_String(tr, kBypKey, m.data(), true);
}

void SetBandType(MediaTrack* tr, int band, int type)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0 || band < 0 || band >= BandCount) return;
    char k[32], v[16];
    std::snprintf(k, sizeof(k), "BANDTYPE%d", band);
    std::snprintf(v, sizeof(v), "%d", type);
    TrackFX_SetNamedConfigParm(tr, fx, k, v);
}

// Comme Cubase : toucher une bande coupée l'allume (et sort l'EQ du bypass)
static void TurnOn(MediaTrack* tr, int fx, int band)
{
    if (band < 4) Unbypass(tr, fx); else PreUnbypass(tr, fx);
    char k[32], v[8] = {};
    std::snprintf(k, sizeof(k), "BANDENABLED%d", band);
    if (TrackFX_GetNamedConfigParm(tr, fx, k, v, sizeof(v)) && v[0] == '0') TrackFX_SetNamedConfigParm(tr, fx, k, "1");
}

void SetFreq(MediaTrack* tr, int band, double hz)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0 || band < 0 || band >= BandCount) return;
    TurnOn(tr, fx, band);
    SetParamValue(tr, fx, band * 3, std::clamp(hz, kMinFreq, kMaxFreq));
}

void SetGain(MediaTrack* tr, int band, double db)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0 || band < 0 || band >= BandCount) return;
    TurnOn(tr, fx, band);
    SetParamValue(tr, fx, band * 3 + 1, std::clamp(db, kMinGain, kMaxGain));
}

void SetQ(MediaTrack* tr, int band, double q)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0 || band < 0 || band >= BandCount) return;
    TurnOn(tr, fx, band);
    SetParamValue(tr, fx, band * 3 + 2, QToBw(std::clamp(q, kMinQ, kMaxQ)));
}

void SetPreBypassed(MediaTrack* tr, bool bypassed)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = FindFx(tr);
    if (fx < 0 || bypassed == !PreBypassState(tr).empty()) return;
    if (!bypassed) { PreUnbypass(tr, fx); return; }
    const State s = Read(tr);
    char st[64];
    std::snprintf(st, sizeof(st), "%d;%d;%.3f", s.band[Hp].on ? 1 : 0, s.band[Lp].on ? 1 : 0, s.preGain);
    SetBandEnabled(tr, fx, Hp, false);
    SetBandEnabled(tr, fx, Lp, false);
    SetParamValue(tr, fx, kGlobalGainParam, 0.0);
    GetSetMediaTrackInfo_String(tr, kPreBypKey, st, true);
}

void SetPreGain(MediaTrack* tr, double db)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = Ensure(tr);
    if (fx < 0) return;
    PreUnbypass(tr, fx);
    SetParamValue(tr, fx, kGlobalGainParam, std::clamp(db, kMinGain, kMaxGain));
}

bool IsPost(MediaTrack* tr)
{
    return tr && ext::Get(tr, kPosKey) == "post";
}

void SetPost(MediaTrack* tr, bool post)
{
    if (!tr || IsPost(tr) == post) return;
    Undo_BeginBlock2(nullptr);
    ext::Set(tr, kPosKey, post ? "post" : "");
    // Déplace le ReaEQ existant : en tête (Pre) ou après le dernier plugin (Post). Les inserts gardent
    // leurs slots : le Channel EQ n'en a pas (SlotLogic : slot 0 en tête, kPinnedPost ailleurs).
    const int fx = FindFx(tr), n = TrackFX_GetCount(tr);
    const int to = post ? n - 1 : 0;
    if (fx >= 0 && fx != to) TrackFX_CopyToTrack(tr, fx, tr, to, true);
    ForgetTrack(tr);
    Undo_EndBlock2(nullptr, post ? "rvfCubaseLayout: channel EQ post (after the inserts)"
                                 : "rvfCubaseLayout: channel EQ pre (before the inserts)", kUndoFx);
}

void Reset(MediaTrack* tr)
{
    g_cache.erase(tr);   // relu au prochain Read
    const int fx = FindFx(tr);
    if (fx < 0) return;
    const Chunk c = ReadChunk(tr, fx);
    if (!c.ok) return;
    Undo_BeginBlock2(nullptr);
    std::string b64 = Base64Encode(Build(c.version, Defaults(), c.tail));
    TrackFX_SetNamedConfigParm(tr, fx, "vst_chunk", b64.c_str());
    SetParamValue(tr, fx, kGlobalGainParam, 0.0);
    char empty[1] = {};
    GetSetMediaTrackInfo_String(tr, kBypKey, empty, true);
    GetSetMediaTrackInfo_String(tr, kPreBypKey, empty, true);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: reset channel EQ", kUndoFx);
}

void CopyCuts(MediaTrack* src, MediaTrack* dst)
{
    if (!src || !dst || src == dst) return;
    const State a = Read(src);
    const State st = a.exists ? a : Defaults();
    if (!st.exists && FindFx(dst) < 0) return;   // rien à copier sur une piste sans Channel EQ
    // Bypass du Pre de la cible levé d'abord (il rétablirait ses anciennes coupures par-dessus) ; son Gain
    // n'est pas touché
    SetPreBypassed(dst, false);
    for (int b : { (int)Hp, (int)Lp })
    {
        const BandState& bs = st.band[b];
        SetFreq(dst, b, bs.freq);
        SetQ(dst, b, bs.q);
        SetBandOn(dst, b, bs.on);
    }
    g_cache.erase(dst);
}

void CopyEq(MediaTrack* src, MediaTrack* dst)
{
    if (!src || !dst || src == dst) return;
    const State a = Read(src);
    const State st = a.exists ? a : Defaults();
    if (!st.exists && FindFx(dst) < 0) return;
    SetEqBypassed(dst, false);
    for (int b = Lo; b <= Hi; ++b)
    {
        const BandState& bs = st.band[b];
        SetBandType(dst, b, bs.type);
        SetFreq(dst, b, bs.freq);
        SetGain(dst, b, bs.gain);
        SetQ(dst, b, bs.q);
        SetBandOn(dst, b, bs.on);
    }
    if (st.eqBypassed) SetEqBypassed(dst, true);
    g_cache.erase(dst);
}

void UndoPoint()
{
    Undo_BeginBlock2(nullptr);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: channel EQ", kUndoFx);
}

namespace {
Biquad Coefficients(const BandState& b, double fs);

// Coefficients des dernières bandes calculées : une courbe évalue la même bande en des centaines de
// fréquences par image, les coefficients ne dépendent que des réglages
const Biquad& CachedCoefficients(const BandState& b, double fs)
{
    struct Slot { int type = -1; double freq = 0, gain = 0, q = 0, fs = 0; Biquad c{}; };
    static Slot slots[8];
    static int next = 0;
    for (Slot& s : slots)
        if (s.type == b.type && s.freq == b.freq && s.gain == b.gain && s.q == b.q && s.fs == fs) return s.c;
    Slot& s = slots[next];
    next = (next + 1) % 8;
    s.type = b.type; s.freq = b.freq; s.gain = b.gain; s.q = b.q; s.fs = fs;
    s.c = Coefficients(b, fs);
    return s.c;
}
} // namespace

double BandResponse(const BandState& b, double hz, double fs)
{
    if (!b.on || hz >= fs * 0.5) return b.on && (b.type == LowPass) ? -150.0 : 0.0;
    const double w = 2.0 * kPi * hz / fs;
    return 20.0 * std::log10(std::max(1e-9, Magnitude(CachedCoefficients(b, fs), w)));
}

namespace {
Biquad Coefficients(const BandState& b, double fs)
{
    const double w0 = 2.0 * kPi * std::clamp(b.freq, 1.0, fs * 0.45) / fs;
    const double cw = std::cos(w0), sw = std::sin(w0);
    const double A = std::pow(10.0, b.gain / 40.0), sA = std::sqrt(A);
    const double q = std::max(0.05, b.q);
    const double alpha = sw / (2.0 * q);
    Biquad c{};
    switch (b.type)
    {
    case LowShelf:
        c = { A * ((A + 1) - (A - 1) * cw + 2 * sA * alpha), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - 2 * sA * alpha),
              (A + 1) + (A - 1) * cw + 2 * sA * alpha, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - 2 * sA * alpha };
        break;
    case HighShelf:
        c = { A * ((A + 1) + (A - 1) * cw + 2 * sA * alpha), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - 2 * sA * alpha),
              (A + 1) - (A - 1) * cw + 2 * sA * alpha, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - 2 * sA * alpha };
        break;
    case HighPass:
        c = { (1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + alpha, -2 * cw, 1 - alpha };
        break;
    case LowPass:
        c = { (1 - cw) / 2, 1 - cw, (1 - cw) / 2, 1 + alpha, -2 * cw, 1 - alpha };
        break;
    default:   // cloche
        c = { 1 + alpha * A, -2 * cw, 1 - alpha * A, 1 + alpha / A, -2 * cw, 1 - alpha / A };
        break;
    }
    return c;
}
} // namespace

double EqResponse(const State& s, double hz)
{
    if (!s.exists || !s.enabled) return 0.0;
    double db = 0.0;
    for (int i = 0; i < 4; ++i) db += BandResponse(s.band[i], hz, s.srate);
    return db;
}

double CutResponse(const State& s, double hz)
{
    if (!s.exists || !s.enabled) return 0.0;
    return BandResponse(s.band[Hp], hz, s.srate) + BandResponse(s.band[Lp], hz, s.srate);
}

double Response(const State& s, double hz)
{
    if (!s.exists || !s.enabled) return 0.0;
    return s.preGain + EqResponse(s, hz) + CutResponse(s, hz);
}

} // namespace rvf::ceq
