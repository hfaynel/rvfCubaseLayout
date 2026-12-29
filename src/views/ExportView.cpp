#include "views/ExportView.h"
#include "core/DelayComp.h"
#include "core/Deferred.h"
#include "core/Guids.h"
#include "core/PathUtil.h"
#include "core/ReaperApi.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"

#include <shellapi.h>
#ifdef _WIN32
#include <shobjidl.h>
#endif
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Couleurs relevées sur la fenêtre Export Audio Mixdown de Cubase
constexpr ImU32 kBg      = IM_COL32(0x26, 0x27, 0x29, 255);
constexpr ImU32 kPanel   = IM_COL32(0x1E, 0x1F, 0x21, 255);
constexpr ImU32 kLine    = IM_COL32(0x45, 0x46, 0x49, 255);
constexpr ImU32 kText    = IM_COL32(0xDC, 0xDC, 0xDE, 255);
constexpr ImU32 kDim     = IM_COL32(0x8C, 0x8D, 0x90, 255);
constexpr ImU32 kOrange  = IM_COL32(0xF0, 0x8A, 0x24, 255);
constexpr ImU32 kAlert   = IM_COL32(0xFF, 0x5A, 0x4E, 255);

ExportView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

// Titre de section : texte gras puis trait jusqu'au bord (comme Cubase)
void SectionTitle(const char* t, float w)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushFont(theme::Bold());
    const ImVec2 ts = ImGui::CalcTextSize(t);
    DL()->AddText(p, kText, t);
    ImGui::PopFont();
    const float y = std::floor(p.y + ts.y * 0.55f);
    DL()->AddLine(ImVec2(p.x + ts.x + 8.f * ui::S(), y), ImVec2(p.x + w, y), kLine, 1.f);
    ImGui::Dummy(ImVec2(w, ts.y + 6.f * ui::S()));
}

// Libellé à gauche, contrôle aligné à droite (colonnes du panneau File Location / File Format)
void RowLabel(const char* t, float labelW)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(t);
    ImGui::SameLine(labelW);
}

// Boutons segmentés (Single / Multiple, Locators / Cycle Markers / Entire Project)
bool Segmented(const char* id, const char* const* labels, int n, int* cur, float w)
{
    const float s = ui::S(), h = std::floor(26.f * s), bw = std::floor(w / n);
    bool changed = false;
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    for (int i = 0; i < n; ++i)
    {
        ImGui::SetCursorScreenPos(ImVec2(p.x + i * bw, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##seg", ImVec2(bw, h)) && *cur != i) { *cur = i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = *cur == i;
        const ImVec2 a(p.x + i * bw, p.y), b(a.x + bw, a.y + h);
        DL()->AddRectFilled(a, b, on ? IM_COL32(0xC8, 0xC9, 0xCB, 255) : (hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x3A, 0x3B, 0x3E, 255)),
                            3.f * s, i == 0 ? ImDrawFlags_RoundCornersLeft : i == n - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone);
        const ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        DL()->AddText(ImVec2(std::floor(a.x + (bw - ts.x) * 0.5f), std::floor(a.y + (h - ts.y) * 0.5f)), on ? IM_COL32(0x16, 0x16, 0x18, 255) : kText, labels[i]);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
    ImGui::Dummy(ImVec2(w, 4.f * s));
    ImGui::PopID();
    return changed;
}

std::string ProjectDir()
{
    char fn[1024] = {};
    EnumProjects(-1, fn, sizeof(fn));
    std::string f(fn);
    const size_t k = f.find_last_of("\\/");
    return k == std::string::npos ? std::string() : f.substr(0, k);
}

std::string ProjectBaseName()
{
    char n[512] = {};
    GetProjectName(nullptr, n, sizeof(n));
    std::string s(n);
    if (s.size() > 4 && (s.substr(s.size() - 4) == ".rpp" || s.substr(s.size() - 4) == ".RPP")) s.resize(s.size() - 4);
    return s.empty() ? std::string("Mixdown") : s;
}

using path::Wide;

// Choix d'un dossier (boîte Windows) : appelé hors du dessin
void BrowseFolder(HWND owner, const std::string& start)
{
#ifndef _WIN32
    // macOS : boîte de choix de dossier de SWELL
    (void)owner;
    char out[4096] = {};
    if (BrowseForDirectory("Export folder", start.empty() ? nullptr : start.c_str(), out, sizeof(out)) && s_view)
        s_view->SetPath(out);
#else
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // déjà fait par REAPER en général (sans effet alors)
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"Export folder");
    if (!start.empty())
    {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(Wide(start).c_str(), nullptr, IID_PPV_ARGS(&item)))) { dlg->SetFolder(item); item->Release(); }
    }
    if (SUCCEEDED(dlg->Show(owner)))
    {
        IShellItem* res = nullptr;
        if (SUCCEEDED(dlg->GetResult(&res)))
        {
            PWSTR p = nullptr;
            if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &p)))
            {
                if (s_view) s_view->SetPath(path::Narrow(p));
                CoTaskMemFree(p);
            }
            res->Release();
        }
    }
    dlg->Release();
#endif
}

void OnExportDone(bool ok)
{
    if (s_wnd && s_wnd->IsOpen()) s_wnd->RenderNow();
    (void)ok;
}

// Export réussi sans « Keep Dialog Open » : la fenêtre se ferme
void OnExportDoneClose(bool ok)
{
    if (ok && s_wnd) s_wnd->Close();
    else OnExportDone(ok);
}

// « | » sépare les champs des réglages mémorisés (ProjExtState « export ») : refusé à la saisie du nom
// et du chemin (interdit de toute façon dans un nom de fichier Windows), sinon tous les réglages
// suivants étaient décalés à la relecture
int RejectBar(ImGuiInputTextCallbackData* d) { return d->EventChar == '|' ? 1 : 0; }

std::string NoBar(std::string v)
{
    for (char& c : v) if (c == '|') c = '_';
    return v;
}

} // namespace

namespace exportview {

void Toggle()
{
    if (!s_wnd)
    {
        auto v = std::make_unique<ExportView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) { s_wnd->Close(); return; }
    s_wnd->Open();
    if (HWND h = s_wnd->Hwnd()) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
    s_wnd->RenderNow();
}

void OpenForTrack(MediaTrack* tr)
{
    if (!tr) return;
    std::vector<std::string> guids;
    const bool sel = IsTrackSelected(tr);
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (MediaTrack* t = GetTrack(nullptr, i); t == tr || (sel && IsTrackSelected(t))) guids.push_back(guid::TrackGuid(t));
    if (!IsOpen()) Toggle();
    if (s_view) s_view->Preselect(guids);   // après l'ouverture (qui relit les réglages du projet)
    if (s_wnd)
    {
        if (HWND h = s_wnd->Hwnd()) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
        s_wnd->RenderNow();
    }
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

} // namespace exportview

// --- Réglages : gardés dans le projet (comme Cubase), dossier par défaut = celui du projet ----------
void ExportView::OnOpen() { Load(); }

void ExportView::Load()
{
    std::vector<char> buf(1 << 16);
    GetProjExtState(nullptr, "rvfStudio", "export", buf.data(), (int)buf.size());
    std::string v(buf.data());
    std::vector<std::string> f;
    size_t pos = 0;
    while (pos <= v.size() && !v.empty())
    {
        size_t end = v.find('|', pos);
        if (end == std::string::npos) end = v.size();
        f.push_back(v.substr(pos, end - pos));
        pos = end + 1;
    }
    auto num = [&](size_t i, int def) { return i < f.size() && !f[i].empty() ? std::atoi(f[i].c_str()) : def; };
    std::snprintf(m_name, sizeof(m_name), "%s", f.size() > 0 && !f[0].empty() ? f[0].c_str() : ProjectBaseName().c_str());
    m_path = f.size() > 1 ? f[1] : std::string();
    if (m_path.empty())
    {
        m_path = ProjectDir();
        if (m_path.empty()) if (const char* last = GetExtState("rvfStudio", "export_lastpath"); last && *last) m_path = last;
    }
    m_range    = std::clamp(num(2, exportmix::Locators), 0, 2);
    m_unique   = num(3, 0) != 0;
    m_rate     = num(4, 0);
    m_bits     = num(5, 24);
    m_channels = num(6, 2);
    m_realtime = num(7, 0) != 0;
    m_after    = std::clamp(num(8, 0), 0, 2);
    m_keepOpen = num(9, 0) != 0;
    m_master   = num(10, 1) != 0;
    m_multiple = num(11, 0) != 0;
    m_tracks.clear();
    if (f.size() > 12)
    {
        const std::string& g = f[12];
        size_t p = 0;
        while (p < g.size())
        {
            size_t e = g.find(',', p);
            if (e == std::string::npos) e = g.size();
            if (e > p) m_tracks.insert(g.substr(p, e - p));
            p = e + 1;
        }
    }
    // Format (champs ajoutés après la liste des pistes : anciens réglages lisibles)
    m_type       = std::clamp(num(13, exportmix::Wav), 0, 1);
    m_mp3Mode    = std::clamp(num(14, exportmix::Mp3Cbr), 0, 1);
    m_mp3Bitrate = std::clamp(num(15, 320), 8, 320);
    m_mp3Quality = std::clamp(num(16, 9), 0, 9);
    m_mp3Best    = num(17, 0) != 0;
    std::snprintf(m_pathBuf, sizeof(m_pathBuf), "%s", m_path.c_str());
}

void ExportView::Save() const
{
    std::string g;
    for (const std::string& t : m_tracks) { if (!g.empty()) g += ','; g += t; }
    char head[64];
    std::string v = NoBar(m_name) + "|" + NoBar(m_path) + "|";   // collé depuis ailleurs : neutralisé
    std::snprintf(head, sizeof(head), "%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|", m_range, m_unique ? 1 : 0, m_rate, m_bits, m_channels,
                  m_realtime ? 1 : 0, m_after, m_keepOpen ? 1 : 0, m_master ? 1 : 0, m_multiple ? 1 : 0);
    v += head;
    v += g;
    char tail[64];
    std::snprintf(tail, sizeof(tail), "|%d|%d|%d|%d|%d", m_type, m_mp3Mode, m_mp3Bitrate, m_mp3Quality, m_mp3Best ? 1 : 0);
    v += tail;
    SetProjExtState(nullptr, "rvfStudio", "export", v.c_str());
    if (!m_path.empty()) SetExtState("rvfStudio", "export_lastpath", m_path.c_str(), true);
}

void ExportView::Preselect(const std::vector<std::string>& guids)
{
    m_master = false;
    m_tracks = std::set<std::string>(guids.begin(), guids.end());
    m_multiple = guids.size() > 1;
    Save();
}

exportmix::Settings ExportView::Current() const
{
    exportmix::Settings s;
    s.includeMaster = m_master;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (const std::string g = guid::TrackGuid(GetTrack(nullptr, i)); m_tracks.count(g)) s.trackGuids.push_back(g);
    s.range = m_range;
    s.name = m_name;
    s.path = m_path;
    s.uniqueNames = m_unique;
    s.sampleRate = m_rate;
    s.bitDepth = m_bits;
    s.channels = m_channels;
    s.fileType = m_type;
    s.mp3Mode = m_mp3Mode;
    s.mp3Bitrate = m_mp3Bitrate;
    s.mp3Quality = m_mp3Quality;
    s.mp3Best = m_mp3Best;
    s.realtime = m_realtime || exportmix::HasHardwareInserts();
    s.releaseConstrain = m_releaseCdc;
    s.after = m_after;
    return s;
}

// =============================================================================================
void ExportView::DrawChannels(float w, float h)
{
    const float s = ui::S();
    SectionTitle("Channel Selection", w);
    static const char* const kMode[] = { "Single", "Multiple" };
    int mode = m_multiple ? 1 : 0;
    if (Segmented("mode", kMode, 2, &mode, std::floor(260.f * s)))
    {
        m_multiple = mode == 1;
        if (!m_multiple && m_master) m_tracks.clear();   // un seul canal
        if (!m_multiple && m_tracks.size() > 1) { const std::string keep = *m_tracks.begin(); m_tracks.clear(); m_tracks.insert(keep); }
        Save();
    }
    ImGui::SetNextItemWidth(w);
    ImGui::InputTextWithHint("##search", "Search", m_search, sizeof(m_search));
    std::string needle(m_search);
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char c) { return (char)std::tolower(c); });

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(kPanel));
    ImGui::BeginChild("##chlist", ImVec2(w, h), ImGuiChildFlags_Borders);
    bool changed = false;
    auto check = [&](const char* id, bool on) -> bool {
        // Single : bouton radio ; Multiple : case à cocher
        bool v = on;
        if (m_multiple) { if (ImGui::Checkbox(id, &v)) return true; }
        else if (ImGui::RadioButton(id, on)) return true;
        return false;
    };
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "Output Channels");
    if (check("##master", m_master))
    {
        if (m_multiple) m_master = !m_master;
        else { m_master = true; m_tracks.clear(); }
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("Master (stereo out)");
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "Tracks");
    int depth = 0;
    char name[256];
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const int d = depth;
        depth += (int)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH");
        name[0] = 0;
        GetTrackName(tr, name, sizeof(name));
        if (!needle.empty())
        {
            std::string low(name);
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (low.find(needle) == std::string::npos) continue;
        }
        const std::string g = guid::TrackGuid(tr);
        ImGui::PushID(i);
        const bool on = m_tracks.count(g) > 0;
        if (check("##t", on))
        {
            if (m_multiple) { if (on) m_tracks.erase(g); else m_tracks.insert(g); }
            else { m_tracks.clear(); m_tracks.insert(g); m_master = false; }
            changed = true;
        }
        ImGui::SameLine(0.f, 6.f * s + std::max(0, needle.empty() ? d : 0) * 14.f * s);
        // Pastille de couleur de la piste, puis son nom (gras pour un dossier)
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float fh = ImGui::GetFrameHeight();
        DL()->AddRectFilled(ImVec2(p.x, p.y + 3.f * s), ImVec2(p.x + 4.f * s, p.y + fh - 3.f * s), trk::Color(tr) ? trk::Color(tr) : IM_COL32(0x6A, 0x6B, 0x6E, 255));
        ImGui::SetCursorScreenPos(ImVec2(p.x + 10.f * s, p.y));
        ImGui::AlignTextToFramePadding();
        const bool folder = GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH") > 0.0;
        if (folder) ImGui::PushFont(theme::Bold());
        ImGui::Text("%d  %s", i + 1, name);
        if (folder) ImGui::PopFont();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (changed) Save();
}

void ExportView::DrawRange(float w)
{
    const float s = ui::S();
    ImGui::Dummy(ImVec2(0.f, 6.f * s));
    SectionTitle("Export Range", w);
    static const char* const kRange[] = { "Locators", "Cycle Markers", "Entire Project" };
    if (Segmented("range", kRange, 3, &m_range, std::floor(400.f * s))) Save();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(kPanel));
    ImGui::BeginChild("##rangeinfo", ImVec2(w, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_Borders);
    char a[64], b[64];
    auto row = [&](const char* label, const char* value) {
        ImGui::TextUnformatted(label);
        const float vw = ImGui::CalcTextSize(value).x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - vw - 4.f * s));
        ImGui::TextUnformatted(value);
    };
    if (m_range == exportmix::Locators)
    {
        double l = 0.0, r = 0.0;
        GetSet_LoopTimeRange2(nullptr, false, true, &l, &r, false);
        const char* src = "Loop";
        if (r <= l) { GetSet_LoopTimeRange2(nullptr, false, false, &l, &r, false); src = "Time selection"; }
        if (r > l)
        {
            format_timestr_pos(l, a, sizeof(a), 2);
            format_timestr_pos(r, b, sizeof(b), 2);
            row("Left Locator Position", a);
            row("Right Locator Position", b);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "(%s)", src);
        }
        else ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "No loop or time selection: the whole project is exported");
    }
    else if (m_range == exportmix::CycleMarkers)
    {
        int idx = 0, count = 0;
        bool isRgn = false;
        double p0 = 0.0, p1 = 0.0;
        const char* nm = nullptr;
        int num = 0;
        while ((idx = EnumProjectMarkers3(nullptr, idx, &isRgn, &p0, &p1, &nm, &num, nullptr)) > 0)
        {
            if (!isRgn) continue;
            ++count;
            format_timestr_pos(p0, a, sizeof(a), 2);
            format_timestr_pos(p1, b, sizeof(b), 2);
            char label[300], val[160];
            std::snprintf(label, sizeof(label), "%d  %s", num, nm && *nm ? nm : "(unnamed region)");
            std::snprintf(val, sizeof(val), "%s  -  %s", a, b);
            row(label, val);
        }
        if (count == 0) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "No region in this project");
        else ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kDim), "One file per region");
    }
    else
    {
        format_timestr_pos(0.0, a, sizeof(a), 2);
        format_timestr_pos(GetProjectLength(nullptr), b, sizeof(b), 2);
        row("Project Start", a);
        row("Project End", b);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void ExportView::DrawFile(float w)
{
    const float s = ui::S(), labelW = std::floor(170.f * s);
    const float fieldW = w - labelW;
    SectionTitle("File Location", w);
    RowLabel("Name", labelW);
    ImGui::SetNextItemWidth(fieldW);
    if (ImGui::InputText("##name", m_name, sizeof(m_name), ImGuiInputTextFlags_CallbackCharFilter, RejectBar)) Save();
    RowLabel("Path", labelW);
    ImGui::SetNextItemWidth(fieldW - ImGui::GetFrameHeight() - 4.f * s);
    if (ImGui::InputText("##path", m_pathBuf, sizeof(m_pathBuf), ImGuiInputTextFlags_CallbackCharFilter, RejectBar)) { m_path = m_pathBuf; Save(); }
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button("...##browse", ImVec2(ImGui::GetFrameHeight(), 0.f)))
        deferred::Post([owner = m_host, start = m_path] { BrowseFolder(owner ? GetAncestor(owner, GA_ROOT) : nullptr, start); });
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose the export folder");
    if (std::string(m_pathBuf) != m_path) std::snprintf(m_pathBuf, sizeof(m_pathBuf), "%s", m_path.c_str());
    RowLabel("Preview", labelW);
    {
        // Nom d'aperçu (teste les fichiers existants) : recalculé pendant une saisie, sinon deux fois par seconde
        const DWORD t = GetTickCount();
        if (ImGui::IsAnyItemActive() || t - m_previewTick >= 500 || m_preview.empty())
        {
            m_preview = exportmix::PreviewName(Current());
            m_previewTick = t;
        }
        const std::string& pv = m_preview;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0x3A, 0x3B, 0x3E, 255));
        ImGui::SetNextItemWidth(fieldW);
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", pv.c_str());
        ImGui::InputText("##preview", buf, sizeof(buf), ImGuiInputTextFlags_ReadOnly);
        ImGui::PopStyleColor();
    }
    RowLabel("Conflicts", labelW);
    ImGui::SetNextItemWidth(fieldW);
    static const char* const kConf[] = { "Always Overwrite", "Create Unique Filename" };
    int conf = m_unique ? 1 : 0;
    if (ImGui::Combo("##conf", &conf, kConf, 2)) { m_unique = conf == 1; Save(); }

    ImGui::Dummy(ImVec2(0.f, 8.f * s));
    SectionTitle("File Format", w);
    RowLabel("File Type", labelW);
    ImGui::SetNextItemWidth(std::floor(170.f * s));
    static const char* const kType[] = { "Wave", "MPEG 1 Layer 3 (MP3)" };
    if (ImGui::Combo("##type", &m_type, kType, 2)) Save();
    const bool mp3 = m_type == exportmix::Mp3;
    RowLabel("Sample Rate", labelW);
    ImGui::SetNextItemWidth(std::floor(170.f * s));
    {
        static const int kRates[] = { 0, 44100, 48000, 88200, 96000, 176400, 192000 };
        char cur[48];
        if (m_rate == 0) std::snprintf(cur, sizeof(cur), "Project");
        else std::snprintf(cur, sizeof(cur), "%.1f kHz", m_rate / 1000.0);
        if (ImGui::BeginCombo("##rate", cur))
        {
            for (int r : kRates)
            {
                char lbl[48];
                if (r == 0) std::snprintf(lbl, sizeof(lbl), "Project");
                else std::snprintf(lbl, sizeof(lbl), "%.1f kHz", r / 1000.0);
                if (ImGui::Selectable(lbl, r == m_rate)) { m_rate = r; Save(); }
            }
            ImGui::EndCombo();
        }
    }
    if (!mp3)
    {
        RowLabel("Bit Depth", labelW);
        ImGui::SetNextItemWidth(std::floor(170.f * s));
        static const char* const kBits[] = { "16 bit", "24 bit", "32 bit float" };
        int bi = m_bits == 16 ? 0 : m_bits == 32 ? 2 : 1;
        if (ImGui::Combo("##bits", &bi, kBits, 3)) { m_bits = bi == 0 ? 16 : bi == 2 ? 32 : 24; Save(); }
    }
    else
    {
        // MP3 (LAME) : débit constant ou qualité variable ; Best quality impose le meilleur réglage
        RowLabel("", labelW);
        if (ImGui::Checkbox("Best quality", &m_mp3Best)) Save();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Best possible MP3: 320 kBit/s with LAME's highest quality encoding");
        ImGui::BeginDisabled(m_mp3Best);
        RowLabel("Mode", labelW);
        ImGui::SetNextItemWidth(std::floor(170.f * s));
        static const char* const kMode[] = { "Constant (CBR)", "Variable (VBR)" };
        if (ImGui::Combo("##mp3mode", &m_mp3Mode, kMode, 2)) Save();
        if (m_mp3Mode == exportmix::Mp3Cbr)
        {
            RowLabel("Bit Rate", labelW);
            ImGui::SetNextItemWidth(std::floor(170.f * s));
            static const int kRates[] = { 64, 96, 112, 128, 160, 192, 224, 256, 320 };
            char cur[32];
            std::snprintf(cur, sizeof(cur), "%d kBit/s", m_mp3Bitrate);
            if (ImGui::BeginCombo("##mp3br", cur))
            {
                for (int r : kRates)
                {
                    char lbl[32];
                    std::snprintf(lbl, sizeof(lbl), "%d kBit/s", r);
                    if (ImGui::Selectable(lbl, r == m_mp3Bitrate)) { m_mp3Bitrate = r; Save(); }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            RowLabel("Quality", labelW);
            ImGui::SetNextItemWidth(std::floor(170.f * s));
            char cur[32];
            std::snprintf(cur, sizeof(cur), "%d %%%s", (m_mp3Quality + 1) * 10, m_mp3Quality == 9 ? " (best)" : "");
            if (ImGui::BeginCombo("##mp3q", cur))
            {
                for (int q = 9; q >= 0; --q)
                {
                    char lbl[32];
                    std::snprintf(lbl, sizeof(lbl), "%d %%%s", (q + 1) * 10, q == 9 ? " (best)" : q == 0 ? " (smallest)" : "");
                    if (ImGui::Selectable(lbl, q == m_mp3Quality)) { m_mp3Quality = q; Save(); }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::EndDisabled();
    }
    RowLabel("Channels", labelW);
    ImGui::SetNextItemWidth(std::floor(170.f * s));
    {
        static const char* const kCh[] = { "Mono", "Stereo" };
        int ci = m_channels == 1 ? 0 : 1;
        if (ImGui::Combo("##ch", &ci, kCh, 2)) { m_channels = ci == 0 ? 1 : 2; Save(); }
    }

    ImGui::Dummy(ImVec2(0.f, 8.f * s));
    SectionTitle("Options", w);
    RowLabel("After Export", labelW);
    ImGui::SetNextItemWidth(std::floor(220.f * s));
    static const char* const kAfter[] = { "Do Nothing", "Open Folder", "Add to Project (new tracks)" };
    if (ImGui::Combo("##after", &m_after, kAfter, 3)) Save();

    // Temps réel : obligatoire avec une insertion matérielle (ReaInsert)
    const bool hw = exportmix::HasHardwareInserts();
    ImGui::BeginDisabled(hw);
    bool rt = m_realtime || hw;
    if (ImGui::Checkbox("Real Time Export", &rt) && !hw) { m_realtime = rt; Save(); }
    ImGui::EndDisabled();
    if (hw)
    {
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kOrange), "required: hardware insert (ReaInsert) in the project");
    }
    // Constrain Delay Compensation : coupé pendant l'export, rétabli ensuite
    if (dcomp::IsActive())
    {
        ImGui::Checkbox("Turn off Constrain Delay Compensation during the export", &m_releaseCdc);
        if (!m_releaseCdc)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAlert), "Constrain Delay Compensation is ON: high-latency plugins will be missing from the export");
        else
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kOrange), "Constrain Delay Compensation is ON: off for the export, back on after");
    }
    if (ImGui::Checkbox("Keep Dialog Open", &m_keepOpen)) Save();
}

void ExportView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) { RequestClose(); return; }
    // Cases à cocher, boutons radio et champs : fond plus clair que les panneaux (visibles décochés)
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0x3C, 0x3D, 0x41, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0x4A, 0x4B, 0x4F, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0x55, 0x56, 0x5A, 255));

    const float pad = std::floor(14.f * s), gap = std::floor(28.f * s);
    const float bottomH = std::floor(56.f * s);
    const float colW = std::floor((ws.x - 2.f * pad - gap) * 0.5f);
    const float top = ImGui::GetCursorPosY();
    const float availH = ws.y - top - bottomH - pad;

    // --- Colonne de gauche : canaux, plage ------------------------------------------------------------
    ImGui::SetCursorPos(ImVec2(pad, top));
    ImGui::BeginGroup();
    const float listH = std::max(120.f * s, availH * 0.58f - 90.f * s);
    DrawChannels(colW, listH);
    ImGui::BeginChild("##rangecol", ImVec2(colW, std::max(80.f * s, top + availH - ImGui::GetCursorPosY())), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground);
    DrawRange(colW - 2.f * s);
    ImGui::EndChild();
    ImGui::EndGroup();

    // --- Colonne de droite : fichier, format, options ------------------------------------------------
    ImGui::SetCursorPos(ImVec2(pad + colW + gap, top));
    ImGui::BeginChild("##right", ImVec2(colW, availH), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    DrawFile(colW - 4.f * s);
    ImGui::EndChild();

    // --- Bas : message, Show in Explorer, Export Audio --------------------------------------------------
    const float by = ws.y - bottomH + std::floor(12.f * s);
    DL()->AddLine(ImVec2(wp.x + pad, wp.y + by - 8.f * s), ImVec2(wp.x + ws.x - pad, wp.y + by - 8.f * s), kLine, 1.f);
    const std::string& msg = exportmix::LastMessage();
    if (!msg.empty())
    {
        ImGui::SetCursorPos(ImVec2(pad, by + 6.f * s));
        const bool bad = msg.rfind("Export failed", 0) == 0 || msg.rfind("Export cancelled", 0) == 0 || msg.rfind("Choose", 0) == 0;
        ImGui::PushTextWrapPos(ws.x - 2.f * 200.f * s - 2.f * pad);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(bad ? kAlert : kDim), "%s", msg.c_str());
        ImGui::PopTextWrapPos();
    }
    const float bw = std::floor(190.f * s), bh = std::floor(32.f * s);
    ImGui::SetCursorPos(ImVec2(ws.x - pad - 2.f * bw - 10.f * s, by));
#ifdef _WIN32
    constexpr const char* kShow = "Show in Explorer";
#else
    constexpr const char* kShow = "Show in Finder";
#endif
    if (ImGui::Button(kShow, ImVec2(bw, bh)) && !m_path.empty())
        ShellExecuteW(nullptr, L"open", Wide(m_path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    ImGui::SameLine(0.f, 10.f * s);
    const bool busy = exportmix::Busy();
    const bool nothing = !m_master && m_tracks.empty();
    ImGui::BeginDisabled(busy || nothing);
    if (ImGui::Button(busy ? "Exporting..." : "Export Audio", ImVec2(bw, bh)))
    {
        Save();
        const exportmix::Settings st = Current();
        const bool keep = m_keepOpen;
        deferred::Post([st, keep] {
            exportmix::Start(st, keep ? OnExportDone : OnExportDoneClose);
        });
    }
    ImGui::EndDisabled();
    if (nothing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Select the master or at least one track");
    ImGui::PopStyleColor(3);
}

} // namespace rvf
