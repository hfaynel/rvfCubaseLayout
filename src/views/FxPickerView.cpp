#include "views/FxPickerView.h"
#include "core/AudioIO.h"
#include "core/FxSlots.h"
#include "core/MsRack.h"
#include "core/Deferred.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>

namespace rvf {

using namespace rvf::theme;

namespace fxpicker {
namespace {
FxPickerView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;
}

namespace {
void OpenAt(MediaTrack* tr, int slot, int replaceFx, const std::string& rackGuid, int lane);
}

void Open(MediaTrack* tr, int slot, int replaceFx)
{
    OpenAt(tr, slot, replaceFx, {}, -1);
}

void OpenLane(MediaTrack* tr, const std::string& rackGuid, int lane)
{
    OpenAt(tr, 0, -1, rackGuid, lane);
}

namespace {
void OpenAt(MediaTrack* tr, int slot, int replaceFx, const std::string& rackGuid, int lane)
{
    if (!s_wnd)
    {
        auto v = std::make_unique<FxPickerView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) s_wnd->Close(false);   // rouverte à la souris pour ce slot

    // Près de la souris, dans l'écran où elle se trouve
    POINT pt{};
    GetCursorPos(&pt);
    const int w = 470, h = 780;   // à 100 % ; ajusté au DPI par la fenêtre
    RECT rc{ pt.x - 40, pt.y - 20, pt.x - 40 + w, pt.y - 20 + h };
#ifdef _WIN32
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfo(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))
    {
        const RECT& wa = mi.rcWork;
        if (rc.right > wa.right)   OffsetRect(&rc, wa.right - rc.right, 0);
        if (rc.bottom > wa.bottom) OffsetRect(&rc, 0, wa.bottom - rc.bottom);
        if (rc.left < wa.left)     OffsetRect(&rc, wa.left - rc.left, 0);
        if (rc.top < wa.top)       OffsetRect(&rc, 0, wa.top - rc.top);
    }
#endif
    s_view->Setup(tr, slot, replaceFx, rc, rackGuid, lane);
    s_wnd->Open();
}
} // namespace

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}
} // namespace fxpicker

// Filtres : « f0 f1 f2 k0 k1 catégorie » (ExtState persistant)
FxPickerView::FxPickerView()
{
    const char* v = GetExtState("rvfStudio", "picker_filters");
    // « VST3 CLAP JS Effects Instruments catégorie [VST] » (VST ajouté ensuite : absent = allumé)
    int f[6] = { 1, 1, 1, 1, 1, 1 }, cat = -1;
    if (v && *v && std::sscanf(v, "%d %d %d %d %d %d %d", &f[0], &f[1], &f[2], &f[3], &f[4], &cat, &f[5]) >= 6)
    {
        for (int i = 0; i < 3; ++i) m_format[i] = f[i] != 0;
        m_format[3] = f[5] != 0;
        for (int i = 0; i < 2; ++i) m_kind[i] = f[3 + i] != 0;
        int n = 0;
        slots::Categories(&n);
        m_category = cat >= 0 && cat < n ? cat : -1;
        if (!m_format[0] && !m_format[1] && !m_format[2] && !m_format[3]) m_format[0] = m_format[1] = m_format[2] = m_format[3] = true;
        if (!m_kind[0] && !m_kind[1]) m_kind[0] = m_kind[1] = true;
    }
}

void FxPickerView::SaveFilters() const
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d", (int)m_format[0], (int)m_format[1], (int)m_format[2],
                  (int)m_kind[0], (int)m_kind[1], m_category, (int)m_format[3]);
    SetExtState("rvfStudio", "picker_filters", buf, true);
}

void FxPickerView::Setup(MediaTrack* tr, int slot, int replaceFx, RECT rect, const std::string& rackGuid, int lane)
{
    m_track = tr;
    m_rackGuid = rackGuid;
    m_lane = lane;
    m_slot = slot;
    m_replaceFx = replaceFx;
    m_rect = rect;
    m_filter[0] = 0;
    m_selected = 0;
    m_focus = true;
    m_cacheKey.clear();
}

void FxPickerView::Draw(float)
{
    const float s = ui::S();
    MediaTrack* const tr = m_track;
    if (!tr || !ValidatePtr2(nullptr, tr, "MediaTrack*")) { RequestClose(); return; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { RequestClose(); return; }   // fermer sans rien faire

    // Titre + croix de fermeture
    {
        const float w = ImGui::GetContentRegionAvail().x;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushFont(Bold());
        if (m_replaceFx >= 0)
        {
            char cur[256] = {};
            TrackFX_GetFXName(tr, m_replaceFx, cur, sizeof(cur));
            ImGui::Text(ICON_REFRESH_CW "  Slot %d  -  replace %s", m_slot, cur);
        }
        else if (m_lane >= 0) ImGui::Text(ICON_PLUS "  M/S Inserts  -  add to %s", m_lane == 0 ? "Mid" : "Side");
        else ImGui::Text(ICON_PLUS "  Slot %d  -  add insert", m_slot);
        ImGui::PopFont();
        const float bs = 20.f * s;
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - bs, p.y - 2.f * s));
        if (ImGui::InvisibleButton("##close", ImVec2(bs, bs))) { RequestClose(); return; }
        const bool hov = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 c(p.x + w - bs * 0.5f, p.y - 2.f * s + bs * 0.5f);
        if (hov) dl->AddRectFilled(ImVec2(c.x - bs * 0.5f, c.y - bs * 0.5f), ImVec2(c.x + bs * 0.5f, c.y + bs * 0.5f), col::Solo, 3.f * s);
        const float a = 4.5f * s;
        const ImU32 xc = hov ? col::TextDark : col::Text;
        dl->AddLine(ImVec2(c.x - a, c.y - a), ImVec2(c.x + a, c.y + a), xc, 1.6f * s);
        dl->AddLine(ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y - a), xc, 1.6f * s);
        if (hov) ImGui::SetTooltip("Close (Esc)");
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + ImGui::GetTextLineHeightWithSpacing() + 2.f * s));
    }

    if (m_focus) { ImGui::SetKeyboardFocusHere(); m_focus = false; }
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool enter = ImGui::InputTextWithHint("##q", ICON_SEARCH "  Search plug-ins (several words allowed)",
                                                m_filter, sizeof(m_filter),
                                                ImGuiInputTextFlags_EnterReturnsTrue);

    // Filtres : allumé = affiché. Deux groupes cumulés (ET) : format (VST3 / CLAP / JS) et nature
    // (Effects / Instruments), plus le type d'effet. Clic = allumer / éteindre (un groupe garde au
    // moins un bouton allumé), Ctrl+clic = celui-ci seulement. VST = VST2 sans version VST3 / CLAP.
    static const char* kFormats[] = { "VST3", "CLAP", "JS", "VST" };
    static const char* kKinds[]   = { "Effects", "Instruments" };
    auto chip = [&](const char* label, bool on) {
        // Couleur fixe au survol et à l'appui : seul le clic (allumé / éteint) la change
        const ImVec4 bg = on ? ImGui::ColorConvertU32ToFloat4(col::Accent) : ImGui::GetStyleColorVec4(ImGuiCol_Button);
        ImGui::PushStyleColor(ImGuiCol_Button, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? ImGui::ColorConvertU32ToFloat4(col::TextDark) : ImGui::GetStyleColorVec4(ImGuiCol_Text));
        const bool c = ImGui::Button(label, ImVec2(0.f, ImGui::GetFrameHeight()));   // même hauteur que la liste Type
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: show / hide   Ctrl+click: only this one");
        return c;
    };
    auto group = [&](const char* const* labels, bool* on, int n) {
        for (int i = 0; i < n; ++i)
        {
            if (i) ImGui::SameLine(0.f, 3.f * s);
            if (!chip(labels[i], on[i])) continue;
            if (ImGui::GetIO().KeyCtrl) { for (int k = 0; k < n; ++k) on[k] = k == i; }
            else
            {
                on[i] = !on[i];
                bool any = false;
                for (int k = 0; k < n; ++k) any |= on[k];
                if (!any) on[i] = true;   // jamais tout éteint (la liste serait vide)
            }
            m_selected = 0;
            SaveFilters();
        }
    };
    group(kFormats, m_format, 4);
    ImGui::SameLine(0.f, 10.f * s);
    group(kKinds, m_kind, 2);
    ImGui::SameLine(0.f, 10.f * s);
    int catCount = 0;
    const char* const* cats = slots::Categories(&catCount);
    ImGui::SetNextItemWidth(std::max(60.f * s, ImGui::GetContentRegionAvail().x));
    if (ImGui::BeginCombo("##fxcat", m_category < 0 ? "All types" : cats[m_category]))
    {
        if (ImGui::Selectable("All types", m_category < 0)) { m_category = -1; m_selected = 0; SaveFilters(); }
        for (int c = 0; c < catCount; ++c)
            if (ImGui::Selectable(cats[c], m_category == c)) { m_category = c; m_selected = 0; SaveFilters(); }
        ImGui::EndCombo();
    }

    const auto& all = slots::Installed();
    const std::string key = std::string(m_filter) + "|" + std::to_string(m_format[0]) + std::to_string(m_format[1]) +
                            std::to_string(m_format[2]) + std::to_string(m_format[3]) + std::to_string(m_kind[0]) + std::to_string(m_kind[1]) + "|" +
                            std::to_string(m_category) + "|" + std::to_string(all.size());
    if (key != m_cacheKey)
    {
        m_cacheKey = key;
        m_results.clear();
        std::vector<std::string> tokens;
        {
            std::string q = m_filter, tok;
            for (char& c : q) c = (char)std::tolower((unsigned char)c);
            for (char c : q + " ")
                if (c == ' ') { if (!tok.empty()) tokens.push_back(tok); tok.clear(); }
                else tok += c;
        }
        for (int i = 0; i < (int)all.size(); ++i)
        {
            const auto& f = all[i];
            {
                const bool vst3 = f.type == "VST3" || f.type == "VST3i";
                const bool clap = f.type == "CLAP" || f.type == "CLAPi";
                const bool js   = f.type == "JS";
                const bool vst2 = f.type == "VST" || f.type == "VSTi";
                if (!((m_format[0] && vst3) || (m_format[1] && clap) || (m_format[2] && js) || (m_format[3] && vst2))) continue;
            }
            if (!(f.instrument ? m_kind[1] : m_kind[0])) continue;
            if (m_category >= 0 && !(f.categories & (1u << m_category))) continue;
            bool ok = true;
            for (const auto& t : tokens) if (all[i].lower.find(t) == std::string::npos) { ok = false; break; }
            if (ok) m_results.push_back(i);
        }
        m_selected = 0;
    }

    // External Effects (Audio Connections) : appareils analogiques, insérés avec ReaInsert, comme Cubase
    if (m_kind[0] && m_category < 0)
    {
        std::string q = m_filter;
        for (char& c : q) c = (char)std::tolower((unsigned char)c);
        std::vector<std::string> words;
        {
            std::string tok;
            for (const char c : q + " ")
                if (c == ' ') { if (!tok.empty()) words.push_back(tok); tok.clear(); }
                else tok += c;
        }
        const std::vector<audioio::ExtFx>& ext = audioio::Effects();
        bool header = false;
        for (size_t k = 0; k < ext.size(); ++k)
        {
            std::string low = ext[k].name + " external";
            for (char& c : low) c = (char)std::tolower((unsigned char)c);
            bool ok = true;
            for (const auto& w : words) if (low.find(w) == std::string::npos) { ok = false; break; }
            if (!ok) continue;
            if (!header) { ImGui::TextDisabled("External Effects"); header = true; }
            ImGui::PushID((int)k);
            const float rowRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(ext[k].name.c_str(), false, audioio::Connected(ext[k]) ? 0 : ImGuiSelectableFlags_Disabled))
            {
                // Après la frame (le projet ne change pas pendant le dessin)
                deferred::Post([tr, fx = ext[k], slot = m_slot, replace = m_replaceFx] {
                    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                    const int idx = audioio::InsertExternalEffect(tr, fx, slot, replace);
                    if (idx >= 0) TrackFX_Show(tr, idx, 3);
                    else Log("rvfCubaseLayout: could not insert ReaInsert for \"%s\"\n", fx.name.c_str());
                });
                ImGui::PopID();
                RequestClose();
                return;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hardware insert (ReaInsert): send, return and delay from Audio Connections");
            const char* tag = "External";
            ImGui::SameLine(rowRight - ImGui::CalcTextSize(tag).x);
            ImGui::TextDisabled("%s", tag);
            ImGui::PopID();
        }
        if (header) ImGui::Separator();
    }

    // M/S Inserts (traitement Mid / Side dans un container REAPER) : seulement pour un slot libre
    if (m_lane < 0 && m_replaceFx < 0 && m_kind[0] && m_category < 0)
    {
        std::string q = m_filter;
        for (char& c : q) c = (char)std::tolower((unsigned char)c);
        bool ok = true;
        std::string tok;
        for (const char c : q + " ")
            if (c != ' ') tok += c;
            else if (!tok.empty()) { ok &= std::string("m/s rack mid side ms").find(tok) != std::string::npos; tok.clear(); }
        if (ok)
        {
            ImGui::TextDisabled("Racks");
            const float rowRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable("M/S Inserts##msrack"))
            {
                deferred::Post([tr, slot = m_slot] {
                    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                    if (msrack::Insert(tr, slot) < 0) Log("rvfCubaseLayout: could not insert the M/S Inserts\n");
                });
                RequestClose();
                return;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Mid / Side processing: encoder, a Mid chain, a Side chain, decoder\n(REAPER container with the stock JS Mid/Side Encoder and Decoder)");
            const char* tag = "Container";
            ImGui::SameLine(rowRight - ImGui::CalcTextSize(tag).x);
            ImGui::TextDisabled("%s", tag);
            ImGui::Separator();
        }
    }

    const int n = (int)m_results.size();
    bool scrollToSel = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) { m_selected = std::min(m_selected + 1, n - 1); scrollToSel = true; }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))   { m_selected = std::max(m_selected - 1, 0);     scrollToSel = true; }
    int chosen = (enter && n > 0) ? m_results[std::clamp(m_selected, 0, n - 1)] : -1;

    ImGui::BeginChild("##results", ImVec2(0, std::max(60.f * s, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 2.f * s)), ImGuiChildFlags_Borders);
    ImGuiListClipper clipper;
    clipper.Begin(n);
    if (scrollToSel) clipper.IncludeItemByIndex(m_selected);
    while (clipper.Step())
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r)
        {
            const auto& fx = all[m_results[r]];
            ImGui::PushID(r);
            const float rowRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(fx.label.c_str(), r == m_selected)) chosen = m_results[r];
            if (r == m_selected && scrollToSel) ImGui::SetScrollHereY();
            if (!fx.type.empty())
            {
                const float tw = ImGui::CalcTextSize(fx.type.c_str()).x;
                ImGui::SameLine(rowRight - tw);
                ImGui::TextDisabled("%s", fx.type.c_str());
            }
            ImGui::PopID();
        }
    ImGui::EndChild();

    const float footRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::TextDisabled("%d plug-in(s)", n);
    const char* refresh = ICON_REFRESH_CW "  Refresh list";
    ImGui::SameLine(footRight - ImGui::CalcTextSize(refresh).x - ImGui::GetStyle().FramePadding.x * 2.f);
    if (ImGui::SmallButton(refresh)) { slots::Installed(true); m_cacheKey.clear(); }

    if (chosen >= 0)
    {
        const auto& fx = all[chosen];
        if (m_lane >= 0)
        {
            // Voie d'un M/S Inserts : après la frame (le projet ne change pas pendant le dessin)
            deferred::Post([tr, guid = m_rackGuid, lane = m_lane, name = fx.name, ident = fx.ident] {
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                const int a = msrack::AddToLane(tr, guid, lane, name.c_str(), ident.c_str());
                if (a >= 0) TrackFX_Show(tr, a, 3);
                else Log("rvfCubaseLayout: could not add \"%s\" to the M/S Inserts\n", name.c_str());
            });
            RequestClose();
            return;
        }
        // Après la frame : un plugin qui ouvre une boîte modale à son chargement (licence, démo) faisait
        // tourner une boucle de messages au milieu du dessin, et le sélecteur pouvait être détruit pendant
        // son propre rendu
        deferred::Post([tr, replace = m_replaceFx, slot = m_slot, name = fx.name, ident = fx.ident] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            const int idx = replace >= 0 ? slots::Replace(tr, replace, name.c_str(), ident.c_str())
                                         : slots::InsertAtSlot(tr, name.c_str(), ident.c_str(), slot);
            if (idx >= 0) TrackFX_Show(tr, idx, 3);   // comme Cubase : l'interface s'ouvre à l'insertion
            else Log("rvfCubaseLayout: could not load \"%s\"\n", name.c_str());
        });
        RequestClose();
    }
}

} // namespace rvf
