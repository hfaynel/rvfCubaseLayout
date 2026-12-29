#include "ptx/RppWriter.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace ptx {

namespace {

// Texte entre guillemets : RPP n'a pas d'échappement, on choisit un délimiteur absent du texte
std::string Quote(const std::string& in)
{
    std::string s;
    for (char c : in) if ((unsigned char)c >= 0x20 && c != 0x7F) s += c;
    const char* marks = "\"'`";
    for (const char* q = marks; *q; ++q)
        if (s.find(*q) == std::string::npos) return *q + s + *q;
    for (char& c : s) if (c == '`') c = '\'';
    return "`" + s + "`";
}

class Writer
{
public:
    std::vector<std::string> lines;

    // Uniquement des nombres et des mots-clés dans fmt ; le texte libre passe par Line
    void Put(const char* fmt, ...)
    {
        char b[256];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(b, sizeof(b), fmt, ap);
        va_end(ap);
        Line(b);
    }

    void Line(const std::string& s)
    {
        if (!s.empty() && s[0] == '>' && m_depth > 0) --m_depth;
        lines.push_back(std::string(size_t(m_depth) * 2, ' ') + s);
        if (!s.empty() && s[0] == '<') ++m_depth;
    }

private:
    int m_depth = 0;
};

const char* SourceType(const std::string& path)
{
    std::string e = path.size() >= 4 ? path.substr(path.size() - 4) : "";
    for (char& c : e) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return e == ".mp3" ? "MP3" : "WAVE";   // WAVE couvre aussi l'AIFF
}

void Notes(Writer& w, const std::string& text)
{
    w.Line("<NOTES 0 2");
    for (size_t a = 0; a < text.size();)
    {
        size_t z = text.find('\n', a);
        if (z == std::string::npos) z = text.size();
        std::string l;
        for (size_t i = a; i < z; ++i) if ((unsigned char)text[i] >= 0x20) l += text[i];
        // Longues lignes coupées sans casser un caractère UTF-8
        do
        {
            size_t n = std::min<size_t>(l.size(), 1000);
            while (n < l.size() && n > 0 && ((unsigned char)l[n] & 0xC0) == 0x80) --n;
            w.Line("|" + l.substr(0, n));
            l.erase(0, n);
        } while (!l.empty());
        a = z + 1;
    }
    w.Line(">");
}

void Item(Writer& w, const Clip& c, const Media& m, bool split)
{
    w.Line("<ITEM");
    w.Put("POSITION %.12f", c.start);
    w.Put("LENGTH %.12f", c.length);
    w.Line("LOOP 0");
    if (split) w.Line(c.side < 0 && c.pair ? "YPOS 0 0.5 1" : c.side > 0 && c.pair ? "YPOS 0.5 0.5 1" : "YPOS 0 1 1");
    if (c.pair) w.Put("GROUP %d", c.pair);
    w.Line("NAME " + Quote(c.name));
    w.Put("VOLPAN 1 %d 1 %d", c.side, c.side ? 1 : -1);   // moitié gauche / droite : pan à fond, 0 dB
    w.Put("SOFFS %.12f", c.offset);
    w.Line(std::string("<SOURCE ") + SourceType(m.path));
    w.Line("FILE " + Quote(m.path));
    w.Line(">");
    w.Line(">");
}

} // namespace

std::vector<std::string> WriteRpp(const Arrangement& a, const Session& s)
{
    Writer w;
    w.Line("<REAPER_PROJECT 0.1 \"7.0/win64\" 0");
    Notes(w, a.report.Text());
    w.Line("PANLAW 1");
    w.Line("PANMODE 3");
    w.Line("TIMELOCKMODE 0");        // positions fixes en temps, comme les pistes « samples » de Pro Tools
    w.Put("SAMPLERATE %u 1 0", a.sampleRate);
    const TempoPoint& t0 = a.tempo.front();
    w.Put("TEMPO %.10f %d %d 0", t0.bpm, t0.num, t0.den);
    w.Put("MASTER_VOLUME %.10f 0 -1 -1 1", a.masterGain);
    if (a.tempo.size() > 1)
    {
        w.Line("<TEMPOENVEX");
        w.Line("ACT 1 -1");
        w.Line("VIS 1 0 1");
        w.Line("LANEHEIGHT 0 0");
        w.Line("ARM 0");
        w.Line("DEFSHAPE 1 -1 -1");
        for (const TempoPoint& p : a.tempo)
        {
            if (p.num) w.Put("PT %.12f %.10f 1 %d 0 1", p.time, p.bpm, (p.den << 16) | p.num);
            else       w.Put("PT %.12f %.10f 1", p.time, p.bpm);
        }
        w.Line(">");
    }
    for (const OutMarker& m : a.markers)
    {
        // Couleur native Windows (rouge en octet faible) avec le drapeau « couleur choisie »
        const int color = m.rgb < 0 ? 0 : 0x1000000 | (m.rgb >> 16 & 255) | (m.rgb & 0xFF00) | (m.rgb & 255) << 16;
        const bool region = m.end > m.start;
        char head[64], tail[64];
        std::snprintf(head, sizeof(head), "MARKER %d %.12f ", m.number, m.start);
        std::snprintf(tail, sizeof(tail), " %d %d 1 R", region ? 1 : 0, color);
        w.Line(head + Quote(m.name) + tail);
        if (region) w.Put("MARKER %d %.12f \"\" 1", m.number, m.end);
    }
    for (const OutTrack& t : a.tracks)
    {
        const Track& src = s.tracks[t.source];
        const bool wide = src.stereo || src.kind == TrackKind::Folder || src.kind == TrackKind::Vca;
        const bool full = !wide || (t.panL == -1 && t.panR == 1);
        bool split = false;
        for (const Clip& c : t.clips) split = split || c.pair;

        // Loi de Pro Tools : -3 dB au centre, 0 dB sur les côtés (sinus). Une piste stéréo pannée à fond
        // reste en mode normal, à 0 dB : même résultat, avec un seul bouton de pan.
        const bool law = t.panCompensated || !full;
        w.Line("<TRACK");
        w.Line("NAME " + Quote(src.name));
        w.Line("BEAT 0");
        if (!full) w.Line("PANMODE 6");   // deux pans, comme une piste stéréo de Pro Tools
        w.Put("PANLAWFLAGS %d", law ? 0 : 3);
        w.Put("VOLPAN %.10f %.6f %s %.6f %.6f", t.gain, wide ? 0.0 : t.panL,
              law ? "0.70794578" : "1", wide ? t.panL : -1.0, wide ? t.panR : 1.0);
        w.Put("ISBUS %d %d", t.folderClose ? 2 : t.folderOpen, t.folderClose ? -t.folderClose : t.folderOpen);
        if (split) w.Line("FREEMODE 1");   // moitiés gauche et droite l'une sous l'autre
        if (t.vcaLead || t.vcaFollow)
            w.Put("GROUP_FLAGS 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 %u %u", t.vcaLead, t.vcaFollow);
        w.Line("NCHAN 2");
        for (const Receive& r : t.receives)
            w.Put("AUXRECV %zu 0 %.10f %.6f 0 0 0 0 0 -1:U 0 -1 ''", r.from, r.gain, r.pan);
        w.Put("MAINSEND %d 0", t.toParent ? 1 : 0);
        for (const Clip& c : t.clips) Item(w, c, a.media[c.media], split);
        w.Line(">");
    }
    w.Line(">");
    return std::move(w.lines);
}

} // namespace ptx
