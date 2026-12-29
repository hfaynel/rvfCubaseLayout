#include "core/AudioIO.h"
#include "core/FxSlots.h"
#include "core/ChunkUtil.h"

#include <cmath>
#include <cctype>
#include <cstdint>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace rvf::audioio {

namespace {

std::vector<Bus> g_bus[2];
std::vector<ExtFx> g_fx;
bool g_fxLoaded = false;
bool g_loaded[2] = {};
constexpr const char* kKeys[2] = { "io_in", "io_out" };

// Noms échappés : ';' sépare les bus, '|' les champs
std::string Escape(const std::string& s)
{
    std::string o;
    for (const char c : s)
    {
        if (c == '%' || c == ';' || c == '|' || (unsigned char)c < 32)
        { char b[4]; std::snprintf(b, sizeof(b), "%%%02X", (unsigned char)c); o += b; }
        else o += c;
    }
    return o;
}

std::string Unescape(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '%' && i + 2 < s.size())
        {
            const char hex[3] = { s[i + 1], s[i + 2], 0 };
            o += (char)std::strtol(hex, nullptr, 16);
            i += 2;
        }
        else o += s[i];
    }
    return o;
}

void Load(Dir d)
{
    if (g_loaded[d]) return;
    g_loaded[d] = true;
    const char* v = GetExtState("rvfStudio", kKeys[d]);
    if (!v || !*v) return;
    std::string all(v);
    size_t pos = 0;
    while (pos <= all.size())
    {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        const size_t a = item.find('|'), b = a == std::string::npos ? a : item.find('|', a + 1);
        if (b == std::string::npos) continue;
        Bus bus;
        bus.channels = std::clamp(std::atoi(item.substr(0, a).c_str()), 1, 64);
        if (bus.channels > 2) bus.channels &= ~1;   // multicanal : pair (REAPER)
        bus.port = std::max(0, std::atoi(item.substr(a + 1, b - a - 1).c_str()));
        bus.name = Unescape(item.substr(b + 1));
        g_bus[d].push_back(bus);
    }
}

// Envoi matériel n° i de la piste vers ce bus ? (port, mono, et nombre de canaux au-delà de la stéréo)
bool SendMatches(MediaTrack* tr, int i, const Bus& b)
{
    const int dst = (int)GetTrackSendInfo_Value(tr, 1, i, "I_DSTCHAN");
    const bool mono = (dst & 1024) != 0;
    if ((dst & 1023) != b.port || mono != (b.channels == 1)) return false;
    if (b.channels == 1) return true;
    const int src = (int)GetTrackSendInfo_Value(tr, 1, i, "I_SRCCHAN");
    if (src < 0) return false;
    const int count = src >> 10;   // 0 = stéréo, 1 = mono, 2 = 4 canaux, 3 = 6 canaux...
    return b.channels == 2 ? count == 0 : count == b.channels / 2;
}

// Assez de canaux sur la piste pour un bus multicanal (REAPER : nombre pair, 128 au plus)
void EnsureTrackChannels(MediaTrack* tr, int channels)
{
    if (!tr || channels <= 2) return;
    const int need = std::min(128, (channels + 1) & ~1);
    if ((int)GetMediaTrackInfo_Value(tr, "I_NCHAN") < need) SetMediaTrackInfo_Value(tr, "I_NCHAN", need);
}

} // namespace

std::vector<Bus>& Buses(Dir d) { Load(d); return g_bus[d]; }

const int kSpeakerChannels[] = { 1, 2, 4, 6, 8, 10, 12, 16 };
const int kSpeakerCount = (int)(sizeof(kSpeakerChannels) / sizeof(kSpeakerChannels[0]));

const char* SpeakerName(int channels)
{
    switch (channels)
    {
    case 1:  return "Mono";
    case 2:  return "Stereo";
    case 4:  return "Quadro";
    case 6:  return "5.1";
    case 8:  return "7.1";
    case 10: return "7.1.2";
    case 12: return "7.1.4";
    default:
    {
        static char buf[24];
        std::snprintf(buf, sizeof(buf), "%d Channels", channels);
        return buf;
    }
    }
}

// Noms des canaux dans l'ordre de REAPER / Cubase (L R C LFE Ls Rs...)
std::string ChannelName(int channels, int index)
{
    static const char* const kQuad[] = { "L", "R", "Ls", "Rs" };
    static const char* const k714[] = { "L", "R", "C", "LFE", "Ls", "Rs", "Lss", "Rss", "Tfl", "Tfr", "Trl", "Trr" };
    static const char* const k712[] = { "L", "R", "C", "LFE", "Ls", "Rs", "Lss", "Rss", "Tml", "Tmr" };
    if (channels == 1) return "Mono";
    if (channels == 2) return index == 0 ? "Left" : "Right";
    if (channels == 4 && index < 4) return kQuad[index];
    if ((channels == 6 || channels == 8 || channels == 12) && index < channels) return k714[index];
    if (channels == 10 && index < 10) return k712[index];
    return "Ch " + std::to_string(index + 1);
}

// Effets externes : « canaux|envoi|retour|délai|gain envoi|gain retour|nom;... »
std::vector<ExtFx>& Effects()
{
    if (!g_fxLoaded)
    {
        g_fxLoaded = true;
        const char* v = GetExtState("rvfStudio", "io_fx");
        std::string all = v ? v : "";
        size_t pos = 0;
        while (!all.empty() && pos <= all.size())
        {
            size_t end = all.find(';', pos);
            if (end == std::string::npos) end = all.size();
            const std::string item = all.substr(pos, end - pos);
            pos = end + 1;
            std::vector<std::string> f;
            size_t a = 0;
            for (int k = 0; k < 6; ++k)
            {
                const size_t b = item.find('|', a);
                if (b == std::string::npos) break;
                f.push_back(item.substr(a, b - a));
                a = b + 1;
            }
            if (f.size() < 6) continue;
            ExtFx fx;
            fx.channels = std::clamp(std::atoi(f[0].c_str()), 1, 2);
            fx.sendPort = std::max(0, std::atoi(f[1].c_str()));
            fx.returnPort = std::max(0, std::atoi(f[2].c_str()));
            fx.delayMs = std::atof(f[3].c_str());
            fx.sendGainDb = std::atof(f[4].c_str());
            fx.returnGainDb = std::atof(f[5].c_str());
            fx.name = Unescape(item.substr(a));
            g_fx.push_back(fx);
        }
    }
    return g_fx;
}

void SaveEffects()
{
    std::string v;
    char num[160];
    for (const ExtFx& fx : Effects())
    {
        if (!v.empty()) v += ';';
        std::snprintf(num, sizeof(num), "%d|%d|%d|%.3f|%.2f|%.2f|", fx.channels, fx.sendPort, fx.returnPort, fx.delayMs, fx.sendGainDb, fx.returnGainDb);
        v += num;
        v += Escape(fx.name);
    }
    SetExtState("rvfStudio", "io_fx", v.c_str(), true);
}

bool Connected(const ExtFx& fx)
{
    return fx.sendPort + fx.channels <= NumPorts(Out) && fx.returnPort + fx.channels <= NumPorts(In);
}

void Save(Dir d)
{
    std::string v;
    for (const Bus& b : Buses(d))
    {
        if (!v.empty()) v += ';';
        v += std::to_string(b.channels) + '|' + std::to_string(b.port) + '|' + Escape(b.name);
    }
    SetExtState("rvfStudio", kKeys[d], v.c_str(), true);
}

int NumPorts(Dir d) { return d == In ? GetNumAudioInputs() : GetNumAudioOutputs(); }

const char* PortName(Dir d, int i)
{
    if (i < 0 || i >= NumPorts(d)) return "";
    const char* n = d == In ? GetInputChannelName(i) : GetOutputChannelName(i);
    return n ? n : "";
}

void DeviceName(Dir d, char* buf, int n)
{
    if (n < 1) return;
    buf[0] = 0;
    if (!GetAudioDeviceInfo(d == In ? "IDENT_IN" : "IDENT_OUT", buf, n) || !buf[0])
        std::snprintf(buf, (size_t)n, "Not Connected");
    // REAPER préfixe parfois le mode au nom du pilote (« ASIO ASIO MADIface USB ») : un seul suffit
    const char* sp = std::strchr(buf, ' ');
    if (sp && sp > buf)
    {
        const size_t w = (size_t)(sp - buf);
        if (std::strncmp(buf, sp + 1, w) == 0 && (sp[1 + w] == ' ' || sp[1 + w] == 0))
            std::memmove(buf, sp + 1, std::strlen(sp + 1) + 1);
    }
}

bool Connected(Dir d, const Bus& b) { return b.port + b.channels <= NumPorts(d); }

int RecInputOf(const Bus& b)
{
    if (b.channels > 2) return 2048 | b.port;   // multicanal : autant de canaux que la piste
    return b.channels == 2 ? (1024 | b.port) : b.port;
}

const Bus* InputBusFor(int recInput, MediaTrack* tr)
{
    if (recInput < 0 || (recInput & 4096)) return nullptr;   // aucune, MIDI
    if (recInput & 2048)
    {
        const int nch = tr ? (int)GetMediaTrackInfo_Value(tr, "I_NCHAN") : 0;
        const Bus* any = nullptr;
        for (const Bus& b : Buses(In))
            if (b.channels > 2 && b.port == (recInput & 1023))
            {
                if (b.channels == nch) return &b;
                if (!any) any = &b;
            }
        return tr ? nullptr : any;
    }
    for (const Bus& b : Buses(In)) if (RecInputOf(b) == recInput) return &b;
    return nullptr;
}

void SetRecInputBus(MediaTrack* tr, const Bus& b)
{
    if (!tr) return;
    EnsureTrackChannels(tr, b.channels);
    if (b.channels > 2 && (int)GetMediaTrackInfo_Value(tr, "I_NCHAN") != b.channels)
        SetMediaTrackInfo_Value(tr, "I_NCHAN", b.channels);   // l'entrée multicanal prend tous les canaux de la piste
    SetMediaTrackInfo_Value(tr, "I_RECINPUT", RecInputOf(b));
}

const Bus* OutputBusOf(MediaTrack* tr)
{
    if (!tr) return nullptr;
    for (int i = 0, n = GetTrackNumSends(tr, 1); i < n; ++i)
        for (const Bus& b : Buses(Out))
            if (SendMatches(tr, i, b)) return &b;
    return nullptr;
}

void ClearOutputBus(MediaTrack* tr)
{
    if (!tr) return;
    for (int i = GetTrackNumSends(tr, 1) - 1; i >= 0; --i)
        for (const Bus& b : Buses(Out))
            if (SendMatches(tr, i, b)) { RemoveTrackSend(tr, 1, i); break; }
}

void SetOutputBus(MediaTrack* tr, const Bus& b)
{
    if (!tr) return;
    ClearOutputBus(tr);
    const int i = CreateTrackSend(tr, nullptr);   // nullptr = envoi matériel
    if (i < 0) return;
    // Source : paire 1/2 de la piste (REAPER la mixe en mono vers un bus mono) ; multicanal : les
    // canaux 1..n de la piste, qu'on élargit si besoin
    EnsureTrackChannels(tr, b.channels);
    SetTrackSendInfo_Value(tr, 1, i, "I_SRCCHAN", b.channels > 2 ? (double)((b.channels / 2) << 10) : 0.0);
    SetTrackSendInfo_Value(tr, 1, i, "I_DSTCHAN", (double)(b.channels == 1 ? (1024 | b.port) : b.port));
    SetTrackSendInfo_Value(tr, 1, i, "D_VOL", 1.0);
    SetTrackSendInfo_Value(tr, 1, i, "I_SENDMODE", 0.0);   // post-fader, comme une sortie
}

// =============================================================================================
// ReaInsert : son état interne (bloc VST, 56 octets) relevé par une sonde dans REAPER :
//   uint32 0x0DDDEEEE, uint32 24 (taille de l'en-tête suivant),
//   int32 sortie G, sortie D, entrée G, entrée D (canaux de la carte, 0 = premier), int32 -1, uint32 drapeaux,
//   double délai (samples / 200000, voir kDelayScale), double volume d'envoi, double volume de retour (linéaires).
// Les ports ne sont pas des paramètres : on réécrit ce bloc (via « vst_chunk », sinon dans l'état de la piste).
namespace {

constexpr uint32_t kReaInsertMagic = 0x0DDDEEEEu;
// Délai de ReaInsert (« Additional Delay Compensation ») : samples / 200000, ni secondes ni ms
// (relevé : -1 sample = -0.000005, -4 samples = -0.00002). Paramètre 0 et bloc interne : même valeur.
constexpr double kDelayScale = 200000.0;
using chunk::Base64Encode;
using chunk::Base64Decode;

// Réécrit les ports, le délai et les gains dans un bloc ReaInsert ; false si ce n'est pas le format connu
bool PatchReaInsert(std::vector<unsigned char>& b, const ExtFx& fx)
{
    if (b.size() < 56) return false;
    uint32_t magic = 0, hdr = 0;
    std::memcpy(&magic, b.data(), 4);
    std::memcpy(&hdr, b.data() + 4, 4);
    if (magic != kReaInsertMagic || hdr != 24) return false;
    const int32_t ports[4] = { fx.sendPort, fx.channels == 2 ? fx.sendPort + 1 : -1,
                               fx.returnPort, fx.channels == 2 ? fx.returnPort + 1 : -1 };
    std::memcpy(b.data() + 8, ports, sizeof(ports));
    const double samples = std::round(fx.delayMs * SampleRate() / 1000.0);   // ReaInsert : samples entiers
    const double vals[3] = { samples / kDelayScale, std::pow(10.0, fx.sendGainDb / 20.0), std::pow(10.0, fx.returnGainDb / 20.0) };
    std::memcpy(b.data() + 32, vals, sizeof(vals));
    return true;
}

// Repli : le bloc dans l'état de la piste (ligne base64 qui commence par l'en-tête de ReaInsert)
bool PatchInTrackChunk(MediaTrack* tr, int fxIdx, const ExtFx& fx)
{
    char guid[64] = {};
    if (const GUID* g = TrackFX_GetFXGUID(tr, fxIdx)) guidToString(g, guid); else return false;
    std::vector<char> buf(1 << 20);
    while (true)
    {
        buf[0] = 0;
        if (!GetTrackStateChunk(tr, buf.data(), (int)buf.size(), false)) return false;
        if (std::strlen(buf.data()) < buf.size() - 2) break;   // tout tient dans le tampon
        if (buf.size() >= (size_t)256 << 20) return false;
        buf.resize(buf.size() * 4);
    }
    std::string chunk(buf.data());
    const size_t fxid = chunk.find(std::string("FXID ") + guid);
    if (fxid == std::string::npos) return false;
    const size_t vst = chunk.rfind("<VST", fxid);
    if (vst == std::string::npos) return false;
    // En-tête 0x0DDDEEEE + 24 en base64 : « 7u7dDRgAAAA »
    const size_t line = chunk.find("7u7dDRgAAAA", vst);
    if (line == std::string::npos || line > fxid) return false;
    const size_t eol = chunk.find_first_of("\r\n", line);
    std::vector<unsigned char> b = Base64Decode(chunk.substr(line, eol - line));
    if (!PatchReaInsert(b, fx)) return false;
    chunk.replace(line, eol - line, Base64Encode(b));
    return SetTrackStateChunk(tr, chunk.c_str(), false);
}

} // namespace

int InsertExternalEffect(MediaTrack* tr, const ExtFx& fx, int slot, int replaceFx)
{
    if (!tr) return -1;
    Undo_BeginBlock2(nullptr);
    int idx = replaceFx >= 0 ? slots::Replace(tr, replaceFx, "ReaInsert (Cockos)", "reainsert.dll")
                             : slots::InsertAtSlot(tr, "ReaInsert (Cockos)", "reainsert.dll", slot);
    if (idx >= 0)
    {
        bool ok = false;
        char cur[1024] = {};
        if (TrackFX_GetNamedConfigParm(tr, idx, "vst_chunk", cur, sizeof(cur)) && cur[0])
        {
            std::vector<unsigned char> b = Base64Decode(cur);
            if (PatchReaInsert(b, fx)) ok = TrackFX_SetNamedConfigParm(tr, idx, "vst_chunk", Base64Encode(b).c_str());
        }
        if (!ok) ok = PatchInTrackChunk(tr, idx, fx);
        if (!ok) Log("rvfCubaseLayout: ReaInsert inserted but could not be configured for \"%s\"\n", fx.name.c_str());
        // Gains aussi en paramètres (1 = envoi, 2 = retour ; 0..2 linéaire)
        TrackFX_SetParam(tr, idx, 1, std::clamp(std::pow(10.0, fx.sendGainDb / 20.0), 0.0, 2.0));
        TrackFX_SetParam(tr, idx, 2, std::clamp(std::pow(10.0, fx.returnGainDb / 20.0), 0.0, 2.0));
        TrackFX_SetNamedConfigParm(tr, idx, "renamed_name", fx.name.c_str());   // « WES COMP » dans la chaîne
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: insert external effect", -1);
    return idx;
}

double SampleRate()
{
    char buf[32] = {};
    if (GetAudioDeviceInfo("SRATE", buf, sizeof(buf)))
        if (const double sr = std::atof(buf); sr > 0.0) return sr;
    return 48000.0;
}

bool DelayFromInserted(const ExtFx& fx, double* delayMs)
{
    char name[256], ident[1024];
    for (int t = -1, n = CountTracks(nullptr); t < n; ++t)
    {
        MediaTrack* tr = t < 0 ? GetMasterTrack(nullptr) : GetTrack(nullptr, t);
        for (int i = 0, nf = TrackFX_GetCount(tr); i < nf; ++i)
        {
            name[0] = ident[0] = 0;
            if (!TrackFX_GetNamedConfigParm(tr, i, "renamed_name", name, sizeof(name)) || fx.name != name) continue;
            TrackFX_GetNamedConfigParm(tr, i, "fx_ident", ident, sizeof(ident));
            std::string low(ident);
            for (char& c : low) c = (char)std::tolower((unsigned char)c);
            if (low.find("reainsert") == std::string::npos) continue;
            double mn = 0.0, mx = 0.0;
            const double samples = std::round(TrackFX_GetParam(tr, i, 0, &mn, &mx) * kDelayScale);   // paramètre 0 = délai
            *delayMs = samples * 1000.0 / SampleRate();
            return true;
        }
    }
    return false;
}

void SetMasterOutputBus(MediaTrack* master, const Bus& b)
{
    if (!master) return;
    // Nouvelle sortie choisie : l'écoute rapide (Mid / Side / Flip) est oubliée, sinon son retour en Normal
    // recréerait les anciennes sorties à la place de celle-ci
    SetProjExtState(nullptr, "rvfStudio", "master_flip", "");
    for (int i = GetTrackNumSends(master, 1) - 1; i >= 0; --i) RemoveTrackSend(master, 1, i);
    SetOutputBus(master, b);
}

void MasterOutputLabel(MediaTrack* master, char* buf, int n)
{
    if (n < 1) return;
    if (const Bus* b = OutputBusOf(master)) { std::snprintf(buf, (size_t)n, "%s", b->name.c_str()); return; }
    const int ns = master ? GetTrackNumSends(master, 1) : 0;
    if (ns == 0) { std::snprintf(buf, (size_t)n, "None"); return; }
    // Sortie matérielle sans bus : noms des ports (« Output 1 / Output 2 »)
    const int dst = (int)GetTrackSendInfo_Value(master, 1, 0, "I_DSTCHAN");
    const int src = (int)GetTrackSendInfo_Value(master, 1, 0, "I_SRCCHAN");
    const int port = dst & 1023;
    const char* a = PortName(Out, port);
    const int count = src >= 0 && !(dst & 1024) && (src >> 10) >= 2 ? (src >> 10) * 2 : 0;
    if (dst & 1024) std::snprintf(buf, (size_t)n, "%s", *a ? a : "Not Connected");
    else if (count)
    {
        const char* c = PortName(Out, port + count - 1);
        std::snprintf(buf, (size_t)n, "%s - %s", *a ? a : "Not Connected", *c ? c : "Not Connected");
    }
    else
    {
        const char* c = PortName(Out, port + 1);
        std::snprintf(buf, (size_t)n, "%s / %s", *a ? a : "Not Connected", *c ? c : "Not Connected");
    }
    if (ns > 1) { const size_t l = std::strlen(buf); std::snprintf(buf + l, (size_t)n - l, " (+%d)", ns - 1); }
}

// --- Flip stéréo du master ---------------------------------------------------------------------------
namespace {
constexpr const char* kFlipKey = "master_flip";
struct HwSend { int src = 0, dst = 0, mode = 0; double vol = 1.0, pan = 0.0; bool mute = false, phase = false, mono = false; };

std::vector<HwSend> ReadHwSends(MediaTrack* m)
{
    std::vector<HwSend> v;
    for (int i = 0, n = GetTrackNumSends(m, 1); i < n; ++i)
    {
        HwSend h;
        h.src = (int)GetTrackSendInfo_Value(m, 1, i, "I_SRCCHAN");
        h.dst = (int)GetTrackSendInfo_Value(m, 1, i, "I_DSTCHAN");
        h.mode = (int)GetTrackSendInfo_Value(m, 1, i, "I_SENDMODE");
        h.vol = GetTrackSendInfo_Value(m, 1, i, "D_VOL");
        h.pan = GetTrackSendInfo_Value(m, 1, i, "D_PAN");
        h.mute = GetTrackSendInfo_Value(m, 1, i, "B_MUTE") != 0.0;
        h.phase = GetTrackSendInfo_Value(m, 1, i, "B_PHASE") != 0.0;
        h.mono = GetTrackSendInfo_Value(m, 1, i, "B_MONO") != 0.0;
        v.push_back(h);
    }
    return v;
}

void AddHwSend(MediaTrack* m, const HwSend& h)
{
    const int i = CreateTrackSend(m, nullptr);
    if (i < 0) return;
    SetTrackSendInfo_Value(m, 1, i, "I_SRCCHAN", h.src);
    SetTrackSendInfo_Value(m, 1, i, "I_DSTCHAN", h.dst);
    SetTrackSendInfo_Value(m, 1, i, "I_SENDMODE", h.mode);
    SetTrackSendInfo_Value(m, 1, i, "D_VOL", h.vol);
    SetTrackSendInfo_Value(m, 1, i, "D_PAN", h.pan);
    SetTrackSendInfo_Value(m, 1, i, "B_MUTE", h.mute ? 1.0 : 0.0);
    SetTrackSendInfo_Value(m, 1, i, "B_PHASE", h.phase ? 1.0 : 0.0);
    SetTrackSendInfo_Value(m, 1, i, "B_MONO", h.mono ? 1.0 : 0.0);
}

// Sortie stéréo : source d'une paire (pas multicanal, pas mono), destination d'une paire (pas mono)
bool IsStereoSend(const HwSend& h) { return h.src >= 0 && (h.src >> 10) == 0 && !(h.dst & 1024); }

std::string FlipState()
{
    char buf[2048] = {};
    GetProjExtState(nullptr, "rvfStudio", kFlipKey, buf, sizeof(buf));
    return buf;
}
} // namespace

bool MasterOutputStereo(MediaTrack* master)
{
    if (!master) return false;
    if (const Bus* b = OutputBusOf(master)) return b->channels == 2;
    const std::vector<HwSend> v = ReadHwSends(master);
    return !v.empty() && std::all_of(v.begin(), v.end(), IsStereoSend);
}

Listen MasterListen(MediaTrack* master)
{
    if (!master) return Listen::Normal;
    const std::string st = FlipState();
    if (st.rfind("out|", 0) == 0) return Listen::Flip;        // format du 23/11 (flip seul)
    if (st.rfind("out:mid|", 0) == 0) return Listen::Mid;
    if (st.rfind("out:side|", 0) == 0) return Listen::Side;
    if (st.rfind("out:flip|", 0) == 0) return Listen::Flip;
    // Première version (22/11/2026) : largeur du master à -100 % (« W -100% ») ; reconnue pour pouvoir revenir
    if (!st.empty() && GetMediaTrackInfo_Value(master, "I_PANMODE") == 5.0 && GetMediaTrackInfo_Value(master, "D_WIDTH") < -0.99)
        return Listen::Flip;
    return Listen::Normal;
}

namespace {
// Retour en Normal : sorties d'avant recréées telles quelles (ou, première version, mode / largeur / pan)
void RestoreOutputs(MediaTrack* master)
{
    const std::string st = FlipState();
    const size_t bar = st.find('|');
    if (st.rfind("out", 0) == 0 && bar != std::string::npos)
    {
        for (int i = GetTrackNumSends(master, 1) - 1; i >= 0; --i) RemoveTrackSend(master, 1, i);
        size_t p = bar + 1;
        while (p < st.size())
        {
            size_t e = st.find('|', p);
            if (e == std::string::npos) e = st.size();
            HwSend h;
            int mute = 0, phase = 0, mono = 0;
            if (std::sscanf(st.substr(p, e - p).c_str(), "%d %d %d %lf %lf %d %d %d", &h.src, &h.dst, &h.mode, &h.vol, &h.pan, &mute, &phase, &mono) == 8)
            {
                h.mute = mute != 0; h.phase = phase != 0; h.mono = mono != 0;
                AddHwSend(master, h);
            }
            p = e + 1;
        }
    }
    else if (!st.empty())
    {
        double mode = -1.0, width = 1.0, pan = GetMediaTrackInfo_Value(master, "D_PAN");
        std::sscanf(st.c_str(), "%lf %lf %lf", &mode, &width, &pan);
        SetMediaTrackInfo_Value(master, "I_PANMODE", mode);
        SetMediaTrackInfo_Value(master, "D_WIDTH", width);
        SetMediaTrackInfo_Value(master, "D_PAN", pan);
    }
    SetProjExtState(nullptr, "rvfStudio", kFlipKey, "");
}
} // namespace

void SetMasterListen(MediaTrack* master, Listen mode)
{
    if (!master) return;
    if (MasterListen(master) != Listen::Normal) RestoreOutputs(master);
    if (mode == Listen::Normal) { TrackList_AdjustWindows(false); return; }

    const std::vector<HwSend> v = ReadHwSends(master);
    if (v.empty() || !std::all_of(v.begin(), v.end(), IsStereoSend)) { TrackList_AdjustWindows(false); return; }   // multicanal
    std::string save = mode == Listen::Mid ? "out:mid" : mode == Listen::Side ? "out:side" : "out:flip";
    for (const HwSend& h : v)
    {
        char b[160];
        std::snprintf(b, sizeof(b), "|%d %d %d %.10g %.10g %d %d %d", h.src, h.dst, h.mode, h.vol, h.pan, h.mute ? 1 : 0, h.phase ? 1 : 0, h.mono ? 1 : 0);
        save += b;
    }
    save += "|";
    SetProjExtState(nullptr, "rvfStudio", kFlipKey, save.c_str());
    for (int i = GetTrackNumSends(master, 1) - 1; i >= 0; --i) RemoveTrackSend(master, 1, i);
    for (const HwSend& h : v)
    {
        const int srcCh = h.src & 1023, port = h.dst & 1023;
        // Sorties mono : un canal du master vers un port (pan et mono sans objet)
        auto mono = [&](int ch, int dstPort, double gain, bool invert) {
            HwSend o = h;
            o.src = 1024 | ch;
            o.dst = 1024 | dstPort;
            o.vol = h.vol * gain;
            o.pan = 0.0;
            o.mono = false;
            o.phase = h.phase != invert;
            AddHwSend(master, o);
        };
        if (mode == Listen::Flip)
        {
            mono(srcCh, port + 1, 1.0, false);   // gauche -> port de droite
            mono(srcCh + 1, port, 1.0, false);   // droite -> port de gauche
        }
        else
        {
            // (G + D) / 2 ou (G - D) / 2 sur les deux ports : chaque canal à -6 dB vers chacun
            const bool side = mode == Listen::Side;
            for (int dp : { port, port + 1 })
            {
                mono(srcCh, dp, 0.5, false);
                mono(srcCh + 1, dp, 0.5, side);
            }
        }
    }
    TrackList_AdjustWindows(false);
}

void OpenWindow()
{
    if (const int cmd = NamedCommandLookup("_RVF_STUDIO_AUDIOCONNECTIONS"); cmd && GetToggleCommandState(cmd) != 1)
        Main_OnCommand(cmd, 0);
}

} // namespace rvf::audioio
