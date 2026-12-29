#include "core/ShapeLogic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rvf::shapes {

namespace {

constexpr double kPi = 3.14159265358979323846;

double Clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

// Progression dans un segment (x : 0..1 -> 0..1) selon sa forme. Proche des courbes de REAPER ; la
// courbe Bézier est une approximation (vignettes et aperçus seulement : REAPER calcule la vraie).
double Curve(int shape, double tension, double x)
{
    switch (shape)
    {
    case Square:       return 0.0;
    case SlowStartEnd: return (1.0 - std::cos(kPi * x)) * 0.5;
    case FastStart:    return 1.0 - (1.0 - x) * (1.0 - x) * (1.0 - x);
    case FastEnd:      return x * x * x;
    case Bezier:
    {
        const double k = std::clamp(tension, -1.0, 1.0);
        return std::pow(x, std::pow(4.0, -k));   // tension > 0 : monte vite au début
    }
    default:           return x;
    }
}

void SortPoints(std::vector<ShapePoint>& pts)
{
    std::stable_sort(pts.begin(), pts.end(), [](const ShapePoint& a, const ShapePoint& b) { return a.t < b.t; });
}

// --- Formes d'usine -------------------------------------------------------------------------
Shape Make(const char* id, const char* name, const char* cat, double qn, bool loop, std::vector<ShapePoint> pts)
{
    Shape s;
    s.id = std::string("factory:") + id;
    s.name = name;
    s.category = cat;
    s.lengthQN = qn;
    s.loop = loop;
    s.factory = true;
    s.pts = std::move(pts);
    SortPoints(s.pts);
    return s;
}

std::vector<Shape> BuildFactory()
{
    std::vector<Shape> v;
    // Montées
    v.push_back(Make("exp-rise", "Exp. rise", "Rises", 4.0, false, { { 0.0, 0.0, FastEnd }, { 1.0, 1.0 } }));
    v.push_back(Make("lin-rise", "Linear rise", "Rises", 4.0, false, { { 0.0, 0.0 }, { 1.0, 1.0 } }));
    v.push_back(Make("soft-rise", "Soft rise", "Rises", 4.0, false, { { 0.0, 0.0, SlowStartEnd }, { 1.0, 1.0 } }));
    // Descentes
    v.push_back(Make("fall-out", "Fall out", "Falls", 4.0, false, { { 0.0, 1.0, FastStart }, { 1.0, 0.0 } }));
    v.push_back(Make("lin-fall", "Linear fall", "Falls", 4.0, false, { { 0.0, 1.0 }, { 1.0, 0.0 } }));
    v.push_back(Make("exp-fall", "Exp. fall", "Falls", 4.0, false, { { 0.0, 1.0, FastEnd }, { 1.0, 0.0 } }));
    // LFO (bouclés : un cycle par forme)
    v.push_back(Make("sine-1-2", "Sine 1/2", "LFO", 2.0, true, { { 0.0, 0.0, SlowStartEnd }, { 0.5, 1.0, SlowStartEnd }, { 1.0, 0.0 } }));
    v.push_back(Make("sine-1-4", "Sine 1/4", "LFO", 1.0, true, { { 0.0, 0.0, SlowStartEnd }, { 0.5, 1.0, SlowStartEnd }, { 1.0, 0.0 } }));
    v.push_back(Make("triangle", "Triangle", "LFO", 2.0, true, { { 0.0, 0.0 }, { 0.5, 1.0 }, { 1.0, 0.0 } }));
    v.push_back(Make("saw", "Saw", "LFO", 1.0, true, { { 0.0, 1.0 }, { 1.0, 0.0 } }));
    {
        // Pas aléatoires : valeurs fixes (toujours la même forme), 16 pas carrés
        static const double steps[16] = { 0.62, 0.18, 0.85, 0.40, 0.95, 0.07, 0.53, 0.71,
                                          0.26, 0.88, 0.34, 0.12, 0.77, 0.47, 0.99, 0.22 };
        std::vector<ShapePoint> p;
        for (int i = 0; i < 16; ++i) p.push_back({ i / 16.0, steps[i], Square });
        v.push_back(Make("random-steps", "Random steps", "LFO", 4.0, true, std::move(p)));
    }
    // Pompages (sidechain) : chute au temps, remontée rapide puis palier
    v.push_back(Make("pump-1-4", "Pump 1/4", "Pumps", 1.0, true, { { 0.0, 0.0, FastStart }, { 0.7, 1.0 }, { 1.0, 1.0 } }));
    v.push_back(Make("pump-1-8", "Pump 1/8", "Pumps", 0.5, true, { { 0.0, 0.0, FastStart }, { 0.7, 1.0 }, { 1.0, 1.0 } }));
    v.push_back(Make("duck-1-4", "Duck 1/4", "Pumps", 1.0, true, { { 0.0, 1.0 }, { 0.06, 0.15, FastStart }, { 0.6, 1.0 }, { 1.0, 1.0 } }));
    // Gates (carrés)
    v.push_back(Make("gate-1-16", "Gate 1/16", "Gates", 0.25, true, { { 0.0, 1.0, Square }, { 0.5, 0.0, Square } }));
    v.push_back(Make("gate-1-8", "Gate 1/8", "Gates", 0.5, true, { { 0.0, 1.0, Square }, { 0.5, 0.0, Square } }));
    v.push_back(Make("trance-gate", "Trance gate", "Gates", 4.0, true,
                     { { 0.0, 1.0, Square }, { 0.125, 0.0, Square }, { 0.25, 1.0, Square }, { 0.3125, 0.0, Square },
                       { 0.375, 1.0, Square }, { 0.5, 0.0, Square }, { 0.625, 1.0, Square }, { 0.75, 0.0, Square },
                       { 0.8125, 1.0, Square }, { 0.875, 0.0, Square } }));
    // Gonflements
    v.push_back(Make("swell", "Swell", "Swells", 4.0, false, { { 0.0, 0.0, SlowStartEnd }, { 0.5, 1.0, SlowStartEnd }, { 1.0, 0.0 } }));
    v.push_back(Make("swell-in", "Swell in", "Swells", 8.0, false, { { 0.0, 0.0, FastEnd }, { 0.85, 1.0, FastStart }, { 1.0, 0.6 } }));
    return v;
}

// --- JSON (petit lecteur pour le format des formes) -----------------------------------------
struct Reader
{
    const char* p;
    const char* end;
    std::string err;

    void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool Eat(char c) { Ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool Fail(const char* m) { if (err.empty()) err = m; return false; }

    bool String(std::string* out)
    {
        Ws();
        if (p >= end || *p != '"') return Fail("string expected");
        ++p;
        out->clear();
        while (p < end && *p != '"')
        {
            char c = *p++;
            if (c == '\\' && p < end)
            {
                const char e = *p++;
                switch (e)
                {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case 'u':
                {
                    // \uXXXX -> UTF-8 (plan de base seulement)
                    if (end - p < 4) return Fail("bad escape");
                    char hex[5] = { p[0], p[1], p[2], p[3], 0 };
                    p += 4;
                    const unsigned cp = (unsigned)std::strtoul(hex, nullptr, 16);
                    if (cp < 0x80) out->push_back((char)cp);
                    else if (cp < 0x800) { out->push_back((char)(0xC0 | (cp >> 6))); out->push_back((char)(0x80 | (cp & 0x3F))); }
                    else { out->push_back((char)(0xE0 | (cp >> 12))); out->push_back((char)(0x80 | ((cp >> 6) & 0x3F))); out->push_back((char)(0x80 | (cp & 0x3F))); }
                    continue;
                }
                default: c = e; break;   // \" \\ \/
                }
            }
            out->push_back(c);
        }
        if (p >= end) return Fail("unterminated string");
        ++p;
        return true;
    }

    bool Number(double* out)
    {
        Ws();
        char* stop = nullptr;
        const double v = std::strtod(p, &stop);
        if (stop == p || stop > end) return Fail("number expected");
        p = stop;
        *out = v;
        return true;
    }

    bool Bool(bool* out)
    {
        Ws();
        if (end - p >= 4 && !std::strncmp(p, "true", 4)) { p += 4; *out = true; return true; }
        if (end - p >= 5 && !std::strncmp(p, "false", 5)) { p += 5; *out = false; return true; }
        return Fail("true / false expected");
    }

    // Valeur inconnue (clé ignorée) : chaîne, nombre, booléen, null, tableau ou objet
    bool Skip()
    {
        Ws();
        if (p >= end) return Fail("value expected");
        if (*p == '"') { std::string s; return String(&s); }
        if (*p == '[' || *p == '{')
        {
            const char open = *p, close = open == '[' ? ']' : '}';
            ++p;
            if (Eat(close)) return true;
            do
            {
                if (open == '{') { std::string k; if (!String(&k) || !Eat(':')) return Fail("bad object"); }
                if (!Skip()) return false;
            } while (Eat(','));
            return Eat(close) || Fail("bad list");
        }
        if (end - p >= 4 && !std::strncmp(p, "null", 4)) { p += 4; return true; }
        bool b;
        if (*p == 't' || *p == 'f') return Bool(&b);
        double d;
        return Number(&d);
    }
};

void AppendEscaped(std::string& o, const std::string& s)
{
    o += '"';
    for (const char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else if ((unsigned char)c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", (unsigned)c); o += b; }
        else o += c;
    }
    o += '"';
}

std::string Num(double v)
{
    char b[32];
    std::snprintf(b, sizeof(b), "%.6g", v);
    return b;
}

} // namespace

const std::vector<std::string>& Categories()
{
    static const std::vector<std::string> k = { "Rises", "Falls", "LFO", "Pumps", "Gates", "Swells", "User" };
    return k;
}

const std::vector<Shape>& FactoryShapes()
{
    static const std::vector<Shape> v = BuildFactory();
    return v;
}

double Evaluate(const Shape& s, double t)
{
    const std::vector<ShapePoint>& p = s.pts;
    if (p.empty()) return 0.0;
    if (t <= p.front().t) return Clamp01(p.front().v);
    if (t >= p.back().t)
    {
        // Forme bouclée : après le dernier point, on revient vers le premier (cycle suivant)
        if (!s.loop || p.size() < 2 || p.back().t >= 1.0) return Clamp01(p.back().v);
        const ShapePoint& a = p.back();
        const double span = 1.0 - a.t + p.front().t;
        const double x = span > 1e-12 ? (t - a.t) / span : 0.0;
        return Clamp01(a.v + (p.front().v - a.v) * Curve(a.shape, a.tension, Clamp01(x)));
    }
    // Segment contenant t (points triés)
    const auto it = std::upper_bound(p.begin(), p.end(), t, [](double x, const ShapePoint& q) { return x < q.t; });
    const ShapePoint& a = *(it - 1);
    const ShapePoint& b = *it;
    const double span = b.t - a.t;
    const double x = span > 1e-12 ? (t - a.t) / span : 1.0;
    return Clamp01(a.v + (b.v - a.v) * Curve(a.shape, a.tension, Clamp01(x)));
}

std::vector<double> Resample(const Shape& s, int n)
{
    n = std::max(2, n);
    std::vector<double> out((size_t)n);
    for (int i = 0; i < n; ++i) out[(size_t)i] = Evaluate(s, (double)i / (n - 1));
    return out;
}

std::vector<EnvPoint> ToEnvelope(const Shape& s, double pos, double lenSec, double minV, double maxV)
{
    std::vector<EnvPoint> out;
    out.reserve(s.pts.size());
    for (const ShapePoint& p : s.pts)
        out.push_back({ pos + Clamp01(p.t) * lenSec, minV + Clamp01(p.v) * (maxV - minV), p.shape, p.tension });
    std::stable_sort(out.begin(), out.end(), [](const EnvPoint& a, const EnvPoint& b) { return a.time < b.time; });
    return out;
}

std::vector<ShapePoint> FromEnvelope(const std::vector<EnvPoint>& pts, double t0, double len, double minV, double maxV)
{
    std::vector<ShapePoint> out;
    const double span = maxV - minV;
    for (const EnvPoint& e : pts)
    {
        ShapePoint p;
        p.t = len > 1e-12 ? Clamp01((e.time - t0) / len) : 0.0;
        p.v = std::fabs(span) > 1e-12 ? Clamp01((e.value - minV) / span) : 0.0;
        p.shape = e.shape;
        p.tension = e.tension;
        out.push_back(p);
    }
    SortPoints(out);
    return out;
}

std::string ToJson(const Shape& s)
{
    std::string o = "{\n  \"name\": ";
    AppendEscaped(o, s.name);
    o += ",\n  \"category\": ";
    AppendEscaped(o, s.category);
    o += ",\n  \"lengthQN\": " + Num(s.lengthQN);
    o += ",\n  \"loop\": ";
    o += s.loop ? "true" : "false";
    o += ",\n  \"points\": [";
    for (size_t i = 0; i < s.pts.size(); ++i)
    {
        const ShapePoint& p = s.pts[i];
        o += i ? ",\n    [" : "\n    [";
        o += Num(p.t) + ", " + Num(p.v) + ", " + std::to_string(p.shape) + ", " + Num(p.tension) + "]";
    }
    o += s.pts.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return o;
}

bool FromJson(const std::string& text, Shape* out, std::string* error)
{
    Reader r{ text.data(), text.data() + text.size(), {} };
    Shape s;
    s.lengthQN = 4.0;
    bool havePoints = false;
    auto fail = [&](const char* m) { if (error) *error = r.err.empty() ? m : r.err; return false; };
    if (!r.Eat('{')) return fail("object expected");
    if (!r.Eat('}'))
    {
        do
        {
            std::string key;
            if (!r.String(&key) || !r.Eat(':')) return fail("key expected");
            if (key == "name") { if (!r.String(&s.name)) return fail("bad name"); }
            else if (key == "category") { if (!r.String(&s.category)) return fail("bad category"); }
            else if (key == "lengthQN") { if (!r.Number(&s.lengthQN)) return fail("bad lengthQN"); }
            else if (key == "loop") { if (!r.Bool(&s.loop)) return fail("bad loop"); }
            else if (key == "points")
            {
                havePoints = true;
                if (!r.Eat('[')) return fail("points: list expected");
                if (!r.Eat(']'))
                {
                    do
                    {
                        // [t, v] ou [t, v, forme] ou [t, v, forme, tension]
                        if (!r.Eat('[')) return fail("point: list expected");
                        ShapePoint p;
                        double shape = 0.0;
                        if (!r.Number(&p.t) || !r.Eat(',') || !r.Number(&p.v)) return fail("point: t, v expected");
                        if (r.Eat(',')) { if (!r.Number(&shape)) return fail("point: shape"); }
                        if (r.Eat(',')) { if (!r.Number(&p.tension)) return fail("point: tension"); }
                        if (!r.Eat(']')) return fail("point: ] expected");
                        p.t = Clamp01(p.t);
                        p.v = Clamp01(p.v);
                        p.shape = std::clamp((int)shape, 0, 5);
                        p.tension = std::clamp(p.tension, -1.0, 1.0);
                        s.pts.push_back(p);
                    } while (r.Eat(','));
                    if (!r.Eat(']')) return fail("points: ] expected");
                }
            }
            else if (!r.Skip()) return fail("bad value");
        } while (r.Eat(','));
        if (!r.Eat('}')) return fail("} expected");
    }
    if (!havePoints || s.pts.empty()) return fail("no points");
    if (!(s.lengthQN > 0.0) || s.lengthQN > 4096.0) s.lengthQN = 4.0;
    if (s.name.empty()) s.name = "Shape";
    SortPoints(s.pts);
    *out = std::move(s);
    return true;
}

std::string SafeFileName(const std::string& name)
{
    std::string o;
    for (const char c : name)
        o += (std::strchr("<>:\"/\\|?*", c) || (unsigned char)c < 0x20) ? '_' : c;
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();   // refusés en fin de nom
    if (o.empty()) o = "Shape";
    return o;
}

} // namespace rvf::shapes
