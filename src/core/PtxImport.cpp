#include "core/PtxImport.h"
#include "core/ReaperApi.h"
#include "ptx/RppWriter.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>

namespace rvf::ptximport {

namespace {

constexpr const char* kTitle = "Pro Tools session import";

reaper_plugin_info_t* g_rec = nullptr;
bool g_registered = false;
std::string g_report, g_error;   // affichés après le chargement, depuis le timer

bool HasPtxExtension(const char* fn)
{
    const char* dot = fn ? std::strrchr(fn, '.') : nullptr;
    return dot && (!_stricmp(dot, ".ptx") || !_stricmp(dot, ".ptxt"));
}

// Une fois le projet chargé : rapport dans la console, ou message d'erreur
void ShowPending()
{
    if (GetCurrentProjectInLoadSave()) return;
    g_rec->Register("-timer", (void*)&ShowPending);
    std::string report, error;
    report.swap(g_report);
    error.swap(g_error);
    if (!report.empty())
    {
        MarkProjectDirty(nullptr);   // jamais enregistré en .rpp : REAPER doit le proposer à la fermeture
        ShowConsoleMsg((report + "\n").c_str());
    }
    if (!error.empty()) ShowMessageBox(error.c_str(), kTitle, 0);
}

void Later()
{
    g_rec->Register("-timer", (void*)&ShowPending);
    g_rec->Register("timer", (void*)&ShowPending);
}

bool ReadFile(const char* fn, ptx::Bytes* out, std::string* err)
{
    const std::filesystem::path path = std::filesystem::u8path(fn);
    std::error_code e;
    const auto size = std::filesystem::file_size(path, e);
    if (e) { *err = "The file could not be opened."; return false; }
    if (size > ptx::kMaxFileSize) { *err = ptx::ErrorText(ptx::Error::TooLarge); return false; }
    const std::unique_ptr<FILE, int (*)(FILE*)> f(_wfopen(path.c_str(), L"rb"), &std::fclose);
    if (!f) { *err = "The file could not be opened."; return false; }
    out->resize((size_t)size);
    out->resize(std::fread(out->data(), 1, out->size(), f.get()));
    return true;
}

bool WantProjectFile(const char* fn) { return HasPtxExtension(fn); }

const char* EnumFileExtensions(int i, char** desc)
{
    static char ptxDesc[] = "Pro Tools sessions";
    if (desc) *desc = ptxDesc;
    return i == 0 ? "PTX" : i == 1 ? "PTXT" : nullptr;
}

// Le fichier est une donnée non sûre : aucune exception ne doit remonter dans REAPER
int LoadProject(const char* fn, ProjectStateContext* out)
{
    if (!fn || !out) return -1;
    std::string err;
    try
    {
        ptx::Bytes bytes;
        if (ReadFile(fn, &bytes, &err))
        {
            ptx::Session s;
            const ptx::Error e = ptx::Read(bytes, &s);
            if (e == ptx::Error::None)
            {
                const ptx::Arrangement a = ptx::Arrange(s, fn);
                const std::vector<std::string> lines = ptx::WriteRpp(a, s);
                std::string report = a.report.Text();   // tout est prêt avant d'écrire la première ligne
                for (const std::string& l : lines) out->AddLine("%s", l.c_str());
                g_report.swap(report);
                Later();
                return 0;
            }
            err = ptx::ErrorText(e);
        }
    }
    catch (const std::exception& e)
    {
        err = std::string("The import failed: ") + e.what();
    }
    g_error = std::string(fn) + "\n\n" + err;
    Later();
    return -1;
}

project_import_register_t g_import{ &WantProjectFile, &EnumFileExtensions, &LoadProject };

} // namespace

void Open()
{
    char fn[4096] = "";
    if (!GetUserFileNameForRead(fn, "Import Pro Tools session", "*.ptx;*.ptxt") || !fn[0]) return;
    if (!HasPtxExtension(fn))
    {
        ShowMessageBox(ptx::ErrorText(ptx::Error::NotPtx), kTitle, 0);
        return;
    }
    // Nouvel onglet, sauf si le projet courant est vide
    char cur[4096] = "";
    EnumProjects(-1, cur, sizeof(cur));
    if (cur[0] || IsProjectDirty(nullptr) || CountTracks(nullptr) > 0 || CountMediaItems(nullptr) > 0)
        Main_OnCommand(40859, 0);
    Main_openProject(fn);
}

void Init(reaper_plugin_info_t* rec)
{
    g_rec = rec;
    // Extension à part reaper_PtxImport.dll déjà chargée : elle s'occupe des .ptx (sinon import en double)
#ifdef _WIN32
    if (GetModuleHandleW(L"reaper_PtxImport.dll")) return;
#endif
    g_registered = rec->Register("projectimport", &g_import) != 0;
}

void Shutdown()
{
    if (!g_rec) return;
    g_rec->Register("-timer", (void*)&ShowPending);
    if (g_registered) g_rec->Register("-projectimport", &g_import);
    g_registered = false;
    g_rec = nullptr;
}

} // namespace rvf::ptximport
