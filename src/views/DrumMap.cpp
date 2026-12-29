#include "views/DrumMap.h"
#include "core/ReaperApi.h"
#include "core/ExtData.h"
#include "core/Deferred.h"
#include "core/PathUtil.h"
#include "views/TrackUtil.h"
#include "ui/Widgets.h"   // Tooltip

#include "imgui.h"   // GetFrameCount : cache des réglages pendant la frame

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <commdlg.h>   // GetSaveFileNameW (fenêtre « Enregistrer sous »)
#include <string>
#include <utility>
#include <vector>

namespace rvf::drum {

namespace {

// Table GM (General MIDI, canal 10), noms de la GM Map de Cubase
const char* const kGm[] = {
    "Acoustic Bass Drum", "Bass Drum", "Side Stick", "Acoustic Snare", "Hand Clap", "Electric Snare",       // 35..40
    "Low Floor Tom", "Closed Hi-Hat", "High Floor Tom", "Pedal Hi-Hat", "Low Tom", "Open Hi-Hat",            // 41..46
    "Low Middle Tom", "High Middle Tom", "Crash Cymbal 1", "High Tom", "Ride Cymbal 1", "Chinese Cymbal",   // 47..52
    "Ride Bell", "Tambourine", "Splash Cymbal", "Cowbell", "Crash Cymbal 2", "Vibraslap",                   // 53..58
    "Ride Cymbal 2", "High Bongo", "Low Bongo", "Mute High Conga", "Open High Conga", "Low Conga",            // 59..64
    "High Timbale", "Low Timbale", "High Agogo", "Low Agogo", "Cabasa", "Maracas",                           // 65..70
    "Short Whistle", "Long Whistle", "Short Guiro", "Long Guiro", "Claves", "High Wood Block",               // 71..76
    "Low Wood Block", "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle",                          // 77..81
};
constexpr int kGmFirst = 35, kGmCount = (int)(sizeof(kGm) / sizeof(kGm[0]));

// Cache : une lecture par piste et par frame (l'éditeur interroge les réglages plusieurs fois)
MediaTrack* g_cacheTr = nullptr;
int g_cacheFrame = -1;
Settings g_cache;

Settings Read(MediaTrack* tr)
{
    Settings st;
    // MIDI Map : « none », « gm », « track » ; absente = anciens réglages (mode Drum + noms)
    const std::string map = ext::Get(tr, "P_EXT:rvf_midimap");
    if (map.empty())
    {
        st.drum = ext::Flag(tr, "P_EXT:rvf_drum");
        st.gm = ext::Get(tr, "P_EXT:rvf_drum_names") != "none";
    }
    else
    {
        st.drum = map == "gm" || map == "track";
        st.gm = map != "track";
    }
    st.namedOnly = ext::Get(tr, "P_EXT:rvf_drum_rows") == "named";
    // « hauteur:q hauteur:q ... »
    const std::string q = ext::Get(tr, "P_EXT:rvf_drumq");
    const char* p = q.c_str();
    while (*p)
    {
        char* end = nullptr;
        const long pitch = std::strtol(p, &end, 10);
        if (end == p || *end != ':') break;
        p = end + 1;
        const long v = std::strtol(p, &end, 10);
        if (end == p) break;
        if (pitch >= 0 && pitch < 128 && v >= 0 && v < kQCount) st.q[pitch] = (signed char)v;
        p = end;
        while (*p == ' ') ++p;
    }
    return st;
}

void PostNames(MediaTrack* tr, std::vector<std::pair<int, std::string>> names, bool clearFirst, const char* undo)
{
    deferred::Post([tr, names, clearFirst, undo] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        if (clearFirst) for (int p = 0; p < 128; ++p) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, "");
        for (const auto& [p, n] : names) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, n.c_str());
        g_cacheFrame = -1;
        trk::UndoPoint(undo);
    });
}

} // namespace

Settings Get(MediaTrack* tr)
{
    if (!tr) return Settings();
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -2;
    if (tr != g_cacheTr || frame != g_cacheFrame || frame == -2)
    {
        g_cache = Read(tr);
        g_cacheTr = tr;
        g_cacheFrame = frame;
    }
    return g_cache;
}

namespace {
// Écrit les réglages dans la piste (après la frame : appelée depuis deferred)
void Write(MediaTrack* tr, const Settings& st)
{
    std::string q;
    for (int p = 0; p < 128; ++p)
        if (st.q[p] >= 0) { if (!q.empty()) q += ' '; q += std::to_string(p) + ':' + std::to_string((int)st.q[p]); }
    ext::Set(tr, "P_EXT:rvf_midimap", !st.drum ? "none" : st.gm ? "gm" : "track");
    ext::Set(tr, "P_EXT:rvf_drum", "");          // anciens réglages (remplacés par rvf_midimap)
    ext::Set(tr, "P_EXT:rvf_drum_names", "");
    ext::Set(tr, "P_EXT:rvf_drum_rows", st.namedOnly ? "named" : "");
    ext::Set(tr, "P_EXT:rvf_drumq", q);
    g_cacheFrame = -1;
    MarkProjectDirty(nullptr);
}
} // namespace

void Set(MediaTrack* tr, const Settings& st, const char* undo)
{
    deferred::Post([tr, st, undo] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        Write(tr, st);
        trk::UndoPoint(undo);
    });
}

const char* GmName(int pitch)
{
    const int k = pitch - kGmFirst;
    return (k >= 0 && k < kGmCount) ? kGm[k] : nullptr;
}

std::string TrackName(MediaTrack* tr, int pitch)
{
    if (!tr || pitch < 0 || pitch > 127) return {};
    const char* n = GetTrackMIDINoteNameEx(nullptr, tr, pitch, 0);
    return n ? std::string(n) : std::string();
}

std::string Name(MediaTrack* tr, int pitch, bool gm)
{
    std::string n = TrackName(tr, pitch);
    if (n.empty() && gm) if (const char* g = GmName(pitch)) n = g;
    return n;
}

void ApplyGmNames(MediaTrack* tr)
{
    std::vector<std::pair<int, std::string>> names;
    for (int k = 0; k < kGmCount; ++k) names.push_back({ kGmFirst + k, kGm[k] });
    PostNames(tr, std::move(names), false, "rvfCubaseLayout: GM note names");
}

void SetName(MediaTrack* tr, int pitch, const std::string& name)
{
    if (pitch < 0 || pitch > 127) return;
    PostNames(tr, { { pitch, name } }, false, "rvfCubaseLayout: rename note");
}

namespace {
// Valeur d'un attribut name="key" ... value="..." dans un bloc XML ("" si absent)
std::string XmlValue(const std::string& block, const char* key)
{
    const std::string tag = std::string("name=\"") + key + "\"";
    const size_t k = block.find(tag);
    if (k == std::string::npos) return {};
    const size_t v = block.find("value=\"", k);
    const size_t close = block.find('>', k);
    if (v == std::string::npos || v > close) return {};
    const size_t e = block.find('"', v + 7);
    if (e == std::string::npos) return {};
    // Entités XML de base
    std::string raw = block.substr(v + 7, e - v - 7), out;
    for (size_t i = 0; i < raw.size(); ++i)
    {
        if (raw[i] == '&')
        {
            static const std::pair<const char*, char> ent[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
            bool done = false;
            for (const auto& [n, c] : ent)
                if (raw.compare(i, std::strlen(n), n) == 0) { out += c; i += std::strlen(n) - 1; done = true; break; }
            if (done) continue;
        }
        out += raw[i];
    }
    return out;
}

// Blocs <item>...</item> de la liste <list name="key" ...> (premier niveau seulement)
std::vector<std::string> XmlListItems(const std::string& xml, const char* key)
{
    std::vector<std::string> items;
    const size_t l = xml.find(std::string("<list name=\"") + key + "\"");
    if (l == std::string::npos) return items;
    const size_t end = xml.find("</list>", l);
    size_t p = l;
    while (true)
    {
        const size_t a = xml.find("<item>", p);
        if (a == std::string::npos || a > end) break;
        const size_t b = xml.find("</item>", a);
        if (b == std::string::npos || b > end) break;
        items.push_back(xml.substr(a, b - a));
        p = b + 7;
    }
    return items;
}

// Quantize de Cubase (Grid, Type) -> index des valeurs Q de l'éditeur (-1 : pas d'équivalent)
// Grid : 0 = 1/1 ... 6 = 1/64 ; Type : 0 = normal, 1 = triolet (1/4 T, 1/8 T, 1/16 T seulement)
int QIndexFromCubase(int grid, int type)
{
    if (type == 0 && grid >= 0 && grid <= 6) return grid;
    if (type == 1 && grid >= 2 && grid <= 4) return grid + 5;
    return -1;
}
} // namespace

void ImportDrm(MediaTrack* tr)
{
    deferred::Post([tr] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        char fn[4096] = {};
        if (!GetUserFileNameForRead(fn, "Import Cubase drum map", "*.drm") || !fn[0]) return;
        wchar_t wfn[4096] = {};
        if (!MultiByteToWideChar(CP_UTF8, 0, fn, -1, wfn, 4096)) return;
        FILE* f = _wfopen(wfn, L"rb");
        if (!f) return;
        std::string xml;
        char buf[8192];
        for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) xml.append(buf, n);
        std::fclose(f);
        if (xml.find("<DrumMap") == std::string::npos) { ShowMessageBox("This file is not a Cubase drum map.", "Import drum map", 0); return; }

        // Valeurs de quantize de la map ; la première est celle par défaut (les sons qui l'utilisent suivent la barre)
        std::vector<int> quant;
        for (const std::string& it : XmlListItems(xml, "Quantize"))
            quant.push_back(QIndexFromCubase(std::atoi(XmlValue(it, "Grid").c_str()), std::atoi(XmlValue(it, "Type").c_str())));

        Settings st = Read(tr);
        st.drum = true;
        st.gm = false;   // les noms de la map remplacent le GM
        for (signed char& q : st.q) q = -1;
        std::vector<std::pair<int, std::string>> names;
        for (const std::string& it : XmlListItems(xml, "Map"))
        {
            const std::string inStr = XmlValue(it, "INote");
            if (inStr.empty()) continue;
            const int in = std::atoi(inStr.c_str());   // note jouée / affichée (O-Note : pas de remap en lecture)
            if (in < 0 || in > 127) continue;
            const std::string name = XmlValue(it, "Name");
            if (!name.empty()) names.push_back({ in, name });
            const int qi = std::atoi(XmlValue(it, "QuantizeIndex").c_str());
            if (qi > 0 && qi < (int)quant.size() && quant[(size_t)qi] >= 0) st.q[in] = (signed char)quant[(size_t)qi];
        }
        if (names.empty()) { ShowMessageBox("No sound names in this drum map.", "Import drum map", 0); return; }
        for (int p = 0; p < 128; ++p) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, "");
        for (const auto& [p, n] : names) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, n.c_str());
        Write(tr, st);
        trk::UndoPoint("rvfCubaseLayout: import drum map");
    });
}

namespace {
using path::Wide;

// Fenêtre « Enregistrer sous » de Windows, ouverte dans <ressources REAPER>/MIDINoteNames (dossier des
// fichiers de noms de REAPER, créé au besoin). "" si annulé.
std::wstring SaveDialog(const wchar_t* title, const wchar_t* filter, const wchar_t* ext, const std::string& defName)
{
    std::wstring dir = Wide(std::string(GetResourcePath()) + "\\MIDINoteNames");
    CreateDirectoryW(dir.c_str(), nullptr);
    wchar_t file[4096] = {};
    std::wstring name = Wide(defName);
    for (wchar_t& c : name) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    wcsncpy_s(file, name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetMainHwnd();
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrInitialDir = dir.c_str();
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = ext;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&ofn) ? std::wstring(file) : std::wstring();
}

std::string XmlEscape(const std::string& s)
{
    std::string o;
    for (const char c : s)
        switch (c)
        {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    return o;
}

// Nom de fichier proposé : nom de la piste
std::string DefaultName(MediaTrack* tr)
{
    char n[256] = {};
    GetTrackName(tr, n, sizeof(n));
    return n[0] ? n : "MIDI Map";
}
} // namespace

void SaveNamesFile(MediaTrack* tr)
{
    deferred::Post([tr] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        const Settings st = Read(tr);
        const std::wstring fn = SaveDialog(L"Save note names", L"REAPER note names (*.txt)\0*.txt\0", L"txt", DefaultName(tr));
        if (fn.empty()) return;
        FILE* f = _wfopen(fn.c_str(), L"wb");
        if (!f) { ShowMessageBox("Cannot write this file.", "Save note names", 0); return; }
        std::fputs("# MIDI note/CC name map\r\n", f);
        for (int p = 0; p < 128; ++p)
        {
            const std::string n = Name(tr, p, st.drum && st.gm);   // noms affichés (GM Map : GM compris)
            if (!n.empty()) std::fprintf(f, "%d %s\r\n", p, n.c_str());
        }
        std::fclose(f);
    });
}

void ExportDrm(MediaTrack* tr)
{
    deferred::Post([tr] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        const Settings st = Read(tr);
        const std::string title = DefaultName(tr);
        const std::wstring fn = SaveDialog(L"Export Cubase drum map", L"Cubase drum map (*.drm)\0*.drm\0", L"drm", title);
        if (fn.empty()) return;
        // Quantize : le premier = 1/16 (sons qui suivent la barre), puis chaque Snap propre à un son
        // index Q de l'éditeur -> Grid / Type de Cubase (inverse de QIndexFromCubase)
        std::vector<int> quant = { 4 };
        auto quantIndex = [&](int qi) {
            if (qi < 0) return 0;
            for (size_t k = 1; k < quant.size(); ++k) if (quant[k] == qi) return (int)k;
            quant.push_back(qi);
            return (int)quant.size() - 1;
        };
        int qOf[128];
        for (int p = 0; p < 128; ++p) qOf[p] = quantIndex(st.q[p]);
        std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<DrumMap>\r\n";
        x += "   <string name=\"Name\" value=\"" + XmlEscape(title) + "\" wide=\"true\"/>\r\n";
        x += "   <list name=\"Quantize\" type=\"list\">\r\n";
        for (size_t k = 0; k < quant.size(); ++k)
        {
            const int qi = k == 0 ? 4 : quant[k];
            const int grid = qi <= 6 ? qi : qi - 5, type = qi <= 6 ? 0 : 1;
            x += "      <item>\r\n         <int name=\"Grid\" value=\"" + std::to_string(grid) + "\"/>\r\n"
                 "         <int name=\"Type\" value=\"" + std::to_string(type) + "\"/>\r\n"
                 "         <float name=\"Swing\" value=\"0\"/>\r\n         <int name=\"Legato\" value=\"50\"/>\r\n      </item>\r\n";
        }
        x += "   </list>\r\n   <list name=\"Map\" type=\"list\">\r\n";
        for (int p = 0; p < 128; ++p)
        {
            const std::string n = Name(tr, p, st.drum && st.gm);
            const std::string ps = std::to_string(p);
            x += "      <item>\r\n"
                 "         <int name=\"INote\" value=\"" + ps + "\"/>\r\n"
                 "         <int name=\"ONote\" value=\"" + ps + "\"/>\r\n"
                 "         <int name=\"Channel\" value=\"9\"/>\r\n"
                 "         <float name=\"Length\" value=\"200\"/>\r\n"
                 "         <int name=\"Mute\" value=\"0\"/>\r\n"
                 "         <int name=\"DisplayNote\" value=\"" + ps + "\"/>\r\n"
                 "         <int name=\"HeadSymbol\" value=\"0\"/>\r\n"
                 "         <int name=\"Voice\" value=\"0\"/>\r\n"
                 "         <int name=\"PortIndex\" value=\"0\"/>\r\n"
                 "         <string name=\"Name\" value=\"" + XmlEscape(n) + "\" wide=\"true\"/>\r\n"
                 "         <int name=\"QuantizeIndex\" value=\"" + std::to_string(qOf[p]) + "\"/>\r\n"
                 "      </item>\r\n";
        }
        x += "   </list>\r\n   <list name=\"Order\" type=\"int\">\r\n";
        for (int p = 0; p < 128; ++p) x += "      <item value=\"" + std::to_string(p) + "\"/>\r\n";
        x += "   </list>\r\n   <list name=\"OutputDevices\" type=\"list\">\r\n      <item>\r\n"
             "         <string name=\"DeviceName\" value=\"Default Device\"/>\r\n"
             "         <string name=\"PortName\" value=\"Default Port\"/>\r\n      </item>\r\n   </list>\r\n"
             "   <int name=\"Flags\" value=\"0\"/>\r\n</DrumMap>\r\n";
        FILE* f = _wfopen(fn.c_str(), L"wb");
        if (!f) { ShowMessageBox("Cannot write this file.", "Export drum map", 0); return; }
        std::fwrite(x.data(), 1, x.size(), f);
        std::fclose(f);
    });
}

const char* MapLabel(const Settings& st) { return !st.drum ? "No MIDI Map" : st.gm ? "GM Map" : "Track names"; }

void MapMenuItems(MediaTrack* tr)
{
    Settings st = Get(tr);
    auto pick = [&](bool on, bool gm) {
        if (st.drum == on && (!on || st.gm == gm)) return;
        st.drum = on; st.gm = gm;
        Set(tr, st, "rvfCubaseLayout: MIDI Map");
    };
    if (ImGui::MenuItem("No MIDI Map", nullptr, !st.drum)) pick(false, st.gm);
    if (ImGui::IsItemHovered()) ui::Tooltip("Keyboard");
    if (ImGui::MenuItem("GM Map", nullptr, st.drum && st.gm)) pick(true, true);
    if (ImGui::IsItemHovered()) ui::Tooltip("Note names of the track, General MIDI names for the others");
    if (ImGui::MenuItem("Track names", nullptr, st.drum && !st.gm)) pick(true, false);
    if (ImGui::IsItemHovered()) ui::Tooltip("Note names of the track only (REAPER note names)");
    ImGui::Separator();
    // Fichiers : noms de REAPER (.txt) et Drum Maps de Cubase (.drm), chargement et export
    if (ImGui::MenuItem("Load note names (.txt)...")) { if (!st.drum) pick(true, false); LoadNamesFile(tr); }
    if (ImGui::IsItemHovered()) ui::Tooltip("REAPER note name file (.txt) -> note names of the track");
    if (ImGui::MenuItem("Save note names (.txt)...")) SaveNamesFile(tr);
    if (ImGui::IsItemHovered()) ui::Tooltip("The names shown in the MIDI editor -> REAPER note name file (.txt),\nalso readable by REAPER's MIDI editor");
    if (ImGui::MenuItem("Load Cubase drum map (.drm)...")) ImportDrm(tr);
    if (ImGui::IsItemHovered()) ui::Tooltip("Names and Snap of the sounds -> this track (map: Track names).\nNot loaded: O-Note remapping, mute, order, output and channel of the sounds\n(REAPER cannot do them without a plugin)");
    if (ImGui::MenuItem("Export Cubase drum map (.drm)...")) ExportDrm(tr);
    if (ImGui::IsItemHovered()) ui::Tooltip("Names and Snap of the sounds -> Cubase drum map (.drm), without remapping");
    ImGui::Separator();
    if (ImGui::MenuItem("Write GM names to the track")) ApplyGmNames(tr);
    if (ImGui::IsItemHovered()) ui::Tooltip("Stored as the note names of the track (also shown by REAPER's MIDI editor)");
    if (ImGui::MenuItem("Clear track note names")) ClearNames(tr);
}

void RowsMenuItems(MediaTrack* tr)
{
    Settings st = Get(tr);
    if (ImGui::MenuItem("All notes", nullptr, !st.namedOnly) && st.namedOnly)   { st.namedOnly = false; Set(tr, st, "rvfCubaseLayout: MIDI Map rows"); }
    if (ImGui::MenuItem("Named sounds", nullptr, st.namedOnly) && !st.namedOnly) { st.namedOnly = true;  Set(tr, st, "rvfCubaseLayout: MIDI Map rows"); }
}

void ClearNames(MediaTrack* tr)
{
    PostNames(tr, {}, true, "rvfCubaseLayout: clear note names");
}

void LoadNamesFile(MediaTrack* tr)
{
    // Dialogue de fichier : hors du dessin ImGui (boucle de messages modale)
    deferred::Post([tr] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        char fn[4096] = {};
        if (!GetUserFileNameForRead(fn, "Load note names", "*.txt") || !fn[0]) return;
        wchar_t wfn[4096] = {};
        if (!MultiByteToWideChar(CP_UTF8, 0, fn, -1, wfn, 4096)) return;
        FILE* f = _wfopen(wfn, L"rb");
        if (!f) return;
        // Format de REAPER : « 36 Kick » par ligne ; # = commentaire ; lignes CC ignorées
        std::vector<std::pair<int, std::string>> names;
        char line[1024];
        while (std::fgets(line, sizeof(line), f))
        {
            const char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!std::isdigit((unsigned char)*p)) continue;
            char* end = nullptr;
            const long pitch = std::strtol(p, &end, 10);
            if (pitch < 0 || pitch > 127 || (*end != ' ' && *end != '\t')) continue;
            std::string n(end);
            const size_t b = n.find_first_not_of(" \t");
            const size_t e = n.find_last_not_of(" \t\r\n");
            if (b == std::string::npos || e < b) continue;
            names.push_back({ (int)pitch, n.substr(b, e - b + 1) });
        }
        std::fclose(f);
        if (names.empty()) return;
        for (int p = 0; p < 128; ++p) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, "");
        for (const auto& [p, n] : names) SetTrackMIDINoteNameEx(nullptr, tr, p, -1, n.c_str());
        g_cacheFrame = -1;
        trk::UndoPoint("rvfCubaseLayout: load note names");
    });
}

} // namespace rvf::drum
