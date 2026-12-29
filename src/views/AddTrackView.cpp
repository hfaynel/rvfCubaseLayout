#include "views/AddTrackView.h"
#include "core/AudioIO.h"
#include "core/CrashLog.h"
#include "core/Deferred.h"
#include "core/FxSlots.h"
#include "core/Guids.h"
#include "core/ReaperApi.h"
#include "platform/NativeMenu.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace addtrack {
namespace {
AddTrackView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;
}

void Open()
{
    if (!s_wnd)
    {
        auto v = std::make_unique<AddTrackView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    s_view->Reset();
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
} // namespace addtrack

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Couleurs mesurées sur le dialogue de Cubase
constexpr ImU32 kBg        = IM_COL32(0x2B, 0x2C, 0x2E, 255);
constexpr ImU32 kPanel     = IM_COL32(0x23, 0x24, 0x26, 255);
constexpr ImU32 kPanelEdge = IM_COL32(0x3E, 0x3F, 0x42, 255);
constexpr ImU32 kField     = IM_COL32(0x1E, 0x1F, 0x21, 255);
constexpr ImU32 kFieldHov  = IM_COL32(0x2A, 0x2B, 0x2E, 255);
constexpr ImU32 kFieldEdge = IM_COL32(0x5A, 0x5B, 0x5E, 255);
constexpr ImU32 kIconBox   = IM_COL32(0x3B, 0x3C, 0x3F, 255);
constexpr ImU32 kText      = IM_COL32(0xE2, 0xE2, 0xE4, 255);
constexpr ImU32 kHint      = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kOkBg      = IM_COL32(0xD9, 0xD9, 0xDB, 255);
constexpr ImU32 kOkText    = IM_COL32(0x22, 0x22, 0x24, 255);
constexpr ImU32 kCancelBg  = IM_COL32(0x5C, 0x5D, 0x60, 255);

using guid::TrackByGuid;

std::string TrackName(MediaTrack* tr)
{
    char n[256] = {};
    GetSetMediaTrackInfo_String(tr, "P_NAME", n, false);
    if (!n[0]) std::snprintf(n, sizeof(n), "Track %d", (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));
    return n;
}

// « Superior Drummer 3 (Toontrack) » -> nom, éditeur
void SplitVendor(const std::string& label, std::string* name, std::string* vendor)
{
    const size_t p = label.rfind(" (");
    if (p != std::string::npos && label.back() == ')') { *name = label.substr(0, p); *vendor = label.substr(p + 2, label.size() - p - 3); }
    else { *name = label; *vendor = "Other"; }
}

std::string InputLabel(int in)
{
    if (in < 0) return "None";
    if (!(in & 4096)) return "Audio input";
    const int dev = (in >> 5) & 63;
    if (dev == 63) return "All MIDI Inputs";
    if (dev == 62) return "Virtual MIDI keyboard";
    char name[256] = {};
    if (GetMIDIInputName(dev, name, sizeof(name))) return name;
    return "MIDI input " + std::to_string(dev + 1);
}

} // namespace

AddTrackView::AddTrackView()
{
    // Dernier instrument choisi (ExtState persistant)
    if (const char* v = GetExtState("rvfStudio", "addtrack_fx"); v && *v)
        for (const slots::InstalledFx& f : slots::Installed())
            if (f.name == v) { m_fxName = f.name; m_fxIdent = f.ident; m_fxLabel = f.label; break; }
}

void AddTrackView::Reset()
{
    m_name[0] = 0;
    m_count = 1;
    if (!m_outGuid.empty() && !TrackByGuid(m_outGuid)) m_outGuid.clear();   // piste supprimée
}

void AddTrackView::InstrumentMenu()
{
    // Instruments regroupés par éditeur (sous-menus), comme le sélecteur de Cubase
    std::map<std::string, std::vector<const slots::InstalledFx*>> byVendor;
    for (const slots::InstalledFx& f : slots::Installed())
    {
        if (!f.instrument) continue;
        std::string name, vendor;
        SplitVendor(f.label, &name, &vendor);
        byVendor[vendor].push_back(&f);
    }
    std::vector<ui::MenuItem> items;
    for (auto& [vendor, list] : byVendor)
    {
        items.push_back({ ">" + vendor });
        std::sort(list.begin(), list.end(), [](const slots::InstalledFx* a, const slots::InstalledFx* b) { return a->label < b->label; });
        for (const slots::InstalledFx* f : list)
        {
            std::string name, v;
            SplitVendor(f->label, &name, &v);
            const std::string text = name + "\t" + f->type;
            const std::string fn = f->name, fi = f->ident, fl = f->label;
            items.push_back({ text, f->name == m_fxName, [this, fn, fi, fl] {
                m_fxName = fn; m_fxIdent = fi; m_fxLabel = fl;
                SetExtState("rvfStudio", "addtrack_fx", fn.c_str(), true);
                if (m_renderNow) m_renderNow();
            } });
        }
        items.push_back({ "<" });
    }
    if (items.empty()) items.push_back({ "No instrument plug-in found", false, nullptr, false });
    ui::NativeMenu(m_host, std::move(items));
}

void AddTrackView::InputMenu()
{
    std::vector<ui::MenuItem> items;
    auto add = [&](const std::string& text, int v) {
        items.push_back({ text, m_input == v, [this, v] { m_input = v; if (m_renderNow) m_renderNow(); } });
    };
    add("All MIDI Inputs", 4096 | (63 << 5));
    add("Virtual MIDI keyboard", 4096 | (62 << 5));
    items.push_back({ "-" });
    char name[256];
    for (int i = 0, n = GetNumMIDIInputs(); i < n && i < 62; ++i)
    {
        name[0] = 0;
        if (GetMIDIInputName(i, name, sizeof(name))) add(name, 4096 | (i << 5));
    }
    items.push_back({ "-" });
    add("None", -1);
    ui::NativeMenu(m_host, std::move(items));
}

void AddTrackView::OutputMenu()
{
    std::vector<ui::MenuItem> items;
    auto redraw = [this] { if (m_renderNow) m_renderNow(); };
    items.push_back({ "Master", m_outGuid.empty() && m_outBus < 0, [this, redraw] { m_outGuid.clear(); m_outBus = -1; redraw(); } });
    // Bus de sortie (Audio Connections)
    const std::vector<audioio::Bus>& buses = audioio::Buses(audioio::Out);
    if (!buses.empty()) items.push_back({ "-" });
    for (size_t k = 0; k < buses.size(); ++k)
        items.push_back({ buses[k].name, m_outBus == (int)k, [this, k, redraw] { m_outBus = (int)k; m_outGuid.clear(); redraw(); },
                          audioio::Connected(audioio::Out, buses[k]) });
    // Pistes de groupe / FX d'abord (comme les Group / FX Channels de Cubase), puis toutes les pistes
    std::vector<ui::MenuItem> groups, all;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* t = GetTrack(nullptr, i);
        const std::string g = guid::TrackGuid(t), type = trk::UserType(t);
        char label[300];
        std::snprintf(label, sizeof(label), "%02d  %s", i + 1, TrackName(t).c_str());
        ui::MenuItem it{ label, m_outGuid == g, [this, g, redraw] { m_outGuid = g; m_outBus = -1; redraw(); } };
        if (type == "group" || type == "fx") groups.push_back(it);
        all.push_back(std::move(it));
    }
    if (!groups.empty()) { items.push_back({ "-" }); items.insert(items.end(), groups.begin(), groups.end()); }
    if (!all.empty())
    {
        items.push_back({ "-" });
        items.push_back({ ">All tracks" });
        items.insert(items.end(), all.begin(), all.end());
        items.push_back({ "<" });
    }
    ui::NativeMenu(m_host, std::move(items));
}

void AddTrackView::Create()
{
    const std::string fxName = m_fxName, fxIdent = m_fxIdent, outGuid = m_outGuid;
    std::string base = m_name;
    if (base.empty() && !m_fxLabel.empty()) { std::string v; SplitVendor(m_fxLabel, &base, &v); }
    const int input = m_input, color = m_color, count = std::clamp(m_count, 1, 64), outBus = m_outBus;
    crash::Note("add instrument track %s x%d", fxName.c_str(), count);
    deferred::Post([=] {
        // Après la piste sélectionnée (comme Cubase), sinon à la fin
        int at = CountTracks(nullptr);
        for (int i = CountTracks(nullptr) - 1; i >= 0; --i)
            if (IsTrackSelected(GetTrack(nullptr, i))) { at = i + 1; break; }
        MediaTrack* out = TrackByGuid(outGuid);
        Undo_BeginBlock2(nullptr);
        PreventUIRefresh(1);
        MediaTrack* first = nullptr;
        for (int k = 0; k < count; ++k)
        {
            InsertTrackAtIndex(at + k, true);
            MediaTrack* tr = GetTrack(nullptr, at + k);
            if (!tr) break;
            if (!first) first = tr;
            trk::SetTimeTimebase(tr);
            if (!fxName.empty())
            {
                int fx = TrackFX_AddByName(tr, fxName.c_str(), false, -1000);
                if (fx < 0 && !fxIdent.empty()) fx = TrackFX_AddByName(tr, fxIdent.c_str(), false, -1000);
            }
            char name[300];
            if (count > 1) std::snprintf(name, sizeof(name), "%s %d", base.c_str(), k + 1);
            else std::snprintf(name, sizeof(name), "%s", base.c_str());
            GetSetMediaTrackInfo_String(tr, "P_NAME", name, true);
            if (color) SetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR", color | 0x1000000);
            SetMediaTrackInfo_Value(tr, "I_RECINPUT", input);
            SetMediaTrackInfo_Value(tr, "I_RECMON", 1);
            trk::SetUserType(tr, "instrument");
            if (out && out != tr) trk::SetOutputTo(tr, out);
            else if (outBus >= 0) trk::SetOutputToBus(tr, outBus);
        }
        if (first)
        {
            SetOnlyTrackSelected(first);
            SetMediaTrackInfo_Value(first, "I_RECARM", 1);   // prête à jouer, comme Cubase
            for (int k = 1; k < count; ++k)
                if (MediaTrack* t = GetTrack(nullptr, at + k)) SetTrackSelected(t, true);
        }
        PreventUIRefresh(-1);
        TrackList_AdjustWindows(false);
        UpdateArrange();
        Undo_EndBlock2(nullptr, count > 1 ? "rvfCubaseLayout: add instrument tracks" : "rvfCubaseLayout: add instrument track", -1);
    });
    RequestClose();
}

void AddTrackView::Draw(float /*scale*/)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    DL()->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), kBg);

    const float m = std::floor(10.f * s), pad = std::floor(26.f * s);
    const float footer = std::floor(48.f * s);
    const ImVec2 pa(wp.x + m, wp.y + m), pb(wp.x + ws.x - m, wp.y + ws.y - footer);
    DL()->AddRectFilled(pa, pb, kPanel, 6.f * s);
    DL()->AddRect(pa, pb, kPanelEdge, 6.f * s, 0, 1.5f * s);

    // --- En-tête : icône et type de piste ----------------------------------------------------------
    const float box = std::floor(56.f * s);
    const ImVec2 ba(pa.x + pad, pa.y + std::floor(28.f * s)), bb(ba.x + box, ba.y + box);
    DL()->AddRectFilled(ba, bb, kIconBox, 4.f * s);
    DL()->AddRect(ba, bb, IM_COL32(0x55, 0x56, 0x59, 255), 4.f * s);
    const ImVec2 bc(std::floor((ba.x + bb.x) * 0.5f), std::floor((ba.y + bb.y) * 0.5f));
    if (!ui::ExternalIcon(DL(), bc, kText, ICON_PIANO, 1.9f))
    {
        const ImVec2 ts = ImGui::CalcTextSize(ICON_PIANO);
        DL()->AddText(ImVec2(bc.x - ts.x * 0.5f, bc.y - ts.y * 0.5f), kText, ICON_PIANO);
    }
    DL()->AddText(ImVec2(bb.x + 34.f * s, std::floor(bc.y - ImGui::GetFontSize() * 0.5f)), kText, "Instrument");
    const float sepY = std::floor(bb.y + 28.f * s);
    DL()->AddLine(ImVec2(pa.x + pad, sepY), ImVec2(pb.x - pad, sepY), IM_COL32(0x4A, 0x4B, 0x4E, 255), 1.f);

    // --- Lignes : libellé à gauche, champ à droite --------------------------------------------------
    const float rowH = std::floor(30.f * s), rowGap = std::floor(8.f * s);
    const float fieldW = std::floor(std::min(250.f * s, (pb.x - pa.x) * 0.55f));
    const float fx0 = pb.x - pad - fieldW;
    float y = sepY + std::floor(22.f * s);
    auto label = [&](const char* text) {
        DL()->AddText(ImVec2(pa.x + pad + 6.f * s, std::floor(y + (rowH - ImGui::GetFontSize()) * 0.5f)), kText, text);
    };
    // Champ déroulant : fond sombre, texte, triangle à droite
    auto combo = [&](const char* id, const std::string& text, bool hint, const char* tip) {
        label(id + 2);
        ImGui::SetCursorScreenPos(ImVec2(fx0, y));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(fieldW, rowH));
        const bool hov = ImGui::IsItemHovered();
        if (hov && tip) ImGui::SetTooltip("%s", tip);
        DL()->AddRectFilled(ImVec2(fx0, y), ImVec2(fx0 + fieldW, y + rowH), hov ? kFieldHov : kField, 3.f * s);
        DL()->AddRect(ImVec2(fx0, y), ImVec2(fx0 + fieldW, y + rowH), kFieldEdge, 3.f * s);
        const float ax = fx0 + fieldW - 16.f * s, cy = y + rowH * 0.5f, k = 5.f * s;
        DL()->AddTriangleFilled(ImVec2(ax - k, cy - k * 0.55f), ImVec2(ax + k, cy - k * 0.55f), ImVec2(ax, cy + k * 0.75f), kText);
        ImGui::PushClipRect(ImVec2(fx0 + 8.f * s, y), ImVec2(ax - k - 6.f * s, y + rowH), true);
        DL()->AddText(ImVec2(fx0 + 10.f * s, std::floor(cy - ImGui::GetFontSize() * 0.5f)), hint ? kHint : kText, text.c_str());
        ImGui::PopClipRect();
        y += rowH + rowGap;
        return clicked;
    };

    {
        std::string name, vendor;
        SplitVendor(m_fxLabel, &name, &vendor);
        if (combo("##Instrument", m_fxLabel.empty() ? "Select an instrument" : name, m_fxLabel.empty(),
                  m_fxLabel.empty() ? nullptr : m_fxLabel.c_str()))
            InstrumentMenu();
    }
    if (combo("##Input Routing", InputLabel(m_input), false, "MIDI input of the new track")) InputMenu();
    {
        std::string out = "Master";
        if (MediaTrack* t = TrackByGuid(m_outGuid)) out = TrackName(t);
        else if (m_outBus >= 0 && m_outBus < (int)audioio::Buses(audioio::Out).size()) out = audioio::Buses(audioio::Out)[(size_t)m_outBus].name;
        if (combo("##Output Routing", out, false, "Where the track goes: Master, an output bus\n(Audio Connections) or another track (group / FX)"))
            OutputMenu();
    }

    // Nom
    label("Name");
    ImGui::SetCursorScreenPos(ImVec2(fx0, y));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kField);
    ImGui::PushStyleColor(ImGuiCol_Border, kFieldEdge);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.f * s, std::floor((rowH - ImGui::GetFontSize()) * 0.5f)));
    ImGui::SetNextItemWidth(fieldW);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##name", "Enter Name", m_name, sizeof(m_name));
    y += rowH + rowGap;

    // Couleur : carré à droite, sélecteur de couleur de REAPER
    label("Track Color");
    {
        const float cw = std::floor(fieldW * 0.52f), cx0 = fx0 + fieldW - cw;
        ImGui::SetCursorScreenPos(ImVec2(cx0, y));
        const bool clicked = ImGui::InvisibleButton("##color", ImVec2(cw, rowH));
        const bool hov = ImGui::IsItemHovered();
        int r = 0, g = 0, b = 0;
        if (m_color) ColorFromNative(m_color, &r, &g, &b);
        const ImU32 fill = m_color ? IM_COL32(r, g, b, 255) : (hov ? kFieldHov : kField);
        DL()->AddRectFilled(ImVec2(cx0, y), ImVec2(cx0 + cw, y + rowH), fill, 3.f * s);
        DL()->AddRect(ImVec2(cx0, y), ImVec2(cx0 + cw, y + rowH), kFieldEdge, 3.f * s);
        const float ax = cx0 + cw - 16.f * s, cy = y + rowH * 0.5f, k = 5.f * s;
        const ImU32 ink = m_color ? ContrastText(fill) : kText;
        DL()->AddTriangleFilled(ImVec2(ax - k, cy - k * 0.55f), ImVec2(ax + k, cy - k * 0.55f), ImVec2(ax, cy + k * 0.75f), ink);
        if (!m_color) DL()->AddText(ImVec2(cx0 + 10.f * s, std::floor(cy - ImGui::GetFontSize() * 0.5f)), kHint, "Auto");
        if (hov) ImGui::SetTooltip(m_color ? "Click: change the color\nRight-click: no color" : "Click: choose a color");
        if (clicked)
            deferred::Post([this] {
                int c = m_color;
                if (GR_SelectColor(m_host, &c)) { m_color = c & 0xFFFFFF; if (m_renderNow) m_renderNow(); }
            });
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) m_color = 0;
    }
    y += rowH + rowGap;

    // Nombre
    label("Count");
    {
        const float iw = std::floor(fieldW * 0.52f);
        ImGui::SetCursorScreenPos(ImVec2(fx0 + fieldW - iw, y));
        ImGui::SetNextItemWidth(iw);
        if (ImGui::InputInt("##count", &m_count, 1, 1)) m_count = std::clamp(m_count, 1, 64);
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);

    // --- Boutons ---------------------------------------------------------------------------------
    const float bw = std::floor(118.f * s), bh = std::floor(32.f * s), by = std::floor(wp.y + ws.y - footer + (footer - bh) * 0.5f);
    auto button = [&](const char* id, const char* text, float x, ImU32 bg, ImU32 ink, bool enabled) {
        ImGui::SetCursorScreenPos(ImVec2(x, by));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(bw, bh)) && enabled;
        const bool hov = ImGui::IsItemHovered() && enabled;
        DL()->AddRectFilled(ImVec2(x, by), ImVec2(x + bw, by + bh), hov ? Lighten(bg, 0.12f) : (enabled ? bg : Lighten(bg, -0.35f)), 3.f * s);
        DL()->AddRect(ImVec2(x, by), ImVec2(x + bw, by + bh), IM_COL32(0x70, 0x71, 0x74, 255), 3.f * s);
        const ImVec2 ts = ImGui::CalcTextSize(text);
        DL()->AddText(ImVec2(std::floor(x + (bw - ts.x) * 0.5f), std::floor(by + (bh - ts.y) * 0.5f)), ink, text);
        return clicked;
    };
    const bool ready = !m_fxName.empty();
    const float cancelX = wp.x + ws.x - m - bw, addX = cancelX - bw - std::floor(14.f * s);
    if (button("##add", "Add Track", addX, kOkBg, kOkText, ready)) Create();
    if (!ready && ImGui::IsItemHovered()) ImGui::SetTooltip("Choose an instrument first");
    if (button("##cancel", "Cancel", cancelX, kCancelBg, kText, true)) RequestClose();

    // Clavier : Entrée = Add Track, Échap = Cancel
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) RequestClose();
    else if (ready && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) Create();
}

} // namespace rvf
