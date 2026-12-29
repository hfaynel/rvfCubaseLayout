#include "views/HubView.h"
#include "core/Deferred.h"
#include "core/PathUtil.h"
#include "core/ReaperApi.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"
#include "ui/ReaperLogoData.h"

#include <shellapi.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Couleurs mesurées sur le Hub de Cubase
constexpr ImU32 kBg        = IM_COL32(0x23, 0x24, 0x26, 255);
constexpr ImU32 kPanel     = IM_COL32(0x2B, 0x2C, 0x2F, 255);
constexpr ImU32 kRowHover  = IM_COL32(0x38, 0x39, 0x3D, 255);
constexpr ImU32 kRowSel    = IM_COL32(0x4A, 0x4B, 0x50, 255);
constexpr ImU32 kText      = IM_COL32(0xEE, 0xEE, 0xF0, 255);
constexpr ImU32 kDate      = IM_COL32(0x9C, 0x9D, 0xA0, 255);
constexpr ImU32 kHint      = IM_COL32(0x7A, 0x7B, 0x7E, 255);
constexpr ImU32 kButton    = IM_COL32(0x45, 0x46, 0x49, 255);
constexpr ImU32 kButtonEdge= IM_COL32(0x5C, 0x5D, 0x61, 255);
constexpr ImU32 kNavOn     = IM_COL32(0xD8, 0xD8, 0xDA, 255);
constexpr ImU32 kNavOnText = IM_COL32(0x1E, 0x1F, 0x21, 255);
constexpr ImU32 kField     = IM_COL32(0x1A, 0x1B, 0x1D, 255);

constexpr const char* kExtSection = "rvfStudio";
constexpr const char* kExtStartup = "HubAtStartup";   // "0" = pas de Hub au démarrage
constexpr const char* kExtHideMissing = "HubHideMissing";   // "0" = montrer les projets récents introuvables

using path::Wide;
using path::Narrow;

// Nom affiché : nom du fichier sans dossier ni extension
std::string BaseName(const std::string& path)
{
    const size_t sl = path.find_last_of("\\/");
    std::string n = sl == std::string::npos ? path : path.substr(sl + 1);
    if (const size_t dot = n.find_last_of('.'); dot != std::string::npos && dot > 0) n.resize(dot);
    return n;
}

// Date de modification « 08/11/2026 21:53 » (ou sans l'heure) ; faux si le fichier n'existe pas
bool FileDate(const std::string& path, bool withTime, std::string* out)
{
    struct _stat64 st{};
    if (_wstat64(Wide(path).c_str(), &st) != 0) return false;
    std::tm tm{};
    const time_t t = (time_t)st.st_mtime;
    localtime_s(&tm, &t);
    char b[32];
    std::strftime(b, sizeof(b), withTime ? "%d/%m/%Y  %H:%M" : "%d/%m/%Y", &tm);
    *out = b;
    return true;
}

bool ContainsNoCase(const std::string& hay, const char* needle)
{
    if (!needle[0]) return true;
    auto lower = [](std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    return lower(hay).find(lower(needle)) != std::string::npos;
}

// Une action de REAPER, seulement si son nom contient le texte attendu (les identifiants peuvent changer)
bool RunIfNamed(int cmd, const char* needle)
{
    const char* name = kbd_getTextFromCmd(cmd, nullptr);
    if (!name || !ContainsNoCase(name, needle)) return false;
    Main_OnCommand(cmd, 0);
    return true;
}

// Projet courant vide et jamais enregistré (démarrage sur « New project »)
bool CurrentProjectIsBlank()
{
    char fn[1024] = {};
    EnumProjects(-1, fn, sizeof(fn));
    return !fn[0] && CountTracks(nullptr) == 0;
}

// Aucun onglet ne contient de projet enregistré
bool NoSavedProjectOpen()
{
    char fn[1024];
    for (int i = 0;; ++i)
    {
        fn[0] = 0;
        if (!EnumProjects(i, fn, sizeof(fn))) break;
        if (fn[0]) return false;
    }
    return CountTracks(nullptr) == 0;
}

void Centered(ImVec2 a, ImVec2 b, ImU32 c, const char* t, ImFont* font = nullptr, float size = 0.f)
{
    if (!font) font = ImGui::GetFont();
    if (size <= 0.f) size = ImGui::GetFontSize();
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, t);
    DL()->AddText(font, size, ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor((a.y + b.y - ts.y) * 0.5f)), c, t);
}

// Logo REAPER vectoriel (tools/reaper-logo.svg -> ReaperLogoData.h), net à toutes les tailles.
// bold : contour de la couleur de chaque forme (fraction de la taille), pour un dessin plus gras.
void DrawReaperLogo(ImDrawList* dl, ImVec2 pos, float size, float bold)
{
    using namespace reaperlogo;
    const float t = size * bold, inner = size - t;   // le contour déborde de t/2 : on rétrécit d'autant
    const ImVec2 o(pos.x + t * 0.5f, pos.y + t * 0.5f);
    std::vector<ImVec2> pts;
    auto load = [&](const Shape& sh) {
        pts.resize((size_t)sh.count);
        for (int k = 0; k < sh.count; ++k)
            pts[(size_t)k] = ImVec2(o.x + kPoints[(sh.first + k) * 2] * inner, o.y + kPoints[(sh.first + k) * 2 + 1] * inner);
    };
    // Contour en segments + disques aux sommets (jointures arrondies) : AddPolyline prolonge les angles
    // en pointe, ce qui fait ressortir les extrémités très aiguës.
    auto stroke = [&](ImU32 col, float w) {
        if (w < 0.5f) return;
        for (size_t k = 0; k < pts.size(); ++k)
        {
            dl->AddLine(pts[k], pts[(k + 1) % pts.size()], col, w);
            dl->AddCircleFilled(pts[k], w * 0.5f, col, 8);
        }
    };
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    // 1) contours des formes colorées SOUS les remplissages : ils n'épaississent que le bord extérieur du
    //    logo (sinon un contour déborde sur la forme voisine, comme le vert sur le marron)
    for (const Shape& sh : kShapes) if (sh.color != white) { load(sh); stroke(sh.color, t); }
    // 2) remplissages, dans l'ordre du SVG
    for (const Shape& sh : kShapes) { load(sh); dl->AddConcavePolyFilled(pts.data(), sh.count, sh.color); }
    // 3) virgule blanche un peu plus grasse, par-dessus
    for (const Shape& sh : kShapes) if (sh.color == white) { load(sh); stroke(white, t * 0.6f); }
}

// Icône à gauche d'un bouton : glyphe de la police Steinberg (clé « #hub... ») centré en c, sinon
// l'icône Lucide d'origine (fallback, texte) posée à x
void HubIcon(ImVec2 c, float x, ImU32 col, const char* key, const char* fallback)
{
    if (key && ui::ExternalIcon(DL(), c, col, key)) return;
    if (fallback) DL()->AddText(ImVec2(x, std::floor(c.y - ImGui::GetFontSize() * 0.5f)), col, fallback);
}

bool HubButton(const char* id, const char* label, ImVec2 p, ImVec2 sz, bool enabled = true, const char* icon = nullptr,
               bool bold = false, const char* key = nullptr)
{
    const float s = ui::S();
    ImGui::SetCursorScreenPos(p);
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    ImGui::EndDisabled();
    const bool hov = enabled && ImGui::IsItemHovered();
    const ImVec2 q(p.x + sz.x, p.y + sz.y);
    DL()->AddRectFilled(p, q, hov ? Lighten(kButton, 0.10f) : kButton, 3.f * s);
    DL()->AddRect(p, q, kButtonEdge, 3.f * s);
    const ImU32 ink = enabled ? kText : kHint;
    if (icon)
    {
        const float fs = ImGui::GetFontSize();
        HubIcon(ImVec2(p.x + 12.f * s + fs * 0.5f, (p.y + q.y) * 0.5f), p.x + 12.f * s, ink, key, icon);
        Centered(ImVec2(p.x + 24.f * s, p.y), q, ink, label, bold ? Bold() : nullptr);
    }
    else Centered(p, q, ink, label, bold ? Bold() : nullptr);
    return clicked && enabled;
}

// Bouton de la colonne de gauche (clair quand il est actif, comme « Projects » dans Cubase)
bool NavButton(const char* id, const char* icon, const char* label, ImVec2 p, ImVec2 sz, bool on, const char* key = nullptr)
{
    const float s = ui::S(), fs = ImGui::GetFontSize();
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered();
    const ImVec2 q(p.x + sz.x, p.y + sz.y);
    DL()->AddRectFilled(p, q, on ? kNavOn : (hov ? Lighten(kButton, 0.08f) : kButton), 3.f * s);
    const ImU32 ink = on ? kNavOnText : kText;
    const float ty = std::floor((p.y + q.y - fs) * 0.5f);
    DL()->PushClipRect(p, ImVec2(q.x - 4.f * s, q.y), true);   // colonne étroite : libellé coupé
    HubIcon(ImVec2(p.x + 10.f * s + fs * 0.5f, (p.y + q.y) * 0.5f), p.x + 10.f * s, ink, key, icon);
    DL()->AddText(ImVec2(p.x + 34.f * s, ty), ink, label);
    DL()->PopClipRect();
    return clicked;
}

// Petite feuille à coin replié (icône des projets)
void DocIcon(ImVec2 c, float h, ImU32 col, bool isTemplate)
{
    const float w = h * 0.74f, f = h * 0.30f;
    const ImVec2 a(std::floor(c.x - w * 0.5f), std::floor(c.y - h * 0.5f));
    const ImVec2 b(a.x + w, a.y + h);
    const ImVec2 pts[5] = { a, ImVec2(b.x - f, a.y), ImVec2(b.x, a.y + f), b, ImVec2(a.x, b.y) };
    DL()->AddConvexPolyFilled(pts, 5, col);
    DL()->AddTriangleFilled(ImVec2(b.x - f, a.y), ImVec2(b.x - f, a.y + f), ImVec2(b.x, a.y + f), kPanel);
    if (isTemplate)   // modèle : deux traits de tranche
    {
        const float s = ui::S();
        for (int i = 0; i < 2; ++i)
        {
            const float x = a.x + w * (0.32f + 0.36f * i);
            DL()->AddLine(ImVec2(x, a.y + h * 0.42f), ImVec2(x, b.y - h * 0.14f), kPanel, 1.6f * s);
        }
    }
}

} // namespace

namespace hub {
namespace {
HubView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;
bool s_startupDone = false;
int  s_ticks = 0;
}

void Open()
{
    // L'éditeur rvf (zone basse) se ferme : le Hub commence une nouvelle session de travail
    if (const int lz = NamedCommandLookup("_RVF_STUDIO_LOWERZONE"); lz && GetToggleCommandState(lz) == 1)
        Main_OnCommand(lz, 0);
    if (!s_wnd)
    {
        auto v = std::make_unique<HubView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    s_view->Refresh();
    if (!s_wnd->IsOpen()) s_wnd->Open();
    if (HWND h = s_wnd->Hwnd())
    {
        // Taille et position : celles que l'utilisateur a laissées (DockWindow les relit), sinon
        // DefaultSize centrée sur REAPER. Ne pas les imposer ici : elles ne seraient jamais gardées.
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
    }
    s_wnd->RenderNow();
}

void Poll()
{
    if (s_startupDone) return;
    // On laisse REAPER finir son démarrage (projet passé en ligne de commande, onglets rouverts...)
    if (++s_ticks < 20 || GetCurrentProjectInLoadSave()) return;
    s_startupDone = true;
    const char* st = GetExtState(kExtSection, kExtStartup);
    if (st && st[0] == '0') return;
    if (NoSavedProjectOpen()) Open();
}

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}
} // namespace hub

void HubView::Refresh()
{
    m_recent.clear();
    m_templates.clear();
    m_selList = m_selIndex = -1;
    m_focusSearch = true;
    const char* hm = GetExtState(kExtSection, kExtHideMissing);
    m_hideMissing = !(hm && hm[0] == '0');

    LoadRecent();

    // Modèles : <ressources>/ProjectTemplates (et ses sous-dossiers directs)
    const std::string dir = path::Native(std::string(GetResourcePath()) + "\\ProjectTemplates");
    auto scan = [this](const std::string& d, auto& self, int depth) -> void {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Wide(d + "\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do
        {
            const std::string n = Narrow(fd.cFileName);
            if (n == "." || n == "..") continue;
            const std::string full = path::Native(d + "\\" + n);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 1) self(full, self, depth + 1); continue; }
            if (n.size() < 4 || _stricmp(n.c_str() + n.size() - 4, ".rpp") != 0) continue;
            Entry e;
            e.path = full;
            e.name = BaseName(full);
            FileDate(full, false, &e.date);
            m_templates.push_back(std::move(e));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    };
    scan(dir, scan, 0);
    std::sort(m_templates.begin(), m_templates.end(),
              [](const Entry& a, const Entry& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
}

void HubView::OpenEntry(const Entry& e, bool asTemplate)
{
    if (!e.exists) return;
    // Projet vide au démarrage : on le remplace ; sinon nouvel onglet, comme Cubase garde le projet ouvert
    const bool blank = CurrentProjectIsBlank();
    deferred::Post([p = e.path, asTemplate, blank] {
        if (!blank) RunIfNamed(40859, "new project tab");
        Main_openProject(((asTemplate ? "template:" : "") + p).c_str());
    });
    RequestClose();
}

// Date de modification d'un fichier (0 si introuvable)
static long long FileTime(const std::wstring& path)
{
    struct _stat64 st;
    return _wstat64(path.c_str(), &st) == 0 ? (long long)st.st_mtime : 0;
}

void HubView::LoadRecent()
{
    m_recent.clear();
    // Projets récents de REAPER : reaper.ini, section [Recent], le numéro le plus haut = le dernier
    // ouvert ou enregistré (recent01 = le plus ancien). Lus du plus haut au plus bas (comme les projets
    // récents du Hub de Cubase) : un projet qu'on vient d'ouvrir passe en tête même sans l'enregistrer.
    // reaper.ini est en UTF-8 sans BOM : GetPrivateProfileString le lirait en ANSI (accents abîmés, projet
    // « introuvable »). On lit donc la section nous-mêmes.
    const std::wstring ini = Wide(get_ini_file());
    m_iniTime = FileTime(ini);
    std::vector<std::pair<int, std::string>> found;   // (numéro, chemin UTF-8)
    if (FILE* f = _wfopen(ini.c_str(), L"rb"))
    {
        char line[4096];
        bool inRecent = false;
        while (fgets(line, sizeof(line), f))
        {
            size_t n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            if (line[0] == '[') { inRecent = _stricmp(line, "[Recent]") == 0; continue; }
            int num = 0, pos = 0;
            if (inRecent && sscanf(line, "recent%d=%n", &num, &pos) == 1 && pos > 0 && line[pos])
                found.emplace_back(num, std::string(line + pos));
        }
        fclose(f);
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& numPath : found)
    {
        const std::string& path = numPath.second;
        // Un même projet peut figurer deux fois : on garde l'entrée la plus récente
        if (std::any_of(m_recent.begin(), m_recent.end(), [&path](const Entry& x) { return _stricmp(x.path.c_str(), path.c_str()) == 0; }))
            continue;
        Entry e;
        e.path = path;
        e.name = BaseName(e.path);
        e.exists = FileDate(e.path, true, &e.date);
        if (!e.exists) e.date = "missing";
        m_recent.push_back(std::move(e));
    }
    // Les projets introuvables à la fin, sans changer l'ordre des autres
    std::stable_partition(m_recent.begin(), m_recent.end(), [](const Entry& e) { return e.exists; });
}

void HubView::PollRecent()
{
    // Une vérification par seconde : reaper.ini change quand REAPER ouvre ou enregistre un projet
    const double now = ImGui::GetTime();
    if (now - m_iniCheck < 1.0) return;
    m_iniCheck = now;
    if (FileTime(Wide(get_ini_file())) == m_iniTime) return;
    // Sélection gardée (par chemin) ; la recherche et les modèles ne bougent pas
    std::string selPath;
    if (m_selList == 0 && m_selIndex >= 0 && m_selIndex < (int)m_recent.size()) selPath = m_recent[m_selIndex].path;
    LoadRecent();
    if (m_selList == 0)
    {
        m_selIndex = -1;
        for (int i = 0; i < (int)m_recent.size(); ++i)
            if (m_recent[i].path == selPath) { m_selIndex = i; break; }
        if (m_selIndex < 0) m_selList = -1;
    }
}

bool HubView::DrawList(const char* id, const char* title, std::vector<Entry>& list, int listIndex,
                       float x0, float y0, float x1, float y1, bool* open)
{
    const float s = ui::S(), fs = ImGui::GetFontSize();
    const float hh = std::floor(34.f * s);
    bool activated = false;

    DL()->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), kPanel, 3.f * s);
    // En-tête repliable « ▼ Recent »
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::PushID(id);
    if (ImGui::InvisibleButton("##hdr", ImVec2(x1 - x0, hh))) *open = !*open;
    const float tx = x0 + 14.f * s, cy = y0 + hh * 0.5f, t = 4.5f * s;
    if (*open) DL()->AddTriangleFilled(ImVec2(tx - t, cy - t * 0.6f), ImVec2(tx + t, cy - t * 0.6f), ImVec2(tx, cy + t * 0.7f), kText);
    else       DL()->AddTriangleFilled(ImVec2(tx - t * 0.6f, cy - t), ImVec2(tx + t * 0.7f, cy), ImVec2(tx - t * 0.6f, cy + t), kText);
    DL()->AddText(ImVec2(tx + 14.f * s, std::floor(cy - fs * 0.5f)), kText, title);
    if (!*open) { ImGui::PopID(); return false; }

    // Lignes, dans une zone qui défile
    // Pas des lignes : hauteur du nom + 10 px entre deux lignes
    const float rh = std::floor(fs * 1.2f + 10.f);
    ImGui::SetCursorScreenPos(ImVec2(x0, y0 + hh));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::BeginChild("##rows", ImVec2(x1 - x0, std::max(rh, y1 - y0 - hh - 4.f * s)), ImGuiChildFlags_None);
    int shown = 0;
    for (int i = 0; i < (int)list.size(); ++i)
    {
        Entry& e = list[i];
        if (!ContainsNoCase(e.name, m_search)) continue;
        if (listIndex == 0 && m_hideMissing && !e.exists) continue;
        ++shown;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##row", ImVec2(w, rh))) { m_selList = listIndex; m_selIndex = i; }
        const bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && e.exists) activated = true;
        if (hov) ImGui::SetTooltip("%s", e.path.c_str());
        ImGui::PopID();
        const bool sel = m_selList == listIndex && m_selIndex == i;
        const ImVec2 q(p.x + w, p.y + rh);
        if (sel || hov) DL()->AddRectFilled(ImVec2(p.x + 4.f * s, p.y), ImVec2(q.x - 4.f * s, q.y), sel ? kRowSel : kRowHover, 3.f * s);
        const ImU32 ink = e.exists ? kText : kHint;
        if (!ui::ExternalIcon(DL(), ImVec2(p.x + 24.f * s, p.y + rh * 0.5f), ink, listIndex == 1 ? "#hubTemplate" : "#hubDoc", 1.25f))
            DocIcon(ImVec2(p.x + 24.f * s, p.y + rh * 0.5f), 17.f * s, ink, listIndex == 1);
        const float big = fs * 1.2f, nx = p.x + 44.f * s;
        // Date à droite ; liste étroite : plus de date, le nom garde la place. Le nom est coupé avant la date.
        const ImVec2 ds = ImGui::CalcTextSize(e.date.c_str());
        const float dx = q.x - ds.x - 16.f * s;
        const bool showDate = dx - nx > 120.f * s;
        DL()->PushClipRect(ImVec2(nx, p.y), ImVec2(showDate ? dx - 12.f * s : q.x - 8.f * s, q.y), true);
        DL()->AddText(Bold(), big, ImVec2(nx, std::floor(p.y + (rh - big) * 0.5f)), ink, e.name.c_str());
        DL()->PopClipRect();
        if (showDate) DL()->AddText(ImVec2(dx, std::floor(p.y + (rh - fs) * 0.5f)), kDate, e.date.c_str());
    }
    if (!shown)
        DL()->AddText(ImVec2(x0 + 44.f * s, ImGui::GetCursorScreenPos().y + 8.f * s), kHint,
                      list.empty() ? (listIndex == 0 ? "No recent project" : "No template in ProjectTemplates")
                                   : "No match");
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopID();
    return activated;
}

void HubView::Draw(float /*scale*/)
{
    PollRecent();
    const float s = ui::S(), fs = ImGui::GetFontSize();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (GetCurrentProjectInLoadSave()) return;

    // Proportions mesurées sur le Hub de Cubase 15 (même largeur de fenêtre, en unités) : boutons bas
    // 24 de haut, colonne de gauche ~15 % de la largeur, lignes de 43, panneaux serrés (5 entre eux)
    const float m = std::floor(18.f * s), gap = std::floor(10.f * s), pgap = std::floor(5.f * s);
    const float bh = std::floor(24.f * s);

    // --- En-tête : nom, version, pilote audio -------------------------------------------------
    const float titleH = TitleFont() != Bold() ? TitleFont()->FontSize * ImGui::GetIO().FontGlobalScale : std::floor(fs * kTitleScale);   // taille exacte : net
    float tx = wp.x + m;
    {
        const float ls = std::floor(titleH * 1.15f), ly = std::floor(wp.y + m + (titleH - ls) * 0.5f);
        DrawReaperLogo(DL(), ImVec2(std::floor(tx), ly), ls, 0.03f);
        tx += ls + std::floor(10.f * s);
    }
    DL()->AddText(TitleFont(), titleH, ImVec2(tx, wp.y + m), kText, "REAPER");
    const float tw = TitleFont()->CalcTextSizeA(titleH, FLT_MAX, 0.f, "REAPER").x;
    DL()->AddText(ImVec2(tx + tw + 10.f * s, wp.y + m + titleH - fs * 1.3f), kDate, GetAppVersion());
    const float titleEnd = tx + tw + 10.f * s + ImGui::CalcTextSize(GetAppVersion()).x;

    {
        char mode[256] = {}, out[256] = {};
        GetAudioDeviceInfo("MODE", mode, sizeof(mode));
        GetAudioDeviceInfo("IDENT_OUT", out, sizeof(out));
        char drv[600];
        if (mode[0]) std::snprintf(drv, sizeof(drv), "%s%s%s", mode, out[0] ? "  -  " : "", out);
        else std::snprintf(drv, sizeof(drv), "Audio device closed");
        // Champ du pilote : ~40 % de la largeur, sans déborder sur le titre ; trop étroit = bouton seul
        const float sb = bh;
        const float right = wp.x + ws.x - m - sb - 4.f * s;
        const float dw = std::floor(std::min({ ws.x * 0.25f, 320.f * s, right - titleEnd - 24.f * s }));
        const ImVec2 a(right - std::max(dw, 0.f), std::floor(wp.y + m + (titleH - bh) * 0.5f)), b(right, a.y + bh);
        if (dw >= 120.f * s)
        {
            DL()->AddRectFilled(a, b, kField, 3.f * s);
            DL()->AddRect(a, b, kButtonEdge, 3.f * s);
            const bool label = dw >= 230.f * s;
            const float lx = a.x + (label ? 100.f : 10.f) * s;
            if (label) DL()->AddText(ImVec2(a.x + 10.f * s, std::floor(a.y + (bh - fs) * 0.5f)), kHint, "Audio Driver");
            const ImVec2 ds = ImGui::CalcTextSize(drv);
            DL()->PushClipRect(ImVec2(lx, a.y), ImVec2(b.x - 8.f * s, b.y), true);
            DL()->AddText(ImVec2(std::max(lx, b.x - 10.f * s - ds.x), std::floor(a.y + (bh - fs) * 0.5f)), kText, drv);
            DL()->PopClipRect();
        }
        if (HubButton("##audio", "", ImVec2(b.x + 4.f * s, a.y), ImVec2(sb, bh), true, ICON_SETTINGS, false, "#hubGear"))
            if (!RunIfNamed(40099, "audio device")) RunIfNamed(40016, "preferences");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Audio device settings\n%s", drv);
    }

    // --- Colonne de gauche ----------------------------------------------------------------------
    const float top = wp.y + m + titleH + 2.f * gap;
    const float navW = std::floor(std::clamp(ws.x * 0.15f, 140.f * s, 200.f * s)), navH = std::floor(25.f * s);
    float ny = top;
    NavButton("##nprojects", ICON_FOLDER, "Projects", ImVec2(wp.x + m, ny), ImVec2(navW, navH), true, "#hubFolder");
    ny += navH + 4.f * s;
    if (NavButton("##ndawproject", ICON_LOG_IN, "Import DAWproject", ImVec2(wp.x + m, ny), ImVec2(navW, navH), false, "#hubImport"))
    {
        // Lancé par l'action (hors du dessin, depuis la boucle de REAPER) : l'import ouvre des boîtes modales
        if (const int cmd = NamedCommandLookup("_RVF_STUDIO_IMPORT_DAWPROJECT"))
            PostMessage(GetMainHwnd(), WM_COMMAND, (WPARAM)cmd, 0);
        RequestClose();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open a .dawproject file (Cubase, Bitwig, Studio One...)");
    ny += navH + 4.f * s;
    if (NavButton("##nptx", ICON_LOG_IN, "Import Pro Tools", ImVec2(wp.x + m, ny), ImVec2(navW, navH), false, "#hubImport"))
    {
        if (const int cmd = NamedCommandLookup("_RVF_STUDIO_IMPORT_PTX"))
            PostMessage(GetMainHwnd(), WM_COMMAND, (WPARAM)cmd, 0);
        RequestClose();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Open a Pro Tools session (.ptx, Pro Tools 10 and later) - experimental\n"
                          "Not imported: fades, automation, MIDI notes, plug-in settings, mutes");
    ny += navH + gap * 2.f;
    if (NavButton("##nmanual", ICON_LIST, "User Guide", ImVec2(wp.x + m, ny), ImVec2(navW, navH), false, "#hubGuide"))
        ShellExecuteW(nullptr, L"open", L"https://www.reaper.fm/userguide.php", nullptr, nullptr, SW_SHOWNORMAL);
    ny += navH + 4.f * s;
    if (NavButton("##ntemplates", ICON_FOLDER_OPEN, "Templates Folder", ImVec2(wp.x + m, ny), ImVec2(navW, navH), false, "#hubFolderOpen"))
    {
        const std::wstring d = Wide(std::string(GetResourcePath()) + "\\ProjectTemplates");
        CreateDirectoryW(d.c_str(), nullptr);
        ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save a project here (.rpp) to use it as a template");
    ny += navH + 4.f * s;
    if (NavButton("##nprefs", ICON_SETTINGS_2, "Preferences", ImVec2(wp.x + m, ny), ImVec2(navW, navH), false, "#hubPrefs"))
        RunIfNamed(40016, "preferences");

    // Afficher au démarrage
    {
        const char* st = GetExtState(kExtSection, kExtStartup);
        bool atStartup = !(st && st[0] == '0');
        const float rowH = ImGui::GetFrameHeightWithSpacing();
        ImGui::SetCursorScreenPos(ImVec2(wp.x + m, wp.y + ws.y - m - bh - 2.f * fs - rowH));
        if (ImGui::Checkbox("Hide missing projects", &m_hideMissing))
        {
            SetExtState(kExtSection, kExtHideMissing, m_hideMissing ? "1" : "0", true);
            if (m_hideMissing && m_selList == 0 && m_selIndex >= 0 && m_selIndex < (int)m_recent.size() &&
                !m_recent[m_selIndex].exists)
                m_selList = m_selIndex = -1;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide recent projects whose file can no longer be found");
        ImGui::SetCursorScreenPos(ImVec2(wp.x + m, wp.y + ws.y - m - bh - 2.f * fs));
        if (ImGui::Checkbox("Show Hub at startup", &atStartup))
            SetExtState(kExtSection, kExtStartup, atStartup ? "1" : "0", true);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Shown when REAPER starts without a saved project.\n"
                              "Set Preferences > General > Open project(s) on startup to \"New project\"\n"
                              "so REAPER no longer reloads the last project by itself.");
    }

    // --- Zone de droite ---------------------------------------------------------------------------
    const float rx0 = wp.x + m + navW + gap, rx1 = wp.x + ws.x - m;
    const float bottomY = wp.y + ws.y - m - bh;

    // Barre « Create Empty Project » + recherche
    const float barH = std::floor(72.f * s);
    DL()->AddRectFilled(ImVec2(rx0, top), ImVec2(rx1, top + barH), kPanel, 3.f * s);
    // Bouton et recherche se partagent la barre (~38 % / 36 %), réduits ensemble si elle est étroite
    const float rw = rx1 - rx0, inner = rw - 48.f * s;
    float cbw = std::min(rw * 0.245f, 240.f * s), sw = std::min(rw * 0.23f, 230.f * s);
    if (cbw + sw > inner && cbw + sw > 0.f) { const float k = inner / (cbw + sw); cbw *= k; sw *= k; }
    cbw = std::floor(std::max(cbw, 60.f * s));
    sw = std::floor(std::max(sw, 60.f * s));
    const float cbh = std::floor(31.f * s);
    const char* emptyLabel = "Create Empty Project";
    if (Bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, emptyLabel).x + 50.f * s > cbw) emptyLabel = "Empty Project";
    if (Bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, emptyLabel).x + 50.f * s > cbw) emptyLabel = "New";
    if (HubButton("##empty", emptyLabel, ImVec2(rx0 + 20.f * s, top + (barH - cbh) * 0.5f), ImVec2(cbw, cbh), true, ICON_PLUS, true, "#hubPlus"))
    {
        const bool blank = CurrentProjectIsBlank();
        if (!blank) deferred::Post([] { RunIfNamed(40859, "new project tab"); });
        RequestClose();
    }
    {
        const float sh = std::floor(24.f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(ImGui::GetStyle().FramePadding.x, std::max(0.f, (sh - fs) * 0.5f)));
        ImGui::SetCursorScreenPos(ImVec2(rx1 - sw - 6.f * s, top + barH - 6.f * s - ImGui::GetFrameHeight()));
        ImGui::SetNextItemWidth(sw);
        if (m_focusSearch) { ImGui::SetKeyboardFocusHere(); m_focusSearch = false; }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, kField);
        if (ImGui::InputTextWithHint("##search", ICON_SEARCH "  Search", m_search, sizeof(m_search)))
            m_selList = m_selIndex = -1;
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    // Listes Recent / Templates (Recent prend la place restante si Templates est replié, et inversement)
    const float ly0 = top + barH + pgap, ly1 = bottomY - pgap;
    const float hdr = std::floor(34.f * s);
    float split;
    if (m_recentOpen && m_templatesOpen) split = std::floor(ly0 + (ly1 - ly0) * 0.51f);
    else if (m_recentOpen)               split = ly1 - hdr - pgap;
    else                                 split = ly0 + hdr;
    bool activate = DrawList("recent", "Recent", m_recent, 0, rx0, ly0, rx1, split, &m_recentOpen);
    activate |= DrawList("templates", "Templates", m_templates, 1, rx0, split + pgap, rx1,
                         m_templatesOpen ? ly1 : split + pgap + hdr, &m_templatesOpen);

    // Bas : Choose File / Open
    const float bw = std::floor(std::clamp(rw * 0.18f, 100.f * s, 180.f * s));
    if (HubButton("##choose", "Choose File...", ImVec2(rx0, bottomY), ImVec2(bw, bh), true, ICON_FOLDER_OPEN, false, "#hubFolderOpen"))
    {
        const bool blank = CurrentProjectIsBlank();
        deferred::Post([blank] {
            if (!blank) RunIfNamed(40859, "new project tab");
            RunIfNamed(40025, "open project");
        });
        RequestClose();
    }
    const Entry* sel = nullptr;
    if (m_selList == 0 && m_selIndex >= 0 && m_selIndex < (int)m_recent.size()) sel = &m_recent[m_selIndex];
    if (m_selList == 1 && m_selIndex >= 0 && m_selIndex < (int)m_templates.size()) sel = &m_templates[m_selIndex];
    const bool canOpen = sel && sel->exists;
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    if (HubButton("##open", "Open", ImVec2(rx1 - bw, bottomY), ImVec2(bw, bh), canOpen) || activate || (enter && canOpen))
    {
        if (canOpen) OpenEntry(*sel, m_selList == 1);
    }
    else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) RequestClose();
}

} // namespace rvf
