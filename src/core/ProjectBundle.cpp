#include "core/ProjectBundle.h"
#include "core/CrashLog.h"
#include "core/PathUtil.h"
#include "core/ReaperApi.h"
#ifndef _WIN32
#include "platform/mac/MacExtras.h"
#endif

#include <windows.h>
#include <commdlg.h>    // GetSaveFileNameW / GetOpenFileNameW
#include <shellapi.h>   // ShellExecuteW

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace rvf::bundle {

namespace {

namespace fs = std::filesystem;

using path::Wide;
using path::Narrow;

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::wstring LowerW(std::wstring s)
{
#ifdef _WIN32
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
#else
    for (wchar_t& c : s) c = (wchar_t)std::towlower((wint_t)c);
#endif
    return s;
}

std::string SizeText(unsigned long long bytes)
{
    char b[32];
    if (bytes >= 1024ull * 1024 * 1024) std::snprintf(b, sizeof(b), "%.2f GB", bytes / (1024.0 * 1024 * 1024));
    else std::snprintf(b, sizeof(b), "%.1f MB", bytes / (1024.0 * 1024));
    return b;
}

std::wstring Stamp()   // 20261122_154210
{
    const time_t now = time(nullptr);
    tm lt{};
    localtime_s(&lt, &now);
    wchar_t b[32];
    wcsftime(b, 32, L"%Y%m%d_%H%M%S", &lt);
    return b;
}

unsigned long long FileSize(const std::wstring& p)
{
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    return GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa) ? ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow : 0;
}

// Fermeture de REAPER (Shutdown) : les travaux en arrière-plan s'arrêtent au plus tôt
std::atomic<bool> g_cancel{ false };

#ifdef _WIN32
// Job Object des tar.exe : tués avec REAPER (KILL_ON_JOB_CLOSE : le handle se ferme à la fin du
// processus, même après un plantage), plus de tar.exe orphelin qui continue d'écrire des Go
HANDLE TarJob()
{
    static const HANDLE h = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        if (j)
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(j, JobObjectExtendedLimitInformation, &li, sizeof(li));
        }
        return j;
    }();
    return h;
}
#endif

// Le thread du travail en cours, gardé pour que Shutdown l'attende. Jamais détruit joignable :
// si Shutdown n'a pas été appelé, il est détaché à la fin du processus (sinon std::terminate)
struct Worker
{
    std::thread t;
    ~Worker() { if (t.joinable()) t.detach(); }
};
Worker g_worker;

template <class Fn, class Arg>
void StartWorker(Fn fn, const Arg& arg)
{
    if (g_worker.t.joinable()) g_worker.t.join();   // le précédent a fini (done), à quelques instructions près
    g_worker.t = std::thread(fn, arg);
}

#ifdef _WIN32
constexpr const char* kTar = "tar.exe";
constexpr const char* kNoTar = "Could not start tar.exe (Windows 10 or later is needed).";
constexpr const char* kFiles = "Explorer";
constexpr wchar_t kSep = L'\\';
#else
constexpr const char* kTar = "tar";
constexpr const char* kNoTar = "Could not start /usr/bin/tar.";
constexpr const char* kFiles = "Finder";
constexpr wchar_t kSep = L'/';
#endif

// Lance le bsdtar du système (tar.exe de Windows, /usr/bin/tar du Mac) et attend la fin ; tick appelé toutes les 200 ms.
// Code de sortie, -1 si non lancé.
template <class Tick>
int RunTar(const std::vector<std::wstring>& args, Tick tick)
{
#ifndef _WIN32
    std::vector<std::string> a{ "/usr/bin/tar" };
    for (const std::wstring& s : args) a.push_back(Narrow(s));
    return mac::RunProcess(a, [&tick] { if (g_cancel) return false; tick(); return true; });
#else
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\"";
    for (const std::wstring& s : args) cmd += L" \"" + s + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Suspendu le temps de le mettre dans le Job Object (avant qu'il ne fasse quoi que ce soit)
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) return -1;
    if (HANDLE job = TarJob()) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT)
    {
        if (g_cancel) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); break; }
        tick();
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
#endif
}

bool FilesEqual(const std::wstring& a, const std::wstring& b)
{
    if (FileSize(a) != FileSize(b)) return false;
    FILE* fa = _wfopen(a.c_str(), L"rb");
    FILE* fb = _wfopen(b.c_str(), L"rb");
    bool eq = fa && fb;
    if (eq)
    {
        std::vector<char> ba(1 << 20), bb(1 << 20);
        for (;;)
        {
            const size_t na = fread(ba.data(), 1, ba.size(), fa), nb = fread(bb.data(), 1, bb.size(), fb);
            if (na != nb || memcmp(ba.data(), bb.data(), na) != 0) { eq = false; break; }
            if (na == 0) break;
        }
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return eq;
}

// --- Travail en arrière-plan (ne touche pas à REAPER) ---------------------------------------------
struct Job
{
    bool load = false;    // false : création d'un bundle ; true : chargement
    int phase = 0;        // chargement : 1 = extraction, 2 = fusion dans le dossier local

    // Création
    std::wstring stage;   // dossier caché de préparation (contient root)
    std::wstring folder;  // nom du dossier du projet dans le zip
    std::wstring zip;
    std::vector<std::pair<std::wstring, std::wstring>> files;   // source -> destination (dans root)
    unsigned long long totalBytes = 0;
    std::vector<std::string> missing;
    bool notePluginFiles = false;
    bool pathChanged = false;

    // Chargement
    std::wstring extract;     // dossier caché d'extraction (à côté du zip)
    std::wstring srcRoot;     // dossier du projet dans l'extraction
    std::wstring target;      // dossier local mis à jour
    std::wstring rppName;     // <projet>.rpp
    std::wstring backupDir;   // Backups\rvfBundle_<date>
    bool reopenNoPrompt = false;
    bool resumed = false;     // fusion interrompue (REAPER fermé) reprise au démarrage suivant
    bool reloadOpen = false;  // reprise : le projet de ce dossier était ouvert, rechargé à la fin
    int nNew = 0, nReplaced = 0, nSame = 0;

    // Bilan, lu par Poll() une fois done
    std::atomic<bool> done{ false };
    std::atomic<float> progress{ 0.f };
    std::atomic<unsigned long long> copied{ 0 };
    std::mutex mx;
    std::vector<std::string> failed;
    std::string error;
    unsigned long long zipBytes = 0;
};

std::shared_ptr<Job> g_job;   // travail en cours ou bilan à afficher

constexpr float kCopyShare = 0.7f;   // création : part de la copie dans la progression (le reste : compression)

void Fail(Job& j, const std::string& e)
{
    std::lock_guard<std::mutex> lk(j.mx);
    j.error = e;
}

DWORD CALLBACK CopyProgress(LARGE_INTEGER, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, LPVOID ctx)
{
    Job* j = (Job*)ctx;
    const unsigned long long now = j->copied.load() + (unsigned long long)done.QuadPart;
    if (j->totalBytes)
    {
        const float f = (float)std::min(1.0, (double)now / (double)j->totalBytes);
        j->progress = j->load ? 0.5f + 0.5f * f : kCopyShare * f;
    }
    return g_cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

void WorkCreate(std::shared_ptr<Job> j)
{
    // 1. Médias : lien physique (même volume, instantané) sinon copie
    std::error_code ec;
    for (const auto& [src, dst] : j->files)
    {
        if (g_cancel) break;
        const unsigned long long sz = FileSize(src);
        fs::create_directories(fs::path(dst).parent_path(), ec);
        if (!CreateHardLinkW(dst.c_str(), src.c_str(), nullptr))
        {
            BOOL cancel = FALSE;
            if (!CopyFileExW(src.c_str(), dst.c_str(), CopyProgress, j.get(), &cancel, 0))
            {
                std::lock_guard<std::mutex> lk(j->mx);
                j->failed.push_back(Narrow(src));
            }
        }
        j->copied += sz;
        if (j->totalBytes) j->progress = kCopyShare * (float)std::min(1.0, (double)j->copied.load() / (double)j->totalBytes);
    }
    j->progress = kCopyShare;

    // 2. Compression, format choisi par l'extension .zip ; progression estimée : taille du zip / médias.
    // Noms en UTF-8 (drapeau du zip) : sinon bsdtar les écrit dans la page de code DOS, et l'Explorateur
    // ou une autre machine lisaient « piŠge » pour « piège ».
    DeleteFileW(j->zip.c_str());
    const int code = g_cancel ? 1 : RunTar({ L"-a", L"-c", L"-f", j->zip, L"--options", L"zip:hdrcharset=UTF-8", L"-C", j->stage, j->folder }, [&j] {
        if (j->totalBytes)
            j->progress = kCopyShare + (1.f - kCopyShare) * (float)std::min(0.98, (double)FileSize(j->zip) / (double)j->totalBytes);
    });
    if (code < 0) Fail(*j, kNoTar);
    else if (code != 0 || !FileSize(j->zip)) Fail(*j, std::string(kTar) + " could not create the zip (exit code " + std::to_string(code) + ").");
    else j->zipBytes = FileSize(j->zip);
    if (g_cancel) DeleteFileW(j->zip.c_str());   // REAPER fermé pendant la création : pas de zip incomplet

    // 3. Ménage : le dossier de préparation (liens physiques et copies seulement, jamais les originaux)
    fs::remove_all(fs::path(j->stage), ec);
    j->progress = 1.f;
    j->done = true;
}

void WorkExtract(std::shared_ptr<Job> j)
{
    j->progress = 0.05f;
    const unsigned long long zipSz = FileSize(j->zip);
    // Progression estimée : taille extraite / taille du zip (l'audio se compresse peu)
    auto tick = [&j, zipSz] {
        if (!zipSz) return;
        unsigned long long sz = 0;
        std::error_code e2;
        for (fs::recursive_directory_iterator it(fs::path(j->extract), e2), end; !e2 && it != end; it.increment(e2))
            if (it->is_regular_file(e2)) sz += it->file_size(e2);
        j->progress = 0.5f * (float)std::min(0.98, (double)sz / (double)zipSz);
    };
    const int code = RunTar({ L"-x", L"-f", j->zip, L"-C", j->extract }, tick);
    if (code < 0) Fail(*j, kNoTar);
    else if (code != 0) Fail(*j, std::string(kTar) + " could not unpack the zip (exit code " + std::to_string(code) + ").");
    if (g_cancel)
    {
        // REAPER fermé pendant l'extraction : le dossier caché ne reste pas
        std::error_code ec;
        fs::remove_all(fs::path(j->extract), ec);
    }
    j->progress = 0.5f;
    j->done = true;
}

// Fusion dans le dossier local : rien n'est supprimé ; un fichier qui change est d'abord copié dans
// Backups\rvfBundle_<date>\ (même chemin relatif).
// Reprenable : interrompue (REAPER fermé, plantage), elle est relancée au démarrage suivant avec les
// mêmes dossiers (ExtState bundle_merge) ; les fichiers déjà déplacés ne sont plus dans l'extraction, et
// une sauvegarde existante n'est jamais écrasée (c'est l'original, pas une copie à moitié écrite).
void WorkMerge(std::shared_ptr<Job> j)
{
    std::error_code ec;
    const fs::path src(j->srcRoot), dst(j->target), bak(j->backupDir);
    std::vector<fs::path> rel;
    for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec))
        {
            const fs::path r = it->path().lexically_relative(src);
            if (LowerW(r.wstring()) == L"bundle.txt") continue;
            rel.push_back(r);
            j->totalBytes += it->file_size(ec);
        }
    fs::create_directories(dst, ec);
    for (const fs::path& r : rel)
    {
        if (g_cancel) return;   // REAPER se ferme : extraction gardée, reprise au prochain démarrage
        const fs::path s = src / r, d = dst / r;
        const unsigned long long sz = FileSize(s.wstring());
        bool ok = true;
        if (fs::exists(d, ec))
        {
            if (FilesEqual(s.wstring(), d.wstring())) { ++j->nSame; j->copied += sz; continue; }
            fs::create_directories((bak / r).parent_path(), ec);
            // ancienne version d'abord ; déjà sauvegardée (fusion reprise) : on garde cette sauvegarde
            ok = CopyFileW(d.c_str(), (bak / r).c_str(), TRUE) != FALSE || GetLastError() == ERROR_FILE_EXISTS;
            if (ok) ++j->nReplaced;
        }
        else ++j->nNew;
        if (ok)
        {
            fs::create_directories(d.parent_path(), ec);
            // Même volume (extraction à côté du zip) : déplacement instantané ; sinon copie
            ok = MoveFileExW(s.c_str(), d.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) != FALSE;
        }
        if (!ok)
        {
            std::lock_guard<std::mutex> lk(j->mx);
            j->failed.push_back(Narrow(r.wstring()));
        }
        j->copied += sz;
        if (j->totalBytes) j->progress = 0.5f + 0.5f * (float)std::min(1.0, (double)j->copied.load() / (double)j->totalBytes);
    }
    fs::remove_all(fs::path(j->extract), ec);
    j->progress = 1.f;
    j->done = true;
}

// --- Lecture du .rpp ---------------------------------------------------------------------------
// Un chemin dans une ligne du .rpp : entre "", '' ou `` (REAPER choisit selon le contenu), sinon un mot
bool SplitToken(const std::string& s, size_t from, std::string* tok, size_t* end)
{
    size_t i = from;
    while (i < s.size() && s[i] == ' ') ++i;
    if (i >= s.size()) return false;
    const char q = s[i];
    if (q == '"' || q == '\'' || q == '`')
    {
        const size_t e = s.find(q, i + 1);
        if (e == std::string::npos) return false;
        *tok = s.substr(i + 1, e - i - 1);
        *end = e + 1;
        return true;
    }
    size_t e = s.find(' ', i);
    if (e == std::string::npos) e = s.size();
    *tok = s.substr(i, e - i);
    *end = e;
    return true;
}

std::string Quote(const std::string& p)
{
    if (p.find('"') == std::string::npos) return "\"" + p + "\"";
    if (p.find('`') == std::string::npos) return "`" + p + "`";
    return "'" + p + "'";
}

std::wstring AskZipPath(bool save, const std::string& dir, const std::string& name)
{
    wchar_t file[4096] = {};
    if (save)
    {
        std::wstring n = Wide(name + ".zip");
        for (wchar_t& c : n) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
        wcsncpy_s(file, n.c_str(), _TRUNCATE);
    }
    const std::wstring wdir = Wide(dir);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetMainHwnd();
    ofn.lpstrFilter = L"Zip archive (*.zip)\0*.zip\0\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrInitialDir = wdir.empty() ? nullptr : wdir.c_str();
    ofn.lpstrTitle = save ? L"Create Project Bundle" : L"Load Project Bundle";
    ofn.lpstrDefExt = L"zip";
    ofn.Flags = save ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR) : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR);
    const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    return ok ? std::wstring(file) : std::wstring();
}

std::string ProjectFile(ReaProject** proj)
{
    char fn[4096] = {};
    *proj = EnumProjects(-1, fn, sizeof(fn));
    return fn;
}

// --- Mémoire des travaux en cours (ExtState, survit à un plantage) --------------------------------
// bundle_temp  : dossiers cachés de travail (préparation, extraction), séparés par '|' ;
// bundle_merge : fusion en cours, extraction|dossier source|dossier local|sauvegardes|nom du .rpp.
// Relus au premier Poll : dossiers orphelins supprimés, fusion interrompue terminée.
constexpr const char* kSection = "rvfStudio";
constexpr const char* kTempKey = "bundle_temp";
constexpr const char* kMergeKey = "bundle_merge";

std::vector<std::string> ListOf(const char* key)
{
    std::vector<std::string> v;
    const char* s = GetExtState(kSection, key);
    std::string cur;
    for (const char* c = s ? s : ""; ; ++c)
    {
        if (*c == '|' || !*c)
        {
            if (!cur.empty()) v.push_back(cur);
            cur.clear();
            if (!*c) break;
        }
        else cur += *c;
    }
    return v;
}

void SetList(const char* key, const std::vector<std::string>& v)
{
    std::string s;
    for (const std::string& e : v) s += (s.empty() ? "" : "|") + e;
    if (s.empty()) DeleteExtState(kSection, key, true);
    else SetExtState(kSection, key, s.c_str(), true);
}

void TempAdd(const std::wstring& dir)
{
    std::vector<std::string> v = ListOf(kTempKey);
    v.push_back(Narrow(dir));
    SetList(kTempKey, v);
}

void TempRemove(const std::wstring& dir)
{
    if (dir.empty()) return;
    std::vector<std::string> v = ListOf(kTempKey);
    const std::string key = Lower(Narrow(dir));
    v.erase(std::remove_if(v.begin(), v.end(), [&key](const std::string& e) { return Lower(e) == key; }), v.end());
    SetList(kTempKey, v);
}

// Dossier caché à côté de path, nom unique (mémorisé : supprimé au démarrage suivant s'il reste)
std::wstring HiddenTemp(const fs::path& besideDir, const wchar_t* prefix)
{
    const std::wstring d = (besideDir / (std::wstring(prefix) + std::to_wstring(GetTickCount64()))).wstring();
    std::error_code ec;
    fs::create_directories(fs::path(d), ec);
    if (ec) return {};
    SetFileAttributesW(d.c_str(), FILE_ATTRIBUTE_HIDDEN);
    TempAdd(d);
    return d;
}

void StartLoadMerge(const std::shared_ptr<Job>& j);

// Chargement, après l'extraction : vérifications et questions (fil principal), puis fusion
void AfterExtract(const std::shared_ptr<Job>& j)
{
    std::error_code ec;
    auto abandon = [&](const std::string& msg) {
        fs::remove_all(fs::path(j->extract), ec);
        TempRemove(j->extract);
        if (!msg.empty()) ShowMessageBox(msg.c_str(), "Load Project Bundle", 0);
    };
    if (!j->error.empty()) { abandon("The project bundle could not be loaded.\n\n" + j->error); return; }

    // Un seul dossier de projet dans le zip, avec son .rpp (<dossier>\<dossier>.rpp de préférence)
    fs::path root;
    int nDirs = 0;
    for (const auto& e : fs::directory_iterator(fs::path(j->extract), ec))
        if (e.is_directory(ec)) { root = e.path(); ++nDirs; }
    fs::path rpp;
    if (nDirs == 1)
    {
        const fs::path pref = root / (root.filename().wstring() + L".rpp");
        if (fs::is_regular_file(pref, ec)) rpp = pref;
        else
            for (const auto& e : fs::directory_iterator(root, ec))
                if (e.is_regular_file(ec) && LowerW(e.path().extension().wstring()) == L".rpp") { rpp = e.path(); break; }
    }
    if (rpp.empty()) { abandon("This zip is not a project bundle (no project folder with a .rpp file inside)."); return; }
    j->srcRoot = root.wstring();
    j->rppName = rpp.filename().wstring();
    const std::string bundleName = Narrow(rpp.stem().wstring());

    // Même projet que celui ouvert : mise à jour de son dossier ; sinon dossier à côté du zip
    ReaProject* proj = nullptr;
    const std::string cur = ProjectFile(&proj);
    const fs::path curPath(Wide(cur));
    if (!cur.empty() && Lower(Narrow(curPath.filename().wstring())) == Lower(Narrow(j->rppName)))
    {
        j->target = curPath.parent_path().wstring();
        j->reopenNoPrompt = true;
        // Toujours une confirmation : le dossier du projet ouvert va être mis à jour et le projet rechargé
        const std::string q = IsProjectDirty(proj)
            ? "The open project \"" + bundleName + "\" has unsaved changes.\nThey will be replaced by the version of the bundle.\n\nContinue?"
            : "This bundle will update the open project \"" + bundleName + "\" in its folder:\n" + Narrow(curPath.parent_path().wstring()) +
              "\n\nChanged files are first copied to Backups\\, nothing is deleted. The project is then reloaded.\n\nContinue?";
        if (ShowMessageBox(q.c_str(), "Load Project Bundle", 1) != 1)
        {
            abandon("");
            return;
        }
    }
    else
    {
        const fs::path dest = fs::path(j->zip).parent_path() / root.filename();
        const std::string q = "This bundle contains the project \"" + bundleName + "\"" +
                              (cur.empty() ? std::string() : ", not the open project \"" + Narrow(curPath.stem().wstring()) + "\"") +
                              ".\n\nOpen it as its own project in:\n" + Narrow(dest.wstring()) +
                              (fs::exists(dest, ec) ? "\n\n(This folder exists: it will be updated, nothing is deleted.)" : "");
        if (ShowMessageBox(q.c_str(), "Load Project Bundle", 1) != 1) { abandon(""); return; }
        j->target = dest.wstring();
    }
    j->backupDir = (fs::path(j->target) / L"Backups" / (L"rvfBundle_" + Stamp())).wstring();
    StartLoadMerge(j);
}

void StartLoadMerge(const std::shared_ptr<Job>& j)
{
    j->phase = 2;
    j->done = false;
    j->progress = 0.5f;
    // Mémorisée avant de commencer : interrompue, la fusion est terminée au démarrage suivant (jamais un
    // projet à moitié fusionné)
    SetList(kMergeKey, { Narrow(j->extract), Narrow(j->srcRoot), Narrow(j->target), Narrow(j->backupDir), Narrow(j->rppName) });
    StartWorker(WorkMerge, j);
}

void FinishLoad(const std::shared_ptr<Job>& j)
{
    // Fusion terminée : plus rien à reprendre ni à nettoyer au démarrage suivant
    DeleteExtState(kSection, kMergeKey, true);
    TempRemove(j->extract);
    const fs::path rpp = fs::path(j->target) / j->rppName;
    std::string msg;
    {
        std::lock_guard<std::mutex> lk(j->mx);
        msg = std::string(j->resumed ? "An interrupted bundle load was completed (REAPER was closed during it).\n" : "") +
              "Project updated from the bundle:\n" + Narrow(rpp.wstring()) + "\n\n" + std::to_string(j->nNew) + " new files, " +
              std::to_string(j->nReplaced) + " replaced, " + std::to_string(j->nSame) + " unchanged.";
        if (j->nReplaced) msg += "\nPrevious versions: " + Narrow(j->backupDir);
        if (!j->failed.empty())
        {
            msg += "\n\nFiles that could not be updated (" + std::to_string(j->failed.size()) + "):";
            for (size_t i = 0; i < j->failed.size() && i < 8; ++i) msg += "\n  " + j->failed[i];
        }
    }
    crash::Note("bundle load: %s", Narrow(rpp.wstring()).c_str());
    // Rechargement (sans « enregistrer les modifications ? » quand l'utilisateur a déjà accepté de les remplacer)
    std::error_code ec;
    // Reprise au démarrage : le projet n'est pas ouvert d'office (un autre est peut-être déjà ouvert)
    if (j->resumed && !j->reloadOpen) msg += "\n\nOpen it with File > Open project.";
    else if (fs::is_regular_file(rpp, ec))
        Main_openProject(((j->reopenNoPrompt ? "noprompt:" : "") + Narrow(rpp.wstring())).c_str());
    ShowMessageBox(msg.c_str(), "Load Project Bundle", 0);
}

// Premier Poll de la session : ce qu'une session précédente a laissé (REAPER fermé ou planté pendant un
// bundle). Fusion interrompue : terminée (ses fichiers restants sont dans l'extraction) ; dossiers de
// travail cachés : supprimés (suppression par fichier, rapide même pour plusieurs Go).
void Recover()
{
    std::error_code ec;
    std::string keep;   // l'extraction de la fusion reprise
    const std::vector<std::string> m = ListOf(kMergeKey);
    // Ouvert depuis le dossier de la fusion ? (REAPER rouvre souvent ce projet au démarrage)
    bool openThere = false;
    if (m.size() == 5)
    {
        char fn[4096];
        for (int i = 0; !openThere && EnumProjects(i, fn, sizeof(fn)); ++i)
            if (fn[0] && fs::path(Wide(fn)).parent_path() == fs::path(Wide(m[2]))) openThere = true;
    }
    // Jamais sans accord : la fusion remplace des fichiers que le projet ouvert utilise peut-être
    if (m.size() == 5 && fs::is_directory(fs::path(Wide(m[1])), ec) && !fs::path(Wide(m[2])).empty() &&
        ShowMessageBox(("REAPER was closed while a bundle was being loaded into:\n" + m[2] +
                        "\n\nFinish updating the project now?" +
                        (openThere ? "\nThe project open from that folder will be reloaded afterwards (unsaved changes in it will be lost)." : "") +
                        "\n\nNo: the update is abandoned (files already replaced keep their backup copy).").c_str(),
                       "Load Project Bundle", 4) == 6)
    {
        auto j = std::make_shared<Job>();
        j->reloadOpen = openThere;
        j->reopenNoPrompt = true;
        j->load = true;
        j->resumed = true;
        j->extract = Wide(m[0]);
        j->srcRoot = Wide(m[1]);
        j->target = Wide(m[2]);
        j->backupDir = Wide(m[3]);
        j->rppName = Wide(m[4]);
        keep = Lower(m[0]);
        crash::Note("bundle: resuming interrupted merge into %s", m[2].c_str());
        g_job = j;
        StartLoadMerge(j);
    }
    else if (!m.empty()) DeleteExtState(kSection, kMergeKey, true);

    std::vector<std::string> left;
    for (const std::string& d : ListOf(kTempKey))
    {
        if (Lower(d) == keep) { left.push_back(d); continue; }
        const fs::path p(Wide(d));
        // Nos dossiers seulement (nom .rvfBundle_... / .rvfBundleIn_...), jamais un autre chemin
        if (p.filename().wstring().rfind(L".rvfBundle", 0) == 0) fs::remove_all(p, ec);
        if (fs::exists(p, ec)) left.push_back(d);   // pas pu (fichier ouvert...) : la prochaine fois
    }
    SetList(kTempKey, left);
}

} // namespace

void Shutdown()
{
    // tar.exe arrêté (et tous ceux du Job Object), puis le thread attendu : il range ses dossiers
    // (préparation, extraction) ; une fusion s'arrête entre deux fichiers et sera terminée au démarrage suivant
    g_cancel = true;
#ifdef _WIN32
    if (HANDLE job = TarJob()) TerminateJobObject(job, 1);
#endif
    if (g_worker.t.joinable()) g_worker.t.join();
}

bool Busy() { return g_job && !g_job->done; }
float Progress() { return g_job ? g_job->progress.load() : 0.f; }

void Create()
{
    if (Busy()) { ShowMessageBox("A project bundle is already being created or loaded.", "Project Bundle", 0); return; }
    ReaProject* proj = nullptr;
    std::string rpp = ProjectFile(&proj);
    if (rpp.empty())
    {
        if (ShowMessageBox("The project has never been saved.\nSave it now?", "Project Bundle", 1) != 1) return;
        Main_SaveProject(proj, true);
        rpp = ProjectFile(&proj);
        if (rpp.empty()) return;
    }
    const fs::path rppPath(Wide(rpp));
    const fs::path projDir = rppPath.parent_path();
    const std::wstring projName = rppPath.stem().wstring();

    const std::wstring zip = AskZipPath(true, Narrow(projDir.wstring()), Narrow(projName));
    if (zip.empty()) return;
    crash::Note("bundle: %s", Narrow(zip).c_str());

    // Dossier de préparation caché à côté du zip : même volume que le zip (souvent celui des médias),
    // donc liens physiques plutôt que copies
    auto j = std::make_shared<Job>();
    j->zip = zip;
    j->folder = projName;
    j->stage = HiddenTemp(fs::path(zip).parent_path(), L".rvfBundle_");
    const fs::path root = fs::path(j->stage) / projName;
    std::error_code ec;
    if (j->stage.empty() || (fs::create_directories(root, ec), ec))
    {
        if (!j->stage.empty()) { fs::remove_all(fs::path(j->stage), ec); TempRemove(j->stage); }
        ShowMessageBox(("Could not create a work folder next to:\n" + Narrow(zip)).c_str(), "Project Bundle", 0);
        return;
    }

    // Copie de l'état en mémoire (modifications non enregistrées comprises) ; le projet ouvert garde
    // son fichier
    const fs::path staged = root / (projName + L".rpp");
    Main_SaveProjectEx(proj, Narrow(staged.wstring()).c_str(), 0);
    {
        ReaProject* p2 = nullptr;
        j->pathChanged = ProjectFile(&p2) != rpp;
    }
    std::string text;
    if (FILE* f = _wfopen(staged.c_str(), L"rb"))
    {
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        fclose(f);
    }
    if (text.empty())
    {
        fs::remove_all(fs::path(j->stage), ec);
        TempRemove(j->stage);
        ShowMessageBox("Could not save a copy of the project.", "Project Bundle", 0);
        return;
    }

    // Passe 1 : lignes FILE des blocs <SOURCE ...> (y compris imbriqués : SECTION, REVERSE) et plugins
    struct Ref { size_t line, ind, end; std::string key; };
    std::vector<std::string> lines;
    std::vector<bool> crs;
    std::vector<Ref> refs;
    std::unordered_map<std::string, fs::path> sources;   // clé (minuscules) -> fichier
    std::vector<std::string> order;                      // clés dans l'ordre d'apparition
    std::set<std::string> missingSet, plugins;
    std::vector<std::string> stack;
    for (size_t pos = 0; pos < text.size();)
    {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        const bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        lines.push_back(line);
        crs.push_back(cr);
        size_t ind = 0;
        while (ind < line.size() && (line[ind] == ' ' || line[ind] == '\t')) ++ind;
        const std::string body = line.substr(ind);
        if (!body.empty() && body[0] == '<')
        {
            const size_t sp = body.find(' ');
            const std::string block = body.substr(1, sp == std::string::npos ? std::string::npos : sp - 1);
            stack.push_back(block);
            // Plugins (listés dans bundle.txt, non inclus)
            if (block == "VST" || block == "AU" || block == "CLAP" || block == "JS" || block == "DX" || block == "LV2")
            {
                std::string tok;
                size_t e = 0;
                if (sp != std::string::npos && SplitToken(body, sp + 1, &tok, &e) && !tok.empty())
                {
                    plugins.insert(block == "JS" ? "JS: " + tok : tok);
                    if (tok.find("ReaSamplOmatic") != std::string::npos || tok.find("ReaVerb (") != std::string::npos)
                        j->notePluginFiles = true;
                }
            }
        }
        else if (body == ">")
        {
            if (!stack.empty()) stack.pop_back();
        }
        else if (!stack.empty() && stack.back().rfind("SOURCE", 0) == 0 && body.rfind("FILE ", 0) == 0)
        {
            std::string p;
            size_t e = 0;
            if (!SplitToken(body, 5, &p, &e) || p.empty()) continue;
            fs::path src(Wide(p));
            if (!src.is_absolute())
            {
                // Relatif : au dossier du projet d'origine (ou, à défaut, de la copie)
                const fs::path a = projDir / src, b = root / src;
                src = fs::exists(a, ec) ? a : b;
            }
            src = src.lexically_normal();
            const std::string key = Lower(Narrow(src.wstring()));
            if (!sources.count(key)) { sources.emplace(key, src); order.push_back(key); }
            refs.push_back({ lines.size() - 1, ind, ind + e, key });
        }
    }

    // Destinations : un fichier du dossier du projet garde son chemin relatif (Audio\prise.wav...),
    // ce qui évite les doublons d'un aller-retour entre machines ; les autres vont dans Media\
    // (homonymes : nom_2.wav, nom_3.wav...). Les chemins relatifs d'abord, pour qu'ils gardent leur nom.
    const std::wstring dirKey = LowerW(projDir.lexically_normal().wstring()) + kSep;
    std::unordered_map<std::string, std::string> mapped;   // clé -> chemin relatif dans le bundle ("" = introuvable)
    std::set<std::wstring> used;                          // chemins relatifs pris (minuscules)
    for (int pass = 0; pass < 2; ++pass)
        for (const std::string& key : order)
        {
            const fs::path& src = sources[key];
            const std::wstring full = src.wstring();
            const bool inside = LowerW(full).rfind(dirKey, 0) == 0;
            if ((pass == 0) != inside || mapped.count(key)) continue;
            if (!fs::is_regular_file(src, ec)) { missingSet.insert(Narrow(full)); mapped[key] = ""; continue; }
            std::wstring rel;
            if (inside) rel = full.substr(dirKey.size());
            else
            {
                const std::wstring stem = src.stem().wstring(), ext = src.extension().wstring();
                const std::wstring media = std::wstring(L"Media") + kSep;
                rel = media + stem + ext;
                for (int k = 2; used.count(LowerW(rel)); ++k) rel = media + stem + L"_" + std::to_wstring(k) + ext;
            }
            used.insert(LowerW(rel));
            j->files.emplace_back(full, (root / rel).wstring());
            j->totalBytes += (unsigned long long)fs::file_size(src, ec);
            mapped[key] = Narrow(rel);
        }

    // Passe 2 : réécriture des lignes FILE
    for (const Ref& r : refs)
    {
        const std::string& rel = mapped[r.key];
        if (rel.empty()) continue;   // introuvable : ligne laissée telle quelle
        std::string& line = lines[r.line];
        line = line.substr(0, r.ind) + "FILE " + Quote(rel) + line.substr(r.end);
    }
    std::string out;
    out.reserve(text.size() + 4096);
    for (size_t i = 0; i < lines.size(); ++i)
    {
        out += lines[i];
        if (crs[i]) out += '\r';
        if (i + 1 < lines.size() || (!text.empty() && text.back() == '\n')) out += '\n';
    }
    if (FILE* f = _wfopen(staged.c_str(), L"wb")) { fwrite(out.data(), 1, out.size(), f); fclose(f); }

    // bundle.txt
    {
        std::string t;
        char date[64];
        const time_t now = time(nullptr);
        tm lt{};
        localtime_s(&lt, &now);
        strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &lt);
        t += "Project bundle created by rvfCubaseLayout\r\n";
        t += "Project: " + rpp + "\r\nDate: " + date + "\r\n\r\n";
        t += "Media (" + std::to_string(j->files.size()) + " files, " + SizeText(j->totalBytes) + "):\r\n";
        for (const auto& f : j->files)
            t += "  " + Narrow(fs::path(f.second).lexically_relative(root).wstring()) + "  <-  " + Narrow(f.first) + "\r\n";
        if (!missingSet.empty())
        {
            t += "\r\nMissing files (not included):\r\n";
            for (const std::string& m : missingSet) t += "  " + m + "\r\n";
        }
        t += "\r\nPlugins used (not included, install them on the other computer):\r\n";
        for (const std::string& p : plugins) t += "  " + p + "\r\n";
        if (plugins.empty()) t += "  (none)\r\n";
        if (j->notePluginFiles)
            t += "\r\nNote: files loaded inside plugins (ReaSamplOmatic5000 samples, ReaVerb impulse responses...)\r\n"
                 "are not included: reload them in the plugin if needed.\r\n";
        if (FILE* f = _wfopen((root / L"bundle.txt").c_str(), L"wb")) { fwrite(t.data(), 1, t.size(), f); fclose(f); }
    }
    j->missing.assign(missingSet.begin(), missingSet.end());

    g_job = j;
    StartWorker(WorkCreate, j);
}

void Load()
{
    if (Busy()) { ShowMessageBox("A project bundle is already being created or loaded.", "Load Project Bundle", 0); return; }
    ReaProject* proj = nullptr;
    const std::string cur = ProjectFile(&proj);
    const std::wstring zip = AskZipPath(false, cur.empty() ? std::string() : Narrow(fs::path(Wide(cur)).parent_path().wstring()), "");
    if (zip.empty()) return;
    crash::Note("bundle load: %s", Narrow(zip).c_str());
    auto j = std::make_shared<Job>();
    j->load = true;
    j->phase = 1;
    j->zip = zip;
    // Extraction à côté du zip (souvent le volume du projet : la fusion déplace au lieu de copier)
    j->extract = HiddenTemp(fs::path(zip).parent_path(), L".rvfBundleIn_");
    if (j->extract.empty())
    {
        ShowMessageBox(("Could not create a work folder next to:\n" + Narrow(zip)).c_str(), "Load Project Bundle", 0);
        return;
    }
    g_job = j;
    StartWorker(WorkExtract, j);
}

void Poll()
{
    static bool recovered = false;
    // Pas pendant le chargement du projet rouvert au démarrage
    // (5 s après le premier passage : REAPER a eu le temps de commencer à rouvrir son projet)
    static const ULONGLONG firstPoll = GetTickCount64();
    if (!recovered && !g_job && GetTickCount64() - firstPoll > 5000 && !GetCurrentProjectInLoadSave()) { recovered = true; Recover(); }   // ce qu'une session interrompue a laissé
    if (!g_job || !g_job->done) return;
    const std::shared_ptr<Job> j = g_job;
    if (j->load)
    {
        if (j->phase == 1)
        {
            g_job.reset();
            AfterExtract(j);   // relance la fusion (g_job) si tout est d'accord
            if (j->phase == 2) g_job = j;
        }
        else
        {
            g_job.reset();
            FinishLoad(j);
        }
        return;
    }
    g_job.reset();
    TempRemove(j->stage);   // supprimé par WorkCreate
    std::string msg;
    {
        std::lock_guard<std::mutex> lk(j->mx);
        if (!j->error.empty())
        {
            ShowMessageBox(("The project bundle could not be created.\n\n" + j->error).c_str(), "Project Bundle", 0);
            return;
        }
        msg = "Project bundle created:\n" + Narrow(j->zip) + "\n\n" + std::to_string(j->files.size() - j->failed.size()) +
              " media files, " + SizeText(j->zipBytes) + ".";
        auto list = [&msg](const char* title, const std::vector<std::string>& v) {
            if (v.empty()) return;
            msg += std::string("\n\n") + title + " (" + std::to_string(v.size()) + "):";
            for (size_t i = 0; i < v.size() && i < 8; ++i) msg += "\n  " + v[i];
            if (v.size() > 8) msg += "\n  ...";
        };
        list("Missing files, not included", j->missing);
        list("Files that could not be copied", j->failed);
        if (j->notePluginFiles) msg += "\n\nFiles loaded inside plugins (ReaSamplOmatic5000, ReaVerb) are not included.";
        if (j->pathChanged) msg += "\n\nWarning: REAPER now points the open project to the bundle copy. Save it again with File > Save As.";
    }
    msg += std::string("\n\nShow the zip in ") + kFiles + "?";
    if (ShowMessageBox(msg.c_str(), "Project Bundle", 4) == 6)
#ifdef _WIN32
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + j->zip + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
#else
        mac::RevealInFinder(Narrow(j->zip));
#endif
}

} // namespace rvf::bundle
