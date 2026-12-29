#include "views/MidiPreview.h"
#include "core/ReaperApi.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Verrou d'un aperçu (preview_register_t) : section critique sous Windows, mutex récursif sous macOS
namespace {
inline void PreviewLockInit(preview_register_t& r)
{
#ifdef _WIN32
    InitializeCriticalSection(&r.cs);
#else
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&r.mutex, &a);
    pthread_mutexattr_destroy(&a);
#endif
}
#ifdef _WIN32
inline void PreviewLock(preview_register_t& r) { EnterCriticalSection(&r.cs); }
inline void PreviewUnlock(preview_register_t& r) { LeaveCriticalSection(&r.cs); }
inline void PreviewLockFree(preview_register_t& r) { DeleteCriticalSection(&r.cs); }
#else
inline void PreviewLock(preview_register_t& r) { pthread_mutex_lock(&r.mutex); }
inline void PreviewUnlock(preview_register_t& r) { pthread_mutex_unlock(&r.mutex); }
inline void PreviewLockFree(preview_register_t& r) { pthread_mutex_destroy(&r.mutex); }
#endif
} // namespace

namespace rvf::midiprev {

namespace {

// Contexte de lecture d'un bloc d'état REAPER (lignes de texte), pour PCM_source::LoadState
class LinesContext : public ProjectStateContext
{
public:
    explicit LinesContext(std::vector<std::string> lines) : m_lines(std::move(lines)) {}
    void  AddLine(const char*, ...) override {}
    int   GetLine(char* buf, int buflen) override
    {
        if (m_pos >= m_lines.size() || buflen < 1) return -1;
        std::snprintf(buf, (size_t)buflen, "%s", m_lines[m_pos++].c_str());
        return 0;
    }
    INT64 GetOutputSize() override { return 0; }
    int   GetTempFlag() override { return 0; }
    void  SetTempFlag(int) override {}

private:
    std::vector<std::string> m_lines;
    size_t m_pos = 0;
};

// Piste sans instrument (ni sortie MIDI matérielle) : le MIDI ne ferait aucun son. On joue à la place
// une sinusoïde générique (attaque courte, décroissance douce), en aperçu de piste aussi : elle passe
// par le volume et la sortie de la piste. Ce n'est pas un effet ajouté à la piste.
class SineSource : public PCM_source
{
public:
    SineSource(std::vector<double> freqs, double length) : m_freqs(std::move(freqs)), m_len(length) {}
    PCM_source* Duplicate() override { return new SineSource(m_freqs, m_len); }
    bool        IsAvailable() override { return true; }
    const char* GetType() override { return "RVFSINE"; }
    bool        SetFileName(const char*) override { return false; }
    int         GetNumChannels() override { return 2; }
    double      GetSampleRate() override { return 48000.0; }
    double      GetLength() override { return m_len; }
    int         PropertiesWindow(HWND) override { return 0; }
    void        GetPeakInfo(PCM_source_peaktransfer_t* b) override { if (b) b->peaks_out = 0; }
    void        SaveState(ProjectStateContext*) override {}
    int         LoadState(const char*, ProjectStateContext*) override { return -1; }
    void        Peaks_Clear(bool) override {}
    int         PeaksBuild_Begin() override { return 0; }
    int         PeaksBuild_Run() override { return 0; }
    void        PeaksBuild_Finish() override {}

    void GetSamples(PCM_source_transfer_t* b) override
    {
        if (!b || !b->samples || b->length <= 0 || b->nch <= 0) return;
        const double sr = b->samplerate > 0.0 ? b->samplerate : 48000.0;
        // Niveau modéré, réparti entre les notes
        const double amp = 0.22 / std::sqrt((double)std::max<size_t>(1, m_freqs.size()));
        constexpr double kTwoPi = 6.283185307179586;
        for (int i = 0; i < b->length; ++i)
        {
            const double t = b->time_s + i / sr;
            double v = 0.0;
            if (t >= 0.0 && t < m_len)
            {
                // Enveloppe : 6 ms d'attaque, décroissance exponentielle, 60 ms de relâchement à la fin
                const double env = std::min(1.0, t / 0.006) * std::exp(-2.2 * t) * std::min(1.0, (m_len - t) / 0.06);
                for (const double f : m_freqs) v += std::sin(kTwoPi * f * t);
                v *= amp * env;
            }
            for (int c = 0; c < b->nch; ++c) b->samples[i * b->nch + c] = (ReaSample)v;
        }
        b->samples_out = b->length;
    }

private:
    std::vector<double> m_freqs;
    double m_len;
};

// La piste fait-elle du son avec du MIDI ? Instrument sur la piste, sortie MIDI vers un synthé
// matériel, send qui transmet le MIDI (piste d'instrument séparée), ou dossier parent qui en a un.
// Sinon l'aperçu MIDI serait muet : on joue la sinusoïde.
bool TrackPlaysMidi(MediaTrack* track, int depth = 0)
{
    if (!track || depth > 8) return false;
    if (TrackFX_GetInstrument(track) >= 0) return true;
    if (GetMediaTrackInfo_Value(track, "I_MIDIHWOUT") >= 0.0) return true;
    for (int i = 0, n = GetTrackNumSends(track, 0); i < n; ++i)
        if (((int)GetTrackSendInfo_Value(track, 0, i, "I_MIDIFLAGS") & 31) != 31) return true;   // 31 = MIDI coupé
    if (GetMediaTrackInfo_Value(track, "B_MAINSEND") != 0.0)
        if (MediaTrack* parent = GetParentTrack(track)) return TrackPlaysMidi(parent, depth + 1);
    return false;
}

// Projet courant (onglet actif) : un aperçu est lancé et arrêté dans le même projet, même si
// l'utilisateur a changé d'onglet entre-temps (nullptr visait le nouvel onglet : l'aperçu continuait
// dans l'ancien avec un registre libéré)
ReaProject* CurrentProject() { return EnumProjects(-1, nullptr, 0); }

void StopPreviewIn(ReaProject* proj, preview_register_t* reg)
{
    // Projet fermé depuis : ses aperçus ont disparu avec lui
    if (proj && !ValidatePtr2(nullptr, proj, "ReaProject*")) return;
    StopTrackPreview2(proj, reg);
}

// Piste encore présente dans son projet (le projet peut ne plus être l'onglet actif)
bool TrackAlive(ReaProject* proj, MediaTrack* track)
{
    if (!track || !proj || !ValidatePtr2(nullptr, proj, "ReaProject*")) return false;
    return ValidatePtr2(proj, track, "MediaTrack*");
}

struct Preview
{
    preview_register_t reg{};
    PCM_source* src = nullptr;
    ReaProject* proj = nullptr;   // projet où l'aperçu joue
    DWORD stopAt = 0;
    bool active = false;
    bool csInit = false;
    bool midi = false;            // source MIDI (sinon sinusoïde)
    bool stopping = false;        // note-off en cours d'envoi, arrêt réel à stopAt
};
Preview g_p;
// Notes MIDI de l'aperçu en cours : arrêter l'aperçu ne coupe pas les notes que l'instrument a déjà
// reçues (pas de note-off), la note précédente continuait donc de sonner. La suivante commence par
// leurs note-off et un « all notes off ».
std::vector<int> g_held;
MediaTrack* g_heldTrack = nullptr;   // piste qui a reçu ces notes
ReaProject* g_heldProj = nullptr;    // et son projet

void Stop()
{
    if (g_p.active) StopPreviewIn(g_p.proj, &g_p.reg);
    g_p.active = false;
    g_p.stopping = false;
    g_p.midi = false;
    g_p.proj = nullptr;
    delete g_p.src;
    g_p.src = nullptr;
    if (g_p.csInit) { PreviewLockFree(g_p.reg); g_p.csInit = false; }
}

// Définis plus bas : source de note-off, et note-off des notes tenues envoyés à
// une autre piste (aperçu ponctuel à part)
PCM_source* BuildFlushSource(const std::vector<int>& notes, double bpm);
void FlushHeld(ReaProject* proj, MediaTrack* track, const std::vector<int>& notes);

} // namespace

// Joue des notes ensemble, puis « all notes off ». lengthTicks à 960 par noire.
void PlayNotes(MediaTrack* track, const std::vector<int>& pitches, int velocity, int lengthTicks, DWORD holdMs)
{
    Stop();
    ReaProject* proj = CurrentProject();
    // Notes encore tenues sur une autre piste (ou dans un autre onglet) : leurs note-off y sont envoyés
    // par un aperçu à part (avant, elles étaient oubliées et continuaient de sonner)
    if (!g_held.empty() && (g_heldTrack != track || g_heldProj != proj))
    {
        if (TrackAlive(g_heldProj, g_heldTrack)) FlushHeld(g_heldProj, g_heldTrack, g_held);
        g_held.clear();
    }
    if (pitches.empty() || !track || !ValidatePtr2(proj, track, "MediaTrack*")) return;
    velocity = std::clamp(velocity, 1, 127);
    PCM_source* src = nullptr;
    const bool midi = TrackPlaysMidi(track);
    if (!midi)
    {
        // Pas d'instrument : sinusoïde générique, durée selon la longueur demandée (à 120 BPM)
        std::vector<double> freqs;
        for (const int p : pitches) freqs.push_back(440.0 * std::pow(2.0, (std::clamp(p, 0, 127) - 69) / 12.0));
        src = new SineSource(std::move(freqs), std::max(0.25, lengthTicks / 960.0 * 0.5 + 0.15));
    }
    else
    {
        src = PCM_Source_CreateFromType("MIDI");
        if (!src) return;
        // Lignes « E delta statut data1 data2 » : deltas en ticks depuis l'évènement précédent
        std::vector<std::string> lines = { "HASDATA 1 960 QN" };
        char ln[48];
        for (const int p : g_held)   // couper les notes précédentes (même piste : vu plus haut)
        {
            std::snprintf(ln, sizeof(ln), "E 0 80 %02x 00", std::clamp(p, 0, 127));
            lines.push_back(ln);
        }
        if (!g_held.empty()) lines.push_back("E 0 b0 7b 00");
        g_held = pitches;
        g_heldTrack = track;
        g_heldProj = proj;
        for (const int p : pitches)
        {
            std::snprintf(ln, sizeof(ln), "E 0 90 %02x %02x", std::clamp(p, 0, 127), velocity);
            lines.push_back(ln);
        }
        for (size_t k = 0; k < pitches.size(); ++k)
        {
            std::snprintf(ln, sizeof(ln), "E %d 80 %02x 00", k == 0 ? lengthTicks : 0, std::clamp(pitches[k], 0, 127));
            lines.push_back(ln);
        }
        lines.push_back("E 1 b0 7b 00");
        lines.push_back(">");
        LinesContext ctx(std::move(lines));
        if (src->LoadState("<SOURCE MIDI", &ctx) < 0) { delete src; return; }
    }

    std::memset(&g_p.reg, 0, sizeof(g_p.reg));
    PreviewLockInit(g_p.reg);
    g_p.csInit = true;
    g_p.reg.src = src;
    g_p.reg.m_out_chan = -1;          // aperçu de piste : sortie = la piste ci-dessous
    g_p.reg.preview_track = track;
    g_p.reg.volume = 1.0;
    g_p.reg.curpos = 0.0;
    g_p.reg.loop = false;
    g_p.src = src;
    g_p.midi = midi;
    if (!PlayTrackPreview2Ex(proj, &g_p.reg, 0, 0.0)) { Stop(); return; }
    g_p.active = true;
    g_p.proj = proj;
    // Source MIDI en noires : sa durée suit le tempo du projet. À tempo lent, holdMs (pensé vers
    // 120 BPM) coupait la note avant son note-off : on attend au moins la durée réelle + la fin du son.
    if (g_p.midi)
    {
        const double t0 = GetCursorPosition();
        const double secs = TimeMap2_QNToTime(proj, TimeMap2_timeToQN(proj, t0) + lengthTicks / 960.0) - t0;
        if (secs > 0.0 && secs < 60.0) holdMs = std::max<DWORD>(holdMs, (DWORD)(secs * 1000.0) + 500);
    }
    g_p.stopAt = GetTickCount() + holdMs;
}

void PlayNote(MediaTrack* track, int pitch, int velocity)
{
    // Une double-croche ; ~0,1 à 0,3 s selon le tempo, plus la fin du son
    PlayNotes(track, { std::clamp(pitch, 0, 127) }, velocity, 240, 700);
}

// --- Note-off envoyés à part -----------------------------------------------------------------------
namespace {

// Source de note-off : note-off des notes données, pédale relâchée et « all notes off »
// sur leurs canaux. Arrêter l'aperçu seul ne coupe pas les notes déjà reçues par l'instrument
// (Kontakt continuait de sonner).
PCM_source* BuildFlushSource(const std::vector<int>& notes, double bpm)
{
    std::vector<std::string> lines = { "HASDATA 1 960 QN" };
    char ln[64];
    bool chans[16] = {};
    for (const int k : notes)
    {
        const int chan = (k >> 8) & 15, pitch = k & 127;
        std::snprintf(ln, sizeof(ln), "E 0 %02x %02x 00", 0x80 | chan, pitch);
        lines.push_back(ln);
        chans[chan] = true;
    }
    for (int c = 0; c < 16; ++c)
        if (chans[c])
        {
            std::snprintf(ln, sizeof(ln), "E 0 %02x 40 00", 0xB0 | c); lines.push_back(ln);   // sustain relâché
            std::snprintf(ln, sizeof(ln), "E 0 %02x 7b 00", 0xB0 | c); lines.push_back(ln);   // all notes off
        }
    lines.push_back("E 480 b0 7b 00");   // une croche : le temps que l'aperçu joue ce qui précède
    std::snprintf(ln, sizeof(ln), "IGNTEMPO 1 %.6f 4 4", std::max(1.0, bpm));
    lines.push_back(ln);
    lines.push_back(">");
    PCM_source* src = PCM_Source_CreateFromType("MIDI");
    if (!src) return nullptr;
    LinesContext ctx(std::move(lines));
    if (src->LoadState("<SOURCE MIDI", &ctx) < 0) { delete src; return nullptr; }
    return src;
}

// Note-off envoyés par un second aperçu (une fois, 0,2 s) : écoute de notes passée sur une autre piste
struct Flush
{
    preview_register_t reg{};
    PCM_source* src = nullptr;
    ReaProject* proj = nullptr;   // projet où l'aperçu joue
    DWORD stopAt = 0;
    bool active = false;
};
Flush g_noteFlush;   // notes tenues de l'écoute de notes (PlayNotes), sur leur ancienne piste

void FlushStop(Flush& f)
{
    if (!f.active) return;
    StopPreviewIn(f.proj, &f.reg);
    PreviewLockFree(f.reg);
    delete f.src;
    f = Flush{};
}

void FlushNotes(Flush& f, ReaProject* proj, MediaTrack* track, const std::vector<int>& notes, double bpm)
{
    if (notes.empty() || !TrackAlive(proj, track)) return;
    FlushStop(f);
    PCM_source* src = BuildFlushSource(notes, bpm);
    if (!src) return;
    std::memset(&f.reg, 0, sizeof(f.reg));
    PreviewLockInit(f.reg);
    f.reg.src = src;
    f.reg.m_out_chan = -1;
    f.reg.preview_track = track;
    f.reg.volume = 1.0;
    f.src = src;
    if (!PlayTrackPreview2Ex(proj, &f.reg, 0, 0.0))
    {
        PreviewLockFree(f.reg);
        delete src;
        f = Flush{};
        return;
    }
    f.proj = proj;
    f.active = true;
    f.stopAt = GetTickCount() + 200;
}
void FlushHeld(ReaProject* proj, MediaTrack* track, const std::vector<int>& notes)
{
    FlushNotes(g_noteFlush, proj, track, notes, 120.0);
}

} // namespace

void Poll()
{
    if (g_p.active && (int)(GetTickCount() - g_p.stopAt) >= 0)
    {
        // Aperçu MIDI : avant d'arrêter, la source est remplacée par les note-off des notes tenues
        // L'arrêt réel a lieu 0,2 s plus tard. Une note encore tenue (tempo très
        // lent, durée mal estimée) ne reste donc jamais bloquée.
        PCM_source* flush = (g_p.midi && !g_p.stopping && !g_held.empty()) ? BuildFlushSource(g_held, 120.0) : nullptr;
        if (flush)
        {
            PreviewLock(g_p.reg);
            PCM_source* old = g_p.reg.src;
            g_p.reg.src = flush;
            g_p.reg.curpos = 0.0;
            g_p.reg.loop = false;
            PreviewUnlock(g_p.reg);
            delete old;
            g_p.src = flush;
            g_p.stopping = true;
            g_p.stopAt = GetTickCount() + 200;   // g_held gardé : une note jouée d'ici là les recoupe
        }
        else { Stop(); g_held.clear(); }
    }
    if (g_noteFlush.active && (int)(GetTickCount() - g_noteFlush.stopAt) >= 0) FlushStop(g_noteFlush);
}

void StopAll() { Stop(); FlushStop(g_noteFlush); }

} // namespace rvf::midiprev
