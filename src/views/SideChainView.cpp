#include "views/SideChainView.h"
#include "core/SideChain.h"
#include "core/CrashLog.h"
#include "core/Deferred.h"
#include "core/Guids.h"
#include "core/ReaperApi.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace sidechainview {
namespace {
SideChainView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;
}

void Open(MediaTrack* tr, int fx)
{
    if (!s_wnd)
    {
        auto v = std::make_unique<SideChainView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    s_view->Target(tr, fx);
    if (!s_wnd->IsOpen()) s_wnd->Open();
    if (s_wnd->Hwnd()) { ShowWindow(s_wnd->Hwnd(), SW_SHOW); SetForegroundWindow(s_wnd->Hwnd()); }
    s_wnd->RenderNow();
}

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}
} // namespace sidechainview

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Couleurs mesurées sur la fenêtre de Cubase
constexpr ImU32 kBg        = IM_COL32(0x2B, 0x2C, 0x2E, 255);
constexpr ImU32 kPanel     = IM_COL32(0x23, 0x24, 0x26, 255);
constexpr ImU32 kPanelEdge = IM_COL32(0x3E, 0x3F, 0x42, 255);
constexpr ImU32 kHeader    = IM_COL32(0x3C, 0x3D, 0x40, 255);
constexpr ImU32 kHeadLine  = IM_COL32(0xD0, 0xD0, 0xD2, 255);
constexpr ImU32 kCell      = IM_COL32(0x45, 0x46, 0x49, 255);
constexpr ImU32 kCellHov   = IM_COL32(0x52, 0x53, 0x56, 255);
constexpr ImU32 kLevelBg   = IM_COL32(0x1A, 0x1A, 0x1C, 255);
constexpr ImU32 kPowerOn   = IM_COL32(0xD9, 0xD9, 0xDB, 255);
constexpr ImU32 kText      = IM_COL32(0xE2, 0xE2, 0xE4, 255);
constexpr ImU32 kInk       = IM_COL32(0x22, 0x22, 0x24, 255);
constexpr ImU32 kHint      = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kButton    = IM_COL32(0x3E, 0x3F, 0x42, 255);
constexpr ImU32 kButtonEdge= IM_COL32(0x5A, 0x5B, 0x5E, 255);

using guid::TrackByGuid;

std::string TrackName(MediaTrack* tr)
{
    char n[256] = {};
    GetSetMediaTrackInfo_String(tr, "P_NAME", n, false);
    if (!n[0]) std::snprintf(n, sizeof(n), "Track %d", (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));
    return n;
}

std::string FxLabel(MediaTrack* tr, int fx)
{
    char n[256] = {};
    TrackFX_GetFXName(tr, fx, n, sizeof(n));
    std::string s = n;
    if (const size_t c = s.find(": "); c != std::string::npos && c <= 6) s = s.substr(c + 2);
    if (const size_t p = s.rfind(" ("); p != std::string::npos && s.back() == ')') s = s.substr(0, p);
    return s;
}

bool IsAncestor(MediaTrack* maybeParent, MediaTrack* tr)
{
    for (MediaTrack* p = GetParentTrack(tr); p; p = GetParentTrack(p))
        if (p == maybeParent) return true;
    return false;
}

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

void TextCentered(ImVec2 a, ImVec2 b, ImU32 col, const char* text)
{
    const ImVec2 ts = ImGui::CalcTextSize(text);
    DL()->AddText(ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor((a.y + b.y - ts.y) * 0.5f)), col, text);
}

void IconIn(ImVec2 a, ImVec2 b, ImU32 col, const char* icon)
{
    const ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
    if (!ui::ExternalIcon(DL(), c, col, icon, 1.0f)) TextCentered(a, b, col, icon);
}

} // namespace

void SideChainView::Target(MediaTrack* tr, int fx)
{
    m_trackGuid = guid::TrackGuid(tr);
    m_fxGuid = sidechain::FxGuid(tr, fx);
    m_search[0] = 0;
}

bool SideChainView::NeedsRender()
{
    const int st = GetProjectStateChangeCount(nullptr);
    const int routing = sidechain::RoutingStamp();
    if (st == m_lastState && routing == m_lastRouting) return false;
    m_lastState = st;
    m_lastRouting = routing;
    return true;
}

void SideChainView::SourceList(MediaTrack* tr, int fx)
{
    const float s = ui::S();
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1.f);
    ImGui::InputTextWithHint("##search", ICON_SEARCH "  Search tracks", m_search, sizeof(m_search));
    ImGui::Separator();

    // Pistes déjà sources : pas proposées
    std::vector<MediaTrack*> already;
    for (const sidechain::Source& src : sidechain::Sources(tr, fx)) already.push_back(src.track);
    const std::string q = Lower(m_search);

    ImGui::BeginChild("##list", ImVec2(0.f, 360.f * s));
    int depth = 0;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        const int d = depth;
        depth += (int)GetMediaTrackInfo_Value(t, "I_FOLDERDEPTH");
        // Ni la piste elle-même, ni ses dossiers parents (boucle de routage)
        if (t == tr || IsAncestor(t, tr) || std::find(already.begin(), already.end(), t) != already.end()) continue;
        const std::string name = TrackName(t);
        if (!q.empty() && Lower(name).find(q) == std::string::npos) continue;

        ImGui::PushID(i);
        const float indent = (q.empty() ? (float)d : 0.f) * 14.f * s;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetFontSize() * 1.7f;
        if (ImGui::InvisibleButton("##t", ImVec2(std::max(1.f, ImGui::GetContentRegionAvail().x), h)))
        {
            deferred::Post([tg = m_trackGuid, fg = m_fxGuid, sg = guid::TrackGuid(t)] {
                MediaTrack* dst = TrackByGuid(tg);
                MediaTrack* src = TrackByGuid(sg);
                if (dst && src) sidechain::AddSource(dst, sidechain::FindFx(dst, fg), src);
            });
            m_search[0] = 0;
            ImGui::CloseCurrentPopup();
        }
        const bool hov = ImGui::IsItemHovered();
        const ImVec2 b(p.x + ImGui::GetItemRectSize().x, p.y + h);
        if (hov) DL()->AddRectFilled(ImVec2(p.x + indent + 18.f * s, p.y), b, kCellHov, 3.f * s);
        const float sq = 8.f * s, cy = p.y + h * 0.5f;
        DL()->AddRectFilled(ImVec2(p.x + indent + 4.f * s, cy - sq * 0.5f), ImVec2(p.x + indent + 4.f * s + sq, cy + sq * 0.5f),
                            trk::Color(t), 2.f * s);
        DL()->AddText(ImVec2(p.x + indent + 24.f * s, std::floor(cy - ImGui::GetFontSize() * 0.5f)), kText, name.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void SideChainView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);
    if (GetCurrentProjectInLoadSave()) return;

    const float m = std::floor(10.f * s), pad = std::floor(22.f * s);
    const ImVec2 pa(wp.x + m, wp.y + m), pb(wp.x + ws.x - m, wp.y + ws.y - m);
    DL()->AddRectFilled(pa, pb, kPanel, 6.f * s);
    DL()->AddRect(pa, pb, kPanelEdge, 6.f * s, 0, 1.5f * s);

    MediaTrack* tr = TrackByGuid(m_trackGuid);
    const int fx = sidechain::FindFx(tr, m_fxGuid);
    const float fs = ImGui::GetFontSize();
    float y = pa.y + std::floor(18.f * s);
    const float x0 = pa.x + pad, x1 = pb.x - pad;

    // --- Titre : « Side-Chain Input ——— plugin (piste) » ---------------------------------------------
    DL()->AddText(ImVec2(x0, y), kText, "Side-Chain Input");
    if (tr && fx >= 0)
    {
        // Numéro du FX comme dans le titre de sa fenêtre REAPER ([3/4]) : plusieurs instances du même plugin
        const std::string info = FxLabel(tr, fx) + "  [" + std::to_string(fx + 1) + "/" + std::to_string(TrackFX_GetCount(tr)) +
                                 "]  on  " + TrackName(tr);
        const ImVec2 ts = ImGui::CalcTextSize(info.c_str());
        DL()->AddText(ImVec2(x1 - ts.x, y), kHint, info.c_str());
        const float lx0 = x0 + ImGui::CalcTextSize("Side-Chain Input").x + 12.f * s, lx1 = x1 - ts.x - 12.f * s;
        if (lx1 > lx0) DL()->AddLine(ImVec2(lx0, y + fs * 0.55f), ImVec2(lx1, y + fs * 0.55f), kPanelEdge, 1.f);
    }
    y += fs + std::floor(16.f * s);

    if (!tr || fx < 0)
    {
        TextCentered(ImVec2(x0, y), ImVec2(x1, pb.y), kHint, "The plug-in is no longer there.");
        return;
    }
    const int aux = sidechain::AuxInputs(tr, fx);
    if (aux <= 0)
    {
        TextCentered(ImVec2(x0, y), ImVec2(x1, pb.y), kHint, "This plug-in has no side-chain input.");
        return;
    }

    // --- Tableau : en-tête --------------------------------------------------------------------------
    const float rowH = std::floor(30.f * s);
    const float cPow = rowH, cName = std::floor((x1 - x0) * 0.36f), cType = std::floor((x1 - x0) * 0.18f);
    const float cBtn = rowH * 3.f;
    const float xName = x0 + cPow, xType = xName + cName, xLevel = xType + cType, xBtns = x1 - cBtn;
    DL()->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + rowH), kHeader);
    DL()->AddLine(ImVec2(x0, y + rowH - 1.f), ImVec2(x1, y + rowH - 1.f), kHeadLine, 2.f * s);
    const float ty = std::floor(y + (rowH - fs) * 0.5f);
    DL()->AddText(ImVec2(xName + 10.f * s, ty), kText, "Name");
    DL()->AddText(ImVec2(xType + 10.f * s, ty), kText, "Type");
    DL()->AddText(ImVec2(xLevel + 10.f * s, ty), kText, "Level");
    y += rowH + std::floor(6.f * s);

    // --- Une ligne par source ----------------------------------------------------------------------
    const std::vector<sidechain::Source> sources = sidechain::Sources(tr, fx);
    const float listBottom = pb.y - std::floor(64.f * s);
    if (sources.empty())
        TextCentered(ImVec2(x0, y), ImVec2(x1, y + rowH), kHint, "No side-chain source yet.");
    for (size_t k = 0; k < sources.size() && y + rowH <= listBottom; ++k)
    {
        const sidechain::Source& src = sources[k];
        if (!src.track) continue;
        ImGui::PushID((int)k);
        const int recv = src.recv;

        // Activation
        ImGui::SetCursorScreenPos(ImVec2(x0, y));
        if (ImGui::InvisibleButton("##pwr", ImVec2(cPow - 2.f * s, rowH)))
        {
            SetTrackSendInfo_Value(tr, -1, recv, "B_MUTE", src.muted ? 0.0 : 1.0);
            trk::UndoPoint("rvfCubaseLayout: side-chain source on/off");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(src.muted ? "Activate this source" : "Deactivate this source");
        const ImU32 pbg = src.muted ? kCell : kPowerOn;
        DL()->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + cPow - 2.f * s, y + rowH), pbg, 3.f * s);
        IconIn(ImVec2(x0, y), ImVec2(x0 + cPow - 2.f * s, y + rowH), src.muted ? kHint : kInk, ICON_POWER);

        // Nom (pastille de couleur de la piste)
        DL()->AddRectFilled(ImVec2(xName, y), ImVec2(xType - 1.f, y + rowH), kCell);
        DL()->AddRectFilled(ImVec2(xName, y), ImVec2(xName + 4.f * s, y + rowH), trk::Color(src.track));
        DL()->PushClipRect(ImVec2(xName, y), ImVec2(xType - 4.f * s, y + rowH), true);
        DL()->AddText(ImVec2(xName + 12.f * s, std::floor(y + (rowH - fs) * 0.5f)), src.muted ? kHint : kText, TrackName(src.track).c_str());
        DL()->PopClipRect();

        // Type : envoi pré / post-fader (clic = basculer)
        ImGui::SetCursorScreenPos(ImVec2(xType, y));
        const bool pre = src.mode != 0;
        if (ImGui::InvisibleButton("##type", ImVec2(cType - 1.f, rowH)))
        {
            SetTrackSendInfo_Value(tr, -1, recv, "I_SENDMODE", pre ? 0.0 : 3.0);
            trk::UndoPoint("rvfCubaseLayout: side-chain send mode");
        }
        const bool hovType = ImGui::IsItemHovered();
        if (hovType) ImGui::SetTooltip(pre ? "Send taken before the source fader\nClick: after the fader"
                                           : "Send taken after the source fader\nClick: before the fader");
        DL()->AddRectFilled(ImVec2(xType, y), ImVec2(xLevel - 1.f, y + rowH), hovType ? kCellHov : kCell);
        DL()->AddText(ImVec2(xType + 10.f * s, std::floor(y + (rowH - fs) * 0.5f)), kText, pre ? "Send  Pre" : "Send  Post");

        // Niveau, comme Cubase : champ + flèches haut / bas (pas de 1 dB). Glisser (haut / droite =
        // plus fort, Maj = fin), molette, double-clic = saisir la valeur, Alt+clic = 0 dB.
        // En fond : le signal envoyé (crête de la source x niveau), pour voir que la side-chain reçoit.
        const float arrowW = std::floor(18.f * s);
        const float lw = xBtns - xLevel - 8.f * s, fw = lw - arrowW;
        const double db = src.vol > 1e-6 ? 20.0 * std::log10(src.vol) : -60.0;
        double ndb = db;
        bool commit = false;   // changement ponctuel (flèche, molette, saisie) : point d'annulation tout de suite
        const ImGuiIO& io = ImGui::GetIO();
        if (m_editRecv == recv)
        {
            ImGui::SetCursorScreenPos(ImVec2(xLevel, y + 2.f * s));
            ImGui::SetNextItemWidth(fw);
            ImGui::SetKeyboardFocusHere();
            if (ImGui::InputText("##lvledit", m_editBuf, sizeof(m_editBuf),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
            {
                ndb = std::atof(m_editBuf);
                commit = true;
                m_editRecv = -1;
            }
            else if (ImGui::IsItemDeactivated() || ImGui::IsKeyPressed(ImGuiKey_Escape)) m_editRecv = -1;
        }
        else
        {
            ImGui::SetCursorScreenPos(ImVec2(xLevel, y));
            ImGui::InvisibleButton("##level", ImVec2(std::max(1.f, fw), rowH));
            const bool hovLvl = ImGui::IsItemHovered();
            if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f))
                ndb += (io.MouseDelta.x - io.MouseDelta.y) * (io.KeyShift ? 0.02 : 0.15);
            if (hovLvl && io.MouseWheel != 0.f) { ndb += io.MouseWheel * (io.KeyShift ? 0.1 : 1.0); commit = true; }
            if (ImGui::IsItemActivated() && io.KeyAlt) { ndb = 0.0; commit = true; }
            if (hovLvl && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                m_editRecv = recv;
                std::snprintf(m_editBuf, sizeof(m_editBuf), "%.2f", db);
            }
            if (ImGui::IsItemDeactivated() && m_levelDragged)
            {
                m_levelDragged = false;
                trk::UndoPoint("rvfCubaseLayout: side-chain level");
            }
            if (hovLvl) ImGui::SetTooltip("Drag up / right or wheel: level (Shift: fine)\nDouble-click: type a value   Alt+click: 0 dB");
            DL()->AddRectFilled(ImVec2(xLevel, y), ImVec2(xLevel + fw, y + rowH), kLevelBg, 3.f * s);
            // Signal envoyé : crête de la source (après son fader) x niveau de l'envoi
            if (!src.muted)
            {
                const double pk = std::max(Track_GetPeakInfo(src.track, 0), Track_GetPeakInfo(src.track, 1)) * src.vol;
                const double pdb = pk > 1e-6 ? 20.0 * std::log10(pk) : -60.0;
                const float f = (float)std::clamp((pdb + 60.0) / 66.0, 0.0, 1.0);
                if (f > 0.f)
                    DL()->AddRectFilled(ImVec2(xLevel + 2.f * s, y + rowH - 5.f * s), ImVec2(xLevel + 2.f * s + (fw - 4.f * s) * f, y + rowH - 2.f * s),
                                        pdb > -0.5 ? IM_COL32(0xE0, 0x50, 0x40, 255) : IM_COL32(0x3C, 0xB4, 0xE6, 255), 1.f);
            }
            char val[32];
            trk::FormatDb(src.vol, val, sizeof(val), true);
            const ImVec2 vs = ImGui::CalcTextSize(val);
            DL()->AddText(ImVec2(xLevel + fw - vs.x - 8.f * s, std::floor(y + (rowH - fs) * 0.5f)), kText, val);
        }
        // Flèches : +1 / -1 dB (Maj : 0.1)
        {
            const float ax = xLevel + fw, half = rowH * 0.5f;
            for (int up = 1; up >= 0; --up)
            {
                const float ay = up ? y : y + half;
                ImGui::SetCursorScreenPos(ImVec2(ax, ay));
                ImGui::PushID(up);
                if (ImGui::InvisibleButton("##step", ImVec2(arrowW, half)))
                {
                    ndb += (up ? 1.0 : -1.0) * (io.KeyShift ? 0.1 : 1.0);
                    commit = true;
                }
                const bool h = ImGui::IsItemHovered();
                ImGui::PopID();
                const float cx = ax + arrowW * 0.5f, cy = ay + half * 0.5f, ka = 4.f * s;
                const ImU32 c = h ? kText : kHint;
                if (up) DL()->AddTriangleFilled(ImVec2(cx - ka, cy + ka * 0.5f), ImVec2(cx + ka, cy + ka * 0.5f), ImVec2(cx, cy - ka * 0.6f), c);
                else    DL()->AddTriangleFilled(ImVec2(cx - ka, cy - ka * 0.5f), ImVec2(cx + ka, cy - ka * 0.5f), ImVec2(cx, cy + ka * 0.6f), c);
            }
        }
        ndb = std::clamp(ndb, -60.0, 12.0);
        if (std::fabs(ndb - db) > 1e-9)
        {
            SetTrackSendInfo_Value(tr, -1, recv, "D_VOL", ndb <= -60.0 ? 0.0 : std::pow(10.0, ndb / 20.0));
            if (commit) trk::UndoPoint("rvfCubaseLayout: side-chain level");
            else m_levelDragged = true;   // glisser : point d'annulation au relâchement
        }

        // Boutons : aller à la piste source, supprimer
        auto iconButton = [&](const char* id, const char* icon, float x, const char* tip) {
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            const bool c = ImGui::InvisibleButton(id, ImVec2(rowH, rowH));
            const bool h = ImGui::IsItemHovered();
            if (h) ImGui::SetTooltip("%s", tip);
            DL()->AddRectFilled(ImVec2(x, y), ImVec2(x + rowH - 1.f, y + rowH), h ? kCellHov : kCell, 3.f * s);
            IconIn(ImVec2(x, y), ImVec2(x + rowH - 1.f, y + rowH), kText, icon);
            return c;
        };
        if (iconButton("##goto", ICON_CROSSHAIR, xBtns + rowH * 0.5f, "Select the source track"))
            deferred::Post([t = src.track] {
                if (!ValidatePtr2(nullptr, t, "MediaTrack*")) return;
                SetOnlyTrackSelected(t);
                Main_OnCommand(40913, 0);   // Track: Vertical scroll selected tracks into view
            });
        if (iconButton("##del", ICON_TRASH_2, xBtns + rowH * 1.5f + 2.f * s, "Remove this side-chain source"))
            deferred::Post([tg = m_trackGuid, recv] { if (MediaTrack* t = TrackByGuid(tg)) sidechain::RemoveSource(t, recv); });

        ImGui::PopID();
        y += rowH + std::floor(4.f * s);
    }

    // --- Add Side-Chain Source ---------------------------------------------------------------------
    const float bw = std::floor(260.f * s), bh = std::floor(32.f * s);
    const float bx = std::floor((pa.x + pb.x - bw) * 0.5f), by = pb.y - std::floor(18.f * s) - bh;

    // État des broches : où arrive la side-chain, ou alerte (cliquer = rebrancher)
    if (const int c = sidechain::Channel(tr, fx); c >= 0)
    {
        const std::string problem = sidechain::Problem(tr, fx);
        const bool ok = problem.empty();
        char line[160];
        if (ok && aux > 1) std::snprintf(line, sizeof(line), "Side-chain inputs <- track channels %d/%d", c + 1, c + 2);
        else if (ok)       std::snprintf(line, sizeof(line), "Side-chain input <- track channel %d", c + 1);
        else std::snprintf(line, sizeof(line), "Channels %d/%d: %s. Click to repair", c + 1, c + 2, problem.c_str());
        const float ly = by - std::floor(30.f * s);
        const ImVec2 ts = ImGui::CalcTextSize(line);
        const float lx = std::floor((pa.x + pb.x - ts.x) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(lx, ly));
        if (ImGui::InvisibleButton("##pins", ImVec2(std::max(1.f, ts.x), ts.y)) && !ok)
            deferred::Post([tg = m_trackGuid, fg = m_fxGuid] {
                if (MediaTrack* t = TrackByGuid(tg)) sidechain::Repair(t, sidechain::FindFx(t, fg));
            });
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(ok ? "The plug-in's side-chain pins read these track channels.\nThe sources are sends to them."
                                 : "Click to repair: side-chain pins reconnected, the track sends only its\nfirst channels to its parent, and other plug-ins stop reading or writing\nthese channels (a plug-in opened in surround by \"Auto\" goes back to stereo).");
        DL()->AddText(ImVec2(lx, ly), ok ? kHint : IM_COL32(0xF0, 0x6A, 0x5A, 255), line);
    }
    ImGui::SetCursorScreenPos(ImVec2(bx, by));
    if (ImGui::InvisibleButton("##add", ImVec2(bw, bh))) ImGui::OpenPopup("##sources");
    const bool hovAdd = ImGui::IsItemHovered();
    DL()->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), hovAdd ? Lighten(kButton, 0.12f) : kButton, 3.f * s);
    DL()->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), kButtonEdge, 3.f * s);
    TextCentered(ImVec2(bx, by), ImVec2(bx + bw, by + bh), kText, "Add Side-Chain Source");

    ImGui::SetNextWindowSize(ImVec2(340.f * s, 0.f));
    if (ImGui::BeginPopup("##sources"))
    {
        SourceList(tr, fx);
        ImGui::EndPopup();
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen("##sources")) RequestClose();
}

} // namespace rvf
