#pragma once
// Cache des pics de forme d'onde par prise (GetMediaItemTake_Peaks), à la résolution de
// l'affichage : un pic par pixel. Recalculé seulement au changement de zoom ou de zone visible.
#include "core/ReaperApi.h"
#include <unordered_map>
#include <vector>

namespace rvf {

class PeaksCache
{
public:
    struct Peaks
    {
        double start = 0.0;          // temps projet du premier pic
        double pps = 0.0;            // pics par seconde (= pixels par seconde)
        int    count = 0;            // nombre de pics par canal
        int    channels = 0;
        int    stride = 0;           // taille demandée : le bloc des min commence à stride * channels
        double itemPos = 0.0;        // position de l'item au calcul : l'item déplacé, les pics le suivent
        double offs = 0.0, rate = 1.0;   // début dans la source et vitesse de la prise au calcul
        PCM_source* src = nullptr;   // source au calcul : une prise recréée à la même adresse (ou dont la
                                     // source a changé) n'hérite pas de l'ancienne forme d'onde
        double vol = 1.0;            // volume item x prise au moment du calcul : REAPER l'inclut déjà
                                     // dans les pics ; le dessin applique seulement le rapport vol actuel / vol
        std::vector<double> buf;     // [max (stride * channels)] puis [min (stride * channels)]
        double Max(int i, int ch) const { return buf[(size_t)i * channels + ch]; }
        double Min(int i, int ch) const { return buf[(size_t)(stride + i) * channels + ch]; }
    };

    // Début de frame : nombre de calculs autorisés ; une fois par seconde, oubli des prises non
    // dessinées depuis 10 s (prises supprimées, hors de la vue : la mémoire ne grossit plus sans fin)
    void BeginFrame(double now)
    {
        m_budget = 6;
        // Prises récentes encore dessinées : leurs crêtes sont peut-être en cours de calcul par REAPER
        m_young = false;
        for (const auto& kv : m_cache)
            if (now - kv.second.firstSeen < kYoungSec && now - kv.second.lastUsed < 1.0) { m_young = true; break; }
        if (now - m_lastPrune < 1.0) return;
        m_lastPrune = now;
        for (auto it = m_cache.begin(); it != m_cache.end();)
            if (now - it->second.lastUsed > 10.0) it = m_cache.erase(it);
            else ++it;
    }
    void Clear() { m_cache.clear(); }
    // Une prise apparue il y a moins de kYoungSec est affichée : la vue doit se redessiner chaque seconde
    // pour relire sa forme d'onde (crêtes que REAPER construit en arrière-plan après un import, un
    // enregistrement, une séparation de stems)
    bool HasYoung() const { return m_young; }

    // Zoom au niveau de l'échantillon (moins de 2 échantillons par pixel) : les pics de REAPER ne
    // donnent plus min / max d'un bloc mais un seul point, parfois accompagné d'un 0 ; on dessine
    // alors l'onde comme une courbe passant par les échantillons (comme Cubase).
    static bool SampleLevel(MediaItem_Take* take, double pps);
    // Valeur du point quand SampleLevel : celle des deux (max / min) qui est la plus loin de 0
    static double PointValue(const Peaks& p, int i, int ch)
    { const double a = p.Max(i, ch), b = p.Min(i, ch); return (a < 0 ? -a : a) >= (b < 0 ? -b : b) ? a : b; }

    // Pics couvrant [t0, t1] à la résolution pps, ou nullptr s'ils ne sont pas (encore) disponibles
    // (budget de la frame épuisé, ou fichiers de pics en cours de construction par REAPER).
    // vol = volume actuel item x prise : recalcul quand il a changé (en attendant, l'appelant
    // corrige les anciens pics par le rapport vol / Peaks::vol).
    const Peaks* Get(MediaItem_Take* take, double t0, double t1, double pps, double vol, double now);

private:
    static constexpr double kYoungSec = 15.0;
    struct Entry { Peaks peaks; double failedAt = -1.0; double lastUsed = 0.0; double firstSeen = -1.0, computedAt = -1.0; };
    std::unordered_map<MediaItem_Take*, Entry> m_cache;
    int m_budget = 6;
    bool m_young = false;
    double m_lastPrune = 0.0;
};

} // namespace rvf
