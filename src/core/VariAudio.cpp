#include "core/VariAudio.h"
#include "core/ExtData.h"
#include "core/ActionLookup.h"
#include "core/CrashLog.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace rvf::vari {

namespace {

// --- Réglages de l'analyse --------------------------------------------------------------------
constexpr int    kSr      = 11025;   // fréquence d'analyse (voix et basse : fondamentale < 1100 Hz)
constexpr int    kHop     = 128;     // ~11,6 ms entre deux trames
constexpr int    kWin     = 384;     // fenêtre d'intégration de YIN (~35 ms)
constexpr int    kTauMin  = 10;      // ~1100 Hz
constexpr int    kTauMax  = 230;     // ~48 Hz
constexpr double kYinThr  = 0.15;    // seuil de la fonction de différence normalisée
constexpr double kAperMax = 0.35;    // au-delà : non voisé (bruit, souffle, consonne)
constexpr double kSilence = -50.0;   // dB (signal normalisé à -1 dB de crête) : en dessous, silence
constexpr double kMinNote = 0.05;    // secondes : segment plus court ignoré
constexpr float  kSplitSt = 0.8f;    // demi-tons : écart durable qui ouvre une nouvelle note
constexpr int    kSplitFr = 4;       // trames d'écart pour couper
constexpr double kOnsetDb = 6.0;     // montée de niveau (dB, en 3 trames) = nouvelle attaque

struct Job
{
    std::atomic<int>   state{ (int)State::Running };
    std::atomic<float> progress{ 0.f };
    std::atomic<bool>  cancel{ false };
    std::vector<float> samples;      // mono, kSr, depuis srcT0
    double srcT0 = 0.0;
    Analysis result;               // notes = notes détectées + coupes manuelles (SyncCuts)
    std::vector<Note> baseNotes;   // notes détectées par l'analyse
    uint64_t cutsGen = 0;          // coupes appliquées à result.notes
    // Ce qui a été analysé (une autre source / plage = nouvelle analyse)
    std::string file;
    double offs = 0.0, len = 0.0;
    // Copie privée de la source (Duplicate), lue par le thread d'analyse : la source de la prise est
    // partagée avec la lecture de REAPER. Libérée par le thread principal une fois l'analyse finie.
    PCM_source* source = nullptr;
};

std::mutex g_mx;
std::unordered_map<std::string, std::shared_ptr<Job>> g_jobs;   // GUID de prise -> analyse
struct Worker { std::shared_ptr<Job> job; std::thread th; };
std::vector<Worker> g_threads;

// Threads d'analyse terminés : rejoints, et leur copie de la source libérée (thread principal)
void ReapWorkers()
{
    for (auto it = g_threads.begin(); it != g_threads.end();)
    {
        if (it->job->state.load() == (int)State::Running) { ++it; continue; }
        if (it->th.joinable()) it->th.join();
        delete it->job->source;
        it->job->source = nullptr;
        it = g_threads.erase(it);
    }
}

std::string Guid(MediaItem_Take* take)
{
    char g[64] = {};
    GetSetMediaItemTakeInfo_String(take, "GUID", g, false);
    return g;
}

std::string SourceFile(PCM_source* src)
{
    char fn[1024] = {};
    if (src) GetMediaSourceFileName(src, fn, sizeof(fn));
    return fn;
}

// Plage de la source utilisée par l'item (secondes de la source)
void SourceRange(MediaItem_Take* take, double* t0, double* t1)
{
    MediaItem* item = GetMediaItemTake_Item(take);
    const double offs = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
    const double rate = std::max(1e-6, GetMediaItemTakeInfo_Value(take, "D_PLAYRATE"));
    const double len  = GetMediaItemInfo_Value(item, "D_LENGTH") * rate;
    *t0 = std::max(0.0, offs);
    *t1 = offs + len;
}

// Lecture de la source en mono à kSr (thread d'analyse, sur la copie privée de la source)
bool ReadSource(PCM_source* src, double t0, double t1, std::vector<float>* out, const std::atomic<bool>* cancel)
{
    if (!src || t1 <= t0) return false;
    const int nch = std::clamp(src->GetNumChannels(), 1, 64);
    const int block = 8192;
    std::vector<double> buf((size_t)block * nch);
    const int total = (int)std::ceil((t1 - t0) * kSr);
    out->assign((size_t)total, 0.f);
    for (int pos = 0; pos < total; pos += block)
    {
        if (cancel && cancel->load()) return false;
        const int n = std::min(block, total - pos);
        std::fill(buf.begin(), buf.end(), 0.0);
        PCM_source_transfer_t tr{};
        tr.time_s = t0 + (double)pos / kSr;
        tr.samplerate = kSr;
        tr.nch = nch;
        tr.length = n;
        tr.samples = buf.data();
        src->GetSamples(&tr);
        for (int k = 0; k < n; ++k)
        {
            double v = 0.0;
            for (int c = 0; c < nch; ++c) v += buf[(size_t)k * nch + c];
            (*out)[(size_t)(pos + k)] = (float)(v / nch);
        }
    }
    return true;
}

float MedianOf(std::vector<float> v)
{
    if (v.empty()) return -1.f;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

// --- YIN ----------------------------------------------------------------------------------------
// Renvoie la période (échantillons, fractionnaire) et l'apériodicité (0 = parfaitement périodique)
double Yin(const float* x, double* aper)
{
    double d[kTauMax + 2];
    double cm[kTauMax + 2];
    d[0] = 0.0;
    for (int tau = 1; tau <= kTauMax + 1; ++tau)
    {
        double sum = 0.0;
        for (int j = 0; j < kWin; ++j)
        {
            const double diff = (double)x[j] - (double)x[j + tau];
            sum += diff * diff;
        }
        d[tau] = sum;
    }
    cm[0] = 1.0;
    double run = 0.0;
    for (int tau = 1; tau <= kTauMax + 1; ++tau)
    {
        run += d[tau];
        cm[tau] = run > 0.0 ? d[tau] * tau / run : 1.0;
    }
    int best = -1;
    for (int tau = kTauMin; tau <= kTauMax; ++tau)
        if (cm[tau] < kYinThr)
        {
            while (tau + 1 <= kTauMax && cm[tau + 1] < cm[tau]) ++tau;   // jusqu'au creux
            best = tau;
            break;
        }
    if (best < 0)   // pas sous le seuil : le creux le plus profond
    {
        best = kTauMin;
        for (int tau = kTauMin + 1; tau <= kTauMax; ++tau)
            if (cm[tau] < cm[best]) best = tau;
    }
    *aper = cm[best];
    // Interpolation parabolique autour du creux
    double t = best;
    if (best > 1 && best < kTauMax + 1)
    {
        const double a = cm[best - 1], b = cm[best], c = cm[best + 1];
        const double den = a - 2.0 * b + c;
        if (std::fabs(den) > 1e-12) t = best + 0.5 * (a - c) / den;
    }
    return t;
}

void Run(std::shared_ptr<Job> job)
{
    // Niveau ramené à une crête de -1 dB : les seuils (silence, attaques) ne dépendent plus du niveau
    // d'enregistrement (une prise très basse était vue comme du silence). Le volume de l'item n'y
    // change rien : l'analyse lit la source.
    {
        float peak = 0.f;
        for (const float v : job->samples) peak = std::max(peak, std::fabs(v));
        if (peak > 1e-7f)
        {
            const float g = 0.89f / peak;
            for (float& v : job->samples) v *= g;
        }
    }
    const std::vector<float>& x = job->samples;
    const int n = (int)x.size();
    const int frames = n > kWin + kTauMax + 2 ? (n - kWin - kTauMax - 2) / kHop + 1 : 0;
    Analysis& a = job->result;
    a.hop = (double)kHop / kSr;
    a.start = job->srcT0 + (kWin * 0.5) / kSr;
    a.pitch.assign((size_t)frames, -1.f);
    a.rmsDb.assign((size_t)frames, -120.f);

    // 1. Hauteur et niveau par trame (niveau court, ~12 ms, pour repérer les attaques)
    std::vector<float> shortDb((size_t)frames, -120.f);
    float maxDb = -120.f;
    for (int f = 0; f < frames; ++f)
    {
        if (job->cancel) return;
        if ((f & 63) == 0) job->progress = 0.9f * f / std::max(1, frames);
        const float* p = x.data() + (size_t)f * kHop;
        double e = 0.0;
        for (int j = 0; j < kWin; ++j) e += (double)p[j] * p[j];
        const float db = (float)(10.0 * std::log10(e / kWin + 1e-14));
        a.rmsDb[(size_t)f] = db;
        maxDb = std::max(maxDb, db);
        double es = 0.0;
        for (int j = (kWin - kHop) / 2; j < (kWin + kHop) / 2; ++j) es += (double)p[j] * p[j];
        shortDb[(size_t)f] = (float)(10.0 * std::log10(es / kHop + 1e-14));
        if (db < kSilence) continue;
        double aper = 1.0;
        const double tau = Yin(p, &aper);
        if (aper > kAperMax || tau <= 0.0) continue;
        const double f0 = kSr / tau;
        a.pitch[(size_t)f] = (float)(69.0 + 12.0 * std::log2(f0 / 440.0));
    }
    // Trop faible par rapport au plus fort du fichier (souffle, repisse) : non voisé
    for (int f = 0; f < frames; ++f)
        if (a.rmsDb[(size_t)f] < maxDb - 40.f) a.pitch[(size_t)f] = -1.f;

    // 2. Lissage : médiane sur 5 trames voisées, et sauts d'octave isolés corrigés
    {
        std::vector<float> sm = a.pitch;
        std::vector<float> w;
        for (int f = 0; f < frames; ++f)
        {
            if (a.pitch[(size_t)f] < 0.f) continue;
            w.clear();
            for (int k = std::max(0, f - 2); k <= std::min(frames - 1, f + 2); ++k)
                if (a.pitch[(size_t)k] >= 0.f) w.push_back(a.pitch[(size_t)k]);
            const float med = MedianOf(w);
            float v = a.pitch[(size_t)f];
            while (v - med > 9.f) v -= 12.f;   // octave au-dessus, isolée
            while (med - v > 9.f) v += 12.f;
            sm[(size_t)f] = std::fabs(v - med) > 2.f ? med : v;
        }
        a.pitch.swap(sm);
    }
    // Trou d'une trame non voisée au milieu d'une note : comblé
    for (int f = 1; f + 1 < frames; ++f)
        if (a.pitch[(size_t)f] < 0.f && a.pitch[(size_t)f - 1] >= 0.f && a.pitch[(size_t)f + 1] >= 0.f &&
            std::fabs(a.pitch[(size_t)f - 1] - a.pitch[(size_t)f + 1]) < 1.f)
            a.pitch[(size_t)f] = 0.5f * (a.pitch[(size_t)f - 1] + a.pitch[(size_t)f + 1]);

    // 3. Découpage en notes
    auto addNote = [&](int f0, int f1) {   // trames [f0, f1)
        if (f1 <= f0) return;
        const double t0 = a.start + f0 * a.hop - a.hop * 0.5, t1 = a.start + (f1 - 1) * a.hop + a.hop * 0.5;
        if (t1 - t0 < kMinNote) return;
        std::vector<float> v;
        for (int k = f0; k < f1; ++k) if (a.pitch[(size_t)k] >= 0.f) v.push_back(a.pitch[(size_t)k]);
        if (v.empty()) return;
        Note nt;
        nt.t0 = t0; nt.t1 = t1;
        nt.pitch = MedianOf(v);
        nt.minP = *std::min_element(v.begin(), v.end());
        nt.maxP = *std::max_element(v.begin(), v.end());
        a.notes.push_back(nt);
    };
    int start = -1, devStart = -1, devCount = 0;
    std::vector<float> cur;
    for (int f = 0; f <= frames; ++f)
    {
        const bool voiced = f < frames && a.pitch[(size_t)f] >= 0.f;
        if (!voiced)
        {
            if (start >= 0) addNote(start, f);
            start = -1; devStart = -1; devCount = 0; cur.clear();
            continue;
        }
        const float p = a.pitch[(size_t)f];
        if (start < 0) { start = f; cur.assign(1, p); continue; }
        // Nouvelle attaque (même hauteur répétée) : le niveau remonte nettement après un creux récent ;
        // la coupure se fait au creux
        int onsetAt = -1;
        if (f - start > 6 && shortDb[(size_t)f] > shortDb[(size_t)f - 1])
        {
            int mi = f - 1;
            for (int k = std::max(start + 1, f - 6); k < f; ++k) if (shortDb[(size_t)k] < shortDb[(size_t)mi]) mi = k;
            if (shortDb[(size_t)f] - shortDb[(size_t)mi] > kOnsetDb && mi - start > 4) onsetAt = mi;
        }
        const bool onset = onsetAt >= 0;
        const float med = MedianOf(cur);
        if (std::fabs(p - med) > kSplitSt)
        {
            if (devStart < 0) devStart = f;
            if (++devCount >= kSplitFr)   // écart durable : la note change à devStart
            {
                addNote(start, devStart);
                start = devStart;
                cur.clear();
                for (int k = devStart; k <= f; ++k) cur.push_back(a.pitch[(size_t)k]);
                devStart = -1; devCount = 0;
                continue;
            }
        }
        else { devStart = -1; devCount = 0; }
        if (onset)
        {
            addNote(start, onsetAt);
            start = onsetAt;
            cur.clear();
            for (int k = onsetAt; k <= f; ++k) if (a.pitch[(size_t)k] >= 0.f) cur.push_back(a.pitch[(size_t)k]);
            devStart = -1; devCount = 0;
            continue;
        }
        cur.push_back(p);
        if (cur.size() > 40) cur.erase(cur.begin());   // médiane glissante (~0,5 s)
    }
    job->baseNotes = a.notes;
    job->samples.clear();
    job->samples.shrink_to_fit();
    job->progress = 1.f;
}

// Note construite sur les trames voisées de [t0, t1) (temps de la source)
bool BuildNote(const Analysis& a, double t0, double t1, Note* out)
{
    const int nf = (int)a.pitch.size();
    const int f0 = std::max(0, (int)std::ceil((t0 - a.start) / a.hop - 1e-9));
    const int f1 = std::min(nf, (int)std::ceil((t1 - a.start) / a.hop - 1e-9));
    std::vector<float> v;
    for (int k = f0; k < f1; ++k) if (a.pitch[(size_t)k] >= 0.f) v.push_back(a.pitch[(size_t)k]);
    if (v.empty()) return false;
    out->t0 = t0; out->t1 = t1;
    out->pitch = MedianOf(v);
    out->minP = *std::min_element(v.begin(), v.end());
    out->maxP = *std::max_element(v.begin(), v.end());
    return true;
}

void SyncCuts(Job& j, MediaItem_Take* take);   // plus bas (coupes de la prise)

} // namespace

State Request(MediaItem_Take* take)
{
    if (!take || TakeIsMIDI(take)) return State::None;
    PCM_source* src = GetMediaItemTake_Source(take);
    if (!src) return State::Failed;
    const std::string g = Guid(take), file = SourceFile(src);
    double t0 = 0.0, t1 = 0.0;
    SourceRange(take, &t0, &t1);
    {
        std::lock_guard<std::mutex> lk(g_mx);
        auto it = g_jobs.find(g);
        if (it != g_jobs.end())
        {
            const Job& j = *it->second;
            // Même source et même plage (à 1 ms près) : on garde l'analyse
            if (j.file == file && std::fabs(j.offs - t0) < 0.001 && std::fabs(j.len - (t1 - t0)) < 0.001)
                return (State)j.state.load();
            it->second->cancel = true;
        }
    }
    ReapWorkers();
    auto job = std::make_shared<Job>();
    job->file = file;
    job->offs = t0;
    job->len = t1 - t0;
    job->srcT0 = t0;
    job->source = src->Duplicate();   // la lecture (longue) se fait dans le thread, sur cette copie
    crash::Note("variaudio analyze %.1f s", t1 - t0);
    if (!job->source) { job->state = (int)State::Failed; }
    {
        std::lock_guard<std::mutex> lk(g_mx);
        g_jobs[g] = job;
    }
    if (job->state == (int)State::Failed) return State::Failed;
    g_threads.push_back(Worker{ job, std::thread([job, t0, t1] {
        if (!ReadSource(job->source, t0, t1, &job->samples, &job->cancel)) { job->state = (int)State::Failed; return; }
        Run(job);
        job->state = job->cancel ? (int)State::Failed : (int)State::Ready;
    }) });
    return State::Running;
}

float Progress(MediaItem_Take* take)
{
    std::lock_guard<std::mutex> lk(g_mx);
    auto it = g_jobs.find(Guid(take));
    return it == g_jobs.end() ? 0.f : it->second->progress.load();
}

std::shared_ptr<const Analysis> Get(MediaItem_Take* take)
{
    if (!take) return nullptr;
    std::lock_guard<std::mutex> lk(g_mx);
    auto it = g_jobs.find(Guid(take));
    if (it == g_jobs.end() || it->second->state != (int)State::Ready) return nullptr;
    SyncCuts(*it->second, take);   // analyse terminée : le thread n'y touche plus
    // L'analyse reste valable tant que l'appelant garde ce pointeur, même si elle est relancée entre-temps
    return std::shared_ptr<const Analysis>(it->second, &it->second->result);
}

void Reanalyze(MediaItem_Take* take)
{
    {
        std::lock_guard<std::mutex> lk(g_mx);
        auto it = g_jobs.find(Guid(take));
        if (it != g_jobs.end()) { it->second->cancel = true; g_jobs.erase(it); }
    }
    Request(take);
}

uint64_t EditSignature(MediaItem_Take* take);   // plus bas (réglages, sélection)

uint64_t Signature(MediaItem_Take* take)
{
    if (!take) return 0;
    uint64_t h = 1;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        auto it = g_jobs.find(Guid(take));
        if (it != g_jobs.end())
            h = ((uint64_t)it->second->state.load() << 8) ^ (uint64_t)(it->second->progress.load() * 50.f) ^
                (uint64_t)(uintptr_t)it->second.get();
    }
    return h ^ (EditSignature(take) * 0x9E3779B97F4A7C15ull);
}

void Shutdown()
{
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto& [g, j] : g_jobs) j->cancel = true;
    }
    for (Worker& w : g_threads)
    {
        if (w.th.joinable()) w.th.join();
        delete w.job->source;
        w.job->source = nullptr;
    }
    g_threads.clear();
    std::lock_guard<std::mutex> lk(g_mx);
    g_jobs.clear();
}

// Stretch markers de la prise (pos : temps de l'item, src : temps de la source), relus quand le projet
// change (les conversions sont appelées des milliers de fois par image)
namespace {
extern uint64_t g_editGen;   // compteur des réglages (défini plus bas)
struct WarpMap
{
    int psc = -1;
    double offs = 0.0, rate = 1.0;
    std::vector<std::pair<double, double>> m;   // (pos, src), triés par pos
};
std::unordered_map<MediaItem_Take*, WarpMap> g_warp;

const WarpMap& Warp(MediaItem_Take* take)
{
    WarpMap& w = g_warp[take];
    const int psc = GetProjectStateChangeCount(nullptr);
    if (w.psc == psc) return w;
    w.psc = psc;
    w.offs = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
    w.rate = std::max(1e-6, GetMediaItemTakeInfo_Value(take, "D_PLAYRATE"));
    w.m.clear();
    for (int i = 0, n = GetTakeNumStretchMarkers(take); i < n; ++i)
    {
        double pos = 0.0, src = 0.0;
        if (GetTakeStretchMarker(take, i, &pos, &src) >= 0) w.m.emplace_back(pos, src);
    }
    std::sort(w.m.begin(), w.m.end());
    return w;
}
} // namespace

double SourceToItem(MediaItem_Take* take, double ts)
{
    const WarpMap& w = Warp(take);
    if (w.m.empty()) return (ts - w.offs) / w.rate;
    // Hors des marqueurs : vitesse de la prise ; entre deux marqueurs : interpolation linéaire
    if (ts <= w.m.front().second) return w.m.front().first - (w.m.front().second - ts) / w.rate;
    if (ts >= w.m.back().second) return w.m.back().first + (ts - w.m.back().second) / w.rate;
    for (size_t i = 0; i + 1 < w.m.size(); ++i)
    {
        const auto& a = w.m[i];
        const auto& b = w.m[i + 1];
        if (ts <= b.second)
        {
            const double span = b.second - a.second;
            return span > 1e-9 ? a.first + (ts - a.second) / span * (b.first - a.first) : a.first;
        }
    }
    return (ts - w.offs) / w.rate;
}

double ItemToSource(MediaItem_Take* take, double t)
{
    const WarpMap& w = Warp(take);
    if (w.m.empty()) return w.offs + t * w.rate;
    if (t <= w.m.front().first) return w.m.front().second - (w.m.front().first - t) * w.rate;
    if (t >= w.m.back().first) return w.m.back().second + (t - w.m.back().first) * w.rate;
    for (size_t i = 0; i + 1 < w.m.size(); ++i)
    {
        const auto& a = w.m[i];
        const auto& b = w.m[i + 1];
        if (t <= b.first)
        {
            const double span = b.first - a.first;
            return span > 1e-9 ? a.second + (t - a.first) / span * (b.second - a.second) : a.second;
        }
    }
    return w.offs + t * w.rate;
}

int WarpMarkerCount(MediaItem_Take* take) { return take ? (int)Warp(take).m.size() : 0; }

bool WarpEdge(MediaItem_Take* take, double srcT, double newItemT, double leftSrc, double rightSrc)
{
    if (!take || !(leftSrc < srcT && srcT < rightSrc)) return false;
    // Marqueur à ce point de la source : existant (à 2 ms près) ou ajouté à sa place actuelle
    auto ensure = [&](double src) -> int {
        for (int i = 0, n = GetTakeNumStretchMarkers(take); i < n; ++i)
        {
            double pos = 0.0, s0 = 0.0;
            if (GetTakeStretchMarker(take, i, &pos, &s0) >= 0 && std::fabs(s0 - src) < 0.002) return i;
        }
        const double pos = SourceToItem(take, src);
        double sp = src;
        const int idx = SetTakeStretchMarker(take, -1, pos, &sp);
        g_warp.erase(take);
        return idx;
    };
    const double lPos = SourceToItem(take, leftSrc), rPos = SourceToItem(take, rightSrc);
    ensure(leftSrc);
    ensure(rightSrc);
    const int idx = ensure(srcT);
    if (idx < 0) return false;
    // Entre ses voisins, avec 10 ms de marge (REAPER borne aussi aux marqueurs voisins)
    const double t = std::clamp(newItemT, lPos + 0.01, rPos - 0.01);
    double sp = srcT;
    SetTakeStretchMarker(take, idx, t, &sp);
    g_warp.erase(take);
    ++g_editGen;
    return true;
}

void ResetWarp(MediaItem_Take* take)
{
    if (!take) return;
    const int n = GetTakeNumStretchMarkers(take);
    if (n > 0) DeleteTakeStretchMarkers(take, 0, &n);
    g_warp.erase(take);
    ++g_editGen;
}

void NoteLabel(float pitch, char* buf, int size, bool withCents)
{
    static const char* kNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int n = (int)std::lround(pitch);
    const int cents = (int)std::lround((pitch - n) * 100.f);
    const int pc = ((n % 12) + 12) % 12, oct = n / 12 - 2;   // Cubase : C3 = 60
    if (withCents) std::snprintf(buf, size, "%s%d %+d", kNames[pc], oct, cents);
    else           std::snprintf(buf, size, "%s%d", kNames[pc], oct);
}


// =============================================================================================
// Étape 2 : édition de la hauteur
// =============================================================================================
namespace {

const char* kScaleNames[] = { "Chromatic", "Major", "Natural Minor", "Harmonic Minor", "Melodic Minor", "Dorian",
                              "Mixolydian", "Major Pentatonic", "Minor Pentatonic", "Blues" };
const char* kRootNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
// Notes de chaque gamme (bits des demi-tons depuis la tonique)
constexpr int kScaleMask[] = {
    0xFFF,                                                     // chromatique
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 11),    // majeure
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 10),    // mineure naturelle
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 11),    // mineure harmonique
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 11),    // mineure mélodique
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 10),    // dorien
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 10),    // mixolydien
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 7) | (1 << 9),                           // pentatonique majeure
    (1 << 0) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 10),                          // pentatonique mineure
    (1 << 0) | (1 << 3) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 10),               // blues
};

struct TakeState
{
    std::vector<std::pair<double, Edit>> edits;   // début du segment (source, s) -> réglages
    Scale scale;
    std::vector<char> sel;
    std::vector<double> cuts;   // coupes manuelles (temps de la source, triées)
    uint64_t cutsGen = 1;
    bool bypass = false;        // toutes les corrections désactivées
    int  loadedState = -1;   // compteur d'état du projet au dernier chargement
    bool live = false;       // modifié en mémoire, pas encore écrit (Commit)
};
std::unordered_map<std::string, TakeState> g_state;
uint64_t g_editGen = 1;   // change à chaque réglage en mémoire (redessin de l'éditeur et de l'Inspector)
uint64_t g_cutsGen = 1;

std::string GetExt(MediaItem_Take* take, const char* key)
{
    return ext::Get(take, key);
}

void SetExt(MediaItem_Take* take, const char* key, const std::string& v)
{
    std::vector<char> b(v.begin(), v.end());
    b.push_back(0);
    GetSetMediaItemTakeInfo_String(take, key, b.data(), true);
}

TakeState& TS(MediaItem_Take* take)
{
    TakeState& st = g_state[Guid(take)];
    const int psc = GetProjectStateChangeCount(nullptr);
    if (!st.live && st.loadedState != psc)
    {
        st.loadedState = psc;
        st.edits.clear();
        const std::string e = GetExt(take, "P_EXT:rvf_vari");
        size_t pos = 0;
        while (pos < e.size())
        {
            size_t end = e.find(';', pos);
            if (end == std::string::npos) end = e.size();
            double t0 = 0.0;
            float sh = 0.f, q = 0.f, str = 0.f;
            int off = 0;
            float am = 1.f, gn = 0.f;   // champs 5 (off), 6 (amount), 7 (gain, dB) : absents des anciens projets
            if (std::sscanf(e.substr(pos, end - pos).c_str(), "%lf:%f:%f:%f:%d:%f:%f", &t0, &sh, &q, &str, &off, &am, &gn) >= 4)
            {
                Edit ed;
                ed.shift = sh; ed.quant = q; ed.straight = str; ed.off = off != 0; ed.amount = std::clamp(am, 0.f, 1.f);
                ed.gain = std::clamp(gn, -48.f, 12.f);
                st.edits.emplace_back(t0, ed);
            }
            pos = end + 1;
        }
        const std::string sc = GetExt(take, "P_EXT:rvf_vari_scale");
        int r = 0, t = 0, sn = 0, gd = 0;
        if (std::sscanf(sc.c_str(), "%d,%d,%d,%d", &r, &t, &sn, &gd) >= 2)
        {
            st.scale.root = std::clamp(r, 0, 11);
            st.scale.type = std::clamp(t, 0, (int)std::size(kScaleNames) - 1);
            st.scale.snap = sn != 0;
            st.scale.guides = gd != 0;
        }
        std::vector<double> cuts;
        const std::string cs = GetExt(take, "P_EXT:rvf_vari_cuts");
        for (size_t p = 0; p < cs.size();)
        {
            size_t end = cs.find(';', p);
            if (end == std::string::npos) end = cs.size();
            if (end > p) cuts.push_back(std::atof(cs.substr(p, end - p).c_str()));
            p = end + 1;
        }
        std::sort(cuts.begin(), cuts.end());
        if (cuts != st.cuts) { st.cuts = cuts; st.cutsGen = ++g_cutsGen; }
        st.bypass = GetExt(take, "P_EXT:rvf_vari_off") == "1";
    }
    return st;
}

// Décalage et correction par trame, sans tenir compte de la comparaison (rendu dans Commit)
float FullOffset(const Note& n, const Edit& e, const Scale& sc)   // sans le dosage (Amount)
{
    const float base = n.pitch + e.shift;
    const float target = SnapPitch(base, sc, sc.type != 0);   // Correct Pitch / Quantize Pitches : vers la gamme choisie
    return e.shift + e.quant * (target - base);
}

float RawOffset(const Note& n, const Edit& e, const Scale& sc) { return e.amount * FullOffset(n, e, sc); }

float RawFrame(float framePitch, const Note& n, const Edit& e, const Scale& sc)
{
    const float off = FullOffset(n, e, sc);
    if (framePitch < 0.f) return e.amount * off;
    return e.amount * (off + e.straight * (n.pitch - framePitch));
}

// Coupes manuelles appliquées aux notes détectées (au changement des coupes ou après une analyse)
void SyncCuts(Job& j, MediaItem_Take* take)
{
    const TakeState& st = TS(take);
    if (j.cutsGen == st.cutsGen) return;
    j.cutsGen = st.cutsGen;
    Analysis& a = j.result;
    a.notes.clear();
    for (const Note& n : j.baseNotes)
    {
        std::vector<double> b{ n.t0 };
        for (double c : st.cuts) if (c > n.t0 + 0.02 && c < n.t1 - 0.02) b.push_back(c);
        b.push_back(n.t1);
        if (b.size() == 2) { a.notes.push_back(n); continue; }
        for (size_t i = 0; i + 1 < b.size(); ++i)
        {
            Note part;
            if (BuildNote(a, b[i], b[i + 1], &part)) a.notes.push_back(part);
        }
    }
}

// Enveloppe active / inactive (ligne ACT de son état) : la comparaison garde les points
void SetEnvelopeActive(TrackEnvelope* env, bool on)
{
    std::vector<char> buf(1 << 22);
    if (!GetEnvelopeStateChunk(env, buf.data(), (int)buf.size(), false)) return;
    std::string ch = buf.data();
    const size_t p = ch.find("\nACT ");
    if (p == std::string::npos || p + 5 >= ch.size()) return;
    const char want = on ? '1' : '0';
    if (ch[p + 5] == want) return;
    ch[p + 5] = want;
    SetEnvelopeStateChunk(env, ch.c_str(), false);
}

int FindEdit(const TakeState& st, double t0)
{
    for (int i = 0; i < (int)st.edits.size(); ++i)
        if (std::fabs(st.edits[(size_t)i].first - t0) < 0.03) return i;
    return -1;
}

// Commande « Take: Toggle take pitch envelope » (41612)
int PitchEnvCommand()
{
    static int id = -1;
    // Identifiant numérique connu, confirmé par son nom anglais (actions::Known : pack de langue)
    if (id < 0) id = actions::Known(41612, "Take: Toggle take pitch envelope");
    return id;
}

TrackEnvelope* PitchEnvelope(MediaItem_Take* take, bool create)
{
    TrackEnvelope* env = GetTakeEnvelopeByName(take, "Pitch");
    if (env || !create) return env;
    const int cmd = PitchEnvCommand();
    if (!cmd) return nullptr;
    MediaItem* item = GetMediaItemTake_Item(take);
    // La commande agit sur la prise active des items sélectionnés : on sélectionne l'item seul,
    // puis on rétablit la sélection
    std::vector<MediaItem*> sel;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) sel.push_back(GetSelectedMediaItem(nullptr, i));
    MediaItem_Take* prevActive = GetActiveTake(item);
    SetActiveTake(take);
    SelectAllMediaItems(nullptr, false);
    SetMediaItemSelected(item, true);
    Main_OnCommand(cmd, 0);
    SelectAllMediaItems(nullptr, false);
    for (MediaItem* it : sel) if (ValidatePtr2(nullptr, it, "MediaItem*")) SetMediaItemSelected(it, true);
    if (prevActive && prevActive != take) SetActiveTake(prevActive);
    return GetTakeEnvelopeByName(take, "Pitch");
}

// Commande « Take: Toggle take volume envelope » (40693)
int VolumeEnvCommand()
{
    static int id = -1;
    if (id < 0) id = actions::Known(40693, "Take: Toggle take volume envelope");
    return id;
}

// Enveloppe de volume de la prise (gain des segments), créée comme celle de hauteur
TrackEnvelope* VolumeEnvelope(MediaItem_Take* take, bool create)
{
    TrackEnvelope* env = GetTakeEnvelopeByName(take, "Volume");
    if (env || !create) return env;
    const int cmd = VolumeEnvCommand();
    if (!cmd) return nullptr;
    MediaItem* item = GetMediaItemTake_Item(take);
    std::vector<MediaItem*> sel;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) sel.push_back(GetSelectedMediaItem(nullptr, i));
    MediaItem_Take* prevActive = GetActiveTake(item);
    SetActiveTake(take);
    SelectAllMediaItems(nullptr, false);
    SetMediaItemSelected(item, true);
    Main_OnCommand(cmd, 0);
    SelectAllMediaItems(nullptr, false);
    for (MediaItem* it : sel) if (ValidatePtr2(nullptr, it, "MediaItem*")) SetMediaItemSelected(it, true);
    if (prevActive && prevActive != take) SetActiveTake(prevActive);
    return GetTakeEnvelopeByName(take, "Volume");
}

// Algorithme élastique Soloist (voix / instrument monophonique), sous-mode 0
int SoloistMode()
{
    for (int m = 0; m < 64; ++m)
    {
        const char* nm = nullptr;
        if (!EnumPitchShiftModes(m, &nm)) break;
        if (nm && std::strstr(nm, "Soloist")) return m << 16;
    }
    return -1;
}

} // namespace

const char* const* ScaleNames(int* count) { *count = (int)std::size(kScaleNames); return kScaleNames; }
const char* const* RootNames(int* count)  { *count = (int)std::size(kRootNames); return kRootNames; }

Scale GetScale(MediaItem_Take* take) { return take ? TS(take).scale : Scale{}; }
void  SetScale(MediaItem_Take* take, const Scale& sc) { TakeState& st = TS(take); st.scale = sc; st.live = true; ++g_editGen; }

bool InScale(int note, const Scale& sc)
{
    const int k = (((note - sc.root) % 12) + 12) % 12;
    return (kScaleMask[std::clamp(sc.type, 0, (int)std::size(kScaleMask) - 1)] >> k) & 1;
}

float SnapPitch(float p, const Scale& sc, bool useScale)
{
    const int n = (int)std::lround(p);
    if (!useScale || sc.type == 0) return (float)n;
    for (int d = 0; d <= 6; ++d)
    {
        // le plus proche d'abord, en départageant selon le côté où se trouve p
        const int a = (p >= n) ? n + d : n - d, b = (p >= n) ? n - d : n + d;
        if (InScale(a, sc)) return (float)a;
        if (InScale(b, sc)) return (float)b;
    }
    return (float)n;
}

Edit GetEdit(MediaItem_Take* take, const Note& n)
{
    const TakeState& st = TS(take);
    const int i = FindEdit(st, n.t0);
    return i >= 0 ? st.edits[(size_t)i].second : Edit{};
}

void SetEdit(MediaItem_Take* take, const Note& n, const Edit& e)
{
    TakeState& st = TS(take);
    const int i = FindEdit(st, n.t0);
    if (i >= 0) st.edits[(size_t)i].second = e;
    else st.edits.emplace_back(n.t0, e);
    st.live = true;
    ++g_editGen;
}

// Affichage : un segment désactivé (ou toute la prise en comparaison) est à sa hauteur d'origine
float NoteOffset(MediaItem_Take* take, const Note& n, const Edit& e, const Scale& sc)
{
    if (e.off || TS(take).bypass) return 0.f;
    return RawOffset(n, e, sc);
}

float FrameCorrection(float framePitch, MediaItem_Take* take, const Note& n, const Edit& e, const Scale& sc)
{
    if (e.off || TS(take).bypass) return 0.f;
    return RawFrame(framePitch, n, e, sc);
}

bool Bypassed(MediaItem_Take* take) { return take && TS(take).bypass; }

void SetBypassed(MediaItem_Take* take, bool on)
{
    TakeState& st = TS(take);
    if (st.bypass == on) return;
    st.bypass = on;
    st.live = true;
    ++g_editGen;
}

void ToggleSelectedOff(MediaItem_Take* take)
{
    const std::shared_ptr<const Analysis> a = Get(take);
    if (!a) return;
    const std::vector<char>& sel = Selection(take);
    // Un segment sélectionné actif : on désactive tout ; sinon on réactive tout
    bool anyOn = false;
    for (size_t k = 0; k < a->notes.size(); ++k)
        if (k < sel.size() && sel[k] && !GetEdit(take, a->notes[k]).off) anyOn = true;
    for (size_t k = 0; k < a->notes.size(); ++k)
        if (k < sel.size() && sel[k])
        {
            Edit e = GetEdit(take, a->notes[k]);
            e.off = anyOn;
            SetEdit(take, a->notes[k], e);
        }
}

const std::vector<double>& Cuts(MediaItem_Take* take) { return TS(take).cuts; }

bool AddCut(MediaItem_Take* take, double srcT)
{
    const std::shared_ptr<const Analysis> a = Get(take);
    if (!a) return false;
    // Segment coupé : chaque partie garde au moins 50 ms
    const Note* host = nullptr;
    for (const Note& n : a->notes) if (srcT > n.t0 + kMinNote && srcT < n.t1 - kMinNote) host = &n;
    if (!host) return false;
    const Edit e = GetEdit(take, *host);
    TakeState& st = TS(take);
    st.cuts.insert(std::upper_bound(st.cuts.begin(), st.cuts.end(), srcT), srcT);
    st.cutsGen = ++g_cutsGen;
    if (e.Stored())   // la seconde partie reprend les réglages
    {
        Note part = *host;
        part.t0 = srcT;
        SetEdit(take, part, e);
    }
    st.live = true;
    ++g_editGen;
    return true;
}

bool RemoveCut(MediaItem_Take* take, double srcT, double tol)
{
    TakeState& st = TS(take);
    int best = -1;
    for (int i = 0; i < (int)st.cuts.size(); ++i)
        if (std::fabs(st.cuts[(size_t)i] - srcT) <= tol && (best < 0 || std::fabs(st.cuts[(size_t)i] - srcT) < std::fabs(st.cuts[(size_t)best] - srcT)))
            best = i;
    if (best < 0) return false;
    const double c = st.cuts[(size_t)best];
    st.cuts.erase(st.cuts.begin() + best);
    st.cutsGen = ++g_cutsGen;
    // Réglages de la seconde partie : ils n'ont plus de segment
    if (const int i = FindEdit(st, c); i >= 0) st.edits.erase(st.edits.begin() + i);
    st.live = true;
    ++g_editGen;
    return true;
}

bool MoveCut(MediaItem_Take* take, double fromSrc, double toSrc)
{
    TakeState& st = TS(take);
    int idx = -1;
    for (int i = 0; i < (int)st.cuts.size(); ++i) if (std::fabs(st.cuts[(size_t)i] - fromSrc) < 1e-6) idx = i;
    if (idx < 0) return false;
    // Bornes : la coupe reste entre ses voisines (coupes ou bords du segment), 50 ms de chaque côté
    const double lo = idx > 0 ? st.cuts[(size_t)idx - 1] : -1e9, hi = idx + 1 < (int)st.cuts.size() ? st.cuts[(size_t)idx + 1] : 1e9;
    double segLo = lo, segHi = hi;
    if (const std::shared_ptr<const Analysis> a = Get(take))
        for (const Note& n : a->notes)
        {
            if (std::fabs(n.t0 - fromSrc) < 1e-6) segHi = std::min(segHi, n.t1);   // partie droite
            if (std::fabs(n.t1 - fromSrc) < 1e-6) segLo = std::max(segLo, n.t0);   // partie gauche
        }
    if (toSrc <= segLo + kMinNote || toSrc >= segHi - kMinNote) return false;
    // La partie droite garde ses réglages : ils suivent son nouveau début
    if (const int i = FindEdit(st, fromSrc); i >= 0) st.edits[(size_t)i].first = toSrc;
    st.cuts[(size_t)idx] = toSrc;
    st.cutsGen = ++g_cutsGen;
    st.live = true;
    ++g_editGen;
    return true;
}

int NoteAtFrame(const Analysis& a, int frame)
{
    const double t = a.start + frame * a.hop;
    // Segments triés par début : recherche dichotomique
    int lo = 0, hi = (int)a.notes.size() - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        const Note& n = a.notes[(size_t)mid];
        if (t < n.t0) hi = mid - 1;
        else if (t > n.t1) lo = mid + 1;
        else return mid;
    }
    return -1;
}

std::vector<char>& Selection(MediaItem_Take* take)
{
    TakeState& st = TS(take);
    if (const std::shared_ptr<const Analysis> a = Get(take); a && st.sel.size() != a->notes.size()) st.sel.assign(a->notes.size(), 0);
    return st.sel;
}

uint64_t EditSignature(MediaItem_Take* take)
{
    const TakeState& st = TS(take);
    uint64_t h = g_editGen;
    for (size_t k = 0; k < st.sel.size(); ++k) if (st.sel[k]) h = (h ^ (k + 1)) * 1099511628211ull;
    return h;
}

bool HasEdits(MediaItem_Take* take)
{
    for (const auto& [t, e] : TS(take).edits) if (!e.Empty()) return true;
    return false;
}

bool HasActiveEdits(MediaItem_Take* take)
{
    for (const auto& [t, e] : TS(take).edits) if (e.Active()) return true;
    return false;
}

void ResetEdits(MediaItem_Take* take, bool selectedOnly)
{
    TakeState& st = TS(take);
    const std::shared_ptr<const Analysis> a = Get(take);
    ++g_editGen;
    if (!selectedOnly || !a) { st.edits.clear(); st.live = true; return; }
    const std::vector<char>& sel = Selection(take);
    for (size_t k = 0; k < a->notes.size(); ++k)
        if (k < sel.size() && sel[k])
            if (const int i = FindEdit(st, a->notes[k].t0); i >= 0) st.edits[(size_t)i].second = Edit{};
    st.live = true;
}

void Commit(MediaItem_Take* take, const char* undoDesc)
{
    if (!take || !ValidatePtr2(nullptr, take, "MediaItem_Take*")) return;
    const std::shared_ptr<const Analysis> a = Get(take);
    TakeState& st = TS(take);
    crash::Note("variaudio commit");
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);

    // Réglages dans la prise
    std::string e;
    char tmp[96];
    for (const auto& [t0, ed] : st.edits)
    {
        if (!ed.Stored()) continue;
        std::snprintf(tmp, sizeof(tmp), "%.4f:%.4f:%.3f:%.3f:%d:%.3f:%.2f;", t0, ed.shift, ed.quant, ed.straight, ed.off ? 1 : 0, ed.amount, ed.gain);
        e += tmp;
    }
    SetExt(take, "P_EXT:rvf_vari", e);
    std::string cs;
    for (double c : st.cuts) { std::snprintf(tmp, sizeof(tmp), "%.4f;", c); cs += tmp; }
    SetExt(take, "P_EXT:rvf_vari_cuts", cs);
    SetExt(take, "P_EXT:rvf_vari_off", st.bypass ? "1" : "");
    std::snprintf(tmp, sizeof(tmp), "%d,%d,%d,%d", st.scale.root, st.scale.type, st.scale.snap ? 1 : 0, st.scale.guides ? 1 : 0);
    SetExt(take, "P_EXT:rvf_vari_scale", tmp);

    // Enveloppe de hauteur
    const bool any = HasActiveEdits(take);
    if (a && (any || PitchEnvelope(take, false)))
        if (TrackEnvelope* env = PitchEnvelope(take, any))
        {
            MediaItem* item = GetMediaItemTake_Item(take);
            const double ilen = GetMediaItemInfo_Value(item, "D_LENGTH");
            DeleteEnvelopePointRange(env, -1.0, ilen + 10.0);
            constexpr double kRamp = 0.008;   // passage de 0 à la correction autour d'un segment
            const Scale& sc = st.scale;
            double lastT = -1.0;              // fin du dernier segment corrigé (temps de l'item)
            const int nn = (int)a->notes.size();
            auto edited = [&](int k) { return k >= 0 && k < nn && GetEdit(take, a->notes[(size_t)k]).Active(); };
            bool noSort = true;   // tri une seule fois à la fin
            auto add = [&](double t, double v) {
                if (t < 0.0 || t > ilen) return;
                InsertEnvelopePoint(env, t, v, 0, 0.0, false, &noSort);
            };
            for (int k = 0; k < nn; ++k)
            {
                const Note& n = a->notes[(size_t)k];
                const Edit ed = GetEdit(take, n);
                if (!ed.Active()) continue;
                const double nt0 = SourceToItem(take, n.t0), nt1 = SourceToItem(take, n.t1);
                if (nt1 < 0.0 || nt0 > ilen) continue;
                // Retour à 0 avant le segment, sauf s'il suit de près un autre segment corrigé
                if (!(edited(k - 1) && nt0 - lastT < 2.0 * kRamp)) add(std::max(lastT + 0.001, nt0 - kRamp), 0.0);
                if (ed.straight <= 0.f)
                {
                    const float v = RawOffset(n, ed, sc);
                    add(nt0, v);
                    add(nt1, v);
                }
                else
                {
                    // Courbe aplatie : un point toutes les deux trames
                    const int f0 = std::max(0, (int)std::ceil((n.t0 - a->start) / a->hop));
                    const int f1 = std::min((int)a->pitch.size() - 1, (int)std::floor((n.t1 - a->start) / a->hop));
                    add(nt0, RawFrame(f0 < (int)a->pitch.size() ? a->pitch[(size_t)f0] : -1.f, n, ed, sc));
                    for (int f = f0; f <= f1; f += 2)
                        add(SourceToItem(take, a->start + f * a->hop), RawFrame(a->pitch[(size_t)f], n, ed, sc));
                    add(nt1, RawFrame(f1 >= 0 ? a->pitch[(size_t)f1] : -1.f, n, ed, sc));
                }
                lastT = nt1;
                const double next = k + 1 < nn ? SourceToItem(take, a->notes[(size_t)k + 1].t0) : 1e9;
                if (!(edited(k + 1) && next - nt1 < 2.0 * kRamp)) add(nt1 + kRamp, 0.0);
            }
            Envelope_SortPoints(env);
            SetEnvelopeActive(env, !st.bypass);   // comparaison : enveloppe inactive, points gardés
        }
    // Volume des segments (étape 3) : enveloppe de volume de la prise, écrite seulement si elle est à nous
    // (P_EXT:rvf_vari_vol) ou n'a pas encore de points : une enveloppe dessinée à la main n'est pas écrasée
    {
        bool anyGain = false;
        if (a) for (const Note& n : a->notes) { const Edit ed = GetEdit(take, n); if (ed.HasGain() && !ed.off) anyGain = true; }
        TrackEnvelope* env = VolumeEnvelope(take, false);
        const bool mine = GetExt(take, "P_EXT:rvf_vari_vol") == "1";
        if (a && (anyGain || (env && mine)) && (mine || !env || CountEnvelopePoints(env) == 0))
            if ((env = VolumeEnvelope(take, anyGain)) != nullptr)
            {
                MediaItem* item = GetMediaItemTake_Item(take);
                const double ilen = GetMediaItemInfo_Value(item, "D_LENGTH");
                DeleteEnvelopePointRange(env, -1.0, ilen + 10.0);
                const int mode = GetEnvelopeScalingMode(env);
                auto val = [&](double db) { return ScaleToEnvelopeMode(mode, std::pow(10.0, db / 20.0)); };
                constexpr double kRamp = 0.008;
                bool noSort = true;
                auto add = [&](double t, double db) {
                    if (t < 0.0 || t > ilen) return;
                    InsertEnvelopePoint(env, t, val(db), 0, 0.0, false, &noSort);
                };
                add(0.0, 0.0);
                for (const Note& n : a->notes)
                {
                    const Edit ed = GetEdit(take, n);
                    if (!ed.HasGain() || ed.off || st.bypass) continue;
                    const double nt0 = SourceToItem(take, n.t0), nt1 = SourceToItem(take, n.t1);
                    if (nt1 < 0.0 || nt0 > ilen) continue;
                    add(nt0 - kRamp, 0.0);
                    add(nt0, ed.gain);
                    add(nt1, ed.gain);
                    add(nt1 + kRamp, 0.0);
                }
                Envelope_SortPoints(env);
                SetExt(take, "P_EXT:rvf_vari_vol", anyGain ? "1" : "");
            }
    }

    // Algorithme : élastique Soloist (fait pour la voix), si la prise n'en a pas déjà un de ce type
    if (any)
    {
        const int pm = (int)GetMediaItemTakeInfo_Value(take, "I_PITCHMODE");
        const int solo = SoloistMode();
        if (solo >= 0 && (pm < 0 || (pm >> 16) != (solo >> 16))) SetMediaItemTakeInfo_Value(take, "I_PITCHMODE", solo);
    }
    st.live = false;
    st.loadedState = -1;
    PreventUIRefresh(-1);
    UpdateArrange();
    Undo_EndBlock2(nullptr, undoDesc ? undoDesc : "rvfCubaseLayout: PitchLab", -1);
}

int PitchEnvRange()
{
    int sz = 0;
    if (const int* v = (const int*)get_config_var("pitchenvrange", &sz); v && sz == (int)sizeof(int)) return *v & 0xFF;
    return -1;
}

void SetPitchEnvRange(int semitones)
{
    int sz = 0;
    if (int* v = (int*)get_config_var("pitchenvrange", &sz); v && sz == (int)sizeof(int))
        *v = (*v & ~0xFF) | std::clamp(semitones, 1, 255);
}

void ExtractMidi(MediaItem_Take* take)
{
    const std::shared_ptr<const Analysis> a = Get(take);
    if (!a || a->notes.empty()) return;
    MediaItem* item = GetMediaItemTake_Item(take);
    MediaTrack* tr = GetMediaItem_Track(item);
    if (!tr) return;
    const double ipos = GetMediaItemInfo_Value(item, "D_POSITION"), ilen = GetMediaItemInfo_Value(item, "D_LENGTH");
    const Scale sc = GetScale(take);
    Undo_BeginBlock2(nullptr);
    PreventUIRefresh(1);
    const int idx = (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER");   // juste sous la piste
    InsertTrackAtIndex(idx, true);
    MediaTrack* nt = GetTrack(nullptr, idx);
    if (nt)
    {
        char name[300] = {}, base[256] = {};
        GetTrackName(tr, base, sizeof(base));
        std::snprintf(name, sizeof(name), "%s MIDI", base);
        GetSetMediaTrackInfo_String(nt, "P_NAME", name, true);
        if (MediaItem* mi = CreateNewMIDIItemInProj(nt, ipos, ipos + ilen, nullptr))
            if (MediaItem_Take* mt = GetActiveTake(mi))
            {
                for (const Note& n : a->notes)
                {
                    const double t0 = std::max(0.0, SourceToItem(take, n.t0)), t1 = std::min(ilen, SourceToItem(take, n.t1));
                    if (t1 <= t0) continue;
                    const int pitch = std::clamp((int)std::lround(n.pitch + NoteOffset(take, n, GetEdit(take, n), sc)), 0, 127);
                    const double p0 = MIDI_GetPPQPosFromProjTime(mt, ipos + t0), p1 = MIDI_GetPPQPosFromProjTime(mt, ipos + t1);
                    MIDI_InsertNote(mt, false, false, p0, p1, 0, pitch, 100, nullptr);
                }
                MIDI_Sort(mt);
            }
    }
    PreventUIRefresh(-1);
    TrackList_AdjustWindows(false);
    UpdateArrange();
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: PitchLab extract MIDI", -1);
}

int CorrectionState(MediaItem_Take* take)
{
    if (!take) return 0;
    // Geste en cours (réglages en mémoire, pas encore écrits) : l'état de l'éditeur
    if (const auto it = g_state.find(Guid(take)); it != g_state.end() && it->second.live)
        return HasActiveEdits(take) ? (it->second.bypass ? 2 : 1) : 0;
    struct Cached { int psc = -1, state = 0; };
    static std::unordered_map<MediaItem_Take*, Cached> cache;
    const int psc = GetProjectStateChangeCount(nullptr);
    Cached& c = cache[take];
    if (c.psc == psc) return c.state;
    c.psc = psc;
    // Une entrée active (réglage non nul, pas désactivée, Amount > 0) suffit
    c.state = 0;
    const std::string e = GetExt(take, "P_EXT:rvf_vari");
    for (size_t pos = 0; pos < e.size() && !c.state;)
    {
        size_t end = e.find(';', pos);
        if (end == std::string::npos) end = e.size();
        double t0 = 0.0;
        float sh = 0.f, q = 0.f, str = 0.f, am = 1.f;
        int off = 0;
        if (std::sscanf(e.substr(pos, end - pos).c_str(), "%lf:%f:%f:%f:%d:%f", &t0, &sh, &q, &str, &off, &am) >= 4 &&
            (sh != 0.f || q != 0.f || str != 0.f) && !off && am > 0.f)
            c.state = 1;
        pos = end + 1;
    }
    if (c.state && GetExt(take, "P_EXT:rvf_vari_off") == "1") c.state = 2;
    return c.state;
}

} // namespace rvf::vari
