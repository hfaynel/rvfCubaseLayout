#include "views/DelayCompView.h"
#include "core/Deferred.h"
#include "core/ReaperApi.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }
double NowSec() { return GetTickCount() / 1000.0; }

constexpr ImU32 kBg      = IM_COL32(0x2B, 0x2C, 0x2E, 255);
constexpr ImU32 kText    = IM_COL32(0xE2, 0xE2, 0xE4, 255);
constexpr ImU32 kHint    = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kOrange  = IM_COL32(0xF0, 0x8A, 0x24, 255);   // contrainte active (comme le bouton de Cubase)
constexpr ImU32 kAmber   = IM_COL32(0xE8, 0xB3, 0x2E, 255);   // au-dessus du seuil
constexpr ImU32 kHardware= IM_COL32(0x59, 0xB9, 0xFF, 255);
constexpr ImU32 kAlert   = IM_COL32(0xFF, 0x5A, 0x4E, 255);   // insertion matérielle sur une piste anticipative

void FormatLatency(char* buf, size_t n, double ms, int samples)
{
    if (samples <= 0) std::snprintf(buf, n, "-");
    else if (ms >= 1000.0) std::snprintf(buf, n, "%.2f s  (%d smp)", ms / 1000.0, samples);
    else std::snprintf(buf, n, "%.1f ms  (%d smp)", ms, samples);
}

DelayCompView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

} // namespace

namespace dcompview {

void Toggle()
{
    if (!s_wnd)
    {
        auto v = std::make_unique<DelayCompView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) { s_wnd->Close(); return; }
    s_wnd->Open();
    if (HWND h = s_wnd->Hwnd()) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
    s_wnd->RenderNow();
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

} // namespace dcompview

void dcomp::OpenWindow() { if (!dcompview::IsOpen()) dcompview::Toggle(); }

bool DelayCompView::NeedsRender()
{
    return NowSec() - m_lastScan > 0.5;   // latences et états relus deux fois par seconde
}

void DelayCompView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { RequestClose(); return; }

    if (NowSec() - m_lastScan > 0.5 || m_lastScan < 0.0)
    {
        m_list = dcomp::Scan();
        std::stable_sort(m_list.begin(), m_list.end(), [](const dcomp::FxInfo& a, const dcomp::FxInfo& b) { return a.pdcSamples > b.pdcSamples; });
        m_lastScan = NowSec();
    }
    if (!m_editing) m_threshold = (float)dcomp::ThresholdMs();
    const bool active = dcomp::IsActive();
    const float limit = m_threshold;

    // --- Interrupteur, seuil, filtre --------------------------------------------------------------
    const float bh = std::floor(30.f * s);
    {
        const char* label = active ? "Constrain Delay Compensation: ON" : "Constrain Delay Compensation: OFF";
        const float bw = ImGui::CalcTextSize(label).x + 40.f * s;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("##cdc", ImVec2(bw, bh));
        const bool hov = ImGui::IsItemHovered();
        const ImU32 bg = active ? kOrange : (hov ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x3A, 0x3B, 0x3E, 255));
        DL()->AddRectFilled(p, ImVec2(p.x + bw, p.y + bh), bg, 4.f * s);
        const ImU32 fg = active ? IM_COL32(0x16, 0x16, 0x18, 255) : kText;
        const ImVec2 ts = ImGui::CalcTextSize(label);
        ImGui::PushFont(theme::Bold());
        DL()->AddText(ImVec2(std::floor(p.x + (bw - ts.x) * 0.5f), std::floor(p.y + (bh - ts.y) * 0.5f)), fg, label);
        ImGui::PopFont();
        if (hov)
            ImGui::SetTooltip(active ? "Click: re-enable the plugins bypassed by the constraint"
                                     : "Click: bypass the plugins whose latency is above the threshold\n"
                                       "(hardware inserts stay active), to play and record without delay");
        if (clicked) deferred::Post([on = !active] { dcomp::SetActive(on); });
    }
    ImGui::SameLine(0.f, 16.f * s);
    {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (bh - ImGui::GetFrameHeight()) * 0.5f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Threshold");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.f * s);
        ImGui::DragFloat("##thr", &m_threshold, 0.5f, 1.f, 5000.f, "%.0f ms", ImGuiSliderFlags_AlwaysClamp);
        m_editing = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) dcomp::SetThresholdMs(m_threshold);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Plugins with a latency above this value are bypassed by the constraint\nDrag, or Ctrl+click to type");
        ImGui::SameLine(0.f, 16.f * s);
        ImGui::Checkbox("Show all plugins", &m_showAll);
    }

    // --- Résumé -----------------------------------------------------------------------------------
    int withLatency = 0, above = 0, constrained = 0;
    const dcomp::FxInfo* worst = nullptr;
    for (const dcomp::FxInfo& f : m_list)
    {
        if (f.pdcSamples > 0) ++withLatency;
        if (f.constrained) ++constrained;
        else if (f.enabled && !f.hardware && f.pdcMs > limit) ++above;
        if (f.enabled && f.pdcSamples > 0 && (!worst || f.pdcSamples > worst->pdcSamples)) worst = &f;
    }
    ImGui::Dummy(ImVec2(0.f, 4.f * s));
    char line[400];
    std::snprintf(line, sizeof(line), "%d plugins, %d with latency", (int)m_list.size(), withLatency);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHint), "%s", line);
    if (worst)
    {
        char lat[64];
        FormatLatency(lat, sizeof(lat), worst->pdcMs, worst->pdcSamples);
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHint), "-  highest active: %s (%s) %s", worst->name.c_str(), worst->track.c_str(), lat);
    }
    if (active) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kOrange), "%d plugin(s) bypassed by the constraint - turn it off before rendering", constrained);
    else if (above > 0) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAmber), "%d plugin(s) above the threshold", above);
    else ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHint), "No active plugin above the threshold");
    // Insertion matérielle sur une piste en calcul anticipatif : REAPER compense toute l'avance de la
    // piste (latence énorme, démarrage lent). Correction : la piste en temps réel seulement.
    std::vector<MediaTrack*> risky;
    std::string riskyNames;
    for (const dcomp::FxInfo& f : m_list)
        if (f.hardware && f.enabled && !trk::PreventsAnticipative(f.tr) && std::find(risky.begin(), risky.end(), f.tr) == risky.end())
        {
            risky.push_back(f.tr);
            if (!riskyNames.empty()) riskyNames += ", ";
            riskyNames += f.track + " (" + f.name + ")";
        }
    if (!risky.empty())
    {
        ImGui::Dummy(ImVec2(0.f, 2.f * s));
        const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::PushTextWrapPos(rightX - 230.f * s);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAlert), "Hardware insert on a track with anticipative FX: %s." "\n"
                           "REAPER adds the track's whole render-ahead to its latency: long start delay and glitches.", riskyNames.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), rightX - 220.f * s));
        if (ImGui::Button("Fix: real-time FX only", ImVec2(220.f * s, 0.f)))
            deferred::Post([risky] {
                Undo_BeginBlock2(nullptr);
                for (MediaTrack* t : risky)
                    if (ValidatePtr2(nullptr, t, "MediaTrack*") || t == GetMasterTrack(nullptr)) trk::SetPreventAnticipative(t, true);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: prevent anticipative FX (hardware inserts)", -1);
            });
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Turn on \"Prevent Anticipative FX\" on these tracks\n(also in the track right-click menu and the MixConsole)");
    }
    ImGui::Dummy(ImVec2(0.f, 4.f * s));

    // --- Tableau ------------------------------------------------------------------------------------
    const ImGuiTableFlags tf = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV
                             | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, IM_COL32(0x3A, 0x3B, 0x3E, 255));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, IM_COL32(255, 255, 255, 6));
    if (ImGui::BeginTable("##fx", 4, tf, ImVec2(0.f, ImGui::GetContentRegionAvail().y)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Track", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Plugin", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Latency", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableHeadersRow();
        int row = 0;
        for (const dcomp::FxInfo& f : m_list)
        {
            if (!m_showAll && f.pdcSamples <= 0) continue;
            ImGui::PushID(row++);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // Ligne entière cliquable : ouvre l'interface du plugin
            if (ImGui::Selectable(f.track.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
                deferred::Post([tr = f.tr, fx = f.fx] {
                    if (ValidatePtr2(nullptr, tr, "MediaTrack*") && fx < TrackFX_GetCount(tr)) TrackFX_Show(tr, fx, 3);
                });
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: open the plugin");
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(f.name.c_str());
            ImGui::TableSetColumnIndex(2);
            char lat[64];
            FormatLatency(lat, sizeof(lat), f.pdcMs, f.pdcSamples);
            const bool over = !f.hardware && f.pdcMs > limit;
            // Orange : compte dans la compensation (actif au-dessus du seuil) ; gris : bypassé, n'en fait plus partie
            const ImU32 latCol = !f.enabled ? kHint : over ? kAmber : (f.pdcSamples > 0 ? kText : kHint);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(latCol), "%s", lat);
            ImGui::TableSetColumnIndex(3);
            if (f.constrained)    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kOrange), "Constrained (bypassed)");
            else if (f.hardware && f.enabled && !trk::PreventsAnticipative(f.tr))
                                  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAlert), "Hardware insert - anticipative track!");
            else if (f.hardware)  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHardware), "Hardware insert (always compensated)");
            else if (!f.enabled)  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHint), "Bypassed");
            else if (over)        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAmber), active ? "Active (above threshold)" : "Active - above threshold");
            else                  ImGui::TextUnformatted("Active");
            ImGui::PopID();
        }
        if (row == 0)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kHint), "No plugin with latency in this project");
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor(3);
}

} // namespace rvf
