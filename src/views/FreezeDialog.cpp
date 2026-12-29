#include "views/FreezeDialog.h"
#include "core/Deferred.h"
#include "core/Guids.h"
#include "core/ReaperApi.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

namespace rvf {

using namespace rvf::theme;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Couleurs mesurées sur la fenêtre de Cubase
constexpr ImU32 kBg        = IM_COL32(0x2B, 0x2C, 0x2E, 255);
constexpr ImU32 kPanel     = IM_COL32(0x23, 0x24, 0x26, 255);
constexpr ImU32 kPanelEdge = IM_COL32(0x3E, 0x3F, 0x42, 255);
constexpr ImU32 kText      = IM_COL32(0xE2, 0xE2, 0xE4, 255);
constexpr ImU32 kHint      = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kField     = IM_COL32(0x1C, 0x1D, 0x1F, 255);
constexpr ImU32 kButton    = IM_COL32(0x58, 0x59, 0x5C, 255);
constexpr ImU32 kButtonEdge= IM_COL32(0x6E, 0x6F, 0x72, 255);
constexpr ImU32 kDefault   = IM_COL32(0xD8, 0xD8, 0xDA, 255);   // cadre du bouton par défaut (OK)

using guid::TrackByGuid;

void Centered(ImVec2 a, ImVec2 b, ImU32 c, const char* t)
{
    const ImVec2 ts = ImGui::CalcTextSize(t);
    DL()->AddText(ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor((a.y + b.y - ts.y) * 0.5f)), c, t);
}

// Bouton façon Cubase (gris, cadre clair pour le bouton par défaut)
bool DialogButton(const char* id, const char* label, ImVec2 p, ImVec2 sz, bool isDefault)
{
    const float s = ui::S();
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered();
    const ImVec2 q(p.x + sz.x, p.y + sz.y);
    DL()->AddRectFilled(p, q, hov ? Lighten(kButton, 0.10f) : kButton, 4.f * s);
    DL()->AddRect(p, q, isDefault ? kDefault : kButtonEdge, 4.f * s, 0, isDefault ? 2.f * s : 1.f);
    Centered(p, q, kText, label);
    return clicked;
}

} // namespace

namespace freezedialog {
namespace {
FreezeDialog* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;
}

void Open(MediaTrack* tr)
{
    if (!s_wnd)
    {
        auto v = std::make_unique<FreezeDialog>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    s_view->Target(tr);
    if (!s_wnd->IsOpen()) s_wnd->Open();
    if (HWND h = s_wnd->Hwnd())
    {
        // Centrée sur la souris, comme une boîte de dialogue ouverte depuis le bouton
        RECT r{};
        GetWindowRect(h, &r);
        POINT m{};
        GetCursorPos(&m);
        SetWindowPos(h, nullptr, m.x - (r.right - r.left) / 2, m.y - (r.bottom - r.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
    }
    s_wnd->RenderNow();
}

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}
} // namespace freezedialog

void FreezeDialog::Target(MediaTrack* tr)
{
    m_trackGuid = guid::TrackGuid(tr);
    const int* tail = trk::FreezeTailMs();
    m_tailSec = tail ? std::max(0, (*tail + 500) / 1000) : 0;
}

void FreezeDialog::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (GetCurrentProjectInLoadSave()) return;

    const float m = std::floor(10.f * s), pad = std::floor(40.f * s);
    const float bh = std::floor(30.f * s), bw = std::floor(128.f * s);
    const ImVec2 pa(wp.x + m, wp.y + m), pb(wp.x + ws.x - m, wp.y + ws.y - m - bh - m);
    DL()->AddRectFilled(pa, pb, kPanel, 6.f * s);
    DL()->AddRect(pa, pb, kPanelEdge, 6.f * s, 0, 1.5f * s);
    const float fs = ImGui::GetFontSize(), cy = std::floor((pa.y + pb.y) * 0.5f);

    int* tail = trk::FreezeTailMs();
    if (tail)
    {
        DL()->AddText(ImVec2(pa.x + pad, std::floor(cy - fs * 0.5f)), kText, "Tail Size");
        // Champ « 8 s » avec flèches haut / bas (clic, molette)
        const float fh = std::floor(28.f * s), fw = std::floor(82.f * s), aw = std::floor(18.f * s);
        const ImVec2 fa(pb.x - pad - fw, cy - fh * 0.5f), fb(pb.x - pad, cy + fh * 0.5f);
        DL()->AddRectFilled(fa, fb, kField, 4.f * s);
        DL()->AddRect(fa, fb, kButtonEdge, 4.f * s);
        char t[16];
        std::snprintf(t, sizeof(t), "%d s", m_tailSec);
        Centered(fa, ImVec2(fb.x - aw, fb.y), kText, t);
        ImGui::SetCursorScreenPos(fa);
        ImGui::InvisibleButton("##tailbox", ImVec2(fw - aw, fh));
        if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.f)
            m_tailSec += ImGui::GetIO().MouseWheel > 0.f ? 1 : -1;
        const float ax = fb.x - aw * 0.5f, t3 = 4.f * s;
        ImGui::SetCursorScreenPos(ImVec2(fb.x - aw, fa.y));
        if (ImGui::InvisibleButton("##up", ImVec2(aw, fh * 0.5f))) ++m_tailSec;
        const bool hovUp = ImGui::IsItemHovered();
        ImGui::SetCursorScreenPos(ImVec2(fb.x - aw, cy));
        if (ImGui::InvisibleButton("##down", ImVec2(aw, fh * 0.5f))) --m_tailSec;
        const bool hovDown = ImGui::IsItemHovered();
        const float uy = cy - fh * 0.25f, dy = cy + fh * 0.25f;
        DL()->AddTriangleFilled(ImVec2(ax - t3, uy + t3 * 0.6f), ImVec2(ax + t3, uy + t3 * 0.6f), ImVec2(ax, uy - t3 * 0.6f), hovUp ? kDefault : kText);
        DL()->AddTriangleFilled(ImVec2(ax - t3, dy - t3 * 0.6f), ImVec2(ax, dy + t3 * 0.6f), ImVec2(ax + t3, dy - t3 * 0.6f), hovDown ? kDefault : kText);
        m_tailSec = std::clamp(m_tailSec, 0, 60);
    }
    else Centered(pa, pb, kHint, "Tail length: see Preferences > Rendering");

    // OK / Cancel en bas à droite
    const float by = wp.y + ws.y - m - bh;
    const bool ok = DialogButton("##ok", "OK", ImVec2(pb.x - 2.f * bw - m, by), ImVec2(bw, bh), true) ||
                    ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    const bool cancel = DialogButton("##cancel", "Cancel", ImVec2(pb.x - bw, by), ImVec2(bw, bh), false) ||
                        ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (ok)
    {
        if (tail) *tail = m_tailSec * 1000;
        deferred::Post([g = m_trackGuid] { if (MediaTrack* t = TrackByGuid(g)) trk::Freeze(t, true); });
        RequestClose();
    }
    else if (cancel) RequestClose();
}

} // namespace rvf
