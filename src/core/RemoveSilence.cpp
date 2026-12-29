#include "core/RemoveSilence.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rvf::rmsil {

namespace {
constexpr const char* kSection = "rvfStudio";        // ancien nom gardé (compatibilité)
constexpr const char* kKey     = "remove_silence";
constexpr int         kSr      = 48000;              // fréquence de lecture de l'accessor (analyse)
constexpr float       kFloorDb = -150.f;
} // namespace

Settings Defaults() { return Settings{}; }

Settings Load()
{
    Settings s;
    const char* v = GetExtState(kSection, kKey);
    if (!v || !*v) return s;
    double a[6] = {};
    if (std::sscanf(v, "%lf;%lf;%lf;%lf;%lf;%lf", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]) == 6)
    {
        s.thresholdDb  = std::clamp(a[0], -120.0, 0.0);
        s.minSilenceMs = std::clamp(a[1], 0.0, 60000.0);
        s.minSoundMs   = std::clamp(a[2], 0.0, 60000.0);
        s.preRollMs    = std::clamp(a[3], 0.0, 10000.0);
        s.postRollMs   = std::clamp(a[4], 0.0, 10000.0);
        s.fadeMs       = std::clamp(a[5], 0.0, 1000.0);
    }
    return s;
}

void Save(const Settings& s)
{
    char v[160];
    std::snprintf(v, sizeof(v), "%.2f;%.1f;%.1f;%.1f;%.1f;%.1f", s.thresholdDb, s.minSilenceMs, s.minSoundMs,
                  s.preRollMs, s.postRollMs, s.fadeMs);
    SetExtState(kSection, kKey, v, true);
}

std::vector<float> Envelope(MediaItem_Take* take, double itemLength)
{
    std::vector<float> env;
    if (!take || TakeIsMIDI(take) || itemLength <= 0.0) return env;
    PCM_source* src = GetMediaItemTake_Source(take);
    const int nch = src ? std::clamp(GetMediaSourceNumChannels(src), 1, 64) : 0;
    if (nch < 1) return env;
    AudioAccessor* acc = CreateTakeAudioAccessor(take);
    if (!acc) return env;
    const double t0 = GetAudioAccessorStartTime(acc);   // début de l'item dans le temps de l'accessor

    const int hop = (int)std::lround(kHopSec * kSr);   // échantillons par valeur
    const int frames = (int)std::ceil(itemLength / kHopSec);
    constexpr int kBlockFrames = 256;                  // valeurs lues par appel
    std::vector<double> buf((size_t)hop * kBlockFrames * (size_t)nch);
    env.reserve((size_t)frames);
    for (int f0 = 0; f0 < frames; f0 += kBlockFrames)
    {
        const int nf = std::min(kBlockFrames, frames - f0);
        std::fill(buf.begin(), buf.end(), 0.0);
        if (GetAudioAccessorSamples(acc, kSr, nch, t0 + f0 * kHopSec, hop * nf, buf.data()) < 0) break;
        for (int f = 0; f < nf; ++f)
        {
            // RMS du canal le plus fort : un son sur un seul canal n'est pas un silence
            double best = 0.0;
            for (int c = 0; c < nch; ++c)
            {
                double e = 0.0;
                for (int k = 0; k < hop; ++k)
                {
                    const double x = buf[((size_t)f * hop + k) * nch + c];
                    e += x * x;
                }
                best = std::max(best, e / hop);
            }
            env.push_back(best > 0.0 ? std::max(kFloorDb, (float)(10.0 * std::log10(best))) : kFloorDb);
        }
    }
    DestroyAudioAccessor(acc);
    return env;
}

std::vector<std::pair<double, double>> Regions(const std::vector<float>& env, double itemLength, const Settings& s)
{
    std::vector<std::pair<double, double>> out;
    const int n = (int)env.size();
    if (n == 0) return out;

    // 1. Trames au-dessus du seuil, regroupées en sons [a, b) (indices de trames)
    std::vector<std::pair<int, int>> runs;
    for (int i = 0; i < n;)
    {
        if (env[(size_t)i] < (float)s.thresholdDb) { ++i; continue; }
        int j = i;
        while (j < n && env[(size_t)j] >= (float)s.thresholdDb) ++j;
        runs.push_back({ i, j });
        i = j;
    }
    // 2. Silences trop courts : les sons voisins sont réunis
    const int minSil = (int)std::lround(s.minSilenceMs / 1000.0 / kHopSec);
    std::vector<std::pair<int, int>> merged;
    for (const auto& r : runs)
    {
        if (!merged.empty() && r.first - merged.back().second < minSil) merged.back().second = r.second;
        else merged.push_back(r);
    }
    // 3. Sons trop courts : ignorés (clics, bruits)
    const int minSnd = (int)std::lround(s.minSoundMs / 1000.0 / kHopSec);
    // 4. Pre / post-roll, en secondes, bornés à l'item ; les zones qui se chevauchent sont réunies
    for (const auto& r : merged)
    {
        if (r.second - r.first < std::max(1, minSnd)) continue;
        const double a = std::max(0.0, r.first * kHopSec - s.preRollMs / 1000.0);
        const double b = std::min(itemLength, r.second * kHopSec + s.postRollMs / 1000.0);
        if (b <= a) continue;
        if (!out.empty() && a <= out.back().second) out.back().second = std::max(out.back().second, b);
        else out.push_back({ a, b });
    }
    return out;
}

int Apply(const Settings& s)
{
    // Liste figée avant de couper (les coupes changent la sélection)
    std::vector<MediaItem*> items;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) items.push_back(GetSelectedMediaItem(nullptr, i));

    int done = 0;
    bool began = false;
    constexpr double kEps = 1e-4;
    const double fade = s.fadeMs / 1000.0;
    for (MediaItem* item : items)
    {
        MediaItem_Take* take = GetActiveTake(item);
        if (!take || TakeIsMIDI(take)) continue;
        const double pos = GetMediaItemInfo_Value(item, "D_POSITION");
        const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
        const std::vector<float> env = Envelope(take, len);
        if (env.empty()) continue;
        const std::vector<std::pair<double, double>> keep = Regions(env, len, s);
        // Rien à enlever : l'item reste tel quel
        if (keep.size() == 1 && keep[0].first <= kEps && keep[0].second >= len - kEps) continue;

        if (!began) { Undo_BeginBlock2(nullptr); began = true; }
        MediaTrack* tr = GetMediaItem_Track(item);
        ++done;
        if (keep.empty()) { DeleteTrackMediaItem(tr, item); continue; }   // l'item n'est que silence

        // Points de coupe (temps projet), de droite à gauche : l'item d'origine reste la partie gauche
        std::vector<double> cuts;
        for (const auto& k : keep)
        {
            if (k.first > kEps) cuts.push_back(pos + k.first);
            if (k.second < len - kEps) cuts.push_back(pos + k.second);
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double a, double b) { return std::fabs(a - b) < kEps; }), cuts.end());

        std::vector<MediaItem*> pieces;   // de droite à gauche
        MediaItem* left = item;
        for (auto it = cuts.rbegin(); it != cuts.rend(); ++it)
            if (MediaItem* right = SplitMediaItem(left, *it)) pieces.push_back(right);
        pieces.push_back(left);

        for (MediaItem* p : pieces)
        {
            const double ps = GetMediaItemInfo_Value(p, "D_POSITION"), pl = GetMediaItemInfo_Value(p, "D_LENGTH");
            const double mid = ps - pos + pl * 0.5;
            const bool kept = std::any_of(keep.begin(), keep.end(), [mid](const auto& k) { return mid > k.first && mid < k.second; });
            if (!kept) { DeleteTrackMediaItem(tr, p); continue; }
            // Fondus courts aux coupes seulement (les bords d'origine gardent les leurs)
            const double f = std::min(fade, pl * 0.5);
            if (ps > pos + kEps) SetMediaItemInfo_Value(p, "D_FADEINLEN", f);
            if (ps + pl < pos + len - kEps) SetMediaItemInfo_Value(p, "D_FADEOUTLEN", f);
            SetMediaItemSelected(p, true);
        }
    }
    if (began)
    {
        UpdateArrange();
        Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove silence", 4 /* items */);
    }
    return done;
}

int ApplyWithSaved() { return Apply(Load()); }

} // namespace rvf::rmsil
