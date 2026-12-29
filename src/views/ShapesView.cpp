#include "views/ShapesView.h"
#include "core/ShapeStore.h"
#include "core/AutoItems.h"
#include "core/Deferred.h"
#include "core/PathUtil.h"
#include "views/ShapeDrag.h"
#include "core/ReaperApi.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui.h"
#ifndef _WIN32
#include "platform/mac/MacExtras.h"
#endif
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Longueur d'un cycle : « 1/4 », « 1/16 », « 1 bar », « 2 bars » (mesures de 4 noires)
std::string LengthLabel(double qn)
{
    char b[32];
    if (qn >= 4.0 && std::fabs(std::fmod(qn, 4.0)) < 1e-9)
    {
        const int bars = (int)std::lround(qn / 4.0);
        std::snprintf(b, sizeof(b), "%d bar%s", bars, bars > 1 ? "s" : "");
    }
    else if (const double d = 4.0 / qn; std::fabs(d - std::round(d)) < 1e-9) std::snprintf(b, sizeof(b), "1/%d", (int)std::lround(d));
    else std::snprintf(b, sizeof(b), "%g QN", qn);
    return b;
}

using path::Wide;

// Courbe d'une forme dans un rectangle : aire remplie (dégradé léger) + trait
void DrawCurve(ImDrawList* dl, const shapes::Shape& s, ImVec2 a, ImVec2 b, ImU32 line, ImU32 fill, float thick)
{
    const int n = std::max(8, (int)((b.x - a.x) / 2.f));
    const std::vector<double> v = shapes::Resample(s, n);
    std::vector<ImVec2> pts((size_t)n);
    for (int i = 0; i < n; ++i)
        pts[(size_t)i] = ImVec2(a.x + (b.x - a.x) * i / (n - 1), b.y - (float)v[(size_t)i] * (b.y - a.y));
    for (int i = 0; i + 1 < n; ++i)   // remplissage sous la courbe, par bandes verticales
        dl->AddQuadFilled(pts[(size_t)i], pts[(size_t)i + 1], ImVec2(pts[(size_t)i + 1].x, b.y), ImVec2(pts[(size_t)i].x, b.y), fill);
    dl->AddPolyline(pts.data(), n, line, ImDrawFlags_None, thick);
}

} // namespace

bool ShapesView::IsAnimating() const { return shapedrag::Get().active; }

// Pendant le glisser : la souris est capturée par cette fenêtre (bouton enfoncé ici) ; ArrangeView
// trouve la lane sous la souris et écrit la cible. Relâché sur une lane = automation item créé ;
// ailleurs = rien (curseur « interdit »). Échap annule.
void ShapesView::HandleDrag()
{
    shapedrag::State& d = shapedrag::Get();
    if (!d.active) return;
    const bool fresh = d.valid && GetTickCount() - d.tick < 250;   // cible écrite par une image récente
    ImGui::SetMouseCursor(fresh ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_NotAllowed);
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) { d = shapedrag::State{}; return; }
    if (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) return;
    // Relâché
    if (fresh && ValidatePtr2(nullptr, d.env, "TrackEnvelope*"))
        if (const shapes::Shape* sh = shapes::Find(d.shapeId))
        {
            const shapes::Shape shape = *sh;
            TrackEnvelope* env = d.env;
            const double pos = d.pos, len = d.len, cycle = d.cycle;
            const bool loop = d.loop;
            deferred::Post([env, shape, pos, len, cycle, loop] {
                if (ValidatePtr2(nullptr, env, "TrackEnvelope*")) autoitems::InsertShape(env, shape, pos, len, cycle, loop);
            });
        }
    d = shapedrag::State{};
}

void ShapesView::OnOpen()
{
    shapes::Reload();   // formes ajoutées / modifiées sur le disque depuis la dernière ouverture
}

bool ShapesView::Visible(const shapes::Shape& s) const
{
    if (const auto it = m_catOff.find(s.category); it != m_catOff.end() && it->second) return false;
    if (!m_filter[0]) return true;
    // Tous les mots doivent apparaître (nom ou catégorie), dans n'importe quel ordre
    const std::string hay = Lower(s.name + " " + s.category);
    const std::string q = Lower(m_filter);
    size_t pos = 0;
    while (pos < q.size())
    {
        const size_t end = std::min(q.find(' ', pos), q.size());
        if (end > pos && hay.find(q.substr(pos, end - pos)) == std::string::npos) return false;
        pos = end + 1;
    }
    return true;
}

// Pastilles des catégories présentes : clic = afficher / masquer, Ctrl+clic = celle-ci seulement
void ShapesView::Chips(float w)
{
    const float s = ui::S();
    std::vector<std::string> cats;
    for (const std::string& c : shapes::Categories())
        for (const shapes::Shape& sh : shapes::All())
            if (sh.category == c) { cats.push_back(c); break; }
    for (const shapes::Shape& sh : shapes::All())   // catégories utilisateur (dossiers)
        if (std::find(cats.begin(), cats.end(), sh.category) == cats.end()) cats.push_back(sh.category);

    const float x0 = ImGui::GetCursorScreenPos().x;
    float x = x0;
    const float gap = 4.f * s;
    for (const std::string& c : cats)
    {
        const bool on = !m_catOff[c];
        const float cw = ImGui::CalcTextSize(c.c_str()).x + 14.f * s;
        if (x > x0 && x + cw > x0 + w) x = x0;   // retour à la ligne
        else if (x > x0) ImGui::SameLine(0.f, gap);
        const ImVec4 bg = on ? ImGui::ColorConvertU32ToFloat4(col::ShapeAccent) : ImGui::GetStyleColorVec4(ImGuiCol_Button);
        ImGui::PushStyleColor(ImGuiCol_Button, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? ImGui::ColorConvertU32ToFloat4(col::TextDark) : ImGui::GetStyleColorVec4(ImGuiCol_Text));
        ImGui::PushID(c.c_str());
        if (ImGui::Button(c.c_str(), ImVec2(cw, 0.f)))
        {
            if (ImGui::GetIO().KeyCtrl)
                for (const std::string& o : cats) m_catOff[o] = o != c;
            else
            {
                m_catOff[c] = on;
                // Au moins une catégorie reste affichée
                bool any = false;
                for (const std::string& o : cats) any |= !m_catOff[o];
                if (!any) m_catOff[c] = false;
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: show / hide   Ctrl+click: only this one");
        ImGui::PopID();
        ImGui::PopStyleColor(4);
        x += cw + gap;
    }
}

void ShapesView::Tile(const shapes::Shape& sh, float w, float h)
{
    const float s = ui::S();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::PushID(sh.id.c_str());
    ImGui::InvisibleButton("##tile", ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) m_selId = sh.id;
    const bool menu = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    // Glisser (au-delà de quelques pixels) : la forme part vers une lane d'automation
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 5.f) && !shapedrag::Get().active)
    {
        shapedrag::State& d = shapedrag::Get();
        d = shapedrag::State{};
        d.active = true;
        d.shapeId = sh.id;
        m_selId = sh.id;
    }
    if (menu) { m_selId = sh.id; m_menuId = sh.id; }
    if (hov)
        ImGui::SetTooltip("%s\n%s, %s%s%s", sh.name.c_str(), sh.category.c_str(), LengthLabel(sh.lengthQN).c_str(),
                          sh.loop ? ", loops" : "", sh.factory ? "" : "\nRight-click: rename, duplicate, delete...");
    ImGui::PopID();
    if (menu) ImGui::OpenPopup("##shapemenu");   // hors du PushID : même identifiant que dans ContextMenu

    const bool sel = sh.id == m_selId;
    ImDrawList* dl = DL();
    dl->AddRectFilled(a, b, col::FieldBg, 3.f * s);
    // Courbe : zone du haut ; nom et longueur dessous
    const float fs = ImGui::GetFontSize();
    const float textH = fs + 6.f * s;
    const ImVec2 ca(a.x + 6.f * s, a.y + 6.f * s), cb(b.x - 6.f * s, b.y - textH - 2.f * s);
    if (cb.y - ca.y > 8.f)
    {
        const ImU32 line = sel ? col::ShapeAccent : col::Text;
        const ImU32 fill = (line & 0x00FFFFFFu) | (0x26u << IM_COL32_A_SHIFT);
        DrawCurve(dl, sh, ca, cb, line, fill, std::max(1.f, 1.5f * s));
    }
    const std::string len = LengthLabel(sh.lengthQN);
    const float lw = ImGui::CalcTextSize(len.c_str()).x;
    const float ty = b.y - textH + 2.f * s;
    dl->PushClipRect(ImVec2(a.x + 6.f * s, ty), ImVec2(b.x - lw - 12.f * s, b.y), true);
    dl->AddText(ImVec2(a.x + 6.f * s, ty), col::Text, sh.name.c_str());
    dl->PopClipRect();
    dl->AddText(ImVec2(b.x - lw - 6.f * s, ty), col::TextDim, len.c_str());
    if (sel) dl->AddRect(a, b, col::ShapeAccent, 3.f * s, 0, 2.f * s);
    else if (hov) dl->AddRect(a, b, IM_COL32(0xC8, 0xC9, 0xCA, 255), 3.f * s, 0, 1.f * s);
    else dl->AddRect(a, b, col::FieldBorder, 3.f * s);
}

void ShapesView::ContextMenu()
{
    if (ImGui::BeginPopup("##shapemenu"))
    {
        const shapes::Shape* sh = shapes::Find(m_menuId);
        if (!sh) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }
        ImGui::TextDisabled("%s", sh->name.c_str());
        ImGui::Separator();
        if (!sh->factory && ImGui::MenuItem("Rename..."))
        {
            std::snprintf(m_rename, sizeof(m_rename), "%s", sh->name.c_str());
            m_renameOpen = true;
        }
        if (ImGui::MenuItem(sh->factory ? "Duplicate to User" : "Duplicate"))
        {
            const std::string id = shapes::Duplicate(m_menuId);
            if (id.empty()) m_status = "Could not write the shape file";
            else m_selId = id;
        }
        if (!sh->factory)
        {
            if (ImGui::MenuItem("Delete...")) m_deleteOpen = true;
            ImGui::Separator();
#ifndef _WIN32
            if (ImGui::MenuItem("Show in Finder")) mac::RevealInFinder(shapes::FilePath(m_menuId));
#else
            if (ImGui::MenuItem("Show in Explorer"))
            {
                const std::wstring args = L"/select,\"" + Wide(shapes::FilePath(m_menuId)) + L"\"";
                ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
            }
#endif
        }
        ImGui::EndPopup();
    }
    // Renommer : petit champ (pas de boîte de dialogue Windows)
    if (m_renameOpen) { ImGui::OpenPopup("##rename"); m_renameOpen = false; }
    if (ImGui::BeginPopup("##rename"))
    {
        ImGui::TextUnformatted("New name");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(220.f * ui::S());
        const bool enter = ImGui::InputText("##name", m_rename, sizeof(m_rename), ImGuiInputTextFlags_EnterReturnsTrue);
        if ((enter || ImGui::Button("OK")) && m_rename[0])
        {
            const std::string newId = "user:" + (shapes::Find(m_menuId) ? shapes::Find(m_menuId)->category : std::string("User")) +
                                      "/" + shapes::SafeFileName(m_rename);
            if (shapes::Rename(m_menuId, m_rename)) m_selId = shapes::Find(newId) ? newId : std::string();
            else m_status = "Could not rename the shape";
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    // Supprimer : confirmation (le fichier est effacé)
    if (m_deleteOpen) { ImGui::OpenPopup("##delete"); m_deleteOpen = false; }
    if (ImGui::BeginPopup("##delete"))
    {
        const shapes::Shape* sh = shapes::Find(m_menuId);
        ImGui::Text("Delete \"%s\"?", sh ? sh->name.c_str() : "");
        ImGui::TextDisabled("The shape file is removed from the disk.");
        if (ImGui::Button("Delete"))
        {
            if (!shapes::Remove(m_menuId)) m_status = "Could not delete the shape file";
            if (m_selId == m_menuId) m_selId.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// Zone « points sélectionnés » et invite d'enregistrement (nom, catégorie) : jamais de boîte de dialogue
void ShapesView::SaveBar(float w)
{
    const float s = ui::S();
    if (m_saveMode)
    {
        ImGui::TextUnformatted(m_saveMode == 1 ? "Save the selected automation item as a shape" : "Save the selected envelope points as a shape");
        ImGui::SetNextItemWidth(w * 0.55f);
        const bool enter = ImGui::InputTextWithHint("##sname", "Name", m_saveName, sizeof(m_saveName), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##scat", "Category (User)", m_saveCat, sizeof(m_saveCat));
        if (ImGui::Button("Save##shape") || enter)
        {
            std::string id;
            if (m_saveMode == 1)
            {
                autoitems::Selected sel;
                if (autoitems::FindSelected(&sel)) id = autoitems::SaveToShapes(sel.env, sel.idx, m_saveName, m_saveCat);
                m_status = id.empty() ? "Could not save the automation item" : std::string();
            }
            else
            {
                int count = 0;
                id = autoitems::SaveSelectedPoints(m_saveName, m_saveCat, &count);
                m_status = !id.empty() ? std::string() : count < 2 ? "Select at least 2 envelope points first" : "Could not save the points";
            }
            if (!id.empty()) { m_selId = id; m_saveMode = 0; }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel##shape")) m_saveMode = 0;
        ImGui::Dummy(ImVec2(0.f, 3.f * s));
        return;
    }
    // Zone des points sélectionnés (les points d'une enveloppe de REAPER ne se glissent pas jusqu'ici :
    // un clic prend ceux de l'enveloppe sélectionnée)
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float h = std::floor(ImGui::GetFrameHeight() * 1.4f);
    ImGui::InvisibleButton("##savepts", ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) { m_saveMode = 2; m_saveName[0] = 0; m_saveCat[0] = 0; }
    if (hov) ImGui::SetTooltip("Select envelope points in REAPER (one envelope), then click here\nto save them as a new shape");
    ImDrawList* dl = DL();
    const ImU32 c = hov ? col::ShapeAccent : col::FieldBorder;
    for (float x = a.x; x < a.x + w; x += 8.f * s)   // cadre en pointillés
    {
        dl->AddLine(ImVec2(x, a.y), ImVec2(std::min(x + 4.f * s, a.x + w), a.y), c);
        dl->AddLine(ImVec2(x, a.y + h - 1.f), ImVec2(std::min(x + 4.f * s, a.x + w), a.y + h - 1.f), c);
    }
    dl->AddLine(ImVec2(a.x, a.y), ImVec2(a.x, a.y + h), c);
    dl->AddLine(ImVec2(a.x + w - 1.f, a.y), ImVec2(a.x + w - 1.f, a.y + h), c);
    const char* t = "Save selected envelope points as a shape";
    const ImVec2 ts = ImGui::CalcTextSize(t);
    dl->AddText(ImVec2(std::floor(a.x + (w - ts.x) * 0.5f), std::floor(a.y + (h - ts.y) * 0.5f)), hov ? col::Text : col::TextDim, t);
    ImGui::Dummy(ImVec2(0.f, 3.f * s));
}

// Réglages de l'automation item sélectionné : chaque champ se règle en glissant (Ctrl+clic : saisie),
// appliqué après la frame, un point d'annulation au relâchement
void ShapesView::ItemPanel(float w)
{
    const float s = ui::S();
    ImGui::SetNextItemOpen(m_panelOpen, ImGuiCond_Always);
    m_panelOpen = ImGui::CollapsingHeader("Selected automation item");
    if (!m_panelOpen) return;
    autoitems::Selected sel;
    if (!autoitems::FindSelected(&sel))
    {
        ImGui::TextDisabled("Select an automation item in the project");
        return;
    }
    TrackEnvelope* env = sel.env;
    const int i = sel.idx, pool = sel.pool;
    const double pos = sel.pos;
    auto get = [&](const char* k) { return GetSetAutomationItemInfo(env, i, k, 0.0, false); };
    // Réglage appliqué après la frame, item retrouvé par pool + position
    auto post = [env, pool, pos](const char* key, double v) {
        deferred::Post([env, pool, pos, key, v] {
            if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
            if (const int k = autoitems::Find(env, pool, pos); k >= 0) { GetSetAutomationItemInfo(env, k, key, v, true); UpdateArrange(); }
        });
    };
    auto undoOnRelease = [](const char* what) {
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            const std::string u = std::string("rvfCubaseLayout: automation item ") + what;
            deferred::Post([u] { Undo_BeginBlock2(nullptr); Undo_EndBlock2(nullptr, u.c_str(), -1); });
        }
    };

    // Aperçu : un cycle de la source
    shapes::Shape cur;
    const bool haveShape = autoitems::ItemShape(env, i, &cur);
    {
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + std::floor(70.f * s));
        ImGui::Dummy(ImVec2(w, b.y - a.y));
        DL()->AddRectFilled(a, b, col::FieldBg, 3.f * s);
        if (haveShape)
            DrawCurve(DL(), cur, ImVec2(a.x + 6.f * s, a.y + 6.f * s), ImVec2(b.x - 6.f * s, b.y - 6.f * s), col::ShapeAccent,
                      (col::ShapeAccent & 0x00FFFFFFu) | (0x30u << IM_COL32_A_SHIFT), std::max(1.f, 1.5f * s));
        DL()->AddRect(a, b, col::FieldBorder, 3.f * s);
    }
    const float labelW = std::floor(80.f * s);
    auto row = [&](const char* label) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };

    // Forme : remplace le contenu de l'item (et de ses copies)
    row("Shape");
    if (ImGui::BeginCombo("##shape", haveShape ? cur.name.c_str() : ""))
    {
        for (const shapes::Shape& sh : shapes::All())
            if (ImGui::Selectable((sh.name + "##" + sh.id).c_str(), haveShape && sh.name == cur.name))
            {
                const shapes::Shape copy = sh;
                deferred::Post([env, pool, pos, copy] {
                    if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
                    if (const int k = autoitems::Find(env, pool, pos); k >= 0) autoitems::ReplaceShape(env, k, copy);
                });
            }
        ImGui::EndCombo();
    }
    // Longueur (temps, noires)
    {
        const double len = get("D_LENGTH");
        double qn = TimeMap2_timeToQN(nullptr, pos + len) - TimeMap2_timeToQN(nullptr, pos);
        row("Length");
        const double mn = 0.0625, mx = 1024.0;
        if (ImGui::DragScalar("##len", ImGuiDataType_Double, &qn, 0.05f, &mn, &mx, "%.2f beats"))
            post("D_LENGTH", TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, pos) + qn) - pos);
        undoOnRelease("length");
    }
    {
        bool loop = get("D_LOOPSRC") != 0.0;
        row("Loop");
        if (ImGui::Checkbox("##loop", &loop))
        {
            post("D_LOOPSRC", loop ? 1.0 : 0.0);
            deferred::Post([] { Undo_BeginBlock2(nullptr); Undo_EndBlock2(nullptr, "rvfCubaseLayout: automation item loop", -1); });
        }
    }
    {
        double amp = get("D_AMPLITUDE") * 100.0;
        row("Amplitude");
        const double mn = -100.0, mx = 100.0;
        if (ImGui::DragScalar("##amp", ImGuiDataType_Double, &amp, 0.5f, &mn, &mx, "%+.0f %%")) post("D_AMPLITUDE", amp / 100.0);
        undoOnRelease("amplitude");
    }
    {
        double off = (get("D_BASELINE") - 0.5) * 200.0;
        row("Offset");
        const double mn = -100.0, mx = 100.0;
        if (ImGui::DragScalar("##off", ImGuiDataType_Double, &off, 0.5f, &mn, &mx, "%+.0f %%")) post("D_BASELINE", off / 200.0 + 0.5);
        undoOnRelease("offset");
    }
    {
        bool any = false;
        double t = autoitems::Tension(env, i, &any);
        row("Tension");
        ImGui::BeginDisabled(!any);
        const double mn = -1.0, mx = 1.0;
        if (ImGui::DragScalar("##tension", ImGuiDataType_Double, &t, 0.01f, &mn, &mx, any ? "%+.2f" : "no Bezier segment"))
            deferred::Post([env, pool, pos, t] {
                if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
                if (const int k = autoitems::Find(env, pool, pos); k >= 0) autoitems::SetTension(env, k, t);
            });
        undoOnRelease("tension");
        ImGui::EndDisabled();
    }
    {
        double rate = get("D_PLAYRATE");
        row("Playrate");
        const double mn = 0.1, mx = 8.0;
        if (ImGui::DragScalar("##rate", ImGuiDataType_Double, &rate, 0.01f, &mn, &mx, "%.2fx")) post("D_PLAYRATE", rate);
        undoOnRelease("playrate");
    }
    // Plage réelle des valeurs de la source (unités de l'enveloppe)
    {
        double lo = 1e300, hi = -1e300;
        for (int k = 0, n = CountEnvelopePointsEx(env, i | 0x10000000); k < n; ++k)
        {
            double v = 0.0;
            GetEnvelopePointEx(env, i | 0x10000000, k, nullptr, &v, nullptr, nullptr, nullptr);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        char a[64] = {}, b[64] = {};
        if (hi >= lo) { Envelope_FormatValue(env, lo, a, sizeof(a)); Envelope_FormatValue(env, hi, b, sizeof(b)); }
        row("Range");
        ImGui::TextDisabled("%s  to  %s", a, b);
    }
    // Actions
    const float bw = std::floor((w - 2.f * ImGui::GetStyle().ItemSpacing.x) / 3.f);
    const int unpool = autoitems::UnpoolAction(), glue = autoitems::GlueAction();
    ImGui::BeginDisabled(!unpool);
    if (ImGui::Button("Unpool", ImVec2(bw, 0.f)))
        deferred::Post([env, pool, pos, unpool] {
            if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
            if (const int k = autoitems::Find(env, pool, pos); k >= 0) { autoitems::Select(env, k, false); Main_OnCommand(unpool, 0); }
        });
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Make this item independent of its pool copies");
    ImGui::SameLine();
    ImGui::BeginDisabled(!glue);
    if (ImGui::Button("Glue to points", ImVec2(bw, 0.f)))
        deferred::Post([env, pool, pos, glue] {
            if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
            if (const int k = autoitems::Find(env, pool, pos); k >= 0) { autoitems::Select(env, k, false); Main_OnCommand(glue, 0); }
        });
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("REAPER: glue the automation item (keeps it as an item)");
    ImGui::SameLine();
    if (ImGui::Button("Save to Shapes", ImVec2(bw, 0.f)))
    {
        m_saveMode = 1;
        std::snprintf(m_saveName, sizeof(m_saveName), "%s", haveShape ? cur.name.c_str() : "");
        m_saveCat[0] = 0;
    }
}

void ShapesView::Draw(float)
{
    const float s = ui::S();
    HandleDrag();
    const float w = ImGui::GetContentRegionAvail().x;

    // Recherche + relecture du dossier
    const float rb = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(w - rb - 4.f * s);
    ImGui::InputTextWithHint("##q", ICON_SEARCH "  Search shapes (several words allowed)", m_filter, sizeof(m_filter));
    ImGui::SameLine(0.f, 4.f * s);
    if (ImGui::Button(ICON_REFRESH_CW "##reload", ImVec2(rb, rb))) { shapes::Reload(); m_status.clear(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reload the shapes folder\n%s", shapes::Folder().c_str());
    ImGui::Dummy(ImVec2(0.f, 2.f * s));
    Chips(w);
    ImGui::Dummy(ImVec2(0.f, 4.f * s));

    // Grille de vignettes, 2 colonnes à la largeur de la fenêtre ; en dessous : zone des points
    // sélectionnés et panneau de l'item sélectionné (hauteur de l'image précédente)
    const float statusH = m_status.empty() ? 0.f : ImGui::GetTextLineHeightWithSpacing();
    // Barre de défilement toujours présente : sinon elle réduit la largeur, les vignettes rétrécissent,
    // tout tient, elle disparaît, les vignettes regrandissent... (clignotement à chaque redessin)
    ImGui::BeginChild("##grid", ImVec2(0.f, -(statusH + m_panelH)), ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    const float gw = ImGui::GetContentRegionAvail().x;
    const float gap = 6.f * s;
    const float tw = std::floor((gw - gap) * 0.5f), th = std::floor(tw * 0.62f + ImGui::GetFontSize() + 8.f * s);
    int col = 0, shown = 0;
    for (const shapes::Shape& sh : shapes::All())
    {
        if (!Visible(sh)) continue;
        if (col == 1) ImGui::SameLine(0.f, gap);
        Tile(sh, tw, th);
        if (col == 1) ImGui::Dummy(ImVec2(0.f, gap - ImGui::GetStyle().ItemSpacing.y));
        col = 1 - col;
        ++shown;
    }
    if (!shown) ImGui::TextDisabled("No shape matches");
    ContextMenu();
    ImGui::EndChild();
    {
        const float y0 = ImGui::GetCursorPosY();
        SaveBar(w);
        ItemPanel(w);
        m_panelH = ImGui::GetCursorPosY() - y0;
    }
    if (!m_status.empty()) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(IM_COL32(0xF0, 0x8A, 0x24, 255)), "%s", m_status.c_str());
}

} // namespace rvf
