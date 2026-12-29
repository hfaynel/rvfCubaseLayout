#include "views/AudioConnectionsView.h"
#include "core/AudioIO.h"
#include "core/Deferred.h"
#include "core/ReaperApi.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace rvf {

using namespace rvf::theme;
namespace aio = rvf::audioio;

namespace {

// Libellé d'un port (mono), d'une paire (stéréo) ou d'une plage (multicanal) :
// « Analog 1 » / « Analog 1 / Analog 2 » / « Analog 1 - Analog 6 »
std::string PortLabel(aio::Dir d, int port, int channels)
{
    if (port + channels > aio::NumPorts(d)) return "Not Connected";
    std::string s = aio::PortName(d, port);
    if (channels == 2) { s += " / "; s += aio::PortName(d, port + 1); }
    else if (channels > 2) { s += " - "; s += aio::PortName(d, port + channels - 1); }
    return s;
}

// Premier port libre (aucun bus ne l'utilise), sinon 0
int FreePort(aio::Dir d, int channels)
{
    const int n = aio::NumPorts(d);
    for (int p = 0; p + channels <= n; ++p)
    {
        bool used = false;
        for (const aio::Bus& b : aio::Buses(d))
            if (p < b.port + b.channels && b.port < p + channels) { used = true; break; }
        if (!used) return p;
    }
    return 0;
}

// Nom par défaut, comme Cubase : « Mono In », « Stereo Out 2 »...
std::string DefaultName(aio::Dir d, int channels)
{
    const std::string base = std::string(aio::SpeakerName(channels)) + (d == aio::In ? " In" : " Out");
    for (int k = 1;; ++k)
    {
        const std::string name = k == 1 ? base : base + " " + std::to_string(k);
        bool taken = false;
        for (const aio::Bus& b : aio::Buses(d)) if (b.name == name) { taken = true; break; }
        if (!taken) return name;
    }
}

// --- Arborescence façon Cubase : petite flèche grise, icônes de bus et de port --------------------
float ArrowWidth() { return std::floor(ImGui::GetFontSize() * 1.1f); }

// Petit triangle plein (▶ replié, ▼ déplié), gris, plus clair au survol
bool TreeArrow(const char* id, bool open)
{
    const float w = ArrowWidth(), h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    const ImU32 c = ImGui::IsItemHovered() ? col::Text : IM_COL32(0x9A, 0x9B, 0x9E, 255);
    const float k = std::floor(ImGui::GetFontSize() * 0.27f);
    const ImVec2 m(std::floor(p.x + w * 0.45f), std::floor(p.y + h * 0.5f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (open) dl->AddTriangleFilled(ImVec2(m.x - k, m.y - k * 0.6f), ImVec2(m.x + k, m.y - k * 0.6f), ImVec2(m.x, m.y + k * 0.75f), c);
    else      dl->AddTriangleFilled(ImVec2(m.x - k * 0.6f, m.y - k), ImVec2(m.x - k * 0.6f, m.y + k), ImVec2(m.x + k * 0.75f, m.y), c);
    return clicked;
}

// Bouton à icône (police Cubase, sinon Lucide), aux couleurs des boutons de la fenêtre
bool IconButton(const char* id, const char* key, const char* fallback, ImVec2 size)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec4 bg = st.Colors[act ? ImGuiCol_ButtonActive : hov ? ImGuiCol_ButtonHovered : ImGuiCol_Button];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    dl->AddRectFilled(p, q, ImGui::ColorConvertFloat4ToU32(bg), st.FrameRounding);
    const ImVec2 c(std::floor((p.x + q.x) * 0.5f), std::floor((p.y + q.y) * 0.5f));
    if (!ui::ExternalIcon(dl, c, col::Text, key, 0.9f))
    {
        const ImVec2 ts = ImGui::CalcTextSize(fallback);
        dl->AddText(ImVec2(std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)), col::Text, fallback);
    }
    return clicked;
}

// Icône de bus (entrée →], sortie [→) dans une case de largeur fixe
void BusIcon(const char* icon)
{
    const float w = ImGui::GetFontSize() * 1.5f, h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 ts = ImGui::CalcTextSize(icon);
    ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor(p.x + (w - ts.x) * 0.5f), std::floor(p.y + (h - ts.y) * 0.5f)), col::Text, icon);
    ImGui::Dummy(ImVec2(w, h));
}

// Icône de port, comme Cubase : trait suivi d'un cercle pointé (-⊙)
void PortIcon(ImVec2 c)
{
    const float r = std::floor(ImGui::GetFontSize() * 0.32f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(c.x - r * 2.6f, c.y), ImVec2(c.x - r, c.y), col::Text, 1.6f);
    dl->AddCircle(c, r, col::Text, 16, 1.6f);
    dl->AddCircleFilled(c, r * 0.38f, col::Text, 12);
}

// Lignes des canaux d'un bus : Mono, Left / Right, ou L R C LFE... (ports consécutifs : les autres suivent).
// x = début du libellé (colonne 0) ; le port se choisit dans la colonne 3. Renvoie true si changé.
bool ChannelRows(aio::Dir d, int* port, int channels, float x)
{
    bool changed = false;
    const int nPorts = aio::NumPorts(d);
    for (int side = 0; side < channels; ++side)
    {
        ImGui::PushID(200 + side);
        ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());
        ImGui::TableSetColumnIndex(0);
        const float fs = ImGui::GetFontSize();
        ImGui::SetCursorPosX(x);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        PortIcon(ImVec2(std::floor(p.x + fs * 1.1f), std::floor(p.y + ImGui::GetFrameHeight() * 0.5f)));
        ImGui::SetCursorPosX(x + fs * 1.7f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(aio::ChannelName(channels, side).c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const int myPort = *port + side;
        const std::string one = PortLabel(d, myPort, 1);
        if (ImGui::BeginCombo("##side", one.c_str(), ImGuiComboFlags_HeightLarge))
        {
            // Canal k : de k à n - canaux + k (les autres canaux du bus doivent exister)
            const int first = side, last = nPorts - channels + side;
            for (int q = first; q <= last; ++q)
            {
                const std::string lbl = PortLabel(d, q, 1) + "##" + std::to_string(q);
                if (ImGui::Selectable(lbl.c_str(), q == myPort) && q != myPort) { *port = q - side; changed = true; }
            }
            if (nPorts == 0) ImGui::TextDisabled("No audio device ports");
            ImGui::EndCombo();
        }
        if (channels >= 2 && ImGui::IsItemHovered())
            ImGui::SetTooltip(channels == 2 ? "REAPER uses consecutive channel pairs:\nthe other side follows"
                                            : "REAPER uses consecutive channels:\nthe other channels follow");
        ImGui::PopID();
    }
    return changed;
}

} // namespace

void AudioConnectionsView::OnOpen() { m_sized = false; }

void AudioConnectionsView::Load()
{
    if (m_loaded) return;
    m_loaded = true;
    if (const char* v = GetExtState("rvfStudio", "audioconn_tab"); v && *v) m_tab = std::clamp(std::atoi(v), 0, 2);
}

void AudioConnectionsView::Draw(float /*scale*/)
{
    Load();
    // Première ouverture dans un docker flottant : taille raisonnable, au centre de REAPER
    if (!m_sized && m_host)
    {
        m_sized = true;
        const char* done = GetExtState("rvfStudio", "audioconn_sized");
        HWND root = GetAncestor(m_host, GA_ROOT), main = GetMainHwnd();
        if ((!done || done[0] != '1') && root && root != main)
            deferred::Post([root, main] {
                if (!IsWindow(root)) return;
                RECT mr{};
                GetWindowRect(main, &mr);
                const int w = (int)((mr.right - mr.left) * 0.55), h = (int)((mr.bottom - mr.top) * 0.45);
                SetWindowPos(root, nullptr, mr.left + ((mr.right - mr.left) - w) / 2, mr.top + ((mr.bottom - mr.top) - h) / 2,
                             w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                SetExtState("rvfStudio", "audioconn_sized", "1", true);
            });
    }

    static const char* const kTabs[] = { "Inputs", "Outputs", "External Effects" };
    if (ui::Tabs("##audioconn", kTabs, 3, &m_tab))
    {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%d", m_tab);
        SetExtState("rvfStudio", "audioconn_tab", buf, true);
        m_editDir = -1;
    }
    if (m_tab == 2) { DrawEffects(); return; }
    DrawBuses(m_tab == 0 ? aio::In : aio::Out);
}

void AudioConnectionsView::DrawBuses(int dirInt)
{
    const aio::Dir d = (aio::Dir)dirInt;
    const float s = ui::S();
    std::vector<aio::Bus>& buses = aio::Buses(d);
    std::vector<char>& expanded = m_expanded[d];
    expanded.resize(buses.size(), 0);
    int& sel = m_sel[d];
    if (sel >= (int)buses.size()) sel = -1;
    bool changed = false;

    // --- Barre : [Add Bus] [Remove Bus] ........ [Audio Settings...] [+] [-] -------------------
    const float bh = ImGui::GetFrameHeight();
    if (ImGui::Button("Add Bus", ImVec2(110.f * s, bh))) ImGui::OpenPopup("##addbus");
    if (ImGui::BeginPopup("##addbus"))
    {
        for (int c = 0; c < aio::kSpeakerCount; ++c)
            if (const int ch = aio::kSpeakerChannels[c]; ImGui::MenuItem(aio::SpeakerName(ch)))
            {
                buses.push_back({ DefaultName(d, ch), ch, FreePort(d, ch) });
                expanded.push_back(0);
                sel = (int)buses.size() - 1;
                changed = true;
            }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(sel < 0);
    const bool remove = ImGui::Button("Remove Bus", ImVec2(110.f * s, bh));
    ImGui::EndDisabled();
    // À droite : réglages audio de REAPER, tout déplier / replier
    const char* settingsLabel = "Audio Settings...";
    const float sw = ImGui::CalcTextSize(settingsLabel).x + 20.f * s, iw = bh;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - sw - 2.f * iw - 2.f * ImGui::GetStyle().ItemSpacing.x));
    // Préférences (boîte modale) après la frame, pas au milieu du dessin
    if (ImGui::Button(settingsLabel, ImVec2(sw, bh))) deferred::Post([] { Main_OnCommand(40016, 0); });   // Options: Preferences
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("REAPER Preferences (Audio > Device: driver, inputs, outputs)");
    ImGui::SameLine();
    if (IconButton("##expandall", "#expandAll", ICON_CHEVRONS_UP_DOWN, ImVec2(iw, bh))) std::fill(expanded.begin(), expanded.end(), (char)1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Expand all");
    ImGui::SameLine();
    if (IconButton("##collapseall", "#collapseAll", ICON_CHEVRONS_DOWN_UP, ImVec2(iw, bh))) std::fill(expanded.begin(), expanded.end(), (char)0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Collapse all");
    ImGui::Dummy(ImVec2(0.f, 2.f * s));

    char device[256];
    aio::DeviceName(d, device, sizeof(device));
    const int nPorts = aio::NumPorts(d);
    int removeIdx = remove ? sel : -1;

    // --- Tableau : Bus Name | Speakers | Audio Device | Device Port ------------------------------
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, IM_COL32(0x3A, 0x3B, 0x3E, 255));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, IM_COL32(255, 255, 255, 6));
    const ImGuiTableFlags tf = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV
                             | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    const ImVec2 tablePos = ImGui::GetCursorScreenPos(), tableSize(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    if (ImGui::BeginTable("##buses", 4, tf, ImVec2(0.f, tableSize.y)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Bus Name", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Speakers", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("Audio Device", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn("Device Port", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();

        const float arrowW = ArrowWidth(), iconW = ImGui::GetFontSize() * 1.5f;
        for (int k = 0; k < (int)buses.size(); ++k)
        {
            aio::Bus& b = buses[(size_t)k];
            const bool connected = aio::Connected(d, b);
            ImGui::PushID(k);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());

            // Nom (double-clic : renommer), flèche des bus stéréo
            ImGui::TableSetColumnIndex(0);
            const float rowX = ImGui::GetCursorPosX();
            if (TreeArrow("##exp", expanded[(size_t)k] != 0)) expanded[(size_t)k] ^= 1;
            ImGui::SameLine(0.f, 0.f);
            BusIcon(d == aio::In ? ICON_LOG_IN : ICON_LOG_OUT);
            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(rowX + arrowW + iconW);
            if (m_editDir == d && m_editIdx == k)
            {
                if (m_editFocus) { ImGui::SetKeyboardFocusHere(); m_editFocus = false; }
                ImGui::SetNextItemWidth(-FLT_MIN);
                const bool enter = ImGui::InputText("##name", m_editBuf, sizeof(m_editBuf), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                if (enter || ImGui::IsItemDeactivated())
                {
                    if (m_editBuf[0]) { b.name = m_editBuf; changed = true; }
                    m_editDir = -1;
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_editDir = -1;
            }
            else
            {
                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable(b.name.c_str(), sel == k, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap
                                      | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.f, ImGui::GetFrameHeight() - 2.f * ImGui::GetStyle().FramePadding.y)))
                {
                    sel = k;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        m_editDir = d; m_editIdx = k; m_editFocus = true;
                        std::snprintf(m_editBuf, sizeof(m_editBuf), "%s", b.name.c_str());
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to rename");
                if (ImGui::BeginPopupContextItem("##busctx"))
                {
                    sel = k;
                    if (ImGui::MenuItem("Rename"))
                    {
                        m_editDir = d; m_editIdx = k; m_editFocus = true;
                        std::snprintf(m_editBuf, sizeof(m_editBuf), "%s", b.name.c_str());
                    }
                    if (ImGui::MenuItem("Remove Bus")) removeIdx = k;
                    ImGui::EndPopup();
                }
            }

            // Mono / Stéréo
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col::TextDim));
            if (ImGui::BeginCombo("##spk", aio::SpeakerName(b.channels), ImGuiComboFlags_NoArrowButton))
            {
                ImGui::PopStyleColor();
                for (int c = 0; c < aio::kSpeakerCount; ++c)
                    if (const int ch = aio::kSpeakerChannels[c];
                        ImGui::Selectable(aio::SpeakerName(ch), b.channels == ch) && b.channels != ch)
                    {
                        b.channels = ch;
                        if (b.port + ch > nPorts) b.port = std::max(0, nPorts - ch);   // tous les canaux sur la carte
                        changed = true;
                    }
                ImGui::EndCombo();
            }
            else ImGui::PopStyleColor();

            // Carte son
            ImGui::TableSetColumnIndex(2);
            ImGui::AlignTextToFramePadding();
            if (connected) ImGui::TextUnformatted(device);
            else ImGui::TextDisabled("Not Connected");

            // Port(s) : un port (mono), une paire (stéréo) ou une plage consécutive (multicanal, comme REAPER)
            ImGui::TableSetColumnIndex(3);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const std::string cur = PortLabel(d, b.port, b.channels);
            if (ImGui::BeginCombo("##port", cur.c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (int p = 0; p + b.channels <= nPorts; ++p)
                {
                    const std::string lbl = PortLabel(d, p, b.channels) + "##" + std::to_string(p);
                    if (ImGui::Selectable(lbl.c_str(), p == b.port) && p != b.port) { b.port = p; changed = true; }
                }
                if (nPorts == 0) ImGui::TextDisabled("No audio device ports");
                ImGui::EndCombo();
            }

            // Bus déplié : un canal par ligne (Mono, Left / Right, L R C LFE...)
            if (expanded[(size_t)k] && ChannelRows(d, &b.port, b.channels, rowX + arrowW + iconW * 0.5f)) changed = true;
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor(3);
    if (buses.empty())   // état vide : texte grisé au milieu du tableau
    {
        const char* hint = "No bus yet: \"Add Bus\" names ports of your audio interface (mono, stereo or surround)";
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        ImGui::GetWindowDrawList()->AddText(ImVec2(tablePos.x + std::max(0.f, (tableSize.x - ts.x) * 0.5f), tablePos.y + tableSize.y * 0.45f),
                                            col::TextDim, hint);
    }

    if (removeIdx >= 0 && removeIdx < (int)buses.size())
    {
        buses.erase(buses.begin() + removeIdx);
        expanded.erase(expanded.begin() + removeIdx);
        sel = -1;
        m_editDir = -1;
        changed = true;
    }
    if (changed) aio::Save(d);
}

// =============================================================================================
// External Effects : appareils analogiques (envoi vers des sorties, retour par des entrées)
void AudioConnectionsView::DrawEffects()
{
    const float s = ui::S();
    std::vector<aio::ExtFx>& fxs = aio::Effects();
    std::vector<char>& expanded = m_expanded[2];
    expanded.resize(fxs.size(), 0);
    int& sel = m_sel[2];
    if (sel >= (int)fxs.size()) sel = -1;
    bool changed = false;
    constexpr int kEdit = 2;   // m_editDir des effets externes

    // --- Barre : [Add External Effect] [Remove] .................... [+] [-] ---------------------
    const float bh = ImGui::GetFrameHeight();
    if (ImGui::Button("Add External Effect", ImVec2(170.f * s, bh))) ImGui::OpenPopup("##addfx");
    if (ImGui::BeginPopup("##addfx"))
    {
        for (const int ch : { 1, 2 })
            if (ImGui::MenuItem(ch == 1 ? "Mono" : "Stereo"))
            {
                aio::ExtFx fx;
                fx.channels = ch;
                fx.sendPort = FreePort(aio::Out, ch);
                fx.returnPort = FreePort(aio::In, ch);
                for (int k = 1;; ++k)
                {
                    fx.name = k == 1 ? "External Effect" : "External Effect " + std::to_string(k);
                    bool taken = false;
                    for (const aio::ExtFx& o : fxs) if (o.name == fx.name) { taken = true; break; }
                    if (!taken) break;
                }
                fxs.push_back(fx);
                expanded.push_back(7);
                sel = (int)fxs.size() - 1;
                changed = true;
            }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(sel < 0);
    int removeIdx = ImGui::Button("Remove", ImVec2(110.f * s, bh)) ? sel : -1;
    ImGui::SameLine();
    int pingIdx = ImGui::Button("Get Delay from Ping", ImVec2(170.f * s, bh)) ? sel : -1;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Insert the effect, run \"Ping detect\" in ReaInsert,\nthen click here: its delay comes back into this table");
    if (!m_pingMsg.empty())
    {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", m_pingMsg.c_str());
    }
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - 2.f * bh - ImGui::GetStyle().ItemSpacing.x));
    if (IconButton("##fxexpandall", "#expandAll", ICON_CHEVRONS_UP_DOWN, ImVec2(bh, bh))) std::fill(expanded.begin(), expanded.end(), (char)7);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Expand all");
    ImGui::SameLine();
    if (IconButton("##fxcollapseall", "#collapseAll", ICON_CHEVRONS_DOWN_UP, ImVec2(bh, bh))) std::fill(expanded.begin(), expanded.end(), (char)0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Collapse all");
    ImGui::Dummy(ImVec2(0.f, 2.f * s));

    const double sr = aio::SampleRate();
    char devOut[256], devIn[256];
    aio::DeviceName(aio::Out, devOut, sizeof(devOut));
    aio::DeviceName(aio::In, devIn, sizeof(devIn));

    // Valeur numérique façon Cubase : case claire, chiffres sombres en gras ; glisser / Ctrl+clic
    auto valueCell = [&](const char* id, double* v, double lo, double hi, const char* fmt) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0xDC, 0xDC, 0xDC, 255));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0xEC, 0xEC, 0xEC, 255));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0xF5, 0xF5, 0xF5, 255));
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0x10, 0x10, 0x10, 255));
        ImGui::PushFont(theme::Bold());
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::DragScalar(id, ImGuiDataType_Double, v, 0.05f, &lo, &hi, fmt, ImGuiSliderFlags_AlwaysClamp);
        const bool done = ImGui::IsItemDeactivatedAfterEdit();   // enregistré au relâchement, pas à chaque frame
        ImGui::PopFont();
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag, or Ctrl+click to type a value");
        return done;
    };

    // --- Tableau : Bus Name | Speakers | Audio Device | Device Port | Delay | Send Gain | Return Gain
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, IM_COL32(0x3A, 0x3B, 0x3E, 255));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, IM_COL32(255, 255, 255, 6));
    const ImGuiTableFlags tf = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV
                             | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    const ImVec2 tablePos = ImGui::GetCursorScreenPos(), tableSize(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    if (ImGui::BeginTable("##extfx", 7, tf, ImVec2(0.f, tableSize.y)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Bus Name", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Speakers", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("Audio Device", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Device Port", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Delay", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("Send Gain", ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn("Return Gain", ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableHeadersRow();

        const float arrowW = ArrowWidth(), iconW = ImGui::GetFontSize() * 1.5f;
        for (int k = 0; k < (int)fxs.size(); ++k)
        {
            aio::ExtFx& fx = fxs[(size_t)k];
            ImGui::PushID(k);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());

            // Nom (double-clic : renommer) et flèche : Send / Return
            ImGui::TableSetColumnIndex(0);
            const float rowX = ImGui::GetCursorPosX();
            char& ex = expanded[(size_t)k];   // bit 0 : effet déplié, bit 1 : Send Bus, bit 2 : Return Bus
            if (TreeArrow("##exp", (ex & 1) != 0)) ex ^= 1;
            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorPosX(rowX + arrowW);
            if (m_editDir == kEdit && m_editIdx == k)
            {
                if (m_editFocus) { ImGui::SetKeyboardFocusHere(); m_editFocus = false; }
                ImGui::SetNextItemWidth(-FLT_MIN);
                const bool enter = ImGui::InputText("##name", m_editBuf, sizeof(m_editBuf), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                if (enter || ImGui::IsItemDeactivated())
                {
                    if (m_editBuf[0]) { fx.name = m_editBuf; changed = true; }
                    m_editDir = -1;
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_editDir = -1;
            }
            else
            {
                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable(fx.name.c_str(), sel == k, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap
                                      | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.f, ImGui::GetFrameHeight() - 2.f * ImGui::GetStyle().FramePadding.y)))
                {
                    sel = k;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        m_editDir = kEdit; m_editIdx = k; m_editFocus = true;
                        std::snprintf(m_editBuf, sizeof(m_editBuf), "%s", fx.name.c_str());
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to rename");
                if (ImGui::BeginPopupContextItem("##fxctx"))
                {
                    sel = k;
                    if (ImGui::MenuItem("Rename"))
                    {
                        m_editDir = kEdit; m_editIdx = k; m_editFocus = true;
                        std::snprintf(m_editBuf, sizeof(m_editBuf), "%s", fx.name.c_str());
                    }
                    if (ImGui::MenuItem("Get Delay from Ping")) pingIdx = k;
                    if (ImGui::MenuItem("Remove")) removeIdx = k;
                    ImGui::EndPopup();
                }
            }

            // Mono / Stéréo (envoi et retour ont le même nombre de canaux, comme ReaInsert)
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const char* spk = fx.channels == 2 ? "Stereo/Stereo" : "Mono/Mono";
            if (ImGui::BeginCombo("##spk", spk, ImGuiComboFlags_NoArrowButton))
            {
                for (const int ch : { 1, 2 })
                    if (ImGui::Selectable(ch == 1 ? "Mono/Mono" : "Stereo/Stereo", fx.channels == ch) && fx.channels != ch)
                    {
                        fx.channels = ch;
                        if (ch == 2 && fx.sendPort + 1 >= aio::NumPorts(aio::Out)) fx.sendPort = std::max(0, aio::NumPorts(aio::Out) - 2);
                        if (ch == 2 && fx.returnPort + 1 >= aio::NumPorts(aio::In)) fx.returnPort = std::max(0, aio::NumPorts(aio::In) - 2);
                        changed = true;
                    }
                ImGui::EndCombo();
            }

            // Carte son et résumé des ports (le détail est dans les lignes Send / Return)
            ImGui::TableSetColumnIndex(2);
            ImGui::AlignTextToFramePadding();
            if (aio::Connected(fx)) ImGui::TextUnformatted(devOut);
            else ImGui::TextDisabled("Not Connected");
            ImGui::TableSetColumnIndex(3);
            ImGui::AlignTextToFramePadding();
            {
                if (!(ex & 1))
                {
                    const std::string sum = PortLabel(aio::Out, fx.sendPort, fx.channels) + "  >  " + PortLabel(aio::In, fx.returnPort, fx.channels);
                    ImGui::TextDisabled("%s", sum.c_str());
                }
            }

            // Délai (ms) et gains (dB)
            ImGui::TableSetColumnIndex(4);
            {
                // Comme Cubase : « 0.02 ms (1) », samples à la fréquence de la carte
                char fmt[48];
                std::snprintf(fmt, sizeof(fmt), "%%.2f ms (%d)", (int)std::lround(fx.delayMs * sr / 1000.0));
                if (valueCell("##delay", &fx.delayMs, -100.0, 1000.0, fmt)) changed = true;
            }
            ImGui::TableSetColumnIndex(5);
            if (valueCell("##sgain", &fx.sendGainDb, -24.0, 24.0, "%.2f dB")) changed = true;
            ImGui::TableSetColumnIndex(6);
            if (valueCell("##rgain", &fx.returnGainDb, -24.0, 24.0, "%.2f dB")) changed = true;

            // Déplié, comme Cubase : Send Bus (sorties de la carte vers l'appareil) et Return Bus (entrées
            // depuis l'appareil), chacun dépliable en Left / Right
            if (ex & 1)
                for (int side = 0; side < 2; ++side)
                {
                    const bool send = side == 0;
                    const char bit = (char)(send ? 2 : 4);
                    ImGui::PushID(100 + side);
                    ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());
                    ImGui::TableSetColumnIndex(0);
                    const float subX = rowX + arrowW;
                    ImGui::SetCursorPosX(subX);
                    if (TreeArrow("##subexp", (ex & bit) != 0)) ex ^= bit;
                    ImGui::SameLine(0.f, 0.f);
                    BusIcon(send ? ICON_LOG_OUT : ICON_LOG_IN);
                    ImGui::SameLine(0.f, 0.f);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(send ? "Send Bus" : "Return Bus");
                    ImGui::TableSetColumnIndex(1);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", fx.channels == 2 ? "Stereo" : "Mono");
                    ImGui::TableSetColumnIndex(2);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(send ? devOut : devIn);
                    if (ex & bit)
                    {
                        int* port = send ? &fx.sendPort : &fx.returnPort;
                        if (ChannelRows(send ? aio::Out : aio::In, port, fx.channels, subX + arrowW + iconW * 0.5f)) changed = true;
                    }
                    ImGui::PopID();
                }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor(3);
    if (fxs.empty())
    {
        const char* hint = "No external effect yet: \"Add External Effect\" describes a hardware unit (send outputs, return inputs)";
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        ImGui::GetWindowDrawList()->AddText(ImVec2(tablePos.x + std::max(0.f, (tableSize.x - ts.x) * 0.5f), tablePos.y + tableSize.y * 0.45f),
                                            col::TextDim, hint);
    }

    // Délai mesuré par le ping de ReaInsert (effet déjà inséré, du même nom)
    if (pingIdx >= 0 && pingIdx < (int)fxs.size())
    {
        aio::ExtFx& fx = fxs[(size_t)pingIdx];
        double ms = 0.0;
        if (aio::DelayFromInserted(fx, &ms))
        {
            fx.delayMs = ms;
            changed = true;
            char msg[160];
            std::snprintf(msg, sizeof(msg), "%s: %.2f ms (%d samples)", fx.name.c_str(), ms, (int)std::lround(ms * sr / 1000.0));
            m_pingMsg = msg;
        }
        else m_pingMsg = "\"" + fx.name + "\" is not inserted in this project";
    }

    if (removeIdx >= 0 && removeIdx < (int)fxs.size())
    {
        fxs.erase(fxs.begin() + removeIdx);
        expanded.erase(expanded.begin() + removeIdx);
        sel = -1;
        m_editDir = -1;
        changed = true;
    }
    if (changed) aio::SaveEffects();
}

} // namespace rvf
