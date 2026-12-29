#include "ui/EditorToolbar.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui_internal.h"   // ImTextCharFromUtf8
#include <cfloat>
#include <cmath>

namespace rvf::ui {

using namespace rvf::theme;

void DrawGlyphCentered(ImDrawList* dl, ImVec2 c, ImU32 color, const char* utf8, float size)
{
    ImFont* font = ImGui::GetFont();
    if (size <= 0.f) size = ImGui::GetFontSize();
    unsigned int cp = 0;
    const int len = ImTextCharFromUtf8(&cp, utf8, nullptr);
    const ImFontGlyph* g = (len > 0 && utf8[len] == 0) ? font->FindGlyphNoFallback((ImWchar)cp) : nullptr;
    if (!g)   // texte de plusieurs caractères : centré sur sa boîte
    {
        const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, utf8);
        dl->AddText(font, size, ImVec2(std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)), color, utf8);
        return;
    }
    const float k = size / font->FontSize;
    const float gx = (g->X0 + g->X1) * 0.5f * k, gy = (g->Y0 + g->Y1) * 0.5f * k;   // centre du dessin
    dl->AddText(font, size, ImVec2(std::round(c.x - gx), std::round(c.y - gy)), color, utf8);
}

// Cadres des catégories dessinés derrière les boutons (canal 0), boutons au-dessus (canal 1)
EditorToolbar::EditorToolbar(float right, float y, float h) : m_x(right), m_y(y), m_h(h), m_groupRight(right)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
}

EditorToolbar::~EditorToolbar() { End(); }

float EditorToolbar::IconSize() { return (ImGui::GetFontSize() + 4.f * S()) * 0.9f; }
float EditorToolbar::IconScale() { return IconSize() / ImGui::GetFontSize(); }
float EditorToolbar::ButtonSize() { return std::floor(24.f * S()); }

void EditorToolbar::Place(float w)
{
    m_x -= w + 3.f * S();
    ImGui::SetCursorScreenPos(ImVec2(m_x, m_y));
}

void EditorToolbar::Group()
{
    if (m_x >= m_groupRight) return;   // catégorie vide
    m_groups.push_back({ m_x, m_groupRight - 3.f * S() });
    m_x -= 10.f * S();
    m_groupRight = m_x;
}

float EditorToolbar::End()
{
    if (m_ended) return m_x;
    m_ended = true;
    Group();
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSetCurrent(0);
    for (const auto& [gx0, gx1] : m_groups)
    {
        const ImVec2 a(gx0 - 3.f * s, m_y - 2.f * s), b(gx1 + 3.f * s, m_y + m_h + 2.f * s);
        dl->AddRectFilled(a, b, IM_COL32(0x30, 0x31, 0x34, 255), 4.f * s);
        dl->AddRect(a, b, IM_COL32(0x48, 0x49, 0x4C, 255), 4.f * s);
    }
    dl->ChannelsMerge();
    return m_x + 10.f * s;   // sans l'écart après la dernière catégorie
}

bool EditorToolbar::ToolCustom(const char* id, bool on, const char* tip, ImU32 onBg, bool disabled,
                               const std::function<void(ImDrawList*, ImVec2, ImU32)>& draw)
{
    const float s = S();
    Place(m_h);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(m_h, m_h));
    const bool hov = ImGui::IsItemHovered();
    if (hov && tip) ImGui::SetTooltip("%s", tip);
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bgOn = onBg ? onBg : IM_COL32(0xC8, 0xC8, 0xCA, 255);
    dl->AddRectFilled(a, b, on ? bgOn : (hov && !disabled ? IM_COL32(0x4A, 0x4B, 0x4E, 255) : IM_COL32(0x3A, 0x3B, 0x3E, 255)), 3.f * s);
    const ImU32 ink = on ? IM_COL32(0x16, 0x16, 0x18, 255) : disabled ? IM_COL32(0x70, 0x71, 0x74, 255) : col::Text;
    draw(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), ink);
    return clicked && !disabled;
}

bool EditorToolbar::Tool(const char* id, const char* icon, bool on, const char* tip, const char* fallback, ImU32 onBg, bool disabled)
{
    return ToolCustom(id, on, tip, onBg, disabled, [&](ImDrawList* dl, ImVec2 c, ImU32 ink) {
        // Icône externe (« #clé ») si la police est là ; sinon glyphe intégré ou texte de secours
        if (icon && icon[0] == '#' && ExternalIcon(dl, c, ink, icon, IconScale())) return;
        const char* txt = (icon && icon[0] && icon[0] != '#') ? icon : (fallback ? fallback : "?");
        DrawGlyphCentered(dl, c, ink, txt, IconSize());
    });
}

} // namespace rvf::ui
