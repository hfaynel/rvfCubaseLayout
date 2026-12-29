// Automation items dans la vue des pistes : gestes sur la barre de
// titre et poignées de l'item sélectionné (cadre façon Transform de Studio One). Le corps de l'item
// reste dessiné et édité par REAPER ; nos zones sont des « pleins » au milieu du trou de la lane.
// Tout est appliqué après la frame (deferred::Post), un point d'annulation par geste.
#include "views/ArrangeView.h"
#include "views/TrackUtil.h"
#include "core/AutoItems.h"
#include "core/ShapeStore.h"
#include "core/Deferred.h"
#include "platform/NativeMenu.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

std::string LengthText(double pos, double len)
{
    const double qn = TimeMap2_timeToQN(nullptr, pos + len) - TimeMap2_timeToQN(nullptr, pos);
    char b[48];
    if (qn >= 3.999 && std::fabs(qn / 4.0 - std::round(qn / 4.0)) < 1e-3)
        std::snprintf(b, sizeof(b), "%d bar%s", (int)std::lround(qn / 4.0), std::lround(qn / 4.0) > 1 ? "s" : "");
    else std::snprintf(b, sizeof(b), "%.2f beats", qn);
    return b;
}

std::string PosText(double t)
{
    char b[64] = {};
    format_timestr_pos(t, b, sizeof(b), 2);   // mesures.temps
    return b;
}

struct AiVals { double pos, len, offs, rate, amp, base; int loop; };

// Réglages d'un item, retrouvé par son pool et sa position d'avant
void PostVals(TrackEnvelope* env, int pool, double findPos, AiVals v)
{
    deferred::Post([env, pool, findPos, v] {
        if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
        const int i = autoitems::Find(env, pool, findPos);
        if (i < 0) return;
        GetSetAutomationItemInfo(env, i, "D_POSITION", v.pos, true);
        GetSetAutomationItemInfo(env, i, "D_LENGTH", v.len, true);
        GetSetAutomationItemInfo(env, i, "D_STARTOFFS", v.offs, true);
        GetSetAutomationItemInfo(env, i, "D_PLAYRATE", v.rate, true);
        GetSetAutomationItemInfo(env, i, "D_AMPLITUDE", v.amp, true);
        GetSetAutomationItemInfo(env, i, "D_BASELINE", v.base, true);
        if (v.loop >= 0) GetSetAutomationItemInfo(env, i, "D_LOOPSRC", (double)v.loop, true);
        UpdateArrange();
    });
}

} // namespace

void ArrangeView::AutoItemMenu(const AiHit& h)
{
    TrackEnvelope* env = h.env;
    const int pool = h.pool;
    const double pos = h.pos;
    const int unpool = autoitems::UnpoolAction();
    std::vector<ui::MenuItem> items;
    items.push_back({ "Select all copies of this pool", false, [pool] { autoitems::SelectPool(pool); } });
    items.push_back({ "Unpool (make this item unique)", false, [env, pool, pos, unpool] {
        if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
        const int i = autoitems::Find(env, pool, pos);
        if (i < 0) return;
        autoitems::Select(env, i, false);
        Main_OnCommand(unpool, 0);
    }, unpool != 0 });
    items.push_back({ "-", false, nullptr });
    items.push_back({ "Save to Shapes", false, [env, pool, pos] {
        if (ValidatePtr2(nullptr, env, "TrackEnvelope*")) autoitems::SaveToShapes(env, autoitems::Find(env, pool, pos));
    } });
    ui::NativeMenu(m_host, std::move(items));
}

void ArrangeView::HandleAutoItems(const Geometry& g, const TimeView& tv)
{
    const float s = ui::S();
    m_aiZones.clear();
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = DL();
    const ImU32 acc = col::ShapeAccent;
    const bool snapOn = GetToggleCommandState(1157) == 1;   // Options: Toggle snapping
    auto Snap = [&](double t) { return snapOn ? SnapToGrid(nullptr, t) : t; };
    const double minLen = 0.01;
    AiDrag& d = m_aiDrag;
    auto addSolid = [&](ImVec2 a, ImVec2 b) {
        m_aiBars.push_back(RECT{ (LONG)std::floor(a.x), (LONG)std::floor(a.y), (LONG)std::ceil(b.x), (LONG)std::ceil(b.y) });
    };

    // --- Geste en cours ------------------------------------------------------------------------
    if (d.mode && !ValidatePtr2(nullptr, d.env, "TrackEnvelope*")) d = AiDrag{};
    if (d.mode)
    {
        const float dx = io.MousePos.x - d.mx0, dy = io.MousePos.y - d.my0;
        if (!d.moved && (std::fabs(dx) > 3.f * s || std::fabs(dy) > 3.f * s)) d.moved = true;
        const double dt = dx / std::max(1e-9, tv.pps);
        const double fine = io.KeyShift ? 0.2 : 1.0;
        AiVals v{ d.pos0, d.len0, d.offs0, d.rate0, d.amp0, d.base0, -1 };
        switch (d.mode)
        {
        case 1:   // barre : déplacer (Ctrl : copie, appliquée au relâchement)
            v.pos = std::max(0.0, Snap(d.pos0 + dt));
            d.newPos = v.pos;
            d.label = "Position " + PosText(v.pos) + (d.ctrl ? (d.alt ? "  (unique copy)" : "  (pooled copy)") : "");
            break;
        case 2:   // bord gauche : début (Alt : phase, le contenu glisse)
            if (d.alt) { v.offs = d.offs0 + dt * d.rate0; d.label = "Phase offset"; }
            else
            {
                v.pos = std::clamp(Snap(d.pos0 + dt), 0.0, d.pos0 + d.len0 - minLen);
                const double moved = v.pos - d.pos0;
                v.len = d.len0 - moved;
                v.offs = d.offs0 + moved * d.rate0;
                d.label = "Start " + PosText(v.pos) + "   " + LengthText(v.pos, v.len);
            }
            break;
        case 3:   // bord droit : longueur en bouclant (Alt : étirer)
        {
            const double end = std::max(d.pos0 + minLen, Snap(d.pos0 + d.len0 + dt));
            v.len = end - d.pos0;
            if (d.alt) { v.rate = d.rate0 * d.len0 / v.len; d.label = LengthText(d.pos0, v.len) + "   stretched"; }
            else { if (v.len > d.len0 + 1e-9) v.loop = 1; d.label = LengthText(d.pos0, v.len) + (v.loop == 1 ? "   loops" : ""); }
            break;
        }
        case 4:   // haut : amplitude
            v.amp = std::clamp(d.amp0 - dy / std::max(1.f, d.lh) * 2.0 * fine, -1.0, 1.0);
            { char b[48]; std::snprintf(b, sizeof(b), "Amplitude %+.0f %%", v.amp * 100.0); d.label = b; }
            break;
        case 5:   // bas : ligne de base (offset)
            v.base = std::clamp(d.base0 - dy / std::max(1.f, d.lh) * fine, 0.0, 1.0);
            { char b[48]; std::snprintf(b, sizeof(b), "Offset %.0f %%", (v.base - 0.5) * 200.0); d.label = b; }
            break;
        case 6:   // coin : échelle de temps et de valeur (Shift : proportions)
        {
            const double end = std::max(d.pos0 + minLen, Snap(d.pos0 + d.len0 + dt));
            v.len = end - d.pos0;
            v.rate = d.rate0 * d.len0 / v.len;
            v.amp = io.KeyShift ? std::clamp(d.amp0 * v.len / d.len0, -1.0, 1.0)
                                : std::clamp(d.amp0 - dy / std::max(1.f, d.lh) * 2.0, -1.0, 1.0);
            char b[96];
            std::snprintf(b, sizeof(b), "%s   amplitude %+.0f %%", LengthText(d.pos0, v.len).c_str(), v.amp * 100.0);
            d.label = b;
            break;
        }
        }
        const bool liveChange = d.moved && !(d.mode == 1 && d.ctrl) && (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f);
        if (liveChange)
        {
            PostVals(d.env, d.pool, d.curPos, v);
            d.curPos = v.pos;
        }
        d.labelAt = ImVec2(io.MousePos.x + 14.f * s, io.MousePos.y + 10.f * s);

        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            // Fin du geste
            TrackEnvelope* env = d.env;
            const int pool = d.pool;
            const double pos0 = d.pos0, newPos = d.newPos, cur = d.curPos;
            if (d.mode == 1 && !d.moved)
            {
                const bool add = d.ctrl;
                deferred::Post([env, pool, cur, add] {
                    if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
                    if (const int i = autoitems::Find(env, pool, cur); i >= 0) autoitems::Select(env, i, add);
                });
            }
            else if (d.mode == 1 && d.ctrl)
            {
                const bool independent = d.alt;
                deferred::Post([env, pool, pos0, newPos, independent] {
                    if (ValidatePtr2(nullptr, env, "TrackEnvelope*")) autoitems::Copy(env, pool, pos0, newPos, independent);
                });
            }
            else if (d.moved)
            {
                static const char* kUndo[] = { "", "move automation item", "trim automation item start", "change automation item length",
                                               "change automation item amplitude", "change automation item offset", "scale automation item" };
                const std::string u = std::string("rvfCubaseLayout: ") + kUndo[d.mode];
                deferred::Post([u] { trk::UndoPoint(u.c_str(), -1); });
            }
            d = AiDrag{};
        }
    }

    // --- Barres, badges et poignées ------------------------------------------------------------
    for (const AiHit& h : m_aiHits)
    {
        ImGui::PushID((void*)h.env);
        ImGui::PushID(h.idx);
        const ImVec2 barA(h.x0, std::max(h.by0, h.clipTop)), barB(h.x1, std::min(h.by1, h.clipBottom));
        const bool hasBadge = h.badge.z > h.badge.x;
        const float barEnd = hasBadge ? h.badge.x : h.x1;
        auto begin = [&](int mode) {
            d = AiDrag{};
            d.mode = mode;
            d.env = h.env;
            d.pool = h.pool;
            auto get = [&](const char* k) { return GetSetAutomationItemInfo(h.env, h.idx, k, 0.0, false); };
            d.pos0 = d.curPos = d.newPos = get("D_POSITION");
            d.len0 = get("D_LENGTH");
            d.rate0 = get("D_PLAYRATE");
            d.offs0 = get("D_STARTOFFS");
            d.amp0 = get("D_AMPLITUDE");
            d.base0 = get("D_BASELINE");
            d.mx0 = io.MousePos.x;
            d.my0 = io.MousePos.y;
            d.lh = h.lh;
            d.ctrl = io.KeyCtrl;
            d.alt = io.KeyAlt;
        };
        // Barre de titre (hors badge) : clic = sélection, glisser = déplacer, double-clic = fenêtre Shapes
        if (barB.y > barA.y && barEnd > h.x0)
        {
            m_aiZones.push_back({ ImVec4(h.x0, barA.y, barEnd, barB.y), 1 });
            if (!d.mode)
            {
                ImGui::SetCursorScreenPos(barA);
                ImGui::InvisibleButton("##aibar", ImVec2(std::max(1.f, barEnd - h.x0), barB.y - barA.y));
                if (ImGui::IsItemActivated()) begin(1);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    deferred::Post([] {
                        const int c = NamedCommandLookup("_RVF_STUDIO_SHAPES");
                        if (c && GetToggleCommandState(c) != 1) Main_OnCommand(c, 0);
                    });
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) AutoItemMenu(h);
                if (ImGui::IsItemHovered() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
                    ImGui::SetTooltip("Click: select   Drag: move   Ctrl+drag: pooled copy   Ctrl+Alt+drag: unique copy\n"
                                      "Double-click: Automation Shapes   Right-click: pool, Save to Shapes");
            }
        }
        // Badge du pool : clic = sélectionner les copies, clic droit = menu
        if (hasBadge && !d.mode)
        {
            m_aiZones.push_back({ h.badge, 5 });
            ImGui::SetCursorScreenPos(ImVec2(h.badge.x, h.badge.y));
            ImGui::InvisibleButton("##aibadge", ImVec2(h.badge.z - h.badge.x, h.badge.w - h.badge.y));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { const int pool = h.pool; deferred::Post([pool] { autoitems::SelectPool(pool); }); }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) AutoItemMenu(h);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: select all copies of this pool\nRight-click: Unpool, Save to Shapes");
        }

        // Poignées de l'item sélectionné (ou de celui qu'on manipule)
        const bool dragging = d.mode && d.env == h.env && d.pool == h.pool && std::fabs(d.curPos - h.pos) < 1e-6;
        if ((h.sel && !d.mode) || dragging)
        {
            // Bas : au-dessus de l'étiquette que REAPER dessine en bas de l'item (nom : enveloppe)
            const float top = h.by1 + 1.f, bot = h.ly + h.lh - 2.f - (ImGui::GetFontSize() + 4.f * s);
            const float clipT = h.clipTop, clipB = h.clipBottom;
            if (bot - top > 16.f * s)
            {
                const float e = 5.f * s, k = 9.f * s, cx = (h.x0 + h.x1) * 0.5f;
                struct Hd { ImVec2 a, b; int mode, cursor; bool square; };
                std::vector<Hd> hs;
                hs.push_back({ ImVec2(h.x0, top), ImVec2(h.x0 + e, bot - k - 2.f * s), 2, 2, false });           // bord gauche
                hs.push_back({ ImVec2(h.x1 - e, top), ImVec2(h.x1, bot - k - 2.f * s), 3, 2, false });           // bord droit
                if (h.x1 - h.x0 > 4.f * k)
                {
                    hs.push_back({ ImVec2(cx - k * 0.5f, top + 2.f * s), ImVec2(cx + k * 0.5f, top + 2.f * s + k), 4, 3, true });   // amplitude
                    hs.push_back({ ImVec2(cx - k * 0.5f, bot - k), ImVec2(cx + k * 0.5f, bot), 5, 3, true });                       // ligne de base
                }
                hs.push_back({ ImVec2(h.x1 - k, bot - k), ImVec2(h.x1, bot), 6, 4, true });                      // coin
                for (const Hd& hd : hs)
                {
                    const ImVec2 a(hd.a.x, std::max(hd.a.y, clipT)), b(hd.b.x, std::min(hd.b.y, clipB));
                    if (b.y <= a.y || b.x <= a.x) continue;
                    const bool active = dragging && d.mode == hd.mode;
                    bool hov = false;
                    if (!d.mode)
                    {
                        ImGui::PushID(hd.mode);
                        ImGui::SetCursorScreenPos(a);
                        ImGui::InvisibleButton("##aihandle", ImVec2(b.x - a.x, b.y - a.y));
                        hov = ImGui::IsItemHovered();
                        if (ImGui::IsItemActivated()) begin(hd.mode);
                        ImGui::PopID();
                    }
                    const ImU32 fill = (active || hov) ? IM_COL32(255, 255, 255, 255) : (hd.square ? IM_COL32(0xEC, 0xEE, 0xF0, 255) : (acc & 0x00FFFFFFu) | (0xB0u << IM_COL32_A_SHIFT));
                    dl->AddRectFilled(a, b, fill, hd.square ? 2.f * s : 0.f);
                    if (hd.square) dl->AddRect(a, b, acc, 2.f * s, 0, 1.5f * s);
                    addSolid(a, b);
                    m_aiZones.push_back({ ImVec4(a.x, a.y, b.x, b.y), hd.cursor });
                }
            }
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    // Valeur pendant le geste (étiquette posée près de la souris, visible par-dessus les lanes)
    if (d.mode && d.moved && !d.label.empty())
    {
        const ImVec2 ts = ImGui::CalcTextSize(d.label.c_str());
        const ImVec2 a(d.labelAt.x, d.labelAt.y), b(a.x + ts.x + 10.f * s, a.y + ts.y + 6.f * s);
        dl->AddRectFilled(a, b, IM_COL32(0x10, 0x11, 0x12, 235), 3.f * s);
        dl->AddRect(a, b, acc, 3.f * s);
        dl->AddText(ImVec2(a.x + 5.f * s, a.y + 3.f * s), col::Text, d.label.c_str());
        addSolid(a, b);
    }
    (void)g;
}

} // namespace rvf
