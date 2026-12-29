#include "views/SettingsView.h"
#include "core/ReaperApi.h"
#include "core/Settings.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "platform/DockWindow.h"
#include "imgui.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace rvf {

using namespace rvf::theme;

void SettingsView::Draw(float /*scale*/)
{
    const float s = ui::S();
    bool changed = false;
    const float resetW = ImGui::CalcTextSize("Reset").x + 12.f * s;

    ImGui::TextDisabled("Changes apply to all rvfCubaseLayout windows and are saved.");
    ImGui::Spacing();

    // --- Interface ---------------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Interface", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const float w = ImGui::GetContentRegionAvail().x - resetW - 8.f * s;
        // Tailles appliquées au relâchement du curseur : chaque changement recharge et recompile les
        // polices de toutes les fenêtres (à chaque cran, le glisser saccadait)
        static float uiEdit = -1.f, mixEdit = -1.f;
        float ui = uiEdit >= 0.f ? uiEdit : settings::UiScale();
        ImGui::SetNextItemWidth(w * 0.55f);
        if (ImGui::SliderFloat("UI size", &ui, 0.75f, 2.f, "%.2fx")) uiEdit = ui;
        if (ImGui::IsItemDeactivatedAfterEdit()) { settings::SetUiScale(ui); uiEdit = -1.f; }
        else if (!ImGui::IsItemActive()) uiEdit = -1.f;
        ImGui::SameLine(w + 8.f * s);
        if (ImGui::Button("Reset##ui", ImVec2(resetW, 0.f))) { settings::SetUiScale(1.f); }
        float ms = mixEdit >= 0.f ? mixEdit : settings::MixScale();
        ImGui::SetNextItemWidth(w * 0.55f);
        if (ImGui::SliderFloat("Mixer size", &ms, 0.5f, 1.5f, "%.2fx")) mixEdit = ms;
        if (ImGui::IsItemDeactivatedAfterEdit()) { settings::SetMixScale(ms); mixEdit = -1.f; }
        else if (!ImGui::IsItemActive()) mixEdit = -1.f;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("MixConsole only (texts, icons, faders), on top of UI size");
        ImGui::SameLine(w + 8.f * s);
        if (ImGui::Button("Reset##mix", ImVec2(resetW, 0.f))) settings::SetMixScale(0.75f);
        int wave = settings::WaveformOutline() ? 1 : 0;
        ImGui::SetNextItemWidth(w * 0.55f);
        if (ImGui::Combo("Waveforms", &wave, "Filled (dark)\0Track color + outline\0")) settings::SetWaveformOutline(wave == 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How audio waveforms are drawn in the project window");

        bool dbl = settings::DoubleClickEdits();
        if (ImGui::Checkbox("Double-click an item to open the rvf Editor", &dbl)) settings::SetDoubleClickEdits(dbl);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("While Tracks + Timeline is open. REAPER's own double-click comes back when it is closed.\n"
                              "An action you assigned yourself in Preferences > Mouse Modifiers is kept.");

        for (MetricSetting& m : MetricSettings())
        {
            ImGui::PushID(m.key);
            ImGui::SetNextItemWidth(w * 0.55f);
            if (ImGui::SliderFloat(m.label, m.value, m.min, m.max, "%.0f px")) { Touch(); m_dirty = true; }
            ImGui::SameLine(w + 8.f * s);
            ImGui::BeginDisabled(*m.value == m.def);
            if (ImGui::Button("Reset", ImVec2(resetW, 0.f))) { *m.value = m.def; Touch(); changed = true; }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }

    // --- Tailles des icônes rvf, appliquées en direct --------------------------------------------
    if (ImGui::CollapsingHeader("Icons", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const float iw = ImGui::GetContentRegionAvail().x - resetW - 8.f * s;
        float ik = IconScale() * 100.f;
        ImGui::SetNextItemWidth(iw * 0.55f);
        if (ImGui::SliderFloat("Icon size", &ik, 70.f, 130.f, "%.0f %%")) SetIconScale(ik / 100.f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Size of every icon");
        ImGui::SameLine(iw + 8.f * s);
        ImGui::BeginDisabled(IconScale() == 1.f);
        if (ImGui::Button("Reset##iconsize", ImVec2(resetW, 0.f))) SetIconScale(1.f);
        ImGui::EndDisabled();
        float lk = LetterScale() * 100.f;
        ImGui::SetNextItemWidth(iw * 0.55f);
        if (ImGui::SliderFloat("Button letters", &lk, 50.f, 130.f, "%.0f %%")) SetLetterScale(lk / 100.f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Size of the M, S, R, W and e letters on the buttons");
        ImGui::SameLine(iw + 8.f * s);
        ImGui::BeginDisabled(LetterScale() == kDefaultLetterScale);
        if (ImGui::Button("Reset##letters", ImVec2(resetW, 0.f))) SetLetterScale(kDefaultLetterScale);
        ImGui::EndDisabled();
    }

    // --- Couleurs, par groupe ----------------------------------------------------------------
    std::vector<const char*> groups;
    for (const ColorSetting& c : ColorSettings())
    {
        bool known = false;
        for (const char* g : groups) if (!std::strcmp(g, c.group)) known = true;
        if (!known) groups.push_back(c.group);
    }
    for (const char* g : groups)
    {
        if (!ImGui::CollapsingHeader(g)) continue;
        const float w = ImGui::GetContentRegionAvail().x - resetW - 8.f * s;
        for (ColorSetting& c : ColorSettings())
        {
            if (std::strcmp(c.group, g)) continue;
            ImGui::PushID(c.key);
            ImVec4 f = ImGui::ColorConvertU32ToFloat4(*c.value);
            if (ImGui::ColorEdit4(c.label, &f.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_DisplayHex |
                                                 ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf))
            {
                *c.value = ImGui::ColorConvertFloat4ToU32(f);
                Touch();
                m_dirty = true;
            }
            ImGui::SameLine(w + 8.f * s);
            ImGui::BeginDisabled(*c.value == c.def);
            if (ImGui::Button("Reset", ImVec2(resetW, 0.f))) { *c.value = c.def; Touch(); changed = true; }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }

    // Vu-mètres : zones et couleurs (aussi par clic droit sur n'importe quel vu-mètre)
    if (ImGui::CollapsingHeader("Meters"))
        ui::MeterColorEditor();

    // Coût du dessin de chaque fenêtre (depuis l'ouverture ou le dernier Reset) : pour repérer une
    // fenêtre qui charge l'interface. CPU = part d'un cœur passée à la dessiner.
    if (ImGui::CollapsingHeader("Performance"))
    {
        if (ImGui::BeginTable("##perf", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Window");
            ImGui::TableSetupColumn("Frames/s");
            ImGui::TableSetupColumn("Avg ms");
            ImGui::TableSetupColumn("Max ms");
            ImGui::TableSetupColumn("CPU %");
            ImGui::TableHeadersRow();
            const DWORD now = GetTickCount();
            for (DockWindow* w : DockWindow::All())
            {
                if (!w->IsOpen()) continue;
                const DockWindow::Stats& st = w->GetStats();
                const double secs = st.since ? std::max(0.001, (now - st.since) / 1000.0) : 0.001;
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(w->GetView().Title());
                ImGui::TableNextColumn(); ImGui::Text("%.1f", st.frames / secs);
                ImGui::TableNextColumn(); ImGui::Text("%.2f", st.frames ? st.totalMs / st.frames : 0.0);
                ImGui::TableNextColumn(); ImGui::Text("%.2f", st.maxMs);
                ImGui::TableNextColumn(); ImGui::Text("%.1f", st.totalMs / secs / 10.0);
            }
            ImGui::EndTable();
        }
        if (ImGui::Button("Reset##perf"))
            for (DockWindow* w : DockWindow::All()) w->ResetStats();
        ImGui::SameLine();
        ImGui::TextDisabled("Drawing time of each window since it opened or since Reset");
    }
    if (ImGui::CollapsingHeader("About"))
    {
        ImGui::Text("rvfCubaseLayout (built %s)", __DATE__);
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button(ICON_REFRESH_CW "  Reset all to defaults"))
    {
        for (ColorSetting& c : ColorSettings()) *c.value = c.def;
        for (MetricSetting& m : MetricSettings()) *m.value = m.def;
        MeterStops() = DefaultMeterStops();
        Touch();
        changed = true;
    }

    // Sauvegarde : tout de suite pour un bouton, au relâchement pour un glisser (pas à chaque pixel)
    if (changed) SaveSettings();
    else if (m_dirty && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        SaveSettings();
        m_dirty = false;
    }
}

} // namespace rvf
