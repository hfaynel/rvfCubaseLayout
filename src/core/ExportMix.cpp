#include "core/ExportMix.h"
#include "core/AudioIO.h"
#include "core/CrashLog.h"
#include "core/ChunkUtil.h"
#include "core/DelayComp.h"
#include "core/PathUtil.h"
#include "core/Guids.h"

#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace rvf::exportmix {

namespace {

constexpr int kCmdRenderDialog = 40015;   // File: Render project to disk...
constexpr int kCmdRenderLast = 42230;     // File: Render project, using the most recent render settings, auto-close render dialog
constexpr int kIdSpeedCombo = 1001;       // fenêtre Render : vitesse (0 = Online render, 1 = Offline render, full speed)
constexpr int kIdSaveSettings = 1450;     // fenêtre Render : « Save settings »

std::string g_message;
bool g_busy = false;

struct Job
{
    Settings s;
    void (*onDone)(bool) = nullptr;
    std::vector<std::string> prevSelection;   // GUID des pistes sélectionnées avant l'export
    bool constrainWas = false;
    std::vector<std::string> targets;
    std::vector<std::wstring> backups;   // anciens fichiers mis de côté (« Always Overwrite »), chemin d'origine
    // Réglages de rendu du projet avant l'export, rétablis à la fin (la fenêtre Render de REAPER les
    // retrouve tels que l'utilisateur les avait laissés)
    struct SavedRender { bool ok = false; double num[8] = {}; std::string format, file, pattern; } saved;
    int step = 0;
    DWORD t0 = 0;
    HWND dialog = nullptr;
    UINT_PTR timer = 0;
} g_job;

using guid::TrackByGuid;

using path::Wide;

bool FileExists(const std::string& p)
{
    return GetFileAttributesW(Wide(p).c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string JoinPath(const std::string& dir, const std::string& file)
{
    if (dir.empty()) return file;
    const char last = dir.back();
    return (last == '\\' || last == '/') ? dir + file : dir + path::Native("\\") + file;
}

// Plusieurs fichiers : nom + piste et / ou région (motifs de REAPER)
std::string Pattern(const Settings& s, const std::string& base)
{
    std::string p = base;
    const bool stems = !s.trackGuids.empty() && (s.includeMaster || s.trackGuids.size() > 1);
    if (stems) p += " - $track";
    if (s.range == CycleMarkers) p += " - $region";
    return p;
}

// Fichiers du type exporté dans le dossier (« *.wav », « *.mp3 »)
std::wstring ExtPattern(const Settings& s)
{
    const char* e = FileExtension(s);
    return L"\\*" + std::wstring(e, e + std::strlen(e));
}

std::string UniqueBase(const Settings& s)
{
    const std::string base = s.name.empty() ? std::string("Mixdown") : s.name;
    // Nom unique : seulement pour un fichier seul (les motifs $track / $region sont résolus par REAPER)
    if (!s.uniqueNames || Pattern(s, base) != base) return base;
    if (!FileExists(JoinPath(s.path, base + FileExtension(s)))) return base;
    for (int k = 2; k < 1000; ++k)
    {
        const std::string b = base + " " + std::to_string(k);
        if (!FileExists(JoinPath(s.path, b + FileExtension(s)))) return b;
    }
    return base;
}

// Fichiers exportés (.wav / .mp3) du dossier écrits depuis « since » (REAPER ne donne pas la liste des stems)
std::vector<std::string> WrittenSince(const std::string& dir, const std::wstring& pattern, const FILETIME& since)
{
    std::vector<std::string> out;
    const int n = MultiByteToWideChar(CP_UTF8, 0, dir.c_str(), -1, nullptr, 0);
    std::wstring wdir((size_t)std::max(0, n - 1), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, dir.c_str(), -1, wdir.data(), n);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((wdir + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &since) < 0) continue;
        const std::wstring full = wdir + L"\\" + fd.cFileName;
        const int m = WideCharToMultiByte(CP_UTF8, 0, full.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string u((size_t)std::max(0, m - 1), '\0');
        if (m > 1) WideCharToMultiByte(CP_UTF8, 0, full.c_str(), -1, u.data(), m, nullptr, nullptr);
        out.push_back(path::Native(u));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

constexpr const char* kRenderNum[8] = { "RENDER_SETTINGS", "RENDER_BOUNDSFLAG", "RENDER_STARTPOS", "RENDER_ENDPOS",
                                         "RENDER_SRATE", "RENDER_CHANNELS", "RENDER_ADDTOPROJ", "RENDER_DITHER" };

std::string ProjInfoString(const char* key)
{
    std::vector<char> buf(1 << 16);
    GetSetProjectInfo_String(nullptr, key, buf.data(), false);
    return buf.data();
}

void SaveRenderSettings(Job& j)
{
    for (int i = 0; i < 8; ++i) j.saved.num[i] = GetSetProjectInfo(nullptr, kRenderNum[i], 0.0, false);
    j.saved.format = ProjInfoString("RENDER_FORMAT");
    j.saved.file = ProjInfoString("RENDER_FILE");
    j.saved.pattern = ProjInfoString("RENDER_PATTERN");
    j.saved.ok = true;
}

void RestoreRenderSettings(Job& j)
{
    if (!j.saved.ok) return;
    for (int i = 0; i < 8; ++i) GetSetProjectInfo(nullptr, kRenderNum[i], j.saved.num[i], true);
    GetSetProjectInfo_String(nullptr, "RENDER_FORMAT", j.saved.format.data(), true);
    GetSetProjectInfo_String(nullptr, "RENDER_FILE", j.saved.file.data(), true);
    GetSetProjectInfo_String(nullptr, "RENDER_PATTERN", j.saved.pattern.data(), true);
    j.saved.ok = false;
}

// Anciens fichiers mis de côté : supprimés si le nouveau a été écrit, sinon remis en place (export
// annulé ou raté : l'export précédent n'est pas perdu)
void SettleBackups(Job& j)
{
    for (const std::wstring& orig : j.backups)
    {
        const std::wstring bak = orig + L".rvfbak";
        if (GetFileAttributesW(orig.c_str()) != INVALID_FILE_ATTRIBUTES) DeleteFileW(bak.c_str());
        else MoveFileW(bak.c_str(), orig.c_str());
    }
    j.backups.clear();
}

void Finish(bool ok, const std::string& msg)
{
    Job& j = g_job;
    if (j.timer) { KillTimer(nullptr, j.timer); j.timer = 0; }
    SettleBackups(j);
    RestoreRenderSettings(j);
    // Sélection de pistes et contrainte d'avant
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) SetTrackSelected(GetTrack(nullptr, i), false);
    for (const std::string& g : j.prevSelection)
        if (MediaTrack* t = TrackByGuid(g)) SetTrackSelected(t, true);
    if (j.constrainWas && !dcomp::IsActive()) dcomp::SetActive(true);
    g_message = msg;
    g_busy = false;
    crash::Note("export: %s", msg.c_str());
    if (ok && j.s.after == OpenFolder && !j.s.path.empty())
    {
        const int n = MultiByteToWideChar(CP_UTF8, 0, j.s.path.c_str(), -1, nullptr, 0);
        std::wstring w((size_t)std::max(0, n - 1), L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, j.s.path.c_str(), -1, w.data(), n);
        ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (j.onDone) j.onDone(ok);
}

HWND FindRenderDialog()
{
    struct Ctx { HWND found = nullptr; DWORD pid = GetCurrentProcessId(); } ctx;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        Ctx* c = (Ctx*)lp;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != c->pid || !IsWindowVisible(h)) return TRUE;
        // Reconnue par sa structure, pas par son titre (traduit par les packs de langue) : boîte de
        // dialogue avec la liste de vitesse (1001) et le bouton « Save settings » (1450)
        char cls[32] = {};
        GetClassNameA(h, cls, sizeof(cls));
        if (std::strcmp(cls, "#32770") != 0) return TRUE;
        HWND combo = GetDlgItem(h, kIdSpeedCombo), save = GetDlgItem(h, kIdSaveSettings);
        if (!combo || !save) return TRUE;
        char cc[32] = {}, bc[32] = {};
        GetClassNameA(combo, cc, sizeof(cc));
        GetClassNameA(save, bc, sizeof(bc));
        if (_stricmp(cc, "ComboBox") == 0 && _stricmp(bc, "Button") == 0) { c->found = h; return FALSE; }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.found;
}

// Réglages de rendu du projet et fichiers visés. Appelé au départ puis de nouveau juste avant le
// rendu : « Save settings » de la fenêtre Render réécrit tous les réglages tels qu'elle les affiche
// (le mode stems y est perdu), et REAPER ne donne la liste des fichiers stems qu'après coup.
void ApplySettings(Job& j)
{
    ReaProject* p = nullptr;
    int mode = 0;   // master seul
    // Stems : la fenêtre Render de REAPER enregistre 3 pour « Selected tracks (stems) » et 1 pour
    // « Master mix and stems » (la valeur 2 seule de la documentation n'est pas reconnue)
    if (!j.s.trackGuids.empty()) mode = j.s.includeMaster ? 1 : 3;
    const int cur = (int)GetSetProjectInfo(p, "RENDER_SETTINGS", 0.0, false);
    GetSetProjectInfo(p, "RENDER_SETTINGS", (double)((cur & ~(1 | 2 | 8 | 32 | 64 | 128 | 4096 | 8192)) | mode), true);
    if (j.s.range == EntireProject) GetSetProjectInfo(p, "RENDER_BOUNDSFLAG", 1.0, true);
    else if (j.s.range == CycleMarkers) GetSetProjectInfo(p, "RENDER_BOUNDSFLAG", 3.0, true);
    else
    {
        double a = 0.0, b = 0.0;
        GetSet_LoopTimeRange2(nullptr, false, true, &a, &b, false);           // locators = boucle
        if (b <= a) GetSet_LoopTimeRange2(nullptr, false, false, &a, &b, false);   // sinon la sélection de temps
        if (b > a)
        {
            GetSetProjectInfo(p, "RENDER_BOUNDSFLAG", 0.0, true);
            GetSetProjectInfo(p, "RENDER_STARTPOS", a, true);
            GetSetProjectInfo(p, "RENDER_ENDPOS", b, true);
        }
        else GetSetProjectInfo(p, "RENDER_BOUNDSFLAG", 1.0, true);
    }
    // Fréquence : 0 = celle du projet. REAPER, avec 0, rend à sa fréquence par défaut (44,1 kHz) quand le
    // projet n'en impose pas : on passe la vraie (celle du projet, sinon celle de la carte son)
    double srate = (double)j.s.sampleRate;
    if (srate <= 0.0)
        srate = GetSetProjectInfo(p, "PROJECT_SRATE_USE", 0.0, false) != 0.0 ? GetSetProjectInfo(p, "PROJECT_SRATE", 0.0, false)
                                                                             : audioio::SampleRate();
    GetSetProjectInfo(p, "RENDER_SRATE", srate, true);
    GetSetProjectInfo(p, "RENDER_CHANNELS", (double)std::clamp(j.s.channels, 1, 64), true);
    const int add = (int)GetSetProjectInfo(p, "RENDER_ADDTOPROJ", 0.0, false);
    GetSetProjectInfo(p, "RENDER_ADDTOPROJ", (double)(j.s.after == AddToProject ? (add | 1) : (add & ~1)), true);
    std::string fmt;
    if (j.s.fileType == Mp3)
    {
        // MP3 (LAME) : « l3pm » + 7 entiers, relevés dans la fenêtre Render de REAPER (« Save settings ») :
        // débit CBR (VBR : débit minimal 32), options (0), q de LAME (2 = défaut), mode (-1 CBR, 0 VBR,
        // 4 ABR), qualité VBR (9 - index : 0 = 100 %), débit maximal, débit ABR (0)
        const bool vbr = j.s.mp3Mode == Mp3Vbr;
        const int br = std::clamp(j.s.mp3Bitrate, 8, 320);
        int v[7] = { vbr ? 32 : br, 0, 2, vbr ? 0 : -1, vbr ? 9 - std::clamp(j.s.mp3Quality, 0, 9) : 4, vbr ? 320 : br, 0 };
        // Best quality = mode « Maximum bitrate/quality » de la fenêtre Render : 320 kb/s, q = 10
        if (j.s.mp3Best) { const int best[7] = { 320, 0, 10, -1, 4, 320, 0 }; std::memcpy(v, best, sizeof(v)); }
        unsigned char b[4 + sizeof(v)] = { 'l', '3', 'p', 'm' };
        std::memcpy(b + 4, v, sizeof(v));
        fmt = chunk::Base64Encode(b, sizeof(b));
    }
    else
    {
        // WAV : « evaw », bits (16 / 24 / 32 = virgule flottante), puis les options par défaut de REAPER
        const unsigned char wav[7] = { 'e', 'v', 'a', 'w', (unsigned char)(j.s.bitDepth == 16 ? 16 : j.s.bitDepth == 32 ? 32 : 24), 0, 1 };
        fmt = chunk::Base64Encode(wav, sizeof(wav));
    }
    GetSetProjectInfo_String(p, "RENDER_FORMAT", fmt.data(), true);
    std::string path = j.s.path, pattern = Pattern(j.s, UniqueBase(j.s));
    GetSetProjectInfo_String(p, "RENDER_FILE", path.data(), true);
    GetSetProjectInfo_String(p, "RENDER_PATTERN", pattern.data(), true);

    // Fichiers visés ; « Always Overwrite » : les anciens sont mis de côté (sinon REAPER demande),
    // supprimés ou remis en place à la fin (SettleBackups)
    std::vector<char> buf(1 << 16);
    GetSetProjectInfo_String(p, "RENDER_TARGETS", buf.data(), false);
    std::string all(buf.data());
    size_t pos = 0;
    while (pos < all.size())
    {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        if (end > pos) j.targets.push_back(all.substr(pos, end - pos));
        pos = end + 1;
    }
    if (!j.s.uniqueNames)
        for (const std::string& t : j.targets)
            if (FileExists(t))
            {
                const std::wstring w = Wide(t);
                const std::wstring bak = w + L".rvfbak";
                DeleteFileW(bak.c_str());   // reste d'un export interrompu
                if (MoveFileW(w.c_str(), bak.c_str())) j.backups.push_back(w);
                else DeleteFileW(w.c_str());   // fichier verrouillé ailleurs : comme avant
            }

}

// Étapes : 1 = attendre la fenêtre Render (régler la vitesse, enregistrer, fermer) ; 2 = attendre sa
// fermeture, puis rendre (appel bloquant : REAPER affiche sa progression) et tout rétablir.
void CALLBACK OnTimer(HWND, UINT, UINT_PTR, DWORD)
{
    Job& j = g_job;
    if (j.step == 1)
    {
        HWND d = FindRenderDialog();
        if (!d)
        {
            if (GetTickCount() - j.t0 > 5000) Finish(false, "Export failed: REAPER's render window did not open");
            return;
        }
        HWND combo = GetDlgItem(d, kIdSpeedCombo);
        SendMessage(combo, CB_SETCURSEL, j.s.realtime ? 0 : 1, 0);
        SendMessage(d, WM_COMMAND, MAKEWPARAM(kIdSpeedCombo, CBN_SELCHANGE), (LPARAM)combo);
        if (HWND save = GetDlgItem(d, kIdSaveSettings)) SendMessage(save, BM_CLICK, 0, 0);
        PostMessage(d, WM_COMMAND, IDCANCEL, 0);
        j.dialog = d;
        j.step = 2;
        j.t0 = GetTickCount();
        return;
    }
    if (j.step == 2)
    {
        if (IsWindow(j.dialog) && IsWindowVisible(j.dialog))
        {
            if (GetTickCount() - j.t0 > 5000) Finish(false, "Export failed: REAPER's render window did not close");
            return;
        }
        KillTimer(nullptr, j.timer);
        j.timer = 0;
        j.step = 3;
        crash::Note("export: render (%s)", j.s.realtime ? "real time" : "offline");
        j.targets.clear();
        ApplySettings(j);   // réglages réécrits par « Save settings » : on les remet
        FILETIME since;
        GetSystemTimeAsFileTime(&since);
        ULARGE_INTEGER u;
        u.LowPart = since.dwLowDateTime; u.HighPart = since.dwHighDateTime;
        u.QuadPart -= 20000000ull;   // 2 s de marge (horloge du système de fichiers)
        since.dwLowDateTime = u.LowPart; since.dwHighDateTime = u.HighPart;
        Main_OnCommand(kCmdRenderLast, 0);   // rend la main à la fin du rendu
        j.targets = WrittenSince(j.s.path, ExtPattern(j.s), since);
        const int written = (int)j.targets.size();
        char msg[600];
        if (written == 0) std::snprintf(msg, sizeof(msg), "Export cancelled or failed (no file written)");
        else if (j.targets.size() == 1) std::snprintf(msg, sizeof(msg), "Exported: %s", j.targets[0].c_str());
        else std::snprintf(msg, sizeof(msg), "Exported %d files to %s", written, j.s.path.c_str());
        Finish(written > 0, msg);
    }
}

} // namespace

bool HasHardwareInserts()
{
    // Analyse de tous les plugins du projet : refaite quand le projet change, au plus une fois par
    // seconde sinon (la fenêtre Export la demande à chaque image)
    static int psc = -1;
    static DWORD tick = 0;
    static bool value = false;
    const int now = GetProjectStateChangeCount(nullptr);
    const DWORD t = GetTickCount();
    if (now == psc && t - tick < 1000) return value;
    psc = now;
    tick = t;
    value = false;
    for (const dcomp::FxInfo& f : dcomp::Scan())
        if (f.hardware && f.enabled) { value = true; break; }
    return value;
}

bool Busy() { return g_busy; }
const std::string& LastMessage() { return g_message; }

std::string PreviewName(const Settings& s)
{
    const std::string base = UniqueBase(s);
    return Pattern(s, base) + FileExtension(s);
}

const char* FileExtension(const Settings& s) { return s.fileType == Mp3 ? ".mp3" : ".wav"; }

void Start(const Settings& s, void (*onDone)(bool))
{
    if (g_busy) return;
    if (s.path.empty()) { g_message = "Choose a folder (Path) first"; if (onDone) onDone(false); return; }
    g_busy = true;
    g_message = "Exporting...";
    Job& j = g_job;
    j = Job{};
    j.s = s;
    j.onDone = onDone;

    // Sélection de pistes d'avant (rétablie à la fin) ; pistes à exporter sélectionnées
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); IsTrackSelected(t)) j.prevSelection.push_back(guid::TrackGuid(t));
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) SetTrackSelected(GetTrack(nullptr, i), false);
    for (const std::string& g : s.trackGuids)
        if (MediaTrack* t = TrackByGuid(g)) SetTrackSelected(t, true);

    // Constrain Delay Compensation : coupé pendant l'export (les plugins à grosse latence reviennent)
    j.constrainWas = dcomp::IsActive();
    if (j.constrainWas && s.releaseConstrain) dcomp::SetActive(false);
    else j.constrainWas = false;   // rien à rétablir

    SaveRenderSettings(j);
    ApplySettings(j);

    // Vitesse : fenêtre Render de REAPER (ouverte puis refermée par le minuteur), puis rendu
    j.step = 1;
    j.t0 = GetTickCount();
    j.timer = SetTimer(nullptr, 0, 40, OnTimer);
    PostMessage(GetMainHwnd(), WM_COMMAND, kCmdRenderDialog, 0);
}

} // namespace rvf::exportmix
