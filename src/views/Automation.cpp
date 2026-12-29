#include "views/Automation.h"
#include "core/Deferred.h"
#include "ui/IconsData.h"

#include "imgui.h"
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace rvf::autom {

namespace {
// Enveloppes de base : nom REAPER + action « Toggle ... envelope visible » qui la crée si elle
// n'existe pas encore (0 = pas d'action connue : proposée seulement si elle existe déjà).
struct BuiltIn { const char* name; int cmd; };
constexpr BuiltIn kBuiltIns[] = {
    { "Volume", 40406 }, { "Pan", 40407 }, { "Mute", 40867 },
    { "Volume (Pre-FX)", 40408 }, { "Pan (Pre-FX)", 40409 },
    { "Width", 0 }, { "Width (Pre-FX)", 0 }, { "Trim Volume", 0 },
};

struct Target { int fx = -1, param = -1; const char* builtIn = nullptr; int cmd = 0; };

std::string Chunk(TrackEnvelope* env)
{
    std::string c(1 << 16, '\0');
    for (;;)
    {
        if (!GetEnvelopeStateChunk(env, c.data(), (int)c.size(), false)) return {};
        if (std::strlen(c.c_str()) < c.size() - 1 || c.size() >= (1u << 26)) break;
        c.assign(c.size() * 4, '\0');   // tampon trop petit : on agrandit
    }
    c.resize(std::strlen(c.c_str()));
    return c;
}

// Champ n (0, 1...) de la ligne « TAG a b c » de l'enveloppe
void SetField(TrackEnvelope* env, const char* tag, int field, char value)
{
    std::string c = Chunk(env);
    const std::string key = std::string("\n") + tag + " ";
    size_t at = c.find(key);
    if (at == std::string::npos) return;
    size_t p = at + key.size();
    for (int f = 0; f < field; ++f)
    {
        p = c.find(' ', p);
        if (p == std::string::npos) return;
        ++p;
    }
    if (p >= c.size() || c[p] == value) return;
    c[p] = value;
    SetEnvelopeStateChunk(env, c.c_str(), false);
}

bool Visible(TrackEnvelope* env)
{
    const std::string c = Chunk(env);
    const size_t at = c.find("\nVIS ");
    return at != std::string::npos && c[at + 5] == '1';
}

// Visible dans sa propre lane (VIS 1 1) : VIS 1 0 = dessinée par-dessus le média, que nos vues ne montrent pas
bool InOwnLane(TrackEnvelope* env)
{
    const std::string c = Chunk(env);
    const size_t at = c.find("\nVIS ");
    return at != std::string::npos && c.size() > at + 7 && c[at + 5] == '1' && c[at + 7] == '1';
}

void ShowInLane(TrackEnvelope* env, bool on)
{
    SetField(env, "VIS", 0, on ? '1' : '0');
    if (on) { SetField(env, "VIS", 1, '1'); SetField(env, "ACT", 0, '1'); }
}

int CountPoints(TrackEnvelope* env) { return CountEnvelopePoints(env); }

// Action native sur cette piste seulement (sélection rétablie ensuite)
void RunOnTrack(MediaTrack* tr, int cmd)
{
    std::vector<MediaTrack*> sel;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (IsTrackSelected(GetTrack(nullptr, i))) sel.push_back(GetTrack(nullptr, i));
    SetOnlyTrackSelected(tr);
    Main_OnCommand(cmd, 0);
    SetTrackSelected(tr, false);
    for (MediaTrack* t : sel) SetTrackSelected(t, true);
}

TrackEnvelope* Find(MediaTrack* tr, const Target& t)
{
    if (t.builtIn) return GetTrackEnvelopeByName(tr, t.builtIn);
    return GetFXEnvelope(tr, t.fx, t.param, false);
}

// Affiche la cible dans une lane (en la créant si besoin)
void Show(MediaTrack* tr, const Target& t)
{
    TrackEnvelope* env = Find(tr, t);
    if (!env)
    {
        if (t.builtIn && t.cmd) { RunOnTrack(tr, t.cmd); env = GetTrackEnvelopeByName(tr, t.builtIn); }
        else if (!t.builtIn)    env = GetFXEnvelope(tr, t.fx, t.param, true);
    }
    if (env) ShowInLane(env, true);
}

void Finish(const char* undo)
{
    TrackList_AdjustWindows(false);
    UpdateArrange();
    Undo_EndBlock2(nullptr, undo, -1);
}

bool Matches(const char* text, const char* search)
{
    if (!search || !*search) return true;
    // tous les mots de la recherche, sans tenir compte de la casse
    std::string t(text);
    for (char& ch : t) ch = (char)std::tolower((unsigned char)ch);
    std::string s(search);
    for (char& ch : s) ch = (char)std::tolower((unsigned char)ch);
    size_t p = 0;
    while (p < s.size())
    {
        while (p < s.size() && s[p] == ' ') ++p;
        const size_t e = s.find(' ', p);
        const std::string w = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
        if (!w.empty() && t.find(w) == std::string::npos) return false;
        if (e == std::string::npos) break;
        p = e;
    }
    return true;
}
} // namespace

// =============================================================================================
void SetLaneHeight(TrackEnvelope* env, int height)
{
    std::string c = Chunk(env);
    if (c.empty()) return;
    const std::string line = "LANEHEIGHT " + std::to_string(height) + " 0";
    const size_t at = c.find("\nLANEHEIGHT ");
    if (at != std::string::npos)
    {
        const size_t end = c.find('\n', at + 1);
        c.replace(at + 1, (end == std::string::npos ? c.size() : end) - (at + 1), line);
    }
    else
    {
        const size_t nl = c.find('\n');
        if (nl == std::string::npos) return;
        c.insert(nl + 1, line + "\n");
    }
    SetEnvelopeStateChunk(env, c.c_str(), false);
}

void ToggleLanes(MediaTrack* tr, bool expanded)
{
    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
    Undo_BeginBlock2(nullptr);
    const int n = CountTrackEnvelopes(tr);
    if (expanded)
    {
        for (int i = 0; i < n; ++i)
        {
            TrackEnvelope* env = GetTrackEnvelope(tr, i);
            if (Visible(env)) ShowInLane(env, false);
        }
    }
    else
    {
        // Comme Cubase : les automations utilisées ; aucune -> le volume
        bool any = false;
        for (int i = 0; i < n; ++i)
        {
            TrackEnvelope* env = GetTrackEnvelope(tr, i);
            char act[8] = {};
            GetSetEnvelopeInfo_String(env, "ACTIVE", act, false);
            if (act[0] != '1' && CountPoints(env) <= 1) continue;
            ShowInLane(env, true);
            any = true;
        }
        if (!any) Show(tr, Target{ -1, -1, kBuiltIns[0].name, kBuiltIns[0].cmd });
    }
    Finish(expanded ? "rvfCubaseLayout: hide automation" : "rvfCubaseLayout: show automation");
}

bool IsShown(TrackEnvelope* env) { return env && Visible(env); }
bool IsShownInLane(TrackEnvelope* env) { return env && InOwnLane(env); }
void SetShown(TrackEnvelope* env, bool on) { if (env) ShowInLane(env, on); }

void HideLane(TrackEnvelope* env)
{
    deferred::Post([env] {
        if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
        Undo_BeginBlock2(nullptr);
        ShowInLane(env, false);
        Finish("rvfCubaseLayout: hide automation lane");
    });
}

bool AppendNext(MediaTrack* tr)
{
    for (const BuiltIn& b : kBuiltIns)
    {
        if (!b.cmd) continue;
        TrackEnvelope* env = GetTrackEnvelopeByName(tr, b.name);
        if (env && Visible(env)) continue;
        deferred::Post([tr, b] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            Undo_BeginBlock2(nullptr);
            Show(tr, Target{ -1, -1, b.name, b.cmd });
            Finish("rvfCubaseLayout: add automation lane");
        });
        return true;
    }
    return false;
}

bool ParameterMenu(MediaTrack* tr, TrackEnvelope* current, char* search, int searchSize)
{
    bool chosen = false;
    auto choose = [&](const Target& t)
    {
        deferred::Post([tr, current, t] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            Undo_BeginBlock2(nullptr);
            TrackEnvelope* target = Find(tr, t);
            if (target != current || !current)
            {
                if (current && ValidatePtr2(nullptr, current, "TrackEnvelope*")) ShowInLane(current, false);
                Show(tr, t);
            }
            Finish(current ? "rvfCubaseLayout: change automation parameter" : "rvfCubaseLayout: add automation lane");
        });
        chosen = true;
        ImGui::CloseCurrentPopup();
    };
    auto shown = [&](TrackEnvelope* env) { return env && Visible(env); };

    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(260.f * ImGui::GetFontSize() / 13.5f);
    ImGui::InputTextWithHint("##search", ICON_SEARCH "  Search parameter", search, (size_t)searchSize);
    ImGui::Separator();

    // Paramètres de la piste
    for (const BuiltIn& b : kBuiltIns)
    {
        TrackEnvelope* env = GetTrackEnvelopeByName(tr, b.name);
        if ((!env && !b.cmd) || !Matches(b.name, search)) continue;
        if (ImGui::MenuItem(b.name, nullptr, shown(env))) choose(Target{ -1, -1, b.name, b.cmd });
    }

    // Paramètres des plugins : un sous-menu par plugin, ou liste à plat pendant une recherche
    const int nfx = TrackFX_GetCount(tr);
    char fxName[256], pName[256], label[600];
    for (int fx = 0; fx < nfx; ++fx)
    {
        fxName[0] = 0;
        TrackFX_GetFXName(tr, fx, fxName, sizeof(fxName));
        const int np = TrackFX_GetNumParams(tr, fx);
        ImGui::PushID(fx);
        if (search && *search)
        {
            for (int p = 0; p < np; ++p)
            {
                pName[0] = 0;
                TrackFX_GetParamName(tr, fx, p, pName, sizeof(pName));
                std::snprintf(label, sizeof(label), "%s: %s", fxName, pName);
                if (!Matches(label, search)) continue;
                ImGui::PushID(p);
                if (ImGui::MenuItem(label, nullptr, shown(GetFXEnvelope(tr, fx, p, false)))) choose(Target{ fx, p });
                ImGui::PopID();
            }
        }
        else if (ImGui::BeginMenu(fxName))
        {
            for (int p = 0; p < np; ++p)
            {
                pName[0] = 0;
                TrackFX_GetParamName(tr, fx, p, pName, sizeof(pName));
                ImGui::PushID(p);
                if (ImGui::MenuItem(pName, nullptr, shown(GetFXEnvelope(tr, fx, p, false)))) choose(Target{ fx, p });
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::PopID();
    }
    return chosen;
}

} // namespace rvf::autom
