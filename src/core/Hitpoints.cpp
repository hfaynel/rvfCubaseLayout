#include "core/Hitpoints.h"
#include "core/CrashLog.h"
#include "core/ExtData.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <chrono>
#include <string>
#include <thread>
#include <unordered_map>

namespace rvf::hp {

namespace {

// --- Réglages de l'analyse (repris du script Lua) ---------------------------------------------
constexpr int    kHop        = 128;    // taille de trame (~2,9 ms à 44,1 kHz)
constexpr int    kSr         = 44100;  // fréquence d'analyse (l'accessor rééchantillonne)
constexpr int    kBlockFr    = 512;    // trames lues par appel à l'accessor
constexpr int    kLookback   = 8;      // trames de référence pour la montée d'énergie
constexpr int    kPeakWin    = 16;     // trames pour mesurer la crête après l'attaque
constexpr double kMinOdfDb   = 3.0;    // montée minimale (dB) pour être candidat
constexpr double kFloorDb    = -70.0;  // plancher : sortir du silence ne compte pas comme attaque
constexpr int    kRefPre     = 4;      // affinage : trames lues avant la détection
constexpr int    kRefPost    = 6;      // affinage : trames lues après
constexpr double kRefFrac    = 0.25;   // affinage : seuil = bruit + 25 % (crête - bruit)
constexpr double kRefBackMs  = 1.5;    // recul max vers le passage par zéro précédent

const char* kBeats[] = { "All", "1/4", "1/8", "1/16", "1/32" };
constexpr double kBeatQN[] = { 0.0, 1.0, 0.5, 0.25, 0.125 };

struct Cand { double t, s, pdb, sn; };   // temps (relatif à l'item), force, crête (dB), force normalisée
// Analyse d'une prise, gardée tant que ce qu'elle lit ne change pas : source, début dans la source,
// vitesse et longueur (temps relatifs à l'item : une coupe à gauche ou un changement de vitesse les décale)
struct Analysis
{
    PCM_source* src = nullptr;
    double offs = 0.0, rate = 1.0, len = 0.0;
    std::vector<Cand> cands;
    // Aperçu à chaque image : pendant un redimensionnement de l'item (offset / longueur / vitesse qui
    // changent à chaque image), on garde l'ancienne analyse et on n'en refait une que quand l'item
    // est resté immobile kSettleSec. seen* = dernières valeurs vues, seenAt = quand elles ont changé.
    double seenOffs = 0.0, seenRate = 1.0, seenLen = 0.0;
    std::chrono::steady_clock::time_point seenAt{};
    bool pending = false;   // analyse périmée en attente que l'item s'immobilise
};
constexpr double kSettleSec = 0.3;
std::unordered_map<std::string, Analysis> g_cache;   // GUID de prise -> analyse
std::unordered_map<MediaItem_Take*, Params> g_live;            // réglages en direct (glisser en cours)

std::string Guid(MediaItem_Take* take)
{
    char g[64] = {};
    GetSetMediaItemTakeInfo_String(take, "GUID", g, false);
    return g;
}

int HpColor()       { return ColorToNative(80, 200, 255) | 0x1000000; }
int HpManualColor() { return ColorToNative(255, 190, 60) | 0x1000000; }

struct TakeInfo { MediaItem* item; double pos, len, offs, rate; };
TakeInfo Info(MediaItem_Take* take)
{
    MediaItem* item = GetMediaItemTake_Item(take);
    return { item, GetMediaItemInfo_Value(item, "D_POSITION"), GetMediaItemInfo_Value(item, "D_LENGTH"),
             GetMediaItemTakeInfo_Value(take, "D_STARTOFFS"), std::max(1e-6, GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")) };
}

// Lecture de n échantillons à kSr depuis le temps t de la source (copie privée, thread d'analyse)
bool ReadSrc(PCM_source* src, int nch, double t, int n, double* buf)
{
    PCM_source_transfer_t tr{};
    tr.time_s = t;
    tr.samplerate = kSr;
    tr.nch = nch;
    tr.length = n;
    tr.samples = buf;
    src->GetSamples(&tr);
    return tr.samples_out > 0;
}

// Affinage : petite fenêtre autour de la détection, premier échantillon au-dessus de
// bruit + kRefFrac * (crête - bruit), puis recul jusqu'au passage par zéro précédent
double Refine(PCM_source* src, int nch, double t, double t0, double t1, std::vector<double>& rbuf)
{
    const double ws = std::max(t0, t - kRefPre * kHop / (double)kSr);
    int n = (kRefPre + kRefPost) * kHop;
    if (ws + n / (double)kSr > t1) n = (int)std::floor((t1 - ws) * kSr);
    if (n < kHop) return t;
    rbuf.assign((size_t)n * nch, 0.0);
    if (!ReadSrc(src, nch, ws, n, rbuf.data())) return t;
    std::vector<double> x((size_t)n);
    for (int k = 0; k < n; ++k)
    {
        double v = 0.0;
        for (int c = 0; c < nch; ++c) v += rbuf[(size_t)k * nch + c];
        x[(size_t)k] = v / nch;
    }
    const int preEnd = (int)std::floor((t - ws) * kSr) - kHop;   // zone de bruit
    double b = 0.0, p = 0.0;
    for (int k = 0; k < preEnd && k < n; ++k) b = std::max(b, std::fabs(x[(size_t)k]));
    for (int k = std::max(0, preEnd); k < n; ++k) p = std::max(p, std::fabs(x[(size_t)k]));
    if (p <= b * 1.5 || p <= 0.0) return t;   // pas d'attaque nette : on garde la trame
    const double thr = b + kRefFrac * (p - b);
    int k1 = -1;
    for (int k = std::max(0, preEnd); k < n; ++k)
        if (std::fabs(x[(size_t)k]) > thr) { k1 = k; break; }
    if (k1 < 0) return t;
    const int maxBack = (int)std::floor(kRefBackMs * kSr / 1000.0);
    int j = k1;
    while (j > 0 && k1 - j < maxBack)
    {
        if ((x[(size_t)j - 1] <= 0.0) != (x[(size_t)j] <= 0.0)) break;
        --j;
    }
    return ws + j / (double)kSr;
}

// Analyse d'une prise, dans un thread : lit une copie privée de la source (Duplicate) entre
// offs et offs + len * rate (temps de la source), puis ramène les temps au début de l'item.
// La lecture d'une longue prise dure plusieurs secondes : elle gelait REAPER quand elle se faisait
// dans le thread principal (sélection d'un item, rvfCubaseLayout_freeze.log du 20/12).
std::vector<Cand> Analyze(PCM_source* src, double offs, double rate, double len, const std::atomic<bool>& cancel)
{
    std::vector<Cand> out;
    const int nch = src ? std::clamp(src->GetNumChannels(), 1, 64) : 0;
    if (nch < 1 || len <= 0.0) return out;
    const double t0 = offs, t1 = offs + len * rate;
    const int block = kHop * kBlockFr;
    std::vector<double> buf((size_t)block * nch);
    std::vector<double> db, pk;
    db.reserve((size_t)((t1 - t0) * kSr / kHop) + 16);
    pk.reserve(db.capacity());

    double prev = 0.0, t = t0;
    while (t < t1)
    {
        if (cancel.load()) return out;
        std::fill(buf.begin(), buf.end(), 0.0);
        ReadSrc(src, nch, t, block, buf.data());
        const int nframes = std::min(kBlockFr, (int)std::ceil((t1 - t) * kSr / kHop));
        for (int f = 0; f < nframes; ++f)
        {
            double e = 0.0, eh = 0.0, p = 0.0;
            const size_t base = (size_t)f * kHop;
            for (int k = 0; k < kHop; ++k)
            {
                const size_t idx = (base + k) * nch;
                double x = 0.0;
                for (int c = 0; c < nch; ++c) x += buf[idx + c];
                x /= nch;
                const double h = x - prev;
                prev = x;
                e += x * x;
                eh += h * h;
                p = std::max(p, std::fabs(x));
            }
            db.push_back(std::max(kFloorDb, 10.0 * std::log10((e + 2.0 * eh) / kHop + 1e-12)));
            pk.push_back(p);
        }
        t += block / (double)kSr;
    }
    const int nfr = (int)db.size();

    // Montée d'énergie par rapport à la moyenne des trames précédentes
    std::vector<double> odf((size_t)nfr, 0.0);
    for (int i = 0; i < nfr; ++i)
    {
        double sum = 0.0;
        int n = 0;
        for (int j = std::max(0, i - kLookback); j < i; ++j) { sum += db[(size_t)j]; ++n; }
        const double v = db[(size_t)i] - (n > 0 ? sum / n : kFloorDb);
        odf[(size_t)i] = v > 0.0 ? v : 0.0;
    }

    // Maxima locaux
    std::vector<Cand> cands;
    double maxs = 0.0;
    for (int i = 0; i < nfr; ++i)
    {
        const double v = odf[(size_t)i];
        if (v < kMinOdfDb) continue;
        bool isMax = true;
        for (int j = std::max(0, i - 4); j <= std::min(nfr - 1, i + 4); ++j)
            if (odf[(size_t)j] > v || (j < i && odf[(size_t)j] == v)) { isMax = false; break; }
        if (!isMax) continue;
        double p = 0.0;
        for (int j = i; j <= std::min(nfr - 1, i + kPeakWin); ++j) p = std::max(p, pk[(size_t)j]);
        cands.push_back({ t0 + (double)i * kHop / kSr, v, p > 0.0 ? 20.0 * std::log10(p) : -150.0, 0.0 });
        maxs = std::max(maxs, v);
    }

    // Affinage à l'échantillon près, tri, dédoublonnage
    std::vector<double> rbuf;
    for (Cand& c : cands)
    {
        if (cancel.load()) return out;
        c.t = (Refine(src, nch, c.t, t0, t1, rbuf) - offs) / rate;   // temps de la source -> temps de l'item
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.t < b.t; });
    for (const Cand& c : cands)
    {
        if (!out.empty() && c.t - out.back().t < 0.001)
        { if (c.s > out.back().s) out.back() = c; }
        else out.push_back(c);
    }
    for (Cand& c : out) c.sn = maxs > 0.0 ? c.s / maxs : 0.0;
    return out;
}

// --- Analyses en arrière-plan ---------------------------------------------------------------------
// Une tâche par prise ; au plus kMaxRunning threads à la fois (un projet qui s'ouvre peut en demander
// beaucoup). Poll (timer, hors dessin) range les résultats dans g_cache et refait les Refresh en attente.
struct Job
{
    std::string guid;
    PCM_source* key = nullptr;      // source de la prise (clé du cache, jamais lue par le thread)
    PCM_source* copy = nullptr;     // copie privée lue par le thread, libérée par le thread principal
    double offs = 0.0, rate = 1.0, len = 0.0;
    std::atomic<bool> cancel{ false }, done{ false };
    bool started = false;
    std::vector<Cand> result;
    std::thread th;
};
constexpr int kMaxRunning = 2;
std::vector<std::unique_ptr<Job>> g_jobs;
std::unordered_map<std::string, MediaItem_Take*> g_refresh;   // Refresh en attente d'une analyse
uint64_t g_gen = 0;                                           // analyses rangées (Signature : redessin)

// Analyse à jour demandée : rien si une tâche identique existe déjà, sinon l'ancienne est annulée
void StartJob(const std::string& g, PCM_source* src, const TakeInfo& ti)
{
    for (const auto& j : g_jobs)
    {
        if (j->guid != g || j->cancel.load()) continue;
        if (j->key == src && j->offs == ti.offs && j->rate == ti.rate && j->len == ti.len) return;
        j->cancel = true;
    }
    PCM_source* copy = src ? src->Duplicate() : nullptr;
    if (!copy) return;
    auto job = std::make_unique<Job>();
    job->guid = g;
    job->key = src;
    job->copy = copy;
    job->offs = ti.offs;
    job->rate = ti.rate;
    job->len = ti.len;
    crash::Note("hitpoints analyze %.1f s", ti.len);
    g_jobs.push_back(std::move(job));
}

// ready (si donné) : false quand l'analyse à jour n'est pas encore là (elle tourne en arrière-plan) ;
// on rend alors l'analyse précédente, ou une liste vide.
// allowStale : appel d'aperçu (à chaque image). Si seul le cadrage de la même source a changé, on rend
// l'analyse précédente tant que l'item bouge encore (voir Analysis::pending), sans relancer d'analyse.
const std::vector<Cand>& Candidates(MediaItem_Take* take, bool allowStale = false, bool* ready = nullptr)
{
    const std::string g = Guid(take);
    const TakeInfo ti = Info(take);
    PCM_source* src = GetMediaItemTake_Source(take);
    Analysis& a = g_cache[g];
    const bool same = a.src && a.src == src && a.offs == ti.offs && a.rate == ti.rate && a.len == ti.len;
    if (ready) *ready = same;
    if (same) { a.pending = false; return a.cands; }
    if (allowStale && a.src && a.src == src)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!a.pending || a.seenOffs != ti.offs || a.seenRate != ti.rate || a.seenLen != ti.len)
        {
            a.seenOffs = ti.offs;
            a.seenRate = ti.rate;
            a.seenLen = ti.len;
            a.seenAt = now;
            a.pending = true;
            return a.cands;
        }
        if (std::chrono::duration<double>(now - a.seenAt).count() < kSettleSec) return a.cands;
    }
    StartJob(g, src, ti);
    return a.cands;   // analyse précédente (ou vide) en attendant
}

// Analyse en attente dont le délai est écoulé : à refaire à la prochaine image (voir Signature)
bool SettleDue(MediaItem_Take* take)
{
    const auto it = g_cache.find(Guid(take));
    if (it == g_cache.end() || !it->second.pending) return false;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - it->second.seenAt).count() >= kSettleSec;
}

// Positions de hitpoints détectés que l'utilisateur a déplacés ou supprimés (P_EXT:rvf_hp_off,
// temps relatifs à l'item) : la détection ne les recrée plus.
std::vector<double> Suppressed(MediaItem_Take* take)
{
    std::vector<double> out;
    const std::string buf = ext::Get(take, "P_EXT:rvf_hp_off");
    const char* p = buf.c_str();
    char* end = nullptr;
    for (double v = std::strtod(p, &end); end != p; v = std::strtod(p, &end)) { out.push_back(v); p = end; }
    return out;
}

void AddSuppressed(MediaItem_Take* take, double t)
{
    std::vector<double> v = Suppressed(take);
    v.push_back(t);
    std::string s;
    char b[32];
    for (const double x : v) { std::snprintf(b, sizeof(b), "%.6f ", x); s += b; }
    GetSetMediaItemTakeInfo_String(take, "P_EXT:rvf_hp_off", s.data(), true);
}

std::vector<Cand> Filter(const std::vector<Cand>& cands, const Params& p, double itemPos, const std::vector<double>& off)
{
    const double thr = ThresholdDb(p), minInt = p.intensity / 100.0, minLen = p.minLenMs / 1000.0;
    const double div = kBeatQN[std::clamp(p.beats, 0, 4)];
    std::vector<Cand> out;
    if (p.threshold <= 0.f) return out;   // Threshold 0 % = Off
    for (const Cand& c : cands)
    {
        if (c.pdb < thr || c.sn < minInt) continue;
        bool skip = false;
        for (const double o : off) if (std::fabs(c.t - o) < 0.002) { skip = true; break; }
        if (skip) continue;
        if (div > 0.0)
        {
            const double qn = TimeMap2_timeToQN(nullptr, itemPos + c.t);
            if (std::fabs(qn - std::floor(qn / div + 0.5) * div) > div / 4.0) continue;
        }
        const size_t n = out.size();
        if (n == 0 || c.t - out[n - 1].t >= minLen) out.push_back(c);
        else if (c.s > out[n - 1].s && (n < 2 || c.t - out[n - 2].t >= minLen)) out[n - 1] = c;   // trop proche : le plus fort
    }
    return out;
}

// 0 = pas un hitpoint, 1 = détecté (« HP »), 2 = manuel (« HPm »)
int HpKind(MediaItem_Take* take, int i)
{
    char name[32] = {};
    GetTakeMarker(take, i, name, sizeof(name), nullptr);
    if (std::strcmp(name, kName) == 0) return 1;
    if (std::strcmp(name, kManualName) == 0) return 2;
    return 0;
}
bool IsHp(MediaItem_Take* take, int i) { return HpKind(take, i) != 0; }

void WriteMarker(MediaItem_Take* take, int idx, double t, bool manual)
{
    const TakeInfo ti = Info(take);
    double srcpos = ti.offs + t * ti.rate;
    int color = manual ? HpManualColor() : HpColor();
    SetTakeMarker(take, idx, manual ? kManualName : kName, &srcpos, &color);
}

// Efface les hitpoints détectés seulement (les manuels restent)
void RemoveDetected(MediaItem_Take* take)
{
    for (int i = GetNumTakeMarkers(take) - 1; i >= 0; --i)
        if (HpKind(take, i) == 1) DeleteTakeMarker(take, i);
}

// Hitpoints lus sur la prise, avec la force du candidat le plus proche (vélocité MIDI)
struct Hit { double t, sn; };
std::vector<Hit> ReadHits(MediaItem_Take* take)
{
    std::vector<Hit> out;
    const auto it = g_cache.find(Guid(take));
    for (const Marker& m : Markers(take))
    {
        double sn = 1.0;
        if (it != g_cache.end())
        {
            double best = 1e30;
            for (const Cand& c : it->second.cands)
                if (const double d = std::fabs(c.t - m.t); d < best) { best = d; sn = c.sn; }
        }
        out.push_back({ m.t, sn });
    }
    return out;
}

// Coupe l'item aux hitpoints (de la fin vers le début : 'item' reste la partie gauche)
void Split(MediaItem* item, double pos, double len, const std::vector<Hit>& hits, bool beatAttach, MediaItem_Take* take)
{
    RemoveAll(take);
    for (int i = (int)hits.size() - 1; i >= 0; --i)
    {
        const double t = hits[(size_t)i].t;
        if (t <= 0.001 || t >= len - 0.001) continue;
        MediaItem* right = SplitMediaItem(item, pos + t);
        if (right && beatAttach) SetMediaItemInfo_Value(right, "C_BEATATTACHMODE", 2);   // beats (position)
    }
    if (beatAttach) SetMediaItemInfo_Value(item, "C_BEATATTACHMODE", 2);
}

constexpr double kLenQN[] = { 1.0, 0.5, 0.25, 0.125, 0.0625 };

MediaItem* MakeMidi(MediaItem* item, double pos, double len, const std::vector<Hit>& hits, const char* suffix, const MidiOptions& o,
                    const std::vector<VelOverride>& ov)
{
    if (hits.empty()) return nullptr;
    MediaTrack* tr = GetMediaItem_Track(item);
    MediaTrack* ntr = o.destination == 1 ? GetSelectedTrack(nullptr, 0) : nullptr;   // First Selected Track
    if (!ntr)   // New MIDI Track, sous la piste audio
    {
        const int idx = (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER");
        InsertTrackAtIndex(idx, true);
        ntr = GetTrack(nullptr, idx);
        // Nom lu sans tampon de taille fixe (P_NAME dans char[256] débordait au-delà de 255 octets)
        const std::string tname = ext::Get(tr, "P_NAME");
        std::string name = (tname.empty() ? std::string("Audio") : tname) + " - " + suffix;
        GetSetMediaTrackInfo_String(ntr, "P_NAME", const_cast<char*>(name.c_str()), true);
    }

    MediaItem* mitem = CreateNewMIDIItemInProj(ntr, pos, pos + len, nullptr);
    MediaItem_Take* mtake = mitem ? GetActiveTake(mitem) : nullptr;
    if (!mtake) return mitem;
    const bool noSort = true;
    for (size_t i = 0; i < hits.size(); ++i)
    {
        const double st = pos + hits[i].t;
        const double sp = MIDI_GetPPQPosFromProjTime(mtake, st);
        // Longueur : valeur de note (sans dépasser le hitpoint suivant), ou jusqu'au hitpoint suivant
        const double nextEnd = i + 1 < hits.size() ? MIDI_GetPPQPosFromProjTime(mtake, pos + hits[i + 1].t)
                                                   : MIDI_GetPPQPosFromProjTime(mtake, pos + len);
        double ep = o.length >= 0 && o.length < 5
            ? std::min(nextEnd, MIDI_GetPPQPosFromProjQN(mtake, TimeMap2_timeToQN(nullptr, st) + kLenQN[o.length]))
            : nextEnd;
        if (ep <= sp) ep = sp + 1.0;
        int vel = std::clamp((int)std::floor(20.0 + hits[i].sn * 107.0 + 0.5), 1, 127);
        if (o.velocityMode == 1) vel = std::clamp(o.velocity, 1, 127);
        else for (const VelOverride& v : ov) if (std::fabs(v.t - hits[i].t) < 0.002) { vel = std::clamp(v.v, 1, 127); break; }
        MIDI_InsertNote(mtake, false, false, sp, ep, 0, std::clamp(o.pitch, 0, 127), vel, &noSort);
    }
    MIDI_Sort(mtake);
    return mitem;
}

} // namespace

// =============================================================================================
const char* const* BeatLabels(int* count) { if (count) *count = 5; return kBeats; }

std::vector<VelOverride> VelocityOverrides(MediaItem_Take* take)
{
    std::vector<VelOverride> out;
    if (!take) return out;
    const std::string buf = ext::Get(take, "P_EXT:rvf_hp_vel");
    const char* p = buf.c_str();
    char* end = nullptr;
    for (;;)
    {
        const double t = std::strtod(p, &end);
        if (end == p) break;
        p = end;
        const long v = std::strtol(p, &end, 10);
        if (end == p) break;
        p = end;
        out.push_back({ t, (int)v });
    }
    return out;
}

int DynamicVelocity(MediaItem_Take* take, double t)
{
    const std::vector<Cand>& c = Candidates(take);
    if (c.empty()) return 100;
    // Candidats triés par temps : le plus proche par recherche dichotomique
    auto it = std::lower_bound(c.begin(), c.end(), t, [](const Cand& a, double x) { return a.t < x; });
    double sn = 1.0, best = 1e30;
    if (it != c.end()) { best = std::fabs(it->t - t); sn = it->sn; }
    if (it != c.begin() && std::fabs(std::prev(it)->t - t) < best) sn = std::prev(it)->sn;
    return std::clamp((int)std::floor(20.0 + sn * 107.0 + 0.5), 1, 127);
}

int HitVelocity(MediaItem_Take* take, double t, const MidiOptions& o, const std::vector<VelOverride>& ov)
{
    if (o.velocityMode == 1) return std::clamp(o.velocity, 1, 127);
    for (const VelOverride& v : ov) if (std::fabs(v.t - t) < 0.002) return std::clamp(v.v, 1, 127);
    return DynamicVelocity(take, t);
}

void SetVelocity(MediaItem_Take* take, double t, int v)
{
    if (!take) return;
    std::vector<VelOverride> ov = VelocityOverrides(take);
    bool found = false;
    for (VelOverride& o : ov) if (std::fabs(o.t - t) < 0.002) { o.v = v; found = true; }
    if (!found) ov.push_back({ t, v });
    std::string s;
    char b[48];
    for (const VelOverride& o : ov) { std::snprintf(b, sizeof(b), "%.6f %d ", o.t, std::clamp(o.v, 1, 127)); s += b; }
    GetSetMediaItemTakeInfo_String(take, "P_EXT:rvf_hp_vel", s.data(), true);
}

MidiOptions GetMidiOptions()
{
    MidiOptions o;
    if (const char* v = GetExtState("rvfStudio", "hp_midi"); v && *v)
        std::sscanf(v, "%d %d %d %d %d", &o.velocityMode, &o.velocity, &o.pitch, &o.length, &o.destination);
    o.velocityMode = std::clamp(o.velocityMode, 0, 1);
    o.velocity = std::clamp(o.velocity, 1, 127);
    o.pitch = std::clamp(o.pitch, 0, 127);
    o.length = std::clamp(o.length, 0, 5);
    o.destination = std::clamp(o.destination, 0, 1);
    return o;
}

void SetMidiOptions(const MidiOptions& o)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d %d %d %d %d", o.velocityMode, o.velocity, o.pitch, o.length, o.destination);
    SetExtState("rvfStudio", "hp_midi", buf, true);
}

const char* const* MidiLengthLabels(int* count)
{
    static const char* k[] = { "1/4", "1/8", "1/16", "1/32", "1/64", "To next hitpoint" };
    if (count) *count = 6;
    return k;
}

const char* const* MidiDestinationLabels(int* count)
{
    static const char* k[] = { "New MIDI Track", "First Selected Track" };
    if (count) *count = 2;
    return k;
}

void NoteName(int pitch, char* buf, int size)
{
    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    pitch = std::clamp(pitch, 0, 127);
    std::snprintf(buf, (size_t)size, "%s%d", n[pitch % 12], pitch / 12 - 2);
}

// Plus le Threshold est haut, plus on détecte : 100 % = -60 dB, 1 % = -0,6 dB (0 % = Off)
float ThresholdDb(const Params& p) { return -60.f * p.threshold / 100.f; }

Params Get(MediaItem_Take* take)
{
    Params p;
    if (!take) return p;
    if (const auto it = g_live.find(take); it != g_live.end()) return it->second;
    if (const std::string buf = ext::Get(take, "P_EXT:rvf_hp"); !buf.empty())
    {
        int active = 0, edit = 0, ver = 1;
        std::sscanf(buf.c_str(), "%d %f %f %d %d %d %d %d", &active, &p.threshold, &p.intensity, &p.minLenMs, &p.beats, &edit,
                    &p.note, &ver);
        // Version 1 (sans 8e champ) : Threshold à l'envers (100 % = 0 dB), on le retourne pour garder la même détection
        if (ver < 2 && p.threshold > 0.f) p.threshold = std::max(0.1f, 100.f - p.threshold);
        p.active = active != 0;
        p.edit = edit != 0;
        p.threshold = std::clamp(p.threshold, 0.f, 100.f);
        p.intensity = std::clamp(p.intensity, 0.f, 100.f);
        p.minLenMs = std::clamp(p.minLenMs, 1, 2000);
        p.beats = std::clamp(p.beats, 0, 4);
        p.note = std::clamp(p.note, 0, 127);
    }
    return p;
}

void Set(MediaItem_Take* take, const Params& p)
{
    if (!take) return;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%d %.3f %.3f %d %d %d %d 2", p.active ? 1 : 0, p.threshold, p.intensity,
                  p.minLenMs, p.beats, p.edit ? 1 : 0, p.note);   // 2 = version (sens du Threshold)
    GetSetMediaItemTakeInfo_String(take, "P_EXT:rvf_hp", buf, true);
}

void SetLive(MediaItem_Take* take, const Params& p) { if (take) g_live[take] = p; }

bool IsLive(MediaItem_Take* take) { return take && g_live.count(take) != 0; }

std::vector<double> Preview(MediaItem_Take* take)
{
    std::vector<double> out;
    if (!take) return out;
    // Analyse faite au besoin (prise jamais analysée depuis le lancement de REAPER : marqueurs
    // relus du projet, cache vide). Lecture audio seulement, rien n'est écrit dans le projet.
    const std::vector<Cand>& cands = Candidates(take, true);
    const TakeInfo ti = Info(take);
    for (const Cand& c : Filter(cands, Get(take), ti.pos, Suppressed(take))) out.push_back(c.t);
    return out;
}

uint64_t Signature(MediaItem_Take* take)
{
    if (!take) return 0;
    const Params p = Get(take);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](double v) { h = (h ^ (uint64_t)(int64_t)(v * 1000.0)) * 1099511628211ull; };
    mix(p.active); mix(p.threshold); mix(p.intensity); mix(p.minLenMs); mix(p.beats); mix(p.edit); mix(IsLive(take));
    mix(SettleDue(take));   // item immobile depuis kSettleSec : nouvelle image pour refaire l'analyse
    mix((double)g_gen);     // une analyse de fond vient d'arriver
    return h;
}

void Commit(MediaItem_Take* take)
{
    if (!take) return;
    const auto it = g_live.find(take);
    if (it != g_live.end())
    {
        const Params p = it->second;
        g_live.erase(it);
        Set(take, p);
    }
    Refresh(take);
}

std::vector<Marker> Markers(MediaItem_Take* take)
{
    std::vector<Marker> out;
    if (!take) return out;
    const TakeInfo ti = Info(take);
    for (int i = 0, n = GetNumTakeMarkers(take); i < n; ++i)
    {
        char name[32] = {};
        const double sp = GetTakeMarker(take, i, name, sizeof(name), nullptr);
        const bool manual = std::strcmp(name, kManualName) == 0;
        if (!manual && std::strcmp(name, kName) != 0) continue;
        const double t = (sp - ti.offs) / ti.rate;
        if (t >= 0.0 && t < ti.len) out.push_back({ i, t, manual });
    }
    std::sort(out.begin(), out.end(), [](const Marker& a, const Marker& b) { return a.t < b.t; });
    return out;
}

int Count(MediaItem_Take* take) { return (int)Markers(take).size(); }

void RemoveAll(MediaItem_Take* take)
{
    if (!take) return;
    for (int i = GetNumTakeMarkers(take) - 1; i >= 0; --i)
        if (IsHp(take, i)) DeleteTakeMarker(take, i);
    char empty[] = "";
    GetSetMediaItemTakeInfo_String(take, "P_EXT:rvf_hp_off", empty, true);   // tout repart de la détection
}

void Refresh(MediaItem_Take* take)
{
    if (!take || TakeIsMIDI(take)) return;
    const Params p = Get(take);
    bool ready = false;
    const std::vector<Cand>& cands = Candidates(take, false, &ready);
    if (!ready) { g_refresh[Guid(take)] = take; return; }   // refait par Poll quand l'analyse arrive
    const TakeInfo ti = Info(take);
    PreventUIRefresh(1);
    RemoveDetected(take);
    for (const Cand& c : Filter(cands, p, ti.pos, Suppressed(take))) WriteMarker(take, -1, c.t, false);
    PreventUIRefresh(-1);
    UpdateArrange();
}

void ReAnalyze(MediaItem_Take* take)
{
    if (!take) return;
    g_cache.erase(Guid(take));
    Refresh(take);
}

void Poll()
{
    // Tâches finies (ou annulées avant de démarrer) : résultat rangé, copie de la source libérée
    std::vector<MediaItem_Take*> toRefresh;
    for (auto it = g_jobs.begin(); it != g_jobs.end();)
    {
        Job& j = **it;
        if (j.started && !j.done.load()) { ++it; continue; }
        if (!j.started && !j.cancel.load()) { ++it; continue; }
        if (j.th.joinable()) j.th.join();
        delete j.copy;
        j.copy = nullptr;
        if (j.started && !j.cancel.load())
        {
            Analysis& a = g_cache[j.guid];
            a.src = j.key;
            a.offs = j.offs;
            a.rate = j.rate;
            a.len = j.len;
            a.pending = false;
            a.cands = std::move(j.result);
            ++g_gen;
            if (const auto r = g_refresh.find(j.guid); r != g_refresh.end())
            {
                toRefresh.push_back(r->second);
                g_refresh.erase(r);
            }
        }
        it = g_jobs.erase(it);
    }
    // Démarrage des tâches en attente (au plus kMaxRunning à la fois)
    int running = 0;
    for (const auto& j : g_jobs) if (j->started) ++running;
    for (const auto& j : g_jobs)
    {
        if (running >= kMaxRunning) break;
        if (j->started) continue;
        Job* p = j.get();
        p->started = true;
        p->th = std::thread([p] {
            p->result = Analyze(p->copy, p->offs, p->rate, p->len, p->cancel);
            p->done = true;
        });
        ++running;
    }
    // Refresh en attente (peut relancer une analyse si l'item a encore changé)
    for (MediaItem_Take* t : toRefresh)
        if (ValidatePtr2(nullptr, t, "MediaItem_Take*")) Refresh(t);
}

void Shutdown()
{
    for (const auto& j : g_jobs) j->cancel = true;
    for (const auto& j : g_jobs)
    {
        if (j->th.joinable()) j->th.join();
        delete j->copy;
        j->copy = nullptr;
    }
    g_jobs.clear();
    g_refresh.clear();
}

void Add(MediaItem_Take* take, double t)       { if (take) { WriteMarker(take, -1, t, true); UpdateArrange(); } }
// Un hitpoint détecté déplacé ou supprimé : sa position d'origine est mémorisée (plus recréée)
void SuppressIfDetected(MediaItem_Take* take, int i)
{
    if (HpKind(take, i) != 1) return;
    const TakeInfo ti = Info(take);
    AddSuppressed(take, (GetTakeMarker(take, i, nullptr, 0, nullptr) - ti.offs) / ti.rate);
}
void Move(MediaItem_Take* take, int i, double t)
{
    if (!take || !IsHp(take, i)) return;
    SuppressIfDetected(take, i);
    WriteMarker(take, i, t, true);
    UpdateArrange();
}
void Remove(MediaItem_Take* take, int i)
{
    if (!take || !IsHp(take, i)) return;
    SuppressIfDetected(take, i);
    DeleteTakeMarker(take, i);
    UpdateArrange();
}

const char* CreateLabel(Create c)
{
    switch (c)
    {
    case Create::Slices:      return "Slices";
    case Create::Groove:      return "Groove";
    case Create::Markers:     return "Markers";
    case Create::Regions:     return "Regions";
    case Create::Events:      return "Events";
    case Create::WarpMarkers: return "Warp Markers";
    case Create::MidiNotes:   return "MIDI Notes";
    }
    return "";
}

const char* CreateTip(Create c)
{
    switch (c)
    {
    case Create::Slices:      return "Split the event at each hitpoint; slices follow the tempo (beats timebase)";
    case Create::Groove:      return "Like MIDI Notes, and the new MIDI item is selected";
    case Create::Markers:     return "One project marker per hitpoint";
    case Create::Regions:     return "One region per slice (hitpoint to next hitpoint)";
    case Create::Events:      return "Split the event at each hitpoint (time timebase)";
    case Create::WarpMarkers: return "One stretch marker per hitpoint";
    case Create::MidiNotes:   return "New MIDI track with one note per hitpoint: note and velocities set in the rvf Editor\n"
                                     "toolbar (velocity lane, fixed velocity, note)";
    }
    return "";
}

int RunCreate(MediaItem* item, Create c)
{
    MediaItem_Take* take = item ? GetActiveTake(item) : nullptr;
    if (!take || TakeIsMIDI(take)) return 0;
    const TakeInfo ti = Info(take);
    const std::vector<Hit> hits = ReadHits(take);
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    switch (c)
    {
    case Create::Slices: Split(item, ti.pos, ti.len, hits, true, take); break;
    case Create::Events: Split(item, ti.pos, ti.len, hits, false, take); break;
    case Create::Groove:
        if (MediaItem* m = MakeMidi(item, ti.pos, ti.len, hits, "Groove", GetMidiOptions(), VelocityOverrides(take)))
        {
            SelectAllMediaItems(nullptr, false);
            SetMediaItemSelected(m, true);
        }
        break;
    case Create::MidiNotes: MakeMidi(item, ti.pos, ti.len, hits, "Hitpoints MIDI", GetMidiOptions(), VelocityOverrides(take)); break;
    case Create::Markers:
        for (const Hit& h : hits) AddProjectMarker2(nullptr, false, ti.pos + h.t, 0.0, "", -1, 0);
        break;
    case Create::Regions:
        for (size_t i = 0; i < hits.size(); ++i)
        {
            const double e = i + 1 < hits.size() ? hits[i + 1].t : ti.len;
            char name[32];
            std::snprintf(name, sizeof(name), "Slice %d", (int)i + 1);
            AddProjectMarker2(nullptr, true, ti.pos + hits[i].t, ti.pos + e, name, -1, 0);
        }
        break;
    case Create::WarpMarkers:
        for (const Hit& h : hits) SetTakeStretchMarker(take, -1, h.t, nullptr);
        break;
    }
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    UpdateArrange();
    char desc[64];
    std::snprintf(desc, sizeof(desc), "rvfCubaseLayout: Hitpoints - %s", CreateLabel(c));
    Undo_EndBlock2(nullptr, desc, -1);
    return (int)hits.size();
}

} // namespace rvf::hp
