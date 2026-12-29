#include "core/AutoItems.h"
#include "core/ActionLookup.h"
#include "core/CrashLog.h"
#include "core/ShapeStore.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace rvf::autoitems {

void Range(TrackEnvelope* env, double* minV, double* maxV, bool* square)
{
    *minV = 0.0;
    *maxV = 1.0;
    if (square) *square = false;
    if (!env) return;
    // Paramètre de plugin : sa propre plage
    int fx = -1, param = -1;
    if (MediaTrack* tr = Envelope_GetParentTrack(env, &fx, &param); tr && fx >= 0 && param >= 0)
    {
        double mn = 0.0, mx = 1.0;
        TrackFX_GetParam(tr, fx, param, &mn, &mx);
        if (mx > mn) { *minV = mn; *maxV = mx; }
        return;
    }
    char name[256] = {};
    GetEnvelopeName(env, name, sizeof(name));
    std::string n(name);
    for (char& c : n) c = (char)std::tolower((unsigned char)c);
    if (n.find("volume") != std::string::npos)
    {
        // Valeurs stockées à l'échelle de l'enveloppe (fader) : 0 = -inf, max = +6 dB
        *minV = 0.0;
        *maxV = ScaleToEnvelopeMode(GetEnvelopeScalingMode(env), 2.0);
    }
    else if (n.find("pan") != std::string::npos || n.find("width") != std::string::npos)
    {
        *minV = -1.0;
        *maxV = 1.0;
    }
    else if (n.find("mute") != std::string::npos)
    {
        if (square) *square = true;
    }
}

int InsertShape(TrackEnvelope* env, const shapes::Shape& shape, double pos, double len, double cycle, bool loop)
{
    if (!env || len <= 0.0 || cycle <= 0.0 || shape.pts.empty()) return -1;
    double minV = 0.0, maxV = 1.0;
    bool square = false;
    Range(env, &minV, &maxV, &square);

    Undo_BeginBlock2(nullptr);
    // L'item reprend les points déjà présents sur sa plage (pool_id < 0) : on les retire, la forme
    // les remplace (comme un item déposé par-dessus)
    const int idx = InsertAutomationItem(env, -1, pos, len);
    if (idx < 0)
    {
        Undo_EndBlock2(nullptr, "rvfCubaseLayout: insert automation shape", -1);
        crash::Note("autoitems: InsertAutomationItem failed");
        return -1;
    }
    DeleteEnvelopePointRangeEx(env, idx, pos - 1e-9, pos + len + 1e-9);
    // Un point posé exactement à la fin de l'item est ignoré par REAPER (la courbe ne redescendrait
    // pas) : le dernier point est placé juste avant la fin du cycle
    const double lastT = pos + cycle - std::min(1e-3, cycle * 0.01);
    double prevT = -1.0;
    for (shapes::EnvPoint p : shapes::ToEnvelope(shape, pos, cycle, minV, maxV))
    {
        p.time = std::min(p.time, lastT);
        if (p.time <= prevT) continue;   // deux points au même instant : le premier gagne
        prevT = p.time;
        bool noSort = true;
        InsertEnvelopePointEx(env, idx, p.time, p.value, square ? shapes::Square : p.shape, p.tension, false, &noSort);
    }
    Envelope_SortPointsEx(env, idx);
    if (loop && len > cycle + 1e-9)
    {
        // Source du pool = un cycle, répété sur toute la longueur de l'item
        const double qn = TimeMap2_timeToQN(nullptr, pos + cycle) - TimeMap2_timeToQN(nullptr, pos);
        GetSetAutomationItemInfo(env, idx, "D_POOL_QNLEN", qn, true);
        GetSetAutomationItemInfo(env, idx, "D_LOOPSRC", 1.0, true);
        GetSetAutomationItemInfo(env, idx, "D_LENGTH", len, true);
    }
    else GetSetAutomationItemInfo(env, idx, "D_LOOPSRC", loop ? 1.0 : 0.0, true);
    std::string name = shape.name;
    GetSetAutomationItemInfo_String(env, idx, "P_POOL_NAME", name.data(), true);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: insert automation shape", -1);
    UpdateArrange();
    crash::Note("autoitems: shape \"%s\" inserted (%.3f s)", shape.name.c_str(), len);
    return idx;
}

// Item d'un pool à une position (les indices changent quand un item est déplacé : REAPER les trie)
int Find(TrackEnvelope* env, int pool, double pos)
{
    int only = -1, n = 0;
    for (int i = 0, c = CountAutomationItems(env); i < c; ++i)
    {
        if ((int)GetSetAutomationItemInfo(env, i, "D_POOL_ID", 0.0, false) != pool) continue;
        if (std::fabs(GetSetAutomationItemInfo(env, i, "D_POSITION", 0.0, false) - pos) < 1e-6) return i;
        only = i;
        ++n;
    }
    return n == 1 ? only : -1;
}

template <class F> void ForEachEnvelopeT(F f)
{
    auto scan = [&](MediaTrack* tr) {
        for (int e = 0, ne = CountTrackEnvelopes(tr); e < ne; ++e)
            if (TrackEnvelope* env = GetTrackEnvelope(tr, e)) f(env);
    };
    scan(GetMasterTrack(nullptr));
    for (int t = 0, nt = CountTracks(nullptr); t < nt; ++t) scan(GetTrack(nullptr, t));
}

// Sélection : seulement cet item (add : ajouté / retiré de la sélection)
void Select(TrackEnvelope* env, int idx, bool add)
{
    if (!add)
        ForEachEnvelopeT([](TrackEnvelope* e) {
            for (int i = 0, n = CountAutomationItems(e); i < n; ++i) GetSetAutomationItemInfo(e, i, "D_UISEL", 0.0, true);
        });
    const bool was = GetSetAutomationItemInfo(env, idx, "D_UISEL", 0.0, false) != 0.0;
    GetSetAutomationItemInfo(env, idx, "D_UISEL", add ? (was ? 0.0 : 1.0) : 1.0, true);
    UpdateArrange();
}

void SelectPool(int pool)
{
    ForEachEnvelopeT([pool](TrackEnvelope* e) {
        for (int i = 0, n = CountAutomationItems(e); i < n; ++i)
            GetSetAutomationItemInfo(e, i, "D_UISEL", (int)GetSetAutomationItemInfo(e, i, "D_POOL_ID", 0.0, false) == pool ? 1.0 : 0.0, true);
    });
    UpdateArrange();
}

// Identifiant numérique natif (indépendant du pack de langue), confirmé par son nom anglais
// (actions::Known). La recherche par nom partiel renvoyait aussi, avant, « Item: Remove active take
// from MIDI source data pool » (41613).
int UnpoolAction()
{
    static int id = -1;
    if (id < 0) id = actions::Known(42084, "Envelope: Remove automation items from pool (unpool)");   // Envelope: Remove automation items from pool (unpool)
    return id;
}


// Copie d'un item : même pool (les copies changent ensemble) ou indépendante (points recopiés)
void Copy(TrackEnvelope* env, int pool, double srcPos, double newPos, bool independent)
{
    const int src = Find(env, pool, srcPos);
    if (src < 0) return;
    auto get = [&](const char* k) { return GetSetAutomationItemInfo(env, src, k, 0.0, false); };
    const double len = get("D_LENGTH"), offs = get("D_STARTOFFS"), rate = get("D_PLAYRATE"), amp = get("D_AMPLITUDE"),
                 base = get("D_BASELINE"), loop = get("D_LOOPSRC"), qn = get("D_POOL_QNLEN");
    static std::vector<char> nameBuf(1 << 16);
    nameBuf[0] = 0;
    GetSetAutomationItemInfo_String(env, src, "P_POOL_NAME", nameBuf.data(), false);
    std::string name = nameBuf.data();
    // Points d'un cycle de la source (temps du premier passage), lus avant d'insérer (indices décalés après)
    struct P { double t, v, tension; int shape; };
    std::vector<P> pts;
    if (independent)
        for (int k = 0, n = CountEnvelopePointsEx(env, src | 0x10000000); k < n; ++k)
        {
            P p{};
            bool sel = false;
            GetEnvelopePointEx(env, src | 0x10000000, k, &p.t, &p.v, &p.shape, &p.tension, &sel);
            pts.push_back(p);
        }
    Undo_BeginBlock2(nullptr);
    const int ni = InsertAutomationItem(env, independent ? -1 : pool, newPos, len);
    if (ni >= 0)
    {
        if (independent)
        {
            DeleteEnvelopePointRangeEx(env, ni, newPos - 1e-9, newPos + len + 1e-9);   // points de la lane absorbés
            for (const P& p : pts)
            {
                bool noSort = true;
                InsertEnvelopePointEx(env, ni, p.t + (newPos - srcPos), p.v, p.shape, p.tension, false, &noSort);
            }
            Envelope_SortPointsEx(env, ni);
            GetSetAutomationItemInfo(env, ni, "D_POOL_QNLEN", qn, true);
            GetSetAutomationItemInfo_String(env, ni, "P_POOL_NAME", name.data(), true);
        }
        GetSetAutomationItemInfo(env, ni, "D_LENGTH", len, true);
        GetSetAutomationItemInfo(env, ni, "D_STARTOFFS", offs, true);
        GetSetAutomationItemInfo(env, ni, "D_PLAYRATE", rate, true);
        GetSetAutomationItemInfo(env, ni, "D_AMPLITUDE", amp, true);
        GetSetAutomationItemInfo(env, ni, "D_BASELINE", base, true);
        GetSetAutomationItemInfo(env, ni, "D_LOOPSRC", loop, true);
    }
    Undo_EndBlock2(nullptr, independent ? "rvfCubaseLayout: copy automation item (unique)" : "rvfCubaseLayout: copy automation item (pooled)", -1);
    UpdateArrange();
}


// « Save to Shapes » : un cycle de la source de l'item, normalisé sur la plage de l'enveloppe
std::string SaveToShapes(TrackEnvelope* env, int i, const std::string& name, const std::string& category)
{
    if (!env || i < 0 || i >= CountAutomationItems(env)) return {};
    shapes::Shape s;
    if (!ItemShape(env, i, &s)) return {};
    if (!name.empty()) s.name = name;
    s.category = category.empty() ? std::string("User") : category;
    return shapes::Save(std::move(s));
}

bool ItemShape(TrackEnvelope* env, int i, shapes::Shape* out)
{
    if (!env || i < 0 || i >= CountAutomationItems(env)) return false;
    const double pos = GetSetAutomationItemInfo(env, i, "D_POSITION", 0.0, false);
    const double qn = GetSetAutomationItemInfo(env, i, "D_POOL_QNLEN", 0.0, false);
    const double offs = GetSetAutomationItemInfo(env, i, "D_STARTOFFS", 0.0, false);
    const double rate = std::max(1e-6, GetSetAutomationItemInfo(env, i, "D_PLAYRATE", 0.0, false));
    // Début du cycle source dans le temps du projet, et sa durée (à la vitesse de lecture)
    const double t0 = pos - offs / rate;
    const double len = (TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, t0) + qn) - t0) / rate;
    std::vector<shapes::EnvPoint> pts;
    for (int k = 0, n = CountEnvelopePointsEx(env, i | 0x10000000); k < n; ++k)
    {
        shapes::EnvPoint p;
        bool sel = false;
        GetEnvelopePointEx(env, i | 0x10000000, k, &p.time, &p.value, &p.shape, &p.tension, &sel);
        pts.push_back(p);
    }
    if (pts.empty() || len <= 0.0) return false;
    double minV = 0.0, maxV = 1.0;
    Range(env, &minV, &maxV);
    static std::vector<char> nameBuf(1 << 16);   // valeur copiée sans limite de taille
    nameBuf[0] = 0;
    GetSetAutomationItemInfo_String(env, i, "P_POOL_NAME", nameBuf.data(), false);
    out->name = nameBuf[0] ? nameBuf.data() : "Automation item";
    out->category = "User";
    out->lengthQN = qn > 0.0 ? qn : 4.0;
    out->loop = GetSetAutomationItemInfo(env, i, "D_LOOPSRC", 0.0, false) != 0.0;
    out->factory = false;
    out->pts = shapes::FromEnvelope(pts, t0, len, minV, maxV);
    return true;
}

bool FindSelected(Selected* out)
{
    bool found = false;
    ForEachEnvelopeT([&](TrackEnvelope* e) {
        if (found) return;
        for (int i = 0, n = CountAutomationItems(e); i < n; ++i)
            if (GetSetAutomationItemInfo(e, i, "D_UISEL", 0.0, false) != 0.0)
            {
                out->env = e;
                out->idx = i;
                out->pool = (int)GetSetAutomationItemInfo(e, i, "D_POOL_ID", 0.0, false);
                out->pos = GetSetAutomationItemInfo(e, i, "D_POSITION", 0.0, false);
                found = true;
                return;
            }
    });
    return found;
}

void ReplaceShape(TrackEnvelope* env, int i, const shapes::Shape& shape)
{
    if (!env || i < 0 || i >= CountAutomationItems(env) || shape.pts.empty()) return;
    double minV = 0.0, maxV = 1.0;
    bool square = false;
    Range(env, &minV, &maxV, &square);
    const double pos = GetSetAutomationItemInfo(env, i, "D_POSITION", 0.0, false);
    const double rate = std::max(1e-6, GetSetAutomationItemInfo(env, i, "D_PLAYRATE", 0.0, false));
    Undo_BeginBlock2(nullptr);
    // Nouvelle source : un cycle de la forme (longueur de la forme), phase remise à zéro
    GetSetAutomationItemInfo(env, i, "D_STARTOFFS", 0.0, true);
    DeleteEnvelopePointRangeEx(env, i, -1e12, 1e12);
    GetSetAutomationItemInfo(env, i, "D_POOL_QNLEN", shape.lengthQN, true);
    const double cycle = (TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, pos) + shape.lengthQN) - pos) / rate;
    const double lastT = pos + cycle - std::min(1e-3, cycle * 0.01);
    double prevT = -1.0;
    for (shapes::EnvPoint p : shapes::ToEnvelope(shape, pos, cycle, minV, maxV))
    {
        p.time = std::min(p.time, lastT);
        if (p.time <= prevT) continue;
        prevT = p.time;
        bool noSort = true;
        InsertEnvelopePointEx(env, i, p.time, p.value, square ? shapes::Square : p.shape, p.tension, false, &noSort);
    }
    Envelope_SortPointsEx(env, i);
    std::string name = shape.name;
    GetSetAutomationItemInfo_String(env, i, "P_POOL_NAME", name.data(), true);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: replace automation item shape", -1);
    UpdateArrange();
}

double Tension(TrackEnvelope* env, int i, bool* any)
{
    double sum = 0.0;
    int n = 0;
    for (int k = 0, c = CountEnvelopePointsEx(env, i | 0x10000000); k < c; ++k)
    {
        int shape = 0;
        double tension = 0.0;
        GetEnvelopePointEx(env, i | 0x10000000, k, nullptr, nullptr, &shape, &tension, nullptr);
        if (shape == shapes::Bezier) { sum += tension; ++n; }
    }
    if (any) *any = n > 0;
    return n ? sum / n : 0.0;
}

void SetTension(TrackEnvelope* env, int i, double tension)
{
    tension = std::clamp(tension, -1.0, 1.0);
    for (int k = 0, c = CountEnvelopePointsEx(env, i | 0x10000000); k < c; ++k)
    {
        int shape = 0;
        GetEnvelopePointEx(env, i | 0x10000000, k, nullptr, nullptr, &shape, nullptr, nullptr);
        if (shape != shapes::Bezier) continue;
        bool noSort = true;
        SetEnvelopePointEx(env, i | 0x10000000, k, nullptr, nullptr, nullptr, &tension, nullptr, &noSort);
    }
    Envelope_SortPointsEx(env, i);
    UpdateArrange();
}

int GlueAction()
{
    static int id = -1;
    if (id < 0) id = actions::Known(42089, "Envelope: Glue automation items");   // Envelope: Glue automation items
    return id;
}

std::string SaveSelectedPoints(const std::string& name, const std::string& category, int* count)
{
    // Enveloppe à prendre : la dernière touchée (GetSelectedEnvelope), points sélectionnés hors items
    TrackEnvelope* env = GetSelectedEnvelope(nullptr);
    if (count) *count = 0;
    if (!env) return {};
    std::vector<shapes::EnvPoint> pts;
    for (int k = 0, n = CountEnvelopePoints(env); k < n; ++k)
    {
        shapes::EnvPoint p;
        bool sel = false;
        GetEnvelopePoint(env, k, &p.time, &p.value, &p.shape, &p.tension, &sel);
        if (sel) pts.push_back(p);
    }
    if (count) *count = (int)pts.size();
    if (pts.size() < 2) return {};
    const double t0 = pts.front().time, t1 = pts.back().time;
    if (t1 <= t0) return {};
    double minV = 0.0, maxV = 1.0;
    Range(env, &minV, &maxV);
    shapes::Shape s;
    s.name = name.empty() ? std::string("Points") : name;
    s.category = category.empty() ? std::string("User") : category;
    s.lengthQN = TimeMap2_timeToQN(nullptr, t1) - TimeMap2_timeToQN(nullptr, t0);
    s.loop = false;
    s.pts = shapes::FromEnvelope(pts, t0, t1 - t0, minV, maxV);
    return shapes::Save(std::move(s));
}

} // namespace rvf::autoitems
