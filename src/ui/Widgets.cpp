#include "ui/Widgets.h"
#include "ui/EditorToolbar.h"   // DrawGlyphCentered
#include "ui/Theme.h"
#include "ui/IconsData.h"
#include "imgui_internal.h"   // MarkItemEdited

#include <algorithm>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdarg>

namespace rvf::ui {

using namespace rvf::theme;

namespace {
ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

ImVec2 TextSize(ImFont* f, const char* t)
{
    return f->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.f, t);
}

void TextAt(ImFont* f, ImVec2 pos, ImU32 color, const char* t, float clipRight = FLT_MAX)
{
    const ImVec4 clip(pos.x, pos.y - 2.f, clipRight, pos.y + ImGui::GetFontSize() + 2.f);
    DL()->AddText(f, ImGui::GetFontSize(), pos, color, t, nullptr, 0.f, clipRight < FLT_MAX ? &clip : nullptr);
}

// Libellé centré dans un rectangle
void TextCentered(ImFont* f, ImVec2 a, ImVec2 b, ImU32 color, const char* t)
{
    const ImVec2 sz = TextSize(f, t);
    TextAt(f, ImVec2(std::floor((a.x + b.x - sz.x) * 0.5f), std::floor((a.y + b.y - sz.y) * 0.5f)), color, t);
}

// Icône centrée sur son dessin réel (boîte englobante du glyphe), et non sur sa largeur
// d'avance comme du texte : sinon elle paraît décalée et peut déborder de son bouton.
bool IsIcon(const char* t)
{
    unsigned int c = 0;
    const int n = ImTextCharFromUtf8(&c, t, nullptr);
    return c >= ICON_MIN && c <= ICON_MAX && t[n] == 0;
}

} // namespace (réouvert plus bas)

namespace {
// Icône « crossfade » dessinée (pas d'équivalent dans la police Cubase) : deux courbes à puissance égale
// qui se croisent, fondu sortant et fondu entrant, posées sur une ligne de base. Même encombrement que la
// rampe Steinberg (glyphe E337), pour avoir la taille des autres icônes de la Toolbar.
bool CrossfadeIcon(ImDrawList* dl, ImVec2 c, ImU32 color, float scale)
{
    ImFont* f = theme::ExternalIcons();
    const ImFontGlyph* g = f ? f->FindGlyphNoFallback((ImWchar)0xE337) : nullptr;
    if (!g) return false;
    const float k = ImGui::GetFontSize() * scale / f->FontSize;
    const float w = std::floor((g->X1 - g->X0) * k * 1.1f), h = std::floor((g->Y1 - g->Y0) * k);
    const float x0 = std::floor(c.x - w * 0.5f) + 0.5f, x1 = x0 + w;
    const float y1 = std::floor(c.y + h * 0.5f) - 0.5f;   // ligne de base (bas de l'icône)
    const float th = std::max(1.8f, 1.8f * h / 9.f);   // épaisseur du trait, ~2.7 px à 100 %
    constexpr int N = 16;
    ImVec2 out[N + 1], in[N + 1];
    for (int i = 0; i <= N; ++i)
    {
        const float u = (float)i / N, x = x0 + u * w;
        out[i] = ImVec2(x, y1 - std::cos(u * 1.5707963f) * h);   // fondu sortant (haut gauche -> bas droite)
        in[i]  = ImVec2(x, y1 - std::sin(u * 1.5707963f) * h);   // fondu entrant (bas gauche -> haut droite)
    }
    dl->AddPolyline(out, N + 1, color, ImDrawFlags_None, th);
    dl->AddPolyline(in, N + 1, color, ImDrawFlags_None, th);
    dl->AddLine(ImVec2(x0 - 1.f, y1), ImVec2(x1 + 1.f, y1), color, th);
    return true;
}
}

bool ExternalIcon(ImDrawList* dl, ImVec2 c, ImU32 color, const char* key, float scale)
{
    // Crossfade : glyphe U+EF04 de la police rvf, sinon dessiné (police Cubase, Lucide)
    if (std::strcmp(key, "#xfade") == 0 && !theme::IsRvfIconFont()) return CrossfadeIcon(dl, c, color, scale * theme::IconScale());
    const unsigned cp = theme::ExternalGlyph(key);
    if (!cp) return false;
    ImFont* f = theme::ExternalIcons();
    const ImFontGlyph* g = f->FindGlyphNoFallback((ImWchar)cp);
    if (!g) return false;
    // Lettres des boutons (M, S, R, W, e) : un peu plus petites que les pictogrammes
    // (taille réglable dans Settings > Icons, comme la taille de toutes les icônes)
    if (key[0] && !key[1] && ((key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= 'a' && key[0] <= 'z'))) scale *= theme::LetterScale();
    scale *= theme::IconScale();
    const float fs = ImGui::GetFontSize() * scale;
    const float k = fs / f->FontSize;
    char utf8[8] = {};
    ImTextCharToUtf8(utf8, cp);
    dl->AddText(f, fs, ImVec2(std::floor(c.x - (g->X1 - g->X0) * k * 0.5f - g->X0 * k + 0.5f),
                              std::floor(c.y - (g->Y1 - g->Y0) * k * 0.5f - g->Y0 * k + 0.5f)), color, utf8);
    return true;
}

namespace {
void IconCentered(ImVec2 a, ImVec2 b, ImU32 color, const char* icon, float sizeScale = 1.f)
{
    if (ExternalIcon(DL(), ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), color, icon, sizeScale)) return;
    ImFont* f = Regular();
    const float fs = ImGui::GetFontSize() * sizeScale;
    unsigned int c = 0;
    ImTextCharFromUtf8(&c, icon, nullptr);
    const ImFontGlyph* g = f->FindGlyph((ImWchar)c);
    const ImVec2 center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    if (!g) { DL()->AddText(f, fs, center, color, icon); return; }
    const float k = fs / f->FontSize;
    const float gw = (g->X1 - g->X0) * k, gh = (g->Y1 - g->Y0) * k;
    DL()->AddText(f, fs, ImVec2(std::floor(center.x - gw * 0.5f - g->X0 * k + 0.5f),
                                std::floor(center.y - gh * 0.5f - g->Y0 * k + 0.5f)), color, icon);
}

} // namespace

float S() { return ImGui::GetFontSize() / 13.5f; }

// -----------------------------------------------------------------------------
bool SectionHeader(const char* label, bool* open, const char* badge, ImU32 accent, ImU32 fill)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = metric::SectionHeight * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::PushID(label);
    if (ImGui::InvisibleButton("##hdr", ImVec2(w, h))) *open = !*open;
    ImGui::PopID();
    const bool hov = ImGui::IsItemHovered();

    const float r = metric::Rounding * s;
    // En-tête plein (section en service) : sa couleur, un peu plus claire au survol
    ImU32 bg = hov ? col::SectionHover : col::SectionBg;
    if (fill)
    {
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(fill);
        if (hov) { c.x = std::min(1.f, c.x * 1.12f); c.y = std::min(1.f, c.y * 1.12f); c.z = std::min(1.f, c.z * 1.12f); }
        bg = ImGui::ColorConvertFloat4ToU32(c);
    }
    const ImU32 ink = fill ? col::TextDark : col::Text;
    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, r);
    DL()->AddLine(ImVec2(p.x + r, p.y + 0.5f), ImVec2(p.x + w - r, p.y + 0.5f), col::SectionBevel, 1.f);  // liseré du Hub
    if (accent && !fill)
        DL()->AddRectFilled(p, ImVec2(p.x + 3.f * s, p.y + h), accent, r, ImDrawFlags_RoundCornersLeft);

    // Chevron
    const float cx = p.x + 11.f * s, cy = p.y + h * 0.5f, a = 3.5f * s;
    if (*open)
        DL()->AddTriangleFilled(ImVec2(cx - a, cy - a * 0.55f), ImVec2(cx + a, cy - a * 0.55f),
                                ImVec2(cx, cy + a * 0.65f), fill ? ink : col::TextDim);
    else
        DL()->AddTriangleFilled(ImVec2(cx - a * 0.55f, cy - a), ImVec2(cx + a * 0.65f, cy),
                                ImVec2(cx - a * 0.55f, cy + a), fill ? ink : col::TextDim);

    const float fs = ImGui::GetFontSize();
    // Libellé « <icône>  Texte » : l'icône passe à droite de l'en-tête, comme dans Cubase (icône
    // Steinberg si la police externe en a l'équivalent, sinon l'icône Lucide intégrée)
    float right = p.x + w;
    const char* text = label;
    if ((unsigned char)label[0] == 0xEE || (unsigned char)label[0] == 0xEF)
    {
        char icon[8] = {};
        std::memcpy(icon, label, 3);
        const float iw = 16.f * s;
        const ImVec2 ic(right - iw * 0.5f - 3.f * s, cy);
        const ImU32 iconInk = fill ? ink : (*open ? col::VolumeBlue : col::Text);   // section ouverte : icône bleue (Cubase)
        if (!ExternalIcon(DL(), ic, iconInk, icon, 0.9f)) DrawGlyphCentered(DL(), ic, iconInk, icon, fs * 0.9f);
        text = label + 3;
        while (*text == ' ') ++text;
        right -= iw + 4.f * s;
    }
    ImGui::PushClipRect(p, ImVec2(right, p.y + h), true);
    TextAt(Bold(), ImVec2(p.x + 21.f * s, std::floor(cy - fs * 0.5f)), ink, text);
    ImGui::PopClipRect();

    if (badge && *badge)
    {
        const ImVec2 bs = TextSize(Regular(), badge);
        const ImVec2 b0(right - bs.x - 14.f * s, cy - fs * 0.5f - 1.f * s);
        const ImVec2 b1(right - 6.f * s, cy + fs * 0.5f + 1.f * s);
        DL()->AddRectFilled(b0, b1, col::WindowBg, r);
        TextCentered(Regular(), b0, b1, col::TextDim, badge);
    }
    return *open;
}

namespace {
const char* s_bodyId = nullptr;   // pas d'imbrication de sections
}

void BeginSectionBody(const char* id, float* height)
{
    const float s = S();
    s_bodyId = id;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(col::SectionOpen));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, metric::Rounding * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.f * s, 5.f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6.f * s);
    if (height && *height > 0.f)   // hauteur fixée par l'utilisateur : le contenu défile
        ImGui::BeginChild(id, ImVec2(0, *height), ImGuiChildFlags_AlwaysUseWindowPadding);
    else                           // hauteur automatique : s'adapte au contenu
        ImGui::BeginChild(id, ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

bool EndSectionBody(float* height)
{
    const float s = S();
    const float childH = ImGui::GetWindowHeight();
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();

    if (!height) { ImGui::Dummy(ImVec2(0, 2.f * s)); return false; }

    // Poignée de redimensionnement sous la section (glisser = hauteur, double-clic = auto)
    bool released = false;
    const float w = ImGui::GetContentRegionAvail().x;
    const float gh = 7.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(s_bodyId);
    ImGui::InvisibleButton("##resize", ImVec2(w, gh));
    ImGui::PopID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActivated() && *height <= 0.f) *height = childH;
    if (act && ImGui::GetIO().MouseDelta.y != 0.f)
        *height = std::clamp(*height + ImGui::GetIO().MouseDelta.y, 30.f * s, 2000.f * s);
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { *height = 0.f; released = true; }
    if (ImGui::IsItemDeactivated()) released = true;

    const ImU32 gc = act ? col::Accent : (hov ? col::Text : col::ButtonOffHover);
    const float cx = p.x + w * 0.5f, cy = p.y + gh * 0.5f;
    DL()->AddLine(ImVec2(cx - 12.f * s, cy - 1.f * s), ImVec2(cx + 12.f * s, cy - 1.f * s), gc, 1.f * s);
    DL()->AddLine(ImVec2(cx - 12.f * s, cy + 1.5f * s), ImVec2(cx + 12.f * s, cy + 1.5f * s), gc, 1.f * s);
    if (hov && !act) Tooltip("Drag: section height\nDouble-click: automatic height");
    return released;
}

// -----------------------------------------------------------------------------
bool TrackTitle(const char* id, const char* name, ImU32 color, int trackNumber,
                char* newName, int newNameSize)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = metric::TitleHeight * s;
    const float r = metric::Rounding * s;

    ImGui::PushID(id);
    ImGuiStorage* st = ImGui::GetStateStorage();
    // État du renommage : 0 = inactif, 1..N = en attente d'activation (compteur de frames),
    // -1 = champ actif. On redemande le focus tant que le champ n'est pas actif : un clic
    // ou une touche perdue entre REAPER et ImGui ne peut plus bloquer l'édition.
    const ImGuiID editKey = ImGui::GetID("##editing");
    static char s_buf[512];
    bool committed = false;

    int state = st->GetInt(editKey, 0);
    if (state != 0)
    {
        ImGui::SetNextItemWidth(w);
        const ImGuiID inputId = ImGui::GetID("##rename");
        const bool wasActive = ImGui::GetActiveID() == inputId;
        if (!wasActive && state > 0) ImGui::SetKeyboardFocusHere();
        ImGui::PushFont(Bold());
        const bool enter = ImGui::InputText("##rename", s_buf, sizeof(s_buf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopFont();
        const bool escape       = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const bool clickOutside = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsItemHovered();
        const bool editedAway   = ImGui::IsItemDeactivatedAfterEdit() && !escape;   // clic ailleurs = valider, comme Cubase

        if (ImGui::IsItemActive()) state = -1;
        else if (state > 0 && ++state > 90) state = 0;   // jamais activé après ~1,5 s : on abandonne

        if (enter || editedAway)
        {
            std::snprintf(newName, (size_t)newNameSize, "%s", s_buf);
            committed = true;
            state = 0;
        }
        else if (escape || clickOutside || (state == -1 && ImGui::IsItemDeactivated()))
            state = 0;

        st->SetInt(editKey, state);
        ImGui::PopID();
        return committed;
    }

    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##title", ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered();
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        std::snprintf(s_buf, sizeof(s_buf), "%s", name);
        st->SetInt(editKey, 1);
    }
    if (hov) Tooltip("Double-click to rename");

    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), hov ? Lighten(color, 0.08f) : color, r);

    // Numéro de piste dans une pastille sombre à gauche
    // (numéro < 0 : master, pas de pastille)
    char num[16];
    std::snprintf(num, sizeof(num), "%02d", trackNumber);
    const float numW = trackNumber < 0 ? -4.f * s : std::max(TextSize(Bold(), num).x + 10.f * s, 22.f * s);
    const ImVec2 n0(p.x + 3.f * s, p.y + 3.f * s), n1(n0.x + numW, p.y + h - 3.f * s);
    if (trackNumber >= 0)
    {
        DL()->AddRectFilled(n0, n1, IM_COL32(0, 0, 0, 70), r);
        TextCentered(Bold(), n0, n1, ContrastText(color), num);
    }

    const float fs = ImGui::GetFontSize();
    TextAt(Bold(), ImVec2(n1.x + 7.f * s, std::floor(p.y + (h - fs) * 0.5f)), ContrastText(color), name,
           p.x + w - 4.f * s);

    ImGui::PopID();
    return false;
}

// -----------------------------------------------------------------------------
bool StateButton(const char* id, const char* label, bool on, ImU32 onColor, float size)
{
    if (size <= 0.f) size = metric::SmallButton * S();
    return ToggleButton(id, label, on, onColor, ImVec2(size, size));
}

// Grille de boutons façon Cubase (M S / L e...) : boutons jointifs à angles droits, séparés par des
// traits noirs et entourés d'un cadre arrondi
namespace { int s_buttonGrid = 0; }
void PushButtonGrid() { ++s_buttonGrid; }
void PopButtonGrid()  { if (s_buttonGrid > 0) --s_buttonGrid; }

void ButtonGridFrame(ImVec2 p, ImVec2 size, int cols, int rows)
{
    const float s = S();
    const ImU32 line = IM_COL32(0x0E, 0x0F, 0x10, 255);
    const ImVec2 q(p.x + size.x, p.y + size.y);
    for (int c = 1; c < cols; ++c)
    {
        const float x = std::floor(p.x + size.x * (float)c / (float)cols);
        DL()->AddRectFilled(ImVec2(x - 0.5f * s, p.y), ImVec2(x + 0.5f * s, q.y), line);
    }
    for (int r = 1; r < rows; ++r)
    {
        const float y = std::floor(p.y + size.y * (float)r / (float)rows);
        DL()->AddRectFilled(ImVec2(p.x, y - 0.5f * s), ImVec2(q.x, y + 0.5f * s), line);
    }
    DL()->AddRect(ImVec2(p.x - 0.5f, p.y - 0.5f), ImVec2(q.x + 0.5f, q.y + 0.5f), line, 2.f * s, 0, 1.5f * s);
}

bool ToggleButton(const char* id, const char* label, bool on, ImU32 onColor, ImVec2 size, const char* tooltip)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered();
    if (hov && tooltip) Tooltip("%s", tooltip);

    ImU32 bg = on ? onColor : (hov ? col::ButtonOffHover : col::ButtonOff);
    if (on && hov) bg = Lighten(onColor, 0.12f);
    const ImVec2 q(p.x + size.x, p.y + size.y);
    DL()->AddRectFilled(p, q, bg, s_buttonGrid ? 0.f : metric::Rounding * s);
    if (!on && !s_buttonGrid) DL()->AddLine(ImVec2(p.x + 2.f * s, p.y + 0.5f), ImVec2(q.x - 2.f * s, p.y + 0.5f), col::Bevel, 1.f);
    const ImU32 fg = on ? ContrastText(onColor) : (hov ? col::Text : col::TextDim);
    if (ExternalIcon(DL(), ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), fg, label ? label : "")) {}   // police d'icônes externe
    else if (!label || !*label)   // pas de texte = pastille ronde (armement d'enregistrement)
        DL()->AddCircleFilled(ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), std::min(size.x, size.y) * 0.22f, fg);
    else if (IsIcon(label))
        IconCentered(p, q, fg, label);
    else
        TextCentered(Bold(), p, q, fg, label);
    return clicked;
}

// -----------------------------------------------------------------------------
namespace {
ImU32 MixCol(ImU32 a, ImU32 b, float t)
{
    return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t));
}
} // namespace

namespace { bool s_light = false; }
void SetLightBackground(bool on) { s_light = on; }
bool LightBackground() { return s_light; }

void GroupFrame(ImVec2 a, ImVec2 b, ImU32 bodyBg)
{
    const float s = S();
    // Mesuré dans Cubase : fond #303233 sur #262829, bord #131415 ;
    // piste sélectionnée : fond #B2B3B3 sur #BBBCBC, bord #545555
    const ImU32 fill = s_light ? MixCol(bodyBg, IM_COL32(0, 0, 0, 255), 0.05f) : MixCol(bodyBg, IM_COL32(255, 255, 255, 255), 0.04f);
    DL()->AddRectFilled(a, b, fill, 2.f * s);
    DL()->AddRect(a, b, MixCol(bodyBg, IM_COL32(0, 0, 0, 255), s_light ? 0.55f : 0.5f), 2.f * s, 0, 1.f);
}

bool FlatToggle(const char* id, const char* label, bool on, ImU32 onColor, ImVec2 size, const char* tooltip)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered();
    if (hov && tooltip) Tooltip("%s", tooltip);
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const ImVec2 a(p.x + 1.f * s, p.y + 1.f * s), b(q.x - 1.f * s, q.y - 1.f * s);
    if (on) DL()->AddRectFilled(a, b, hov ? Lighten(onColor, 0.12f) : onColor, 2.f * s);
    else if (hov) DL()->AddRectFilled(a, b, s_light ? IM_COL32(0, 0, 0, 22) : IM_COL32(255, 255, 255, 22), 2.f * s);
    const ImU32 fg = on ? ContrastText(onColor)
                        : s_light ? (hov ? IM_COL32(0, 0, 0, 255) : IM_COL32(0x2A, 0x2B, 0x2B, 255))
                                  : (hov ? col::Text : col::TextDim);
    if (ExternalIcon(DL(), ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), fg, label ? label : "")) {}
    else if (!label || !*label)
        DL()->AddCircleFilled(ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), std::min(size.x, size.y) * 0.22f, fg);
    else if (IsIcon(label))
        IconCentered(p, q, fg, label);
    else
        TextCentered(Bold(), p, q, fg, label);
    return clicked;
}

// -----------------------------------------------------------------------------
bool HFader(const char* id, float* value01, float width, float resetValue01, ImU32 fill)
{
    const float s = S();
    const float h = 18.f * s;
    const float capW = 10.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton(id, ImVec2(width, h));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered();
    const bool act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    bool changed = false;

    // Double-clic ou Alt+clic : remise à la valeur par défaut (0 dB)
    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    {
        *value01 = resetValue01;
        changed = true;
    }
    // Glisser relatif (le fader ne saute pas au clic) ; Shift = réglage fin
    else if (act && io.MouseDelta.x != 0.f)
    {
        const float range = std::max(1.f, width - capW);
        *value01 = std::clamp(*value01 + io.MouseDelta.x / range * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f);
        changed = true;
    }
    // Molette
    else if (hov && io.MouseWheel != 0.f)
    {
        *value01 = std::clamp(*value01 + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f);
        changed = true;
    }
    if (changed) ImGui::MarkItemEdited(iid);

    const float cy = p.y + h * 0.5f;
    const float x = p.x + capW * 0.5f + (*value01) * (width - capW);
    DL()->AddRectFilled(ImVec2(p.x, cy - 2.f * s), ImVec2(p.x + width, cy + 2.f * s), col::Groove, 2.f * s);
    DL()->AddRectFilled(ImVec2(p.x, cy - 2.f * s), ImVec2(x, cy + 2.f * s), fill, 2.f * s);

    const ImU32 cap = act ? col::Text : (hov ? Lighten(col::FaderCap, 0.15f) : col::FaderCap);
    DL()->AddRectFilled(ImVec2(x - capW * 0.5f, p.y + 1.f * s), ImVec2(x + capW * 0.5f, p.y + h - 1.f * s),
                        cap, 2.f * s);
    DL()->AddLine(ImVec2(x, p.y + 4.f * s), ImVec2(x, p.y + h - 4.f * s), col::Border, 1.f * s);
    return changed;
}

bool MiniSlider(const char* id, float* value01, float width, float resetValue01)
{
    const float s = S();
    const float h = 18.f * s;
    const float iconW = 11.f * s, knobR = 5.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton(id, ImVec2(width, h));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const float x0 = p.x + iconW + knobR + 2.f * s, x1 = p.x + width - knobR - 1.f * s;
    bool changed = false;

    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { *value01 = resetValue01; changed = true; }
    else if (act && io.MouseDelta.x != 0.f)
    {
        *value01 = std::clamp(*value01 + io.MouseDelta.x / std::max(1.f, x1 - x0) * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f);
        changed = true;
    }
    else if (hov && io.MouseWheel != 0.f)
    { *value01 = std::clamp(*value01 + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f); changed = true; }
    if (changed) ImGui::MarkItemEdited(iid);

    const float cy = std::floor(p.y + h * 0.5f) + 0.5f;
    // Petit triangle « volume » (rampe montante), comme sur les pistes de Cubase
    const float tb = cy + 4.f * s, tt = cy - 4.f * s;
    const ImU32 ink = s_light ? IM_COL32(0x24, 0x24, 0x24, 255) : (hov || act ? col::Text : col::TextDim);
    if (!ExternalIcon(DL(), ImVec2(p.x + iconW * 0.5f, cy), ink, "#volume", 0.85f))
        DL()->AddTriangleFilled(ImVec2(p.x + 1.f * s, tb), ImVec2(p.x + iconW - 2.f * s, tb), ImVec2(p.x + iconW - 2.f * s, tt), ink);
    const float kx = x0 + (*value01) * (x1 - x0);
    if (s_light)   // piste sélectionnée (Cubase) : rail gris, partie active et curseur sombres
    {
        DL()->AddRectFilled(ImVec2(x0, cy - 1.f * s), ImVec2(x1, cy + 1.f * s), IM_COL32(0x97, 0x98, 0x98, 255), 1.f * s);
        DL()->AddRectFilled(ImVec2(x0, cy - 1.f * s), ImVec2(kx, cy + 1.f * s), IM_COL32(0x24, 0x24, 0x24, 255), 1.f * s);
        DL()->AddCircleFilled(ImVec2(kx, cy), knobR, hov || act ? IM_COL32(0, 0, 0, 255) : IM_COL32(0x24, 0x24, 0x24, 255));
    }
    else
    {
        // Ligne : partie active claire, reste sombre
        DL()->AddRectFilled(ImVec2(x0, cy - 1.f * s), ImVec2(x1, cy + 1.f * s), col::Groove, 1.f * s);
        DL()->AddRectFilled(ImVec2(x0, cy - 1.f * s), ImVec2(kx, cy + 1.f * s), Lighten(col::FaderFill, hov || act ? 0.2f : 0.f), 1.f * s);
        // Curseur rond
        DL()->AddCircleFilled(ImVec2(kx + 0.5f, cy + 1.f), knobR, IM_COL32(0, 0, 0, 90));
        DL()->AddCircleFilled(ImVec2(kx, cy), knobR, act ? col::Text : (hov ? Lighten(col::FaderCap, 0.1f) : col::FaderCap));
        DL()->AddCircle(ImVec2(kx, cy), knobR, col::Border, 0, 1.f);
    }
    return changed;
}

bool HPan(const char* id, float* pan, float width)
{
    const float s = S();
    const float h = 20.f * s;   // plus épais (plus facile à attraper)
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton(id, ImVec2(width, h));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    bool changed = false;

    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { *pan = 0.f; changed = true; }
    else if (ImGui::IsItemActive() && io.MouseDelta.x != 0.f)
    {
        *pan = std::clamp(*pan + io.MouseDelta.x / (width * 0.5f) * (io.KeyShift ? 0.1f : 1.f), -1.f, 1.f);
        changed = true;
    }
    else if (hov && io.MouseWheel != 0.f)
    { *pan = std::clamp(*pan + io.MouseWheel * 0.02f, -1.f, 1.f); changed = true; }
    if (changed) ImGui::MarkItemEdited(iid);

    const float r = metric::Rounding * s;
    DL()->AddRectFilled(p, ImVec2(p.x + width, p.y + h), hov ? col::SlotHover : col::Groove, r);
    const float cx = p.x + width * 0.5f;
    const float vx = cx + (*pan) * (width * 0.5f - 2.f * s);
    DL()->AddRectFilled(ImVec2(std::min(cx, vx), p.y + 4.f * s), ImVec2(std::max(cx, vx) + 1.f, p.y + h - 4.f * s),
                        col::Accent, 1.f * s);
    DL()->AddLine(ImVec2(cx, p.y + 1.f * s), ImVec2(cx, p.y + h - 1.f * s), col::TextDim, 1.f);
    // Curseur : trait épais à la position courante (visible aussi au centre)
    const float kx = std::floor(vx);
    DL()->AddRectFilled(ImVec2(kx - 1.5f * s, p.y + 2.f * s), ImVec2(kx + 1.5f * s, p.y + h - 2.f * s), col::Text, 1.f * s);
    return changed;
}

bool RangePan(const char* id, float* left, float* right, float width, float height, bool thin)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const float pad = thin ? 6.f * s : 3.f * s;
    const float x0 = p.x + pad, x1 = p.x + width - pad;
    auto X = [&](float v) { return x0 + (v + 1.f) * 0.5f * (x1 - x0); };
    bool changed = false;

    // Poignée saisie : 1 = L, 2 = R, 3 = les deux (gardée pendant le glisser)
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID grabKey = iid + 1;
    if (ImGui::IsItemActivated())
    {
        const float mx = io.MousePos.x, xl = X(*left), xr = X(*right);
        const float dl = std::fabs(mx - xl), dr = std::fabs(mx - xr);
        int grab = dl <= dr ? 1 : 2;
        if (mx > std::min(xl, xr) + 6.f * s && mx < std::max(xl, xr) - 6.f * s) grab = 3;
        st->SetInt(grabKey, grab);
    }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { *left = -1.f; *right = 1.f; changed = true; }
    else if (act && io.MouseDelta.x != 0.f)
    {
        const float d = io.MouseDelta.x / std::max(1.f, (x1 - x0) * 0.5f) * (io.KeyShift ? 0.1f : 1.f);
        const int grab = st->GetInt(grabKey, 1);
        if (grab == 3)
        {
            const float dd = std::clamp(d, -1.f - std::min(*left, *right), 1.f - std::max(*left, *right));
            *left += dd; *right += dd;
        }
        else (grab == 1 ? *left : *right) = std::clamp((grab == 1 ? *left : *right) + d, -1.f, 1.f);
        changed = true;
    }
    if (changed) ImGui::MarkItemEdited(iid);

    const float cy = std::floor(p.y + height * 0.5f);
    const float xl = X(*left), xr = X(*right);
    if (thin)
    {
        const float th = 4.f * s, kr = 5.5f * s;
        DL()->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), col::SliderTrack, th * 0.5f);
        DL()->AddRectFilled(ImVec2(std::min(xl, xr), cy - th * 0.5f), ImVec2(std::max(xl, xr), cy + th * 0.5f), col::VolumeBlue, th * 0.5f);
        DL()->AddLine(ImVec2((x0 + x1) * 0.5f, cy - 5.f * s), ImVec2((x0 + x1) * 0.5f, cy + 5.f * s), col::TextDim, 1.f);
        const ImU32 kc = (hov || act) ? IM_COL32(255, 255, 255, 255) : IM_COL32(0xEC, 0xEC, 0xEC, 255);
        DL()->AddCircleFilled(ImVec2(xl, cy), kr, kc, 16);
        DL()->AddCircleFilled(ImVec2(xr, cy), kr, kc, 16);
        TextCentered(Bold(), ImVec2(xl - kr, cy - kr), ImVec2(xl + kr, cy + kr), IM_COL32(0x20, 0x20, 0x20, 255), "L");
        TextCentered(Bold(), ImVec2(xr - kr, cy - kr), ImVec2(xr + kr, cy + kr), IM_COL32(0x20, 0x20, 0x20, 255), "R");
    }
    else
    {
        const float r = metric::Rounding * s;
        DL()->AddRectFilled(p, ImVec2(p.x + width, p.y + height), hov ? col::SlotHover : col::Groove, r);
        DL()->AddRectFilled(ImVec2(std::min(xl, xr), p.y + 4.f * s), ImVec2(std::max(xl, xr) + 1.f, p.y + height - 4.f * s), col::Accent, 1.f * s);
        DL()->AddLine(ImVec2((x0 + x1) * 0.5f, p.y + 1.f * s), ImVec2((x0 + x1) * 0.5f, p.y + height - 1.f * s), col::TextDim, 1.f);
        for (float x : { xl, xr })
            DL()->AddRectFilled(ImVec2(std::floor(x) - 1.5f * s, p.y + 2.f * s), ImVec2(std::floor(x) + 1.5f * s, p.y + height - 2.f * s), col::Text, 1.f * s);
    }
    return changed;
}

// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------
int SectionHeaderPower(const char* label, bool* open, const char* badge, int power, const char* iconKey,
                       const char* rightClickTip)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = metric::SectionHeight * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    int result = 0;

    ImGui::PushID(label);
    // Bouton d'activation (carré à droite), soumis avant l'en-tête pour avoir la priorité
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - h, p.y));
    // Clic droit accepté seulement si l'appelant le gère (rightClickTip) : sinon il ne fait rien
    const ImGuiButtonFlags pwrFlags = ImGuiButtonFlags_MouseButtonLeft | (rightClickTip ? ImGuiButtonFlags_MouseButtonRight : 0);
    if (ImGui::InvisibleButton("##pwr", ImVec2(h, h), pwrFlags))
        result = rightClickTip && ImGui::IsMouseReleased(ImGuiMouseButton_Right) ? 3 : 2;
    const bool hovPwr = ImGui::IsItemHovered();
    if (hovPwr)
    {
        if (rightClickTip)
        {
            char tip[256];
            std::snprintf(tip, sizeof(tip), "%s\n%s", power ? "Deactivate all" : "Activate all", rightClickTip);
            Tooltip("%s", tip);   // jamais comme format : un « % » dans le texte lirait des arguments absents
        }
        else Tooltip(power ? "Deactivate all" : "Activate all");
    }
    ImGui::SetCursorScreenPos(p);
    if (ImGui::InvisibleButton("##hdr", ImVec2(std::max(1.f, w - h), h))) { *open = !*open; result = 1; }
    const bool hov = ImGui::IsItemHovered();
    ImGui::PopID();

    const float r = metric::Rounding * s;
    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), hov ? col::SectionHover : col::SectionBg, r);
    DL()->AddLine(ImVec2(p.x + r, p.y + 0.5f), ImVec2(p.x + w - r, p.y + 0.5f), col::SectionBevel, 1.f);

    const float cx = p.x + 9.f * s, cy = p.y + h * 0.5f, a = 3.2f * s;
    if (*open) DL()->AddTriangleFilled(ImVec2(cx - a, cy - a * 0.55f), ImVec2(cx + a, cy - a * 0.55f),
                                       ImVec2(cx, cy + a * 0.65f), col::TextDim);
    else       DL()->AddTriangleFilled(ImVec2(cx - a * 0.55f, cy - a), ImVec2(cx + a * 0.65f, cy),
                                       ImVec2(cx - a * 0.55f, cy + a), col::TextDim);

    const float fs = ImGui::GetFontSize();
    float right = p.x + w - h - 2.f * s;
    if (badge && *badge)
    {
        const ImVec2 bs = TextSize(Regular(), badge);
        right -= bs.x + 4.f * s;
        TextAt(Regular(), ImVec2(right + 2.f * s, std::floor(cy - fs * 0.5f)), col::TextDim, badge);
    }
    TextAt(Bold(), ImVec2(p.x + 17.f * s, std::floor(cy - fs * 0.5f)), col::Text, label, right - 2.f * s);

    // Bouton power : pastille bleue quand tout est actif (comme Cubase)
    const ImVec2 b0(p.x + w - h + 3.f * s, p.y + 3.f * s), b1(p.x + w - 3.f * s, p.y + h - 3.f * s);
    if (power) DL()->AddRectFilled(b0, b1, hovPwr ? Lighten(col::GlobalOn, 0.15f) : col::GlobalOn, r);
    else if (hovPwr) DL()->AddRectFilled(b0, b1, col::ButtonOffHover, r);
    const ImU32 ic = power ? col::Text : col::TextDim;
    if (!iconKey || !ExternalIcon(DL(), ImVec2((b0.x + b1.x) * 0.5f, (b0.y + b1.y) * 0.5f), ic, iconKey, 0.92f))
        IconCentered(b0, b1, ic, ICON_POWER, 0.92f);
    return result;
}

// -----------------------------------------------------------------------------
void DisabledVeil(ImVec2 a, ImVec2 b)
{
    if (b.x <= a.x || b.y <= a.y) return;
    ImGui::GetWindowDrawList()->AddRectFilled(a, b, (col::DisabledVeil & 0x00FFFFFFu) | (0xA8u << IM_COL32_A_SHIFT));
}

void FreezeIcon(ImVec2 a, ImVec2 b, ImU32 color)
{
    // Flocon de neige : six branches (tous les 60°), chacune avec un petit « V » aux deux tiers
    const float s = S();
    const ImVec2 c(std::floor((a.x + b.x) * 0.5f) + 0.5f, std::floor((a.y + b.y) * 0.5f) + 0.5f);
    const float r = std::floor(std::min(b.x - a.x, b.y - a.y) * 0.34f), th = std::max(1.f, 1.4f * s);
    const float branch = r * 0.58f, twig = r * 0.36f;
    for (int k = 0; k < 6; ++k)
    {
        const float ang = 1.5707963f + k * 1.0471976f;   // départ vertical, puis tous les 60°
        const ImVec2 d(std::cos(ang), std::sin(ang));
        DL()->AddLine(c, ImVec2(c.x + d.x * r, c.y + d.y * r), color, th);
        const ImVec2 m(c.x + d.x * branch, c.y + d.y * branch);
        for (const float side : { -0.7853982f, 0.7853982f })   // ±45° par rapport à la branche
        {
            const float ta = ang + side;
            DL()->AddLine(m, ImVec2(m.x + std::cos(ta) * twig, m.y + std::sin(ta) * twig), color, th);
        }
    }
}

SlotHit GroupSlot(const char* id, const char* name, int state, bool chainOff, bool open, ImU32 color)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = metric::SectionHeight * s;   // hauteur de l'en-tête « Inserts »
    const ImVec2 p = ImGui::GetCursorScreenPos();
    SlotHit hit = SlotHit::None;

    // Zones (en x) : nom (avec la flèche) | power ; pas de flèche de menu (clic droit)
    const float wPow = h, xPow = p.x + w - wPow;
    const float wName = std::max(1.f, xPow - p.x);

    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(ImVec2(xPow, p.y));
    if (ImGui::InvisibleButton("##pwr", ImVec2(wPow, h))) hit = SlotHit::Power;
    const bool hovPow = ImGui::IsItemHovered();
    ImGui::SetCursorScreenPos(p);
    if (ImGui::InvisibleButton("##name", ImVec2(wName, h))) hit = SlotHit::Name;   // dernier item : la zone du nom
    const bool hovName = ImGui::IsItemHovered();
    const ImGuiLastItemData nameItem = GImGui->LastItemData;
    ImGui::PopID();
    if (hovPow) Tooltip(state == 1 ? "Bypass" : "Activate");

    // Boîte comme l'en-tête de section (arrondi, liseré clair en haut), dans la couleur du groupe
    const bool on = state == 1 && !chainOff;
    ImU32 bg = on ? color : col::SlotOff;
    if (hovName || hovPow) bg = Lighten(bg, 0.08f);
    const float r = metric::Rounding * s;
    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, r);
    DL()->AddLine(ImVec2(p.x + r, p.y + 0.5f), ImVec2(p.x + w - r, p.y + 0.5f), Lighten(bg, 0.16f), 1.f);
    if (ImGui::GetDragDropPayload() && hovName)
        DL()->AddRect(p, ImVec2(p.x + w, p.y + h), col::Accent, r, 0, 1.5f * s);

    // Flèche (triangle) comme l'en-tête « Inserts »
    const ImU32 arrow = on ? Lighten(col::Text, -0.12f) : col::TextDim;
    const float cx = p.x + 9.f * s, cy = p.y + h * 0.5f, a = 3.2f * s;
    if (open) DL()->AddTriangleFilled(ImVec2(cx - a, cy - a * 0.55f), ImVec2(cx + a, cy - a * 0.55f),
                                      ImVec2(cx, cy + a * 0.65f), arrow);
    else      DL()->AddTriangleFilled(ImVec2(cx - a * 0.55f, cy - a), ImVec2(cx + a * 0.65f, cy),
                                      ImVec2(cx - a * 0.55f, cy + a), arrow);
    const float fs = ImGui::GetFontSize();
    TextAt(Bold(), ImVec2(p.x + 17.f * s, std::floor(cy - fs * 0.5f)), on ? col::Text : col::TextDim, name, xPow - 2.f * s);

    IconCentered(ImVec2(xPow, p.y), ImVec2(xPow + wPow, p.y + h), hovPow ? col::Text : (on ? col::Text : col::TextDim), ICON_POWER, 0.9f);

    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 1.f * s));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 1.f * s));
    GImGui->LastItemData = nameItem;
    return hit;
}

SlotHit InsertSlot(const char* id, const char* name, int state, bool chainOff, int slotNumber, int sidechain, ImU32 onColor)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = (metric::RowHeight - 2.f) * s;
    const float r = 2.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool filled = state != 0;
    const bool compact = w < 130.f * s;   // Channel étroit : boutons plus étroits
    SlotHit hit = SlotHit::None;

    // Zones (en x) : power | éditer | nom | menu
    const float xPow  = p.x,              wPow  = filled ? h : 0.f;
    // Pas de bouton « éditer » : clic sur le nom = interface du plugin
    // Menu toujours là (flèche visible même sur une bande étroite), plus étroit en compact
    const float wMenu = filled ? (compact ? std::floor(h * 0.7f) : h) : 0.f, xMenu = p.x + w - wMenu;
    // Side-chain : bouton juste avant le menu (toujours visible s'il est actif, sinon au survol)
    const float wSc = (filled && sidechain >= 0 && (!compact || sidechain > 0)) ? (compact ? std::floor(h * 0.8f) : h) : 0.f, xSc = xMenu - wSc;
    const float xName = xPow + wPow,       wName = std::max(1.f, xSc - xName);

    ImGui::PushID(id);
    bool hovPow = false, hovMenu = false, hovSc = false;
    if (wPow > 0)  { ImGui::SetCursorScreenPos(ImVec2(xPow, p.y));  if (ImGui::InvisibleButton("##pwr",  ImVec2(wPow, h)))  hit = SlotHit::Power; hovPow  = ImGui::IsItemHovered(); }
    if (wMenu > 0) { ImGui::SetCursorScreenPos(ImVec2(xMenu, p.y)); if (ImGui::InvisibleButton("##menu", ImVec2(wMenu, h))) hit = SlotHit::Menu;  hovMenu = ImGui::IsItemHovered(); }
    if (wSc > 0)   { ImGui::SetCursorScreenPos(ImVec2(xSc, p.y));   if (ImGui::InvisibleButton("##sc", ImVec2(wSc, h)))     hit = SlotHit::SideChain; hovSc = ImGui::IsItemHovered(); }
    ImGui::SetCursorScreenPos(ImVec2(xName, p.y));
    if (ImGui::InvisibleButton("##name", ImVec2(wName, h))) hit = SlotHit::Name;   // dernier item : la zone du nom
    const bool hovName = ImGui::IsItemHovered();
    const ImGuiLastItemData nameItem = GImGui->LastItemData;   // rendu comme « dernier item » à la fin
    ImGui::PopID();
    const bool hov = hovPow || hovMenu || hovName || hovSc;

    if (hovMenu) Tooltip("Insert options");
    if (hovSc) Tooltip(sidechain > 0 ? "Side-chain active: routing..." : "Side-chain routing...");

    // Fond
    ImU32 bg = col::SlotEmpty;
    if (state == 1) bg = chainOff ? col::SlotOff : (onColor ? onColor : col::SlotOn);
    if (state == 2) bg = col::SlotOff;
    if (hov) bg = Lighten(bg, 0.08f);
    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, filled ? r : 0.f);
    if (filled) DL()->AddLine(ImVec2(p.x + r, p.y + 0.5f), ImVec2(p.x + w - r, p.y + 0.5f), Lighten(bg, 0.14f), 1.f);
    else        DL()->AddLine(ImVec2(p.x, p.y + h - 0.5f), ImVec2(p.x + w, p.y + h - 0.5f), col::SlotLine, 1.f);
    if (ImGui::GetDragDropPayload() && hovName)
        DL()->AddRect(p, ImVec2(p.x + w, p.y + h), col::Accent, r, 0, 1.5f * s);

    const float fs = ImGui::GetFontSize();
    const float ty = std::floor(p.y + (h - fs) * 0.5f);
    const ImU32 fg = (state == 1 && !chainOff) ? col::Text : col::TextDim;

    if (filled)
    {
        IconCentered(ImVec2(xPow, p.y), ImVec2(xPow + wPow, p.y + h), hovPow ? col::Text : fg, ICON_POWER, 0.9f);
        if (wMenu > 0)
            IconCentered(ImVec2(xMenu, p.y), ImVec2(xMenu + wMenu, p.y + h), hovMenu ? col::Text : col::TextDim, ICON_CHEVRON_DOWN, 0.54f);
        TextAt(Regular(), ImVec2(xName + 2.f * s, ty), fg, name, xSc - 2.f * s);
        // Side-chain : orange quand des sources arrivent, sinon discret (au survol du slot)
        if (wSc > 0 && (sidechain > 0 || hov))
        {
            const ImU32 kOrange = IM_COL32(0xF0, 0x8A, 0x24, 255);
            if (sidechain > 0) DL()->AddRectFilled(ImVec2(xSc + 2.f * s, p.y + 2.f * s), ImVec2(xSc + wSc - 2.f * s, p.y + h - 2.f * s),
                                                   hovSc ? Lighten(kOrange, 0.12f) : kOrange, r);
            IconCentered(ImVec2(xSc, p.y), ImVec2(xSc + wSc, p.y + h),
                         sidechain > 0 ? IM_COL32(0x20, 0x20, 0x22, 255) : (hovSc ? col::Text : col::TextDim), ICON_LOG_IN, 0.6f);
        }
    }
    else
    {
        if (hovName) IconCentered(p, ImVec2(p.x + h, p.y + h), col::TextDim, ICON_PLUS, 0.9f);
        if (slotNumber > 0)
        {
            char num[8];
            std::snprintf(num, sizeof(num), "%d", slotNumber);
            const float nw = TextSize(Regular(), num).x;
            TextAt(Regular(), ImVec2(p.x + w - nw - 5.f * s, ty), IM_COL32(255, 255, 255, 45), num);
        }
    }
    // L'item suivant commence sous le slot, avec 1 px d'écart
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 1.f * s));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 1.f * s));
    // Le « dernier item » redevient la zone du nom : l'appelant y attache le glisser-déposer, la cible
    // de dépôt et le menu contextuel (sinon ils visaient le Dummy ci-dessus et ne marchaient jamais)
    GImGui->LastItemData = nameItem;
    return hit;
}

SlotHit SendSlot(const char* id, const char* name, bool active, float* levelPos, float resetPos,
                 const char* valueText, bool* levelChanged, int sendMode)
{
    // Boîte de send façon Cubase, entièrement colorée (orange post-fader, bleu pré-fader, gris coupé),
    // deux lignes : nom en haut, barre de niveau en bas (valeur à droite). Au survol, le nom laisse la
    // place aux boutons : on / off, pré / post-fader, flèche (choix de la destination).
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h1 = std::floor((metric::RowHeight - 2.f) * s);   // ligne du nom / des boutons
    const float hb = std::floor(h1 * 0.78f);                       // ligne de la barre de niveau
    const float r = 2.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 q(p.x + w, p.y + h1 + hb);
    const ImGuiIO& io = ImGui::GetIO();
    SlotHit hit = SlotHit::None;
    *levelChanged = false;
    const bool pre = sendMode == 1 || sendMode == 3;
    const bool hovBox = ImGui::IsMouseHoveringRect(p, q) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

    ImGui::PushID(id);
    // Ligne du haut : boutons (actifs au survol seulement)
    bool hovPow = false, hovPre = false, hovMenu = false;
    if (hovBox)
    {
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("##pwr", ImVec2(h1, h1))) hit = SlotHit::Power;
        hovPow = ImGui::IsItemHovered();
        if (hovPow) Tooltip(active ? "Deactivate Send" : "Activate Send");
        if (sendMode >= 0)
        {
            ImGui::SetCursorScreenPos(ImVec2(p.x + h1, p.y));
            if (ImGui::InvisibleButton("##pre", ImVec2(h1, h1))) hit = SlotHit::Pre;
            hovPre = ImGui::IsItemHovered();
            if (hovPre)
                Tooltip(sendMode == 0 ? "Post-Fader Send.\nClick to move to pre-fader position."
                                  : sendMode == 1 ? "Pre-FX Send.\nClick to move to post-fader position."
                                                  : "Pre-Fader Send.\nClick to move to post-fader position.");
        }
        ImGui::SetCursorScreenPos(ImVec2(q.x - h1, p.y));
        if (ImGui::InvisibleButton("##dest", ImVec2(h1, h1))) hit = SlotHit::Menu;
        hovMenu = ImGui::IsItemHovered();
        if (hovMenu) Tooltip("Select Destination");
    }
    // Ligne du bas : niveau (glisser, molette, double-clic / Alt+clic = 0 dB)
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h1));
    ImGui::InvisibleButton("##level", ImVec2(std::max(1.f, w), hb));
    const ImGuiID levelId = ImGui::GetItemID();
    const bool hovLevel = ImGui::IsItemHovered();
    const bool act = ImGui::IsItemActive();
    ImGui::PopID();

    if (hovLevel && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                     (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { *levelPos = resetPos; *levelChanged = true; }
    else if (act && io.MouseDelta.x != 0.f)
    { *levelPos = std::clamp(*levelPos + io.MouseDelta.x / std::max(1.f, w) * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f); *levelChanged = true; }
    else if (hovBox && io.MouseWheel != 0.f)
    { *levelPos = std::clamp(*levelPos + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f); *levelChanged = true; }
    if (*levelChanged) ImGui::MarkItemEdited(levelId);
    if (hovLevel && !act) Tooltip("Drag: send level  (Shift = fine, double-click = 0 dB)");
    if (hovBox && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) hit = SlotHit::Context;

    // Boîte et barre
    ImU32 bg = !active ? col::SlotOff : pre ? col::SendPre : col::SendPost;
    ImU32 bar = !active ? Lighten(col::SlotOff, 0.18f) : pre ? col::SendPreBar : col::SendPostBar;
    if (hovBox) bg = Lighten(bg, 0.06f);
    DL()->AddRectFilled(p, q, bg, r);
    const float bx0 = p.x + 1.f * s, bx1 = q.x - 1.f * s, by0 = p.y + h1, by1 = q.y - 1.f * s;
    DL()->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + (bx1 - bx0) * (*levelPos), by1), act ? Lighten(bar, 0.08f) : bar, r);
    const float fs = ImGui::GetFontSize();
    const ImU32 fg = active ? col::Text : col::TextDim;
    const float vw = TextSize(Regular(), valueText).x;
    TextAt(Regular(), ImVec2(std::floor(bx1 - vw - 3.f * s), std::floor(by0 + (by1 - by0 - fs) * 0.5f)), fg, valueText);

    if (!hovBox)
    {
        // Au repos : le nom
        TextAt(Regular(), ImVec2(p.x + 4.f * s, std::floor(p.y + (h1 - fs) * 0.5f)), fg, name, q.x - 3.f * s);
    }
    else
    {
        // Au survol : on / off, pré / post, flèche
        const ImU32 ic = col::Text;
        const ImVec2 pa(p.x + 2.f * s, p.y + 2.f * s), pb(p.x + h1 - 2.f * s, p.y + h1 - 2.f * s);
        DL()->AddRectFilled(pa, pb, hovPow ? IM_COL32(255, 255, 255, 60) : IM_COL32(255, 255, 255, 28), r);
        IconCentered(pa, pb, active ? ic : col::TextDim, ICON_POWER, 0.85f);
        if (sendMode >= 0)
        {
            // Icône pré / post : demi-disque (côté plein = avant le fader)
            const ImVec2 c(p.x + h1 * 1.5f, p.y + h1 * 0.5f);
            const float rr = h1 * 0.26f;
            if (hovPre) DL()->AddRectFilled(ImVec2(p.x + h1 + 2.f * s, p.y + 2.f * s), ImVec2(p.x + 2.f * h1 - 2.f * s, p.y + h1 - 2.f * s),
                                            IM_COL32(255, 255, 255, 40), r);
            DL()->AddCircle(c, rr, ic, 16, 1.2f * s);
            DL()->PathArcTo(c, rr, pre ? 3.14159265f * 0.5f : -3.14159265f * 0.5f, pre ? 3.14159265f * 1.5f : 3.14159265f * 0.5f, 12);
            DL()->PathFillConvex(ic);
        }
        const ImVec2 ma(q.x - h1, p.y), mb(q.x, p.y + h1);
        if (hovMenu) DL()->AddRectFilled(ImVec2(ma.x + 2.f * s, ma.y + 2.f * s), ImVec2(mb.x - 2.f * s, mb.y - 2.f * s), IM_COL32(255, 255, 255, 40), r);
        const ImVec2 mc((ma.x + mb.x) * 0.5f, (ma.y + mb.y) * 0.5f);
        const float t = h1 * 0.2f;
        DL()->AddTriangleFilled(ImVec2(mc.x - t, mc.y - t * 0.5f), ImVec2(mc.x + t, mc.y - t * 0.5f), ImVec2(mc.x, mc.y + t * 0.6f), ic);
    }

    // Dernier item soumis = la barre de niveau (fin d'un réglage : point d'annulation chez l'appelant) ;
    // l'item suivant (autre send, emplacement libre) part sous la boîte
    ImGui::SetCursorScreenPos(ImVec2(p.x, q.y + 2.f * s));
    return hit;
}

bool EmptySendSlot(const char* id)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h1 = std::floor((metric::RowHeight - 2.f) * s);
    const float h = h1 + std::floor(h1 * 0.78f);   // même hauteur qu'une boîte de send
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered();
    DL()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), hov ? Lighten(col::SlotEmpty, 0.08f) : col::SlotEmpty, 2.f * s);
    if (hov)
    {
        IconCentered(p, ImVec2(p.x + h1, p.y + h1), col::TextDim, ICON_PLUS, 0.9f);
        Tooltip("Select Destination");
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 2.f * s));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 2.f * s));
    return clicked;
}

// -----------------------------------------------------------------------------
namespace {
// Graduations du fader (courbe du fader) et du vu-mètre (sa propre échelle), comme Cubase.
// -150 = -inf (bas de la course).
const float kFaderMarks[] = { 12.f, 6.f, 0.f, -5.f, -10.f, -15.f, -20.f, -30.f, -40.f, -150.f };
const float kMeterMarks[] = { 0.f, -6.f, -12.f, -18.f, -24.f, -30.f, -40.f, -50.f };

// Texte d'une graduation : sans signe (6, 0, 5, 10...), infini en bas
void MarkText(float db, char* t, size_t n)
{
    if (db <= -149.f)
    {
        const bool inf = Regular()->FindGlyphNoFallback((ImWchar)0x221E) != nullptr;
        std::snprintf(t, n, "%s", inf ? "\xE2\x88\x9E" : "oo");
    }
    else std::snprintf(t, n, "%d", (int)std::lround(std::fabs(db)));
}

// Course commune au fader, au vu-mètre et aux graduations
struct Course { float top, bottom; float y(float pos) const { return bottom - pos * (bottom - top); } };
Course CourseOf(float y0, float height)
{
    const float half = FaderCapHeight() * 0.5f;
    return { y0 + half, y0 + height - half };
}
} // namespace

float FaderCapHeight() { return 40.f * S(); }
float FaderLabelWidth() { return 16.f * S(); }

float MeterDbToPos(float db)
{
    // Points relevés sur le vu-mètre de l'inspecteur de Cubase (0 dB en haut de la course)
    static const float kDb[]  = { 0.f, -6.f,   -12.f,  -18.f,  -24.f,  -30.f,  -40.f,  -50.f,  -60.f };
    static const float kPos[] = { 1.f, 0.868f, 0.729f, 0.594f, 0.458f, 0.342f, 0.188f, 0.080f, 0.f };
    // Zone de clip au-dessus de 0 dB (0..+6 dB, en rouge) : le haut de la course lui est réservé
    constexpr float kClipZone = 0.06f;
    if (db >= 0.f) return std::min(1.f, 1.f - kClipZone + db / 6.f * kClipZone);
    for (int i = 1; i < 9; ++i)
        if (db >= kDb[i])
            return (kPos[i] + (db - kDb[i]) / (kDb[i - 1] - kDb[i]) * (kPos[i - 1] - kPos[i])) * (1.f - kClipZone);
    return 0.f;
}

bool VFader(const char* id, float* pos, float width, float height, float resetPos, float (*dbToPos)(float),
            bool labels)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const Course c = CourseOf(p.y, height);
    bool changed = false;

    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { *pos = resetPos; changed = true; }
    else if (act && io.MouseDelta.y != 0.f)
    {
        const float range = std::max(1.f, c.bottom - c.top);
        *pos = std::clamp(*pos - io.MouseDelta.y / range * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f);
        changed = true;
    }
    else if (hov && io.MouseWheel != 0.f)
    { *pos = std::clamp(*pos + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f); changed = true; }
    if (changed) ImGui::MarkItemEdited(iid);

    ImDrawList* dl = DL();
    const float cx = std::floor(p.x + (width - (labels ? FaderLabelWidth() : 0.f)) * 0.5f);

    // Course sombre + rainure fine + graduations du fader à droite de la rainure (comme Cubase :
    // traits sur toute la largeur, chiffres à droite quand il y a la place)
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col::FaderZone, 2.f * s);
    dl->AddRectFilled(ImVec2(cx - 1.f * s, c.top), ImVec2(cx + 1.f * s, c.bottom), col::FaderRail);
    const float labelW = labels ? FaderLabelWidth() : 0.f;
    const float tickX1 = p.x + width - labelW - 4.f * s;
    const float fsL = ImGui::GetFontSize() * 0.8f;
    float lastLabelY = -1e9f;
    for (float db : kFaderMarks)
    {
        const float y = std::floor(c.y(dbToPos(db))) + 0.5f;
        dl->AddLine(ImVec2(cx + 4.f * s, y), ImVec2(std::max(cx + 8.f * s, tickX1), y),
                    db == 0.f ? col::TextDim : col::FaderTick, 1.f);
        if (!labels || y - lastLabelY < fsL - 1.f * s) continue;   // chiffres qui se chevauchent : sautés
        lastLabelY = y;
        char t[8];
        MarkText(db, t, sizeof(t));
        const ImVec2 ts = Regular()->CalcTextSizeA(fsL, FLT_MAX, 0.f, t);
        dl->AddText(Regular(), fsL, ImVec2(p.x + width - 3.f * s - ts.x, std::floor(y - ts.y * 0.5f)),
                    db == 0.f ? col::Text : col::TextDim, t);
    }

    // Curseur ivoire, étroit et haut (proportions de Cubase : ~1 x 3)
    const float capW = std::min(width - 6.f * s, 15.f * s), capH = FaderCapHeight();
    const float y = std::floor(c.y(*pos));
    const ImVec2 c0(cx - std::floor(capW * 0.5f), y - capH * 0.5f), c1(c0.x + capW, y + capH * 0.5f);
    const float k = act ? 0.06f : (hov ? 0.03f : 0.f);   // léger éclaircissement au survol / glisser
    auto L = [&](ImU32 v) { return k > 0.f ? Lighten(v, k) : v; };
    const float band = 2.f * s;

    dl->AddRectFilled(ImVec2(c0.x + 1.f * s, c0.y + 2.f * s), ImVec2(c1.x + 1.f * s, c1.y + 3.f * s), IM_COL32(0, 0, 0, 110), 2.f * s);
    dl->AddRectFilled(c0, ImVec2(c1.x, c0.y + band), L(col::CapTop));
    dl->AddRectFilledMultiColor(ImVec2(c0.x, c0.y + band), ImVec2(c1.x, y - 0.75f * s),
                                L(col::CapUpper), L(col::CapUpper), L(col::CapUpper2), L(col::CapUpper2));
    dl->AddRectFilledMultiColor(ImVec2(c0.x, y + 0.75f * s), ImVec2(c1.x, c1.y - band),
                                L(col::CapLower), L(col::CapLower), L(col::CapLower2), L(col::CapLower2));
    dl->AddRectFilled(ImVec2(c0.x, c1.y - band), c1, L(col::CapBottom));
    dl->AddRectFilled(ImVec2(c0.x, y - 0.75f * s), ImVec2(c1.x, y + 0.75f * s), col::CapLine);   // ligne centrale
    dl->AddRectFilled(ImVec2(c1.x - 1.5f * s, c0.y), c1, IM_COL32(60, 58, 40, 90));                  // ombre côté droit
    dl->AddLine(ImVec2(c0.x, c1.y + 0.5f), ImVec2(c1.x, c1.y + 0.5f), col::CapShadow, 1.f);
    return changed;
}

// -----------------------------------------------------------------------------
void MeterFillV(ImDrawList* dl, float x0, float x1, float yBottom, float yTop, float levelDb, float (*posOf)(float))
{
    const auto& st = theme::MeterStops();
    auto y = [&](float db) { return yBottom - std::clamp(posOf(db), 0.f, 1.f) * (yBottom - yTop); };
    // Bornes : bas de la course, repères sous le niveau, niveau. Les segments sont dessinés au fil des
    // bornes (borne précédente -> suivante), sans tableau intermédiaire : pas d'allocation par vu-mètre
    // et par image (des centaines de vu-mètres dans la MixConsole et la liste des pistes).
    float lo = -150.f;
    auto segment = [&](float hi) {
        const float ylo = y(lo), yhi = y(hi);
        if (ylo - yhi >= 0.5f)
        {
            // Juste au-dessus de lo / juste en dessous de hi (un repère a deux couleurs)
            ImU32 cLo = theme::MeterColorAt(lo), cHi = theme::MeterColorAt(hi);
            for (const theme::MeterStop& m : st)
            {
                if (m.db == lo) cLo = m.above;
                if (m.db == hi) cHi = m.below;
            }
            dl->AddRectFilledMultiColor(ImVec2(x0, yhi), ImVec2(x1, ylo), cHi, cHi, cLo, cLo);
        }
        lo = hi;
    };
    for (const theme::MeterStop& m : st) if (m.db > -150.f && m.db < levelDb) segment(m.db);
    segment(levelDb);
}

namespace {
float EditorPos(float db) { return (std::max(db, -60.f) + 60.f) / 66.f; }   // -60 .. +6 dB, linéaire
}

void MeterColorEditor()
{
    const float s = S();
    auto& st = theme::MeterStops();
    static int sel = 0;
    static bool dirty = false;
    bool changed = false;
    sel = std::clamp(sel, 0, (int)st.size() - 1);

    const float H = 300.f * s, scaleW = 26.f * s, barW = 34.f * s, tagW = 62.f * s, tagH = 18.f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(scaleW + barW + 14.f * s + tagW, H));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float top = p.y + 8.f * s, bottom = p.y + H - 8.f * s;
    auto Y = [&](float db) { return bottom - EditorPos(db) * (bottom - top); };

    // Graduations
    const float fs = ImGui::GetFontSize() * 0.8f;
    for (float db : { 6.f, 0.f, -6.f, -12.f, -18.f, -24.f, -30.f, -40.f, -50.f, -60.f })
    {
        char t[8];
        if (db > 0.f) std::snprintf(t, sizeof(t), "+%d", (int)db);
        else          std::snprintf(t, sizeof(t), "%d", (int)db);   // 0, -6, -12... (signe visible)
        const float yy = std::floor(Y(db)) + 0.5f;
        dl->AddText(Regular(), fs, ImVec2(p.x, yy - fs * 0.5f), col::TextDim, t);
        dl->AddLine(ImVec2(p.x + scaleW - 8.f * s, yy), ImVec2(p.x + scaleW - 2.f * s, yy), db == 0.f ? col::MeterClip : col::TextDim, 1.f);
    }
    // Aperçu du vu-mètre (plein)
    const float bx = p.x + scaleW;
    dl->AddRectFilled(ImVec2(bx - 3.f * s, top - 3.f * s), ImVec2(bx + barW + 3.f * s, bottom + 3.f * s), IM_COL32(0x45, 0x46, 0x48, 255), 4.f * s);
    MeterFillV(dl, bx, bx + barW, bottom, top, 6.f, &EditorPos);

    // Repères : étiquettes « -6.0 » à droite, glisser verticalement (Shift = fin), clic = choisir
    const float tx = bx + barW + 10.f * s;
    for (int i = 0; i < (int)st.size(); ++i)
    {
        const float yy = std::floor(Y(st[i].db));
        const ImVec2 a(tx, yy - tagH * 0.5f), b2(tx + tagW, yy + tagH * 0.5f);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton("##stop", ImVec2(tagW, tagH));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) sel = i;
        if (act && ImGui::GetIO().MouseDelta.y != 0.f)
        {
            const float per = 66.f / std::max(1.f, bottom - top);
            float db = st[i].db - ImGui::GetIO().MouseDelta.y * per * (ImGui::GetIO().KeyShift ? 0.2f : 1.f);
            st[i].db = std::clamp(db, -60.f, 6.f);
            changed = true;
        }
        if (hov) Tooltip("Drag: move (Shift: fine)\nClick: edit its colors below");
        ImGui::PopID();
        // Étiquette en flèche + petites pastilles de couleur sur le bord du vu-mètre
        const bool on = i == sel;
        const ImU32 bg = on ? IM_COL32(0xF2, 0xF2, 0xF2, 255) : (hov ? IM_COL32(0xD8, 0xD8, 0xD8, 255) : IM_COL32(0xB8, 0xB9, 0xBA, 255));
        const ImVec2 pts[5] = { ImVec2(tx - 7.f * s, yy), ImVec2(tx, a.y), ImVec2(b2.x, a.y), ImVec2(b2.x, b2.y), ImVec2(tx, b2.y) };
        dl->AddConvexPolyFilled(pts, 5, bg);
        char t[16];
        if (st[i].db <= -59.95f) std::snprintf(t, sizeof(t), "-oo");
        else std::snprintf(t, sizeof(t), "%.1f", st[i].db);
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(b2.x - ts.x - 5.f * s, yy - ts.y * 0.5f), IM_COL32(0x10, 0x10, 0x10, 255), t);
        dl->AddRectFilled(ImVec2(bx + barW + 1.f * s, yy - 5.f * s), ImVec2(bx + barW + 6.f * s, yy), st[i].above);
        dl->AddRectFilled(ImVec2(bx + barW + 1.f * s, yy), ImVec2(bx + barW + 6.f * s, yy + 5.f * s), st[i].below);
        if (on) dl->AddLine(ImVec2(bx, yy + 0.5f), ImVec2(bx + barW, yy + 0.5f), IM_COL32(255, 255, 255, 200), 1.f);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + H + 4.f * s));

    // Repère choisi : niveau et couleurs
    sel = std::clamp(sel, 0, (int)st.size() - 1);
    theme::MeterStop& m = st[sel];
    auto edit = [&](const char* label, ImU32& c)
    {
        float f[3] = { (c & 255) / 255.f, ((c >> 8) & 255) / 255.f, ((c >> 16) & 255) / 255.f };
        if (ImGui::ColorEdit3(label, f, ImGuiColorEditFlags_NoInputs))
        {
            c = col::rgb((unsigned)(f[0] * 255.f + 0.5f), (unsigned)(f[1] * 255.f + 0.5f), (unsigned)(f[2] * 255.f + 0.5f));
            changed = true;
        }
    };
    ImGui::SetNextItemWidth(90.f * s);
    if (ImGui::DragFloat("Level (dB)", &m.db, 0.1f, -60.f, 6.f, "%.1f")) changed = true;
    edit("Color above", m.above);
    ImGui::SameLine(0.f, 14.f * s);
    edit("Color below", m.below);

    if (ImGui::Button(ICON_PLUS " Add"))
    {
        const float lo = m.db, hi = sel + 1 < (int)st.size() ? st[sel + 1].db : 6.f;
        const float db = sel + 1 < (int)st.size() ? (lo + hi) * 0.5f : std::max(-60.f, lo - 6.f);
        const ImU32 c = theme::MeterColorAt(db);
        st.push_back({ db, c, c });
        sel = (int)st.size() - 1;
        changed = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(st.size() <= 2);
    if (ImGui::Button(ICON_TRASH_2 " Remove")) { st.erase(st.begin() + sel); sel = 0; changed = true; }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) { st = theme::DefaultMeterStops(); sel = 0; changed = true; }

    if (changed)
    {
        // Garder l'ordre (dB croissant) en suivant le repère choisi
        const float selDb = st[std::clamp(sel, 0, (int)st.size() - 1)].db;
        const ImU32 selA = st[std::clamp(sel, 0, (int)st.size() - 1)].above;
        std::stable_sort(st.begin(), st.end(), [](const theme::MeterStop& x, const theme::MeterStop& y) { return x.db < y.db; });
        for (int i = 0; i < (int)st.size(); ++i) if (st[i].db == selDb && st[i].above == selA) { sel = i; break; }
        theme::Touch();
        dirty = true;
    }
    if (dirty && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        theme::SaveSettings();
        dirty = false;
    }
}

void MeterContextMenu(const char* popupId)
{
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup(popupId);
    else if (ImGui::IsItemHovered()) Tooltip("Click: reset clip indicator (Alt+click: all tracks)\nRight-click: meter colors");
    if (ImGui::BeginPopup(popupId))
    {
        ImGui::TextDisabled("Meter colors");
        ImGui::Separator();
        MeterColorEditor();
        ImGui::EndPopup();
    }
}

void VMeter(const float* peaks, const float* holds, int channels, float width, float height,
            float (*dbToPos)(float), bool clipped)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##vmeter", ImVec2(width, height), ImGuiButtonFlags_MouseButtonRight);
    MeterContextMenu("##metercolors");
    ImDrawList* dl = DL();
    const Course c = CourseOf(p.y, height);

    dl->AddRectFilled(ImVec2(p.x, c.top - 2.f * s), ImVec2(p.x + width, c.bottom + 1.f * s), col::MeterBg);
    const int n = std::max(1, channels);
    // Une barre par canal ; en multicanal serré, on supprime l'espace entre les barres
    float gap = 1.f * s;
    if ((width - gap * (n - 1)) / n < 2.f) gap = 0.f;
    const float barW = std::max(1.f, (width - gap * (n - 1)) / n);
    const float pos0 = dbToPos(0.f);
    // Au-dessus de 0 dB, toute la zone de clip s'allume (bien visible, comme Cubase)
    auto lvlDb  = [](float amp) { const float db = 20.f * std::log10(std::max(amp, 1e-8f)); return db > 0.f ? 6.f : db; };
    auto lvlPos = [&](float amp) { return amp > 1e-6f ? std::clamp(dbToPos(lvlDb(amp)), 0.f, 1.f) : 0.f; };

    static float (*s_dbToPos)(float) = nullptr;
    s_dbToPos = dbToPos;
    auto posOf = [](float db) { return s_dbToPos(db); };
    for (int ch = 0; ch < n; ++ch)
    {
        const float x0 = std::floor(p.x + ch * (barW + gap)), x1 = std::floor(p.x + ch * (barW + gap) + barW);
        const float lvl = lvlPos(peaks[ch]);
        if (lvl > 0.f)
        {
            // Zones de couleur du thème (clic droit sur le vu-mètre pour les régler)
            MeterFillV(dl, x0, x1, c.bottom, c.top, lvlDb(peaks[ch]), +posOf);
            dl->AddLine(ImVec2(x0 + 0.5f, c.y(lvl)), ImVec2(x0 + 0.5f, c.bottom), IM_COL32(255, 255, 255, 40), 1.f);   // reflet
        }
        // Crête maintenue : petit trait ; au-dessus de 0 dB, toute la zone de clip reste allumée
        const float h = lvlPos(holds[ch]);
        if (h > 0.f && holds[ch] > 1.f)
        {
            const float yClip = std::floor(c.y(dbToPos(0.f)));
            dl->AddRectFilled(ImVec2(x0, c.top), ImVec2(x1, yClip - 1.f * s), theme::MeterColorAt(6.f));
        }
        else if (h > 0.f)
        {
            const float y = std::floor(c.y(h));
            dl->AddRectFilled(ImVec2(x0, y - 1.f * s), ImVec2(x1, y + 0.5f * s), theme::MeterColorAt(20.f * std::log10(holds[ch])));
        }
    }
    (void)pos0;
    // Clip mémorisé : toute la zone au-dessus de 0 dB reste rouge, sur toute la largeur
    if (clipped)
        dl->AddRectFilled(ImVec2(p.x, c.top), ImVec2(p.x + width, std::floor(c.y(dbToPos(0.f))) - 1.f * s),
                          theme::MeterColorAt(6.f));
    // Filets sombres aux graduations (comme les segments de Cubase)
    for (float db : kMeterMarks)
    {
        const float y = std::floor(c.y(dbToPos(db))) + 0.5f;
        dl->AddLine(ImVec2(p.x, y), ImVec2(p.x + width, y), IM_COL32(29, 20, 21, db == 0.f ? 255 : 170), 1.f);
    }
}

void ValueBox(ImVec2 anchor, const char* text)
{
    const float s = S();
    const float fs = ImGui::GetFontSize();
    const ImVec2 ts = Bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, text);
    const ImVec2 b0(std::floor(anchor.x + 6.f * s), std::floor(anchor.y - ts.y - 10.f * s));
    const ImVec2 b1(b0.x + ts.x + 12.f * s, b0.y + ts.y + 6.f * s);
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    fg->AddRectFilled(ImVec2(b0.x + 1.f * s, b0.y + 1.5f * s), ImVec2(b1.x + 1.f * s, b1.y + 1.5f * s), IM_COL32(0, 0, 0, 90), 2.f * s);
    fg->AddRectFilled(b0, b1, IM_COL32(0xE4, 0xE4, 0xE6, 240), 2.f * s);
    fg->AddText(Bold(), fs, ImVec2(b0.x + 6.f * s, b0.y + 3.f * s), IM_COL32(0x18, 0x18, 0x1A, 255), text);
}

void DbScale(float width, float height, float (*dbToPos)(float))
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    const Course c = CourseOf(p.y, height);
    const float fs = ImGui::GetFontSize() * 0.8f;
    float lastY = -1e9f;
    for (float db : kMeterMarks)
    {
        const float y = c.y(dbToPos(db));
        if (y - lastY < fs - 1.f * s) continue;   // course courte : on saute les chiffres qui se chevauchent
        lastY = y;
        char t[8];
        MarkText(db, t, sizeof(t));   // 0, 6, 12... sans signe, comme Cubase
        const ImVec2 ts = Regular()->CalcTextSizeA(fs, FLT_MAX, 0.f, t);
        DL()->AddText(Regular(), fs, ImVec2(p.x + 2.f * s, std::floor(y - ts.y * 0.5f)),
                      db == 0.f ? col::Text : col::TextDim, t);
    }
}

void Tooltip(const char* fmt, ...)
{
    // Comme SetTooltip : remplace l'info-bulle déjà demandée pendant cette frame
    if (!ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_None)) return;
    const ImGuiStyle& st = ImGui::GetStyle();
    const float viewW = ImGui::GetMainViewport()->WorkSize.x;
    // Largeur du texte : la fenêtre moins les marges de l'info-bulle et l'espace gardé au bord
    const float wrapW = std::max(120.f * S(), viewW - 2.f * st.WindowPadding.x - 2.f * st.DisplaySafeAreaPadding.x - 8.f * S());
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapW);
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

bool ValueRow(const char* id, const char* icon, const char* value, const char* label, bool enabled, ImU32 fill)
{
    const float s = S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = metric::RowHeight * s;
    ImVec2 p = ImGui::GetCursorScreenPos();
    // Deux champs à la suite partagent leur bord (comme les champs Input / Output de Cubase)
    static float s_lastBottom = -1e9f;
    static int   s_lastFrame = -1;
    if (s_lastFrame == ImGui::GetFrameCount() && std::fabs(p.y - s_lastBottom) < 6.f * s)
    { p.y = s_lastBottom - 1.f; ImGui::SetCursorScreenPos(p); }
    s_lastFrame = ImGui::GetFrameCount();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered();
    s_lastBottom = p.y + h;

    const ImVec2 q(p.x + w, p.y + h);
    ImU32 bg = hov ? col::FieldHover : col::FieldBg;
    if (fill)   // fond coloré : un peu plus clair au survol
    {
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(fill);
        if (hov) { c.x += (1.f - c.x) * 0.15f; c.y += (1.f - c.y) * 0.15f; c.z += (1.f - c.z) * 0.15f; }
        bg = ImGui::ColorConvertFloat4ToU32(c);
    }
    DL()->AddRectFilled(p, q, bg, 2.f * s);
    DL()->AddRect(p, q, col::FieldBorder, 2.f * s);
    const float fs = ImGui::GetFontSize();
    const float ty = std::floor(p.y + (h - fs) * 0.5f);
    float x = p.x + 6.f * s;
    if (icon && *icon)
    {
        IconCentered(ImVec2(x, p.y), ImVec2(x + 14.f * s, q.y), fill ? col::FieldBg : col::TextDim, icon);
        x += 20.f * s;
    }
    const float arrowX = q.x - 12.f * s;
    const ImU32 vc = fill ? col::FieldBg : enabled ? col::Text : col::TextDim;
    if (label && *label)   // [icône  libellé ....... valeur ▼]
    {
        const ImVec2 vs = TextSize(Regular(), value);
        const float vx = std::max(x + 40.f * s, arrowX - 10.f * s - vs.x);
        TextAt(Regular(), ImVec2(x, ty), col::TextDim, label, vx - 8.f * s);
        TextAt(Regular(), ImVec2(vx, ty), vc, value, arrowX - 8.f * s);
    }
    else TextAt(Regular(), ImVec2(x, ty), vc, value, arrowX - 8.f * s);
    const float a = 3.5f * s, cy = (p.y + q.y) * 0.5f;
    DL()->AddTriangleFilled(ImVec2(arrowX - a, cy - a * 0.6f), ImVec2(arrowX + a, cy - a * 0.6f), ImVec2(arrowX, cy + a * 0.7f), vc);
    return clicked && enabled;
}

void FieldBox(ImVec2 a, ImVec2 b)
{
    const float s = S();
    DL()->AddRectFilled(a, b, col::FieldBg, 2.f * s);
    DL()->AddRect(a, b, col::FieldBorder, 2.f * s);
}

void FieldSeparator(float x0, float x1, float y)
{
    DL()->AddRectFilled(ImVec2(x0, std::floor(y)), ImVec2(x1, std::floor(y) + 1.f), col::FieldBorder);
}

bool LineSlider(const char* id, float* value01, float width, float height, float resetValue01, ImU32 fill)
{
    const float s = S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    const float knobR = 6.f * s;
    const float x0 = p.x + knobR, x1 = p.x + width - knobR;
    bool changed = false;
    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { *value01 = resetValue01; changed = true; }
    else if (act && io.MouseDelta.x != 0.f)
    {
        *value01 = std::clamp(*value01 + io.MouseDelta.x / std::max(1.f, x1 - x0) * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f);
        changed = true;
    }
    else if (hov && io.MouseWheel != 0.f)
    { *value01 = std::clamp(*value01 + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f); changed = true; }
    if (changed) ImGui::MarkItemEdited(iid);

    const float cy = std::floor(p.y + height * 0.5f);
    const float th = 4.f * s;
    DL()->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), col::SliderTrack, th * 0.5f);
    const float kx = x0 + (*value01) * (x1 - x0);
    if (fill) DL()->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(kx, cy + th * 0.5f), fill, th * 0.5f);
    DL()->AddCircleFilled(ImVec2(kx, cy), knobR, (hov || act) ? IM_COL32(255, 255, 255, 255) : IM_COL32(0xEC, 0xEC, 0xEC, 255), 20);
    return changed;
}

void HintText(const char* text)
{
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 sz = ImGui::CalcTextSize(text);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (w - sz.x) * 0.5f));
    ImGui::TextDisabled("%s", text);
}

// Onglets façon Cubase (Inspector | Visibility...) : actif plus clair, relié au contenu
bool Tabs(const char* id, const char* const* labels, int count, int* current)
{
    const float s = S();
    bool changed = false;
    ImGui::PushID(id);
    const float h = 24.f * s, w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p.x, p.y + h - 1.f), ImVec2(p.x + w, p.y + h), col::FieldBorder);
    float x = p.x;
    for (int i = 0; i < count; ++i)
    {
        ImGui::PushFont(Bold());
        const ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        ImGui::PopFont();
        const float tw = ts.x + 26.f * s;
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", ImVec2(tw, h)) && *current != i) { *current = i; changed = true; }
        const bool on = *current == i, hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 a(x, p.y + 2.f * s), b(x + tw, p.y + h);
        if (on)
        {
            dl->AddRectFilled(a, b, col::SectionOpen, 3.f * s, ImDrawFlags_RoundCornersTop);
            dl->AddRect(a, ImVec2(b.x, b.y + 1.f), col::FieldBorder, 3.f * s, ImDrawFlags_RoundCornersTop, 1.f);
            dl->AddRectFilled(ImVec2(a.x + 1.f, b.y - 1.f), ImVec2(b.x - 1.f, b.y + 1.f), col::SectionOpen);
        }
        else if (hov) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 14), 3.f * s, ImDrawFlags_RoundCornersTop);
        const float fs = ImGui::GetFontSize();
        dl->AddText(Bold(), fs, ImVec2(std::floor(x + (tw - ts.x) * 0.5f), std::floor(p.y + 2.f * s + (h - 2.f * s - fs) * 0.5f)),
                    on ? col::Text : col::TextDim, labels[i]);
        x += tw + 2.f * s;
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 3.f * s));
    ImGui::Dummy(ImVec2(w, 0.f));
    ImGui::PopID();
    return changed;
}


// ---------------------------------------------------------------------------------------------
namespace {
int ResizeStr(ImGuiInputTextCallbackData* d)
{
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        auto* str = static_cast<std::string*>(d->UserData);
        str->resize((size_t)d->BufTextLen);
        d->Buf = str->data();
    }
    return 0;
}
} // namespace

bool InputTextMultilineStr(const char* id, std::string* text, ImVec2 size)
{
    return ImGui::InputTextMultiline(id, text->data(), text->capacity() + 1, size,
                                     ImGuiInputTextFlags_CallbackResize, ResizeStr, text);
}

} // namespace rvf::ui
