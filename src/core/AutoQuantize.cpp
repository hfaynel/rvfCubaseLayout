#include "core/AutoQuantize.h"
#include "core/CrashLog.h"
#include "core/Deferred.h"
#include "core/ExtData.h"
#include "core/ReaperApi.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace rvf::aq {

namespace {

constexpr const char* kSection = "rvfStudio";
constexpr const char* kKey     = "aq";
constexpr const char* kMine    = "P_EXT:rvf_aq";   // « 1 » : Input quantize allumé par nous
constexpr const char* kMineGrid = "P_EXT:rvf_aq_grid";   // grille écrite par nous (évite de relire le chunk)

std::string s_lastSig;   // pistes armées + grille au dernier passage

// Grille du projet (en rondes, 0.25 = noire) -> grille de l'Input quantize (en noires)
double GridQN()
{
    double div = 0.25;
    GetSetProjectGrid(nullptr, false, &div, nullptr, nullptr);
    return div > 0.0 ? div * 4.0 : 0.5;
}

// isundo=true : version « annulation », plus légère, réservée à la LECTURE (vérifier la ligne INQ) ;
// on ne réécrit jamais une piste à partir d'elle (elle peut être incomplète)
std::string TrackChunk(MediaTrack* tr, bool isundo)
{
    std::vector<char> buf(256 * 1024);
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        if (GetTrackStateChunk(tr, buf.data(), (int)buf.size(), isundo))
        {
            const std::string s(buf.data());
            if (s.size() + 64 < buf.size()) return s;   // tampon assez grand (pas tronqué)
        }
        buf.resize(buf.size() * 8);
    }
    return {};
}

// Position de la ligne INQ de la piste elle-même (avant le premier sous-bloc « <... »), npos si absente
size_t FindInq(const std::string& c)
{
    const size_t firstBlock = c.find("\n<", 1);
    size_t at = c.find("\nINQ ");
    if (at != std::string::npos && firstBlock != std::string::npos && at > firstBlock) at = std::string::npos;
    return at;
}

// Champs de la ligne INQ commençant à « at » (complétés aux 8 champs attendus)
std::vector<std::string> InqFields(const std::string& c, size_t at)
{
    const size_t start = at + 5, end = c.find('\n', start);
    std::vector<std::string> f;
    std::string cur;
    for (size_t i = start; i < (end == std::string::npos ? c.size() : end); ++i)
    {
        if (c[i] == ' ' || c[i] == '\r') { if (!cur.empty()) f.push_back(cur); cur.clear(); }
        else cur += c[i];
    }
    if (!cur.empty()) f.push_back(cur);
    while (f.size() < 8) f.push_back(f.size() == 4 ? "100" : f.size() == 7 ? "100" : "0");
    return f;
}

// La ligne INQ est-elle déjà dans l'état voulu ?
bool InqMatches(const std::string& c, bool on, double gridQN)
{
    const size_t at = FindInq(c);
    if (at == std::string::npos) return !on;
    const std::vector<std::string> f = InqFields(c, at);
    const bool wasOn = f[0] == "1";
    return wasOn == on && (!on || std::fabs(std::atof(f[3].c_str()) - gridQN) < 1e-9);
}

// Écrit la ligne INQ de la piste : actif et grille (les autres champs gardés). Renvoie true si changé.
// Le chunk complet (état des plugins compris) n'est relu et réécrit que si la valeur change vraiment :
// réécrire un gros instrument à chaque armement figeait REAPER et pouvait le réinitialiser.
bool SetInq(MediaTrack* tr, bool on, double gridQN)
{
    {
        const std::string light = TrackChunk(tr, true);
        if (!light.empty() && InqMatches(light, on, gridQN)) return false;
    }
    std::string c = TrackChunk(tr, false);
    if (c.empty()) return false;
    if (InqMatches(c, on, gridQN)) return false;
    const size_t at = FindInq(c);
    char line[160];
    if (at == std::string::npos)
    {
        if (!on) return false;
        std::snprintf(line, sizeof(line), "\nINQ 1 0 0 %.10g 100 0 0 100", gridQN);
        const size_t eol = c.find('\n', 1);   // après « <TRACK ... »
        if (eol == std::string::npos) return false;
        c.insert(eol, line);
    }
    else
    {
        const size_t end = c.find('\n', at + 5);
        std::vector<std::string> f = InqFields(c, at);
        f[0] = on ? "1" : "0";
        if (on)
        {
            std::snprintf(line, sizeof(line), "%.10g", gridQN);
            f[3] = line;
        }
        std::string nl = "\nINQ";
        for (const std::string& v : f) nl += " " + v;
        c.replace(at, (end == std::string::npos ? c.size() : end) - at, nl);
    }
    return SetTrackStateChunk(tr, c.c_str(), false);
}

bool Armed(MediaTrack* tr) { return GetMediaTrackInfo_Value(tr, "I_RECARM") != 0.0; }

// Applique l'état à toutes les pistes : armées = allumées à la grille ; nos anciennes non armées ou AQ
// éteint = rendues éteintes
void Apply(bool on)
{
    const double grid = GridQN();
    char gridStr[32];
    std::snprintf(gridStr, sizeof(gridStr), "%.10g", grid);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const bool mine = ext::Flag(tr, kMine);
        if (on && Armed(tr))
        {
            // Déjà allumée par nous à cette grille : rien à relire (armer une autre piste ne relit
            // plus le chunk de toutes les pistes armées)
            if (mine && ext::Get(tr, kMineGrid) == gridStr) continue;
            // Une piste dont l'Input quantize était déjà allumé à la main n'est pas « à nous »
            if (SetInq(tr, true, grid) || mine)
            {
                ext::Set(tr, kMine, "1");
                ext::Set(tr, kMineGrid, gridStr);
            }
        }
        else if (mine)
        {
            SetInq(tr, false, grid);
            ext::Set(tr, kMine, "");
            ext::Set(tr, kMineGrid, "");
        }
    }
}

std::string Signature()
{
    std::string sig = std::to_string(GridQN()) + "|";
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        sig += Armed(tr) ? '1' : '0';
        sig += ext::Flag(tr, kMine) ? '1' : '0';
    }
    return sig;
}

} // namespace

bool IsOn()
{
    char buf[8] = {};
    GetProjExtState(nullptr, kSection, kKey, buf, (int)sizeof(buf));
    return buf[0] == '1';
}

void SetOn(bool on)
{
    Undo_BeginBlock2(nullptr);
    SetProjExtState(nullptr, kSection, kKey, on ? "1" : "");
    Apply(on);
    s_lastSig = Signature();
    Undo_EndBlock2(nullptr, on ? "rvfCubaseLayout: Auto-Quantize on" : "rvfCubaseLayout: Auto-Quantize off", -1);
    crash::Note("aq: %s", on ? "on" : "off");
}

void Toggle()
{
    const bool on = !IsOn();
    deferred::Post([on] { SetOn(on); });
}

void Poll()
{
    if (GetPlayState() & 4) return;   // pas pendant un enregistrement
    const std::string sig = Signature();
    if (sig == s_lastSig) return;
    s_lastSig = sig;
    // Armement ou grille changés : les pistes suivent (sans point d'annulation, comme un réglage dérivé)
    Apply(IsOn());
    s_lastSig = Signature();
}

} // namespace rvf::aq
