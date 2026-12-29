#include "views/LeftZoneView.h"
#include "core/SideChain.h"
#include "core/VariAudio.h"
#include "views/LowerZone.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rvf {

using namespace rvf::theme;

LeftZoneView::LeftZoneView()
{
    if (const char* v = GetExtState("rvfStudio", "lz_panes"); v && *v)
    {
        const int m = std::atoi(v);
        for (int i = 0; i < PaneCount; ++i) m_show[i] = ((m >> i) & 1) != 0;
        if (!ShownCount()) m_show[Channel] = m_show[Inspector] = true;
    }
    if (const char* w = GetExtState("rvfStudio", "lz_channel_w"); w && *w)
        m_channelWidth = std::clamp((float)std::atof(w), 80.f, 400.f);
    if (const char* t = GetExtState("rvfStudio", "lz_tab"); t && *t) m_tab = std::atoi(t) == 1 ? 1 : 0;
}

// Onglets en haut de l'Inspector, comme Cubase : actif plus clair, relié au contenu
void LeftZoneView::Tabs()
{
    static const char* labels[2] = { "Inspector", "Visibility" };
    if (ui::Tabs("##lztabs", labels, 2, &m_tab)) SetExtState("rvfStudio", "lz_tab", m_tab ? "1" : "0", true);
}

void LeftZoneView::Save()
{
    char buf[32];
    int m = 0;
    for (int i = 0; i < PaneCount; ++i) if (m_show[i]) m |= 1 << i;
    std::snprintf(buf, sizeof(buf), "%d", m);
    SetExtState("rvfStudio", "lz_panes", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f", m_channelWidth);
    SetExtState("rvfStudio", "lz_channel_w", buf, true);
}

void LeftZoneView::SetShown(Pane p, bool v)
{
    m_show[p] = v;
    Save();
}

bool LeftZoneView::NeedsRender()
{
    lowerzone::InspectorItem();   // éditeur fermé / masqué entre-temps : l'Inspector revient à la piste
    const unsigned g = lowerzone::InspectorGeneration();
    bool changed = g != m_inspGen;
    m_inspGen = g;
    if (const int r = sidechain::RoutingStamp(); r != m_routing) { m_routing = r; changed = true; }   // bouton side-chain des inserts
    // Section VariAudio : analyse en cours, sélection des segments dans l'éditeur
    uint64_t vs = 0;
    if (MediaItem* it = lowerzone::InspectorItem())
        if (MediaItem_Take* tk = GetActiveTake(it); tk && !TakeIsMIDI(tk) &&
            lowerzone::OpenModule(lowerzone::ItemKind::Audio) == lowerzone::Module::VariAudio)
            vs = vari::Signature(tk);
    if (vs != m_variSig) { m_variSig = vs; changed = true; }
    return changed;
}

bool LeftZoneView::IsAnimating() const
{
    return m_show[Channel] && m_channel.IsAnimating();
}

// Séparateur vertical déplaçable ; width en px à 100 %. Renvoie true au relâchement.
bool LeftZoneView::Splitter(const char* id, float* width, float sign, float height)
{
    const float s = ui::S();
    const float w = 6.f * s;
    ImGui::SameLine(0.f, 0.f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(w, height));
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (act && ImGui::GetIO().MouseDelta.x != 0.f) *width += sign * ImGui::GetIO().MouseDelta.x / s;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + w * 0.5f, p.y + 4.f * s), ImVec2(p.x + w * 0.5f, p.y + height - 4.f * s),
                                        act ? col::Accent : (hov ? col::TextDim : col::Border), 1.f * s);
    ImGui::SameLine(0.f, 0.f);
    return ImGui::IsItemDeactivated();
}

void LeftZoneView::Draw(float)
{
    const float s = ui::S();
    MediaTrack* tr = trk::Current();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImGuiWindowFlags paneFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(col::WindowBg));

    // Channel : largeur réglable ; l'Inspector prend le reste (ou tout, s'il est seul)
    const bool showC = m_show[Channel], showI = m_show[Inspector];
    const float cw = showI ? std::clamp(m_channelWidth * s, 80.f * s, std::max(80.f * s, avail.x - 140.f * s)) : avail.x;
    bool save = false;

    auto paneNoTrack = [&]()
    {
        ImGui::Dummy(ImVec2(0, 20.f * s));
        ui::HintText("No track selected");
    };

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3.f * s, 3.f * s));
    if (showC)
    {
        ImGui::BeginChild("##channel", ImVec2(cw, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding, paneFlags);
        if (tr) { ImGui::PushID(tr); m_channel.Draw(tr); ImGui::PopID(); } else paneNoTrack();
        ImGui::EndChild();
    }
    if (showI)
    {
        if (showC && Splitter("##split", &m_channelWidth, 1.f, avail.y))
        { m_channelWidth = std::clamp(m_channelWidth, 80.f, 400.f); save = true; }
        ImGui::BeginChild("##inspector", ImVec2(0.f, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding, paneFlags);
        Tabs();
        // Contenu de l'onglet : défile seul, sous les onglets
        ImGui::BeginChild("##tabbody", ImVec2(0.f, 0.f));
        if (m_tab == 1) m_visibility.Draw();
        // Item ouvert dans le rvf Editor : l'Inspector montre l'événement, même sans piste sélectionnée
        else if (tr || lowerzone::InspectorItem()) { ImGui::PushID(tr); m_inspector.Draw(tr); ImGui::PopID(); } else paneNoTrack();
        ImGui::EndChild();
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();

    ImGui::PopStyleColor();
    if (save) Save();
}

} // namespace rvf
