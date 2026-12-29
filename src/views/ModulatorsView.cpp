#include "views/ModulatorsView.h"
#include "core/CrashLog.h"
#include "core/Deferred.h"
#include "core/ReaperModulation.h"
#include "views/TrackUtil.h"
#include "ui/IconsData.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace rvf {

using namespace rvf::mods;

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Noms des paramètres d'un plugin (et lesquels sont ceux de l'hôte), relus au plus toutes les 2 s ou
// quand leur nombre change : un plugin à plusieurs centaines de paramètres coûtait autant d'appels à
// REAPER à chaque image. Clé : GUID du plugin (un plugin remplacé a un autre GUID).
struct ParamNames
{
    int count = -1;
    double readAt = -1.0e9;
    std::vector<std::string> names, lower;   // lower : pour la recherche
    std::vector<char> host;
};
std::unordered_map<std::string, ParamNames> g_paramNames;

const ParamNames& ParamNamesOf(MediaTrack* tr, int fx, const std::string& guid, int np)
{
    if (g_paramNames.size() > 256) g_paramNames.clear();   // plugins supprimés : on repart de zéro
    char alt[48];
    std::snprintf(alt, sizeof(alt), "%p/%d", (void*)tr, fx);   // sans GUID : piste et rang
    ParamNames& c = g_paramNames[guid.empty() ? std::string(alt) : guid];
    const double now = ImGui::GetTime();
    if (c.count == np && now - c.readAt < 2.0) return c;
    c.count = np;
    c.readAt = now;
    c.names.resize((size_t)np);
    c.lower.resize((size_t)np);
    c.host.resize((size_t)np);
    for (int p = 0; p < np; ++p)
    {
        c.names[(size_t)p] = modrp::ParamName(tr, fx, p);
        std::string l = c.names[(size_t)p];
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
        c.lower[(size_t)p] = std::move(l);
        c.host[(size_t)p] = modrp::IsHostParam(tr, fx, p) ? 1 : 0;
    }
    return c;
}

// Couleurs des 8 cases (comme les tuiles colorées des modulateurs de Cubase)
constexpr ImU32 kSlotCol[kSlots] = {
    IM_COL32(0xE8, 0xA3, 0x3D, 255), IM_COL32(0x4F, 0xC1, 0xD9, 255), IM_COL32(0x7B, 0xC4, 0x5A, 255),
    IM_COL32(0xA0, 0x7B, 0xDB, 255), IM_COL32(0xE0, 0x6C, 0x9F, 255), IM_COL32(0xD8, 0xC2, 0x4A, 255),
    IM_COL32(0x5A, 0x8C, 0xE0, 255), IM_COL32(0xE0, 0x64, 0x5A, 255),
};
constexpr ImU32 kBox   = IM_COL32(0x1E, 0x1F, 0x21, 255);
constexpr ImU32 kFrame = IM_COL32(0x5A, 0x5C, 0x60, 255);
constexpr ImU32 kGrid  = IM_COL32(0x3A, 0x3B, 0x3D, 255);
constexpr ImU32 kHint  = IM_COL32(0x86, 0x87, 0x8A, 255);
constexpr ImU32 kError = IM_COL32(0xE0, 0x55, 0x55, 255);

constexpr const char* kPayload = "RVF_MODULATOR";   // glisser une case sur un paramètre

ImU32 Dim(ImU32 c, float k)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(v.x * k, v.y * k, v.z * k, v.w));
}

std::string SlotTitle(const Modulator& m, int i)
{
    return std::to_string(i + 1) + "  " + (m.name.empty() ? std::string(TypeName(m.type)) : m.name);
}

// Libellé d'une rangée de réglage, aligné à gauche, puis le contrôle sur le reste de la largeur
void RowLabel(const char* label, float labelW)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelW);
}

} // namespace

// =============================================================================================

bool ModulatorsView::IsAnimating() const
{
    if (modrp::LearnArmed()) return true;   // attend un paramètre touché
    return m_wasPlaying && !m_mods.Empty();   // forme et anneaux suivent la lecture
}

bool ModulatorsView::NeedsRender()
{
    MediaTrack* tr = trk::Current();
    if (tr != m_track) return true;
    return tr && GetProjectStateChangeCount(nullptr) != m_stateCount;
}

void ModulatorsView::OnClose() { modrp::CancelLearn(); }

void ModulatorsView::Commit(bool undo, const char* desc)
{
    MediaTrack* tr = m_track;
    const TrackMods copy = m_mods;
    const std::string d = desc ? desc : "";
    deferred::Post([tr, copy, d, undo] { modrp::Commit(tr, copy, undo ? d.c_str() : nullptr, undo); });
}

void ModulatorsView::AddConnection(int slot, const Target& t)
{
    if (slot < 0 || slot >= kSlots || !m_mods.slot[(size_t)slot].used) return;
    const std::string why = modrp::Conflict(m_mods, slot, t);
    if (!why.empty())
    {
        m_message = why;
        m_messageTime = ImGui::GetTime();
        return;
    }
    Connection c;
    c.target = t;
    c.depth = 0.5f;
    c.bipolar = m_mods.slot[(size_t)slot].type != Type::EnvelopeFollower && m_mods.slot[(size_t)slot].type != Type::MacroKnob;
    m_mods.slot[(size_t)slot].conns.push_back(c);
    m_sel = slot;
    m_done = true;
    m_undo = "rvfCubaseLayout: connect modulator";
}

// --- En-tête : piste, régénérer -------------------------------------------------------------------
void ModulatorsView::Header(float W)
{
    const float s = ui::S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = std::floor(22.f * s);
    DL()->AddRectFilled(p, ImVec2(p.x + W, p.y + h), trk::Color(m_track), 3.f * s);
    const std::string title = "Modulators  -  " + modrp::TrackName(m_track);
    DL()->AddText(theme::Bold(), ImGui::GetFontSize(), ImVec2(p.x + 8.f * s, p.y + (h - ImGui::GetFontSize()) * 0.5f),
                  theme::ContrastText(trk::Color(m_track)), title.c_str());
    if (modrp::HasGenerated(m_mods))
    {
        const float bw = std::floor(96.f * s);
        ImGui::SetCursorScreenPos(ImVec2(p.x + W - bw - 3.f * s, p.y + 2.f * s));
        if (ImGui::Button("Regenerate", ImVec2(bw, h - 4.f * s)))
        {
            MediaTrack* tr = m_track;
            deferred::Post([tr] { modrp::Regenerate(tr); });
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip("Write the automation items of Step, Shaper, Attack Decay, Morph and Wavefold again\n"
                        "(and of LFOs on track volume / pan), after the tempo or the project length changed");
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 4.f * s));
}

// --- Les 8 cases ----------------------------------------------------------------------------------
void ModulatorsView::SlotRow(float W)
{
    const float s = ui::S();
    const float gap = std::floor(4.f * s);
    const float w = std::floor((W - gap * (kSlots - 1)) / kSlots), h = std::floor(44.f * s);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    int addTo = -1, ctxSlot = -1;
    for (int i = 0; i < kSlots; ++i)
    {
        Modulator& m = m_mods.slot[(size_t)i];
        const ImVec2 a(p0.x + i * (w + gap), p0.y), b(a.x + w, a.y + h);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        ImGui::InvisibleButton("##slot", ImVec2(w, h));
        const bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { m_sel = i; if (!m.used) addTo = i; }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && m.used) { m_sel = i; ctxSlot = i; }
        const ImU32 col = kSlotCol[i];
        if (m.used)
        {
            const ImU32 bg = m.enabled ? Dim(col, 0.42f) : theme::col::SlotBg;
            DL()->AddRectFilled(a, b, bg, 3.f * s);
            DL()->AddRectFilled(a, ImVec2(b.x, a.y + 4.f * s), m.enabled ? col : theme::col::ButtonOff, 3.f * s, ImDrawFlags_RoundCornersTop);
            const std::string t = SlotTitle(m, i);
            ImGui::PushClipRect(a, ImVec2(b.x - 18.f * s, b.y), true);
            DL()->AddText(theme::Bold(), ImGui::GetFontSize(), ImVec2(a.x + 6.f * s, a.y + 8.f * s), theme::col::Text, t.c_str());
            char sub[48];
            std::snprintf(sub, sizeof(sub), "%d connection%s", (int)m.conns.size(), m.conns.size() == 1 ? "" : "s");
            DL()->AddText(ImVec2(a.x + 6.f * s, a.y + 25.f * s), theme::col::TextDim, sub);
            ImGui::PopClipRect();
            // Interrupteur en haut à droite
            const ImVec2 pc(b.x - 10.f * s, a.y + 15.f * s);
            DL()->AddCircleFilled(pc, 4.5f * s, m.enabled ? col : theme::col::ButtonOff);
            if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                const ImVec2 mp = ImGui::GetMousePos();
                if (std::fabs(mp.x - pc.x) < 8.f * s && std::fabs(mp.y - pc.y) < 8.f * s)
                {
                    m.enabled = !m.enabled;
                    m_done = true;
                    m_undo = m.enabled ? "rvfCubaseLayout: enable modulator" : "rvfCubaseLayout: disable modulator";
                }
            }
            // Glisser la case sur un paramètre (liste Parameters) : connexion, comme dans Bitwig
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
            {
                ImGui::SetDragDropPayload(kPayload, &i, sizeof(int));
                ImGui::Text("%s: drop on a parameter", SlotTitle(m, i).c_str());
                ImGui::EndDragDropSource();
            }
            if (hov) ui::Tooltip("%s\nClick: show. Drag onto a parameter below: connect.\nRight-click: remove, duplicate.", TypeName(m.type));
        }
        else
        {
            DL()->AddRectFilled(a, b, hov ? theme::col::SlotHover : theme::col::SlotBg, 3.f * s);
            const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const float r = 6.f * s;
            DL()->AddLine(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y), theme::col::TextDim, 1.5f * s);
            DL()->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), theme::col::TextDim, 1.5f * s);
            if (hov) ui::Tooltip("Add a modulator");
        }
        if (i == m_sel) DL()->AddRect(a, b, m.used ? col : theme::col::Accent, 3.f * s, 0, 1.5f * s);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + h + 6.f * s));

    // Ajout : types natifs d'abord, puis ceux rendus en automation items
    if (addTo >= 0) ImGui::OpenPopup("##addmod");
    if (ImGui::BeginPopup("##addmod"))
    {
        ImGui::TextDisabled("REAPER parameter modulation");
        for (Type t : { Type::LFO, Type::EnvelopeFollower, Type::Random, Type::MacroKnob })
            if (ImGui::Selectable(TypeName(t)))
            {
                m_mods.slot[(size_t)m_sel] = MakeDefault(t);
                m_done = true;
                m_undo = "rvfCubaseLayout: add modulator";
            }
        ImGui::Separator();
        ImGui::TextDisabled("Rendered as automation items");
        for (Type t : { Type::Step, Type::Shaper, Type::AttackDecay, Type::MorphLFO, Type::WavefoldLFO })
            if (ImGui::Selectable(TypeName(t)))
            {
                m_mods.slot[(size_t)m_sel] = MakeDefault(t);
                m_done = true;
                m_undo = "rvfCubaseLayout: add modulator";
            }
        ImGui::EndPopup();
    }
    if (ctxSlot >= 0) ImGui::OpenPopup("##slotctx");
    if (ImGui::BeginPopup("##slotctx"))
    {
        Modulator& m = m_mods.slot[(size_t)m_sel];
        if (ImGui::MenuItem("Enabled", nullptr, m.enabled))
        {
            m.enabled = !m.enabled;
            m_done = true;
            m_undo = "rvfCubaseLayout: enable modulator";
        }
        if (ImGui::MenuItem("Duplicate"))
        {
            for (int k = 0; k < kSlots; ++k)
                if (!m_mods.slot[(size_t)k].used)
                {
                    m_mods.slot[(size_t)k] = m;
                    m_mods.slot[(size_t)k].conns.clear();   // un paramètre ne prend qu'un LFO : connexions à refaire
                    m_sel = k;
                    m_done = true;
                    m_undo = "rvfCubaseLayout: duplicate modulator";
                    break;
                }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Remove"))
        {
            m_mods.slot[(size_t)m_sel] = Modulator{};
            m_done = true;
            m_undo = "rvfCubaseLayout: remove modulator";
        }
        ImGui::EndPopup();
    }
}

// --- Réglages du modulateur -------------------------------------------------------------------------
void ModulatorsView::Settings(Modulator& m, float W)
{
    const float s = ui::S();
    const float labelW = std::floor(92.f * s);
    const float fieldW = std::max(60.f * s, W - labelW - 4.f * s);
    auto track = [&](bool changed) {
        if (changed) m_changed = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) { m_done = true; m_undo = "rvfCubaseLayout: modulator settings"; }
    };
    auto pick = [&](bool changed) {
        if (changed) { m_done = true; m_undo = "rvfCubaseLayout: modulator settings"; }
    };
    auto waveCombo = [&](const char* label, const char* id, Wave* w) {
        RowLabel(label, labelW);
        ImGui::SetNextItemWidth(fieldW);
        if (ImGui::BeginCombo(id, WaveName(*w)))
        {
            for (int k = 0; k < (int)Wave::Count; ++k)
                if (ImGui::Selectable(WaveName((Wave)k), (int)*w == k)) { *w = (Wave)k; pick(true); }
            ImGui::EndCombo();
        }
    };

    const Engine eng = EngineOf(m.type);
    ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    ImGui::TextUnformatted(eng == Engine::Generated ? "Rendered as an automation item on each destination"
                         : eng == Engine::Macro     ? "Sets the destinations directly (not automatable)"
                                                    : "REAPER parameter modulation");
    ImGui::PopStyleColor();

    if (m.type == Type::LFO) waveCombo("Waveform", "##wave", &m.wave);
    if (m.type == Type::MorphLFO)
    {
        waveCombo("Waveform 1", "##wave1", &m.wave);
        waveCombo("Waveform 2", "##wave2", &m.wave2);
        float k = (float)m.morph * 100.f;
        RowLabel("Morph", labelW);
        ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##morph", &k, 0.f, 100.f, "%.0f %%"));
        m.morph = k / 100.f;
    }

    if (HasRate(m.type))
    {
        RowLabel("Sync Mode", labelW);
        const float bw = std::floor((fieldW - 2.f * s) * 0.5f), bh = ImGui::GetFrameHeight();
        if (ui::ToggleButton("##freq", "Freq", !m.sync, theme::col::Accent, ImVec2(bw, bh), "Rate in Hz")) { m.sync = false; pick(true); }
        ImGui::SameLine(0.f, 2.f * s);
        if (ui::ToggleButton("##note", "Note", m.sync, theme::col::Accent, ImVec2(bw, bh), "Rate in note values, follows the tempo")) { m.sync = true; pick(true); }
        if (m.sync)
        {
            RowLabel("Note", labelW);
            ImGui::SetNextItemWidth(fieldW);
            if (ImGui::BeginCombo("##rateqn", RateQNLabel(m.rateQN).c_str()))
            {
                for (const auto& r : NoteRates())
                {
                    // LFO natif de REAPER : pas plus court qu'une double croche (0,25 noire)
                    if (eng == Engine::NativeLFO && r.first < 0.25 - 1e-6) continue;
                    if (ImGui::Selectable(r.second, std::fabs(r.first - m.rateQN) < 1e-4)) { m.rateQN = r.first; pick(true); }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            float hz = (float)m.rateHz;
            RowLabel("Frequency", labelW);
            ImGui::SetNextItemWidth(fieldW);
            track(ImGui::SliderFloat("##hz", &hz, 0.01f, 50.f, "%.2f Hz", ImGuiSliderFlags_Logarithmic));
            m.rateHz = hz;
        }
        float ph = (float)m.phase * 360.f;
        RowLabel("Phase", labelW);
        ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##phase", &ph, 0.f, 360.f, "%.0f deg"));
        m.phase = ph / 360.f;
        if (eng != Engine::Generated)
        {
            RowLabel("Retrigger", labelW);
            ImGui::SetNextItemWidth(fieldW);
            const char* names[] = { "Sync to Project Start", "Free" };
            int r = (int)m.retrigger;
            if (ImGui::Combo("##retrig", &r, names, 2)) { m.retrigger = (Retrigger)r; pick(true); }
            if (ImGui::IsItemHovered())
                ui::Tooltip("Sync to Project Start: the phase restarts when playback starts or jumps\n"
                            "Free: the LFO keeps running");
        }
    }

    switch (m.type)
    {
    case Type::EnvelopeFollower:
    {
        float a = (float)m.attackMs, r = (float)m.releaseMs, lo = (float)m.floorDb, hi = (float)m.ceilingDb;
        RowLabel("Attack", labelW);   ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##att", &a, 0.f, 1000.f, "%.0f ms", ImGuiSliderFlags_Logarithmic));
        RowLabel("Release", labelW);  ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##rel", &r, 0.f, 5000.f, "%.0f ms", ImGuiSliderFlags_Logarithmic));
        RowLabel("Threshold", labelW); ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##lo", &lo, -90.f, -1.f, "%.1f dB"));
        RowLabel("Ceiling", labelW);  ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##hi", &hi, -60.f, 12.f, "%.1f dB"));
        m.attackMs = a; m.releaseMs = r; m.floorDb = lo; m.ceilingDb = std::max(hi, lo + 1.f);
        RowLabel("Side-Chain", labelW);
        bool sc = m.sidechain;
        if (ImGui::Checkbox("Follow inputs 3/4##sc", &sc)) { m.sidechain = sc; pick(true); }
        if (ImGui::IsItemHovered())
            ui::Tooltip("Follow the track's inputs 3/4 instead of 1/2: send another track there\n(Routing > Side-Chain)");
        break;
    }
    case Type::MacroKnob:
    {
        float v = (float)m.macro * 100.f;
        RowLabel("Value", labelW);
        ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##macro", &v, 0.f, 100.f, "%.1f %%"));
        m.macro = v / 100.f;
        break;
    }
    case Type::Step:
    {
        int n = m.numSteps;
        RowLabel("Steps", labelW);    ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderInt("##steps", &n, 1, kMaxSteps));
        m.numSteps = std::clamp(n, 1, kMaxSteps);
        float sl = (float)m.slope * 100.f;
        RowLabel("Slope", labelW);    ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##slope", &sl, 0.f, 100.f, "%.0f %%"));
        m.slope = sl / 100.f;
        const float bw = std::floor((fieldW - 4.f * s) / 3.f);
        RowLabel("Edit", labelW);
        if (ImGui::Button("Reverse", ImVec2(bw, 0)))
        {
            std::reverse(m.steps.begin(), m.steps.begin() + m.numSteps);
            pick(true);
        }
        ImGui::SameLine(0.f, 2.f * s);
        if (ImGui::Button("<<", ImVec2(bw, 0)))
        {
            std::rotate(m.steps.begin(), m.steps.begin() + 1, m.steps.begin() + m.numSteps);
            pick(true);
        }
        ImGui::SameLine(0.f, 2.f * s);
        if (ImGui::Button(">>", ImVec2(bw, 0)))
        {
            std::rotate(m.steps.begin(), m.steps.begin() + m.numSteps - 1, m.steps.begin() + m.numSteps);
            pick(true);
        }
        break;
    }
    case Type::Shaper:
        ImGui::TextDisabled("Double-click: add a node. Drag: move. Right-click: delete.");
        break;
    case Type::AttackDecay:
    {
        float sk = (float)m.skew * 100.f, cv = (float)m.curve * 100.f;
        RowLabel("Skew", labelW);     ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##skew", &sk, 1.f, 99.f, "%.0f %%"));
        RowLabel("Curve", labelW);    ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##curve", &cv, -100.f, 100.f, "%.0f"));
        m.skew = sk / 100.f; m.curve = cv / 100.f;
        break;
    }
    case Type::WavefoldLFO:
    {
        float fo = (float)m.fold, sh = (float)m.shape * 100.f;
        RowLabel("Fold", labelW);     ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##fold", &fo, 1.f, 8.f, "%.2f"));
        RowLabel("Shape", labelW);    ImGui::SetNextItemWidth(fieldW);
        track(ImGui::SliderFloat("##shape", &sh, 0.f, 100.f, "%.0f %%"));
        m.fold = fo; m.shape = sh / 100.f;
        break;
    }
    default: break;
    }
}

// --- Aperçu de la forme (et édition des pas / nœuds) -------------------------------------------------
void ModulatorsView::Preview(Modulator& m, float W, float H)
{
    const float s = ui::S();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + W, a.y + H);
    ImGui::InvisibleButton("##preview", ImVec2(W, H));
    const bool hov = ImGui::IsItemHovered();
    const ImU32 col = kSlotCol[m_sel];
    DL()->AddRectFilled(a, b, kBox, 3.f * s);
    const float mid = (a.y + b.y) * 0.5f;
    DL()->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), kGrid, 1.f);
    for (int k = 1; k < 4; ++k)
    {
        const float x = a.x + W * k / 4.f;
        DL()->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), kGrid, 1.f);
    }
    const float pad = 6.f * s;
    auto yOf = [&](double v) { return (float)(mid - v * (H * 0.5f - pad)); };   // v -1..1
    auto vOf = [&](float y) { return std::clamp((double)(mid - y) / (H * 0.5f - pad), -1.0, 1.0); };

    if (m.type == Type::Step)
    {
        const int n = std::clamp(m.numSteps, 1, kMaxSteps);
        const float sw = W / n;
        for (int i = 0; i < n; ++i)
        {
            const float x0 = a.x + i * sw + 1.f, x1 = a.x + (i + 1) * sw - 1.f;
            const float y = yOf(m.steps[(size_t)i]);
            DL()->AddRectFilled(ImVec2(x0, std::min(y, mid)), ImVec2(x1, std::max(y, mid)), Dim(col, 0.8f));
        }
        // Dessiner les pas : glisser sur la grille
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_dragStep = 0;
        if (m_dragStep >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const ImVec2 mp = ImGui::GetMousePos();
            const int i = std::clamp((int)((mp.x - a.x) / sw), 0, n - 1);
            m.steps[(size_t)i] = (float)vOf(mp.y);
            m_changed = true;
        }
        else if (m_dragStep >= 0)
        {
            m_dragStep = -1;
            m_done = true;
            m_undo = "rvfCubaseLayout: edit steps";
        }
    }
    else
    {
        // Courbe sur un cycle (deux pour les LFO : on voit la boucle)
        const int cycles = (m.type == Type::Shaper || m.type == Type::EnvelopeFollower || m.type == Type::MacroKnob) ? 1 : 2;
        std::vector<ImVec2> pts;
        const int N = 240;
        for (int i = 0; i <= N; ++i)
        {
            const double x = (double)i / N * cycles;
            const int cyc = (int)std::floor(x);
            const double v = Evaluate(m, std::min(x - cyc, 0.999999), cyc);
            pts.emplace_back(a.x + W * (float)i / N, yOf(v));
        }
        DL()->AddPolyline(pts.data(), (int)pts.size(), m.enabled ? col : theme::col::TextDim, 0, 1.8f * s);

        if (m.type == Type::Shaper)
        {
            auto nodePos = [&](const ShaperNode& nd) { return ImVec2(a.x + nd.t * W, yOf(nd.v * 2.0 - 1.0)); };
            int nearIdx = -1;
            const ImVec2 mp = ImGui::GetMousePos();
            for (int i = 0; i < (int)m.nodes.size(); ++i)
            {
                const ImVec2 q = nodePos(m.nodes[(size_t)i]);
                const bool over = std::fabs(mp.x - q.x) < 6.f * s && std::fabs(mp.y - q.y) < 6.f * s;
                if (over) nearIdx = i;
                DL()->AddCircleFilled(q, (over ? 5.f : 4.f) * s, theme::col::Text);
            }
            if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && nearIdx < 0)
            {
                ShaperNode nd;
                nd.t = std::clamp((mp.x - a.x) / W, 0.f, 1.f);
                nd.v = (float)((vOf(mp.y) + 1.0) * 0.5);
                m.nodes.push_back(nd);
                std::sort(m.nodes.begin(), m.nodes.end(), [](const ShaperNode& x, const ShaperNode& y) { return x.t < y.t; });
                m_done = true;
                m_undo = "rvfCubaseLayout: add shaper node";
            }
            else if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && nearIdx >= 0 && m.nodes.size() > 2)
            {
                m.nodes.erase(m.nodes.begin() + nearIdx);
                m_done = true;
                m_undo = "rvfCubaseLayout: delete shaper node";
            }
            else if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && nearIdx >= 0) m_dragNode = nearIdx;
            if (m_dragNode >= 0 && m_dragNode < (int)m.nodes.size() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                ShaperNode& nd = m.nodes[(size_t)m_dragNode];
                const float lo = m_dragNode > 0 ? m.nodes[(size_t)m_dragNode - 1].t : 0.f;
                const float hi = m_dragNode + 1 < (int)m.nodes.size() ? m.nodes[(size_t)m_dragNode + 1].t : 1.f;
                nd.t = std::clamp((mp.x - a.x) / W, lo, hi);
                nd.v = (float)((vOf(mp.y) + 1.0) * 0.5);
                m_changed = true;
            }
            else if (m_dragNode >= 0)
            {
                m_dragNode = -1;
                m_done = true;
                m_undo = "rvfCubaseLayout: move shaper node";
            }
        }
    }

    // Position de lecture dans le cycle
    const int shown = (m.type == Type::Shaper || m.type == Type::Step) ? 1 : 2;   // cycles dessinés
    const double pos = modrp::CyclePos(m, shown);
    if (pos >= 0.0 && m.type != Type::MacroKnob && m.type != Type::EnvelopeFollower)
    {
        const float x = a.x + W * (float)pos;
        DL()->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), theme::col::PlayCursor, 1.f);
    }
    DL()->AddRect(a, b, kFrame, 3.f * s);
}

// --- Connexions ---------------------------------------------------------------------------------
void ModulatorsView::Connections(float W)
{
    const float s = ui::S();
    Modulator& m = m_mods.slot[(size_t)m_sel];
    bool open = true;
    ui::SectionHeader("Connections", &open);
    const float bh = ImGui::GetFrameHeight(), bw = std::floor((W - 2.f * s) * 0.5f);
    const bool armed = modrp::LearnArmed();
    if (ui::ToggleButton("##learn", "Learn", armed, theme::col::Accent, ImVec2(bw, bh),
                         "Touch a parameter in a plug-in window of this track to connect it"))
    {
        if (armed) modrp::CancelLearn();
        else
        {
            // GetTouchedOrFocusedFX est lu hors du dessin (rien à modifier, mais même règle que le reste)
            deferred::Post([] { modrp::ArmLearn(); });
        }
    }
    ImGui::SameLine(0.f, 2.f * s);
    if (ImGui::Button("Select...", ImVec2(bw, bh))) ImGui::OpenPopup("##selectparam");
    if (ImGui::BeginPopup("##selectparam"))
    {
        Target t;
        bool chosen = false;
        if (ImGui::Selectable("Track Volume")) { t.kind = TargetKind::TrackVolume; chosen = true; }
        if (ImGui::Selectable("Track Pan"))    { t.kind = TargetKind::TrackPan; chosen = true; }
        ImGui::Separator();
        for (int fx = 0, n = modrp::FxCount(m_track); fx < n; ++fx)
        {
            ImGui::PushID(fx);
            if (ImGui::BeginMenu(modrp::FxName(m_track, fx).c_str()))
            {
                const int np = std::min(modrp::ParamCount(m_track, fx), 512);
                for (int p = 0; p < np; ++p)
                {
                    if (modrp::IsHostParam(m_track, fx, p)) continue;
                    ImGui::PushID(p);
                    if (ImGui::Selectable(modrp::ParamName(m_track, fx, p).c_str()))
                    {
                        t.kind = TargetKind::FxParam;
                        t.fxGuid = modrp::FxGuid(m_track, fx);
                        t.param = p;
                        chosen = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
        if (modrp::FxCount(m_track) == 0) ImGui::TextDisabled("No plug-in on this track");
        ImGui::EndPopup();
        if (chosen) AddConnection(m_sel, t);
    }
    if (armed)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, kSlotCol[m_sel]);
        ImGui::TextWrapped("Touch a parameter in a plug-in window of this track...");
        ImGui::PopStyleColor();
    }
    if (!m_message.empty() && ImGui::GetTime() - m_messageTime < 6.0)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, kError);
        ImGui::TextWrapped("%s", m_message.c_str());
        ImGui::PopStyleColor();
    }

    if (m.conns.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, kHint);
        ImGui::TextWrapped("No connection. Click Learn and touch a parameter in a plug-in window, use Select, "
                           "or drag the slot onto a parameter below.");
        ImGui::PopStyleColor();
        return;
    }
    int remove = -1;
    const float powW = std::floor(18.f * s), polW = std::floor(40.f * s), xW = std::floor(20.f * s);
    const float depthW = std::floor(std::min(110.f * s, W * 0.32f));
    const float nameW = std::max(40.f * s, W - powW - polW - xW - depthW - 4.f * 4.f * s);
    for (int k = 0; k < (int)m.conns.size(); ++k)
    {
        Connection& c = m.conns[(size_t)k];
        ImGui::PushID(k);
        if (ui::ToggleButton("##byp", ICON_POWER, !c.bypass, kSlotCol[m_sel], ImVec2(powW, bh), "Bypass this connection"))
        {
            c.bypass = !c.bypass;
            m_done = true;
            m_undo = "rvfCubaseLayout: bypass modulation";
        }
        ImGui::SameLine(0.f, 4.f * s);
        const bool valid = modrp::TargetValid(m_track, c.target);
        const std::string name = modrp::TargetName(m_track, c.target);
        ImGui::AlignTextToFramePadding();
        const ImVec2 tp = ImGui::GetCursorScreenPos();
        ImGui::PushClipRect(tp, ImVec2(tp.x + nameW, tp.y + bh), true);
        if (valid) ImGui::TextUnformatted(name.c_str()); else ImGui::TextDisabled("%s", name.c_str());
        ImGui::PopClipRect();
        if (ImGui::IsItemHovered()) ui::Tooltip("%s", name.c_str());
        ImGui::SameLine(tp.x + nameW + 4.f * s - ImGui::GetWindowPos().x);
        float d = c.depth * 100.f;
        ImGui::SetNextItemWidth(depthW);
        if (ImGui::SliderFloat("##depth", &d, -100.f, 100.f, "%.0f %%")) { c.depth = d / 100.f; m_changed = true; }
        if (ImGui::IsItemDeactivatedAfterEdit()) { m_done = true; m_undo = "rvfCubaseLayout: modulation depth"; }
        if (ImGui::IsItemHovered()) ui::Tooltip("Modulation depth (Ctrl+click to type)");
        ImGui::SameLine(0.f, 4.f * s);
        if (ui::ToggleButton("##pol", c.bipolar ? "Bi" : "Uni", true, theme::col::ButtonOff, ImVec2(polW, bh),
                             "Bipolar: around the parameter value. Unipolar: from the value in one direction"))
        {
            c.bipolar = !c.bipolar;
            m_done = true;
            m_undo = "rvfCubaseLayout: modulation polarity";
        }
        ImGui::SameLine(0.f, 4.f * s);
        if (ImGui::Button("x", ImVec2(xW, bh))) remove = k;
        if (ImGui::IsItemHovered()) ui::Tooltip("Remove this connection");
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        m.conns.erase(m.conns.begin() + remove);
        m_done = true;
        m_undo = "rvfCubaseLayout: remove modulation";
    }
}

// --- Bouton de paramètre avec anneaux de modulation (Bitwig) -------------------------------------
bool ModulatorsView::ParamKnob(const Target& t, const char* label, float size)
{
    const float s = ui::S();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float cellH = size + ImGui::GetFontSize() * 2.f + 4.f * s;
    ImGui::InvisibleButton("##knob", ImVec2(size, cellH));
    if (!ImGui::IsItemVisible()) return false;   // hors de la zone visible : aucun appel à REAPER
    const bool hov = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    const float r = size * 0.5f - 7.f * s;
    constexpr float kA0 = 2.356194f, kA1 = 7.068583f;   // 135° .. 405°
    auto angle = [&](double v) { return kA0 + (kA1 - kA0) * (float)std::clamp(v, 0.0, 1.0); };

    // Connexions vers ce paramètre
    struct Ring { int slot; Connection* conn; };
    std::vector<Ring> rings;
    for (int i = 0; i < kSlots; ++i)
    {
        Modulator& m = m_mods.slot[(size_t)i];
        if (!m.used) continue;
        for (Connection& cn : m.conns) if (cn.target == t) rings.push_back({ i, &cn });
    }
    const double rest = rings.empty() ? modrp::LiveValue(m_track, t) : modrp::RestValue(m_track, t);
    const double live = modrp::LiveValue(m_track, t);

    DL()->AddCircleFilled(c, r, hov ? theme::col::SlotHover : theme::col::SlotBg, 32);
    DL()->PathArcTo(c, r - 2.f * s, kA0, kA1, 32);
    DL()->PathStroke(kBox, 0, 3.f * s);
    DL()->PathArcTo(c, r - 2.f * s, kA0, angle(rest), 32);
    DL()->PathStroke(theme::col::Accent, 0, 3.f * s);
    const float ar = angle(rest);
    DL()->AddLine(c, ImVec2(c.x + std::cos(ar) * (r - 2.f * s), c.y + std::sin(ar) * (r - 2.f * s)), theme::col::Text, 1.5f * s);
    // Anneaux : plage parcourue par chaque modulation, à la couleur de son modulateur
    for (size_t k = 0; k < rings.size(); ++k)
    {
        const Ring& rg = rings[k];
        const Modulator& m = m_mods.slot[(size_t)rg.slot];
        const Connection lo = *rg.conn;
        const double v0 = mods::Apply(lo, -1.0), v1 = mods::Apply(lo, 1.0);
        const float rr = r + (2.5f + 3.f * k) * s;
        const ImU32 col = (m.enabled && !rg.conn->bypass) ? kSlotCol[rg.slot] : theme::col::ButtonOff;
        DL()->PathArcTo(c, rr, angle(std::min(v0, v1)), angle(std::max(v0, v1)) + 0.001f, 24);
        DL()->PathStroke(col, 0, 2.f * s);
    }
    if (!rings.empty() && std::fabs(live - rest) > 1e-4)
    {
        const float al = angle(live);
        DL()->AddCircleFilled(ImVec2(c.x + std::cos(al) * (r + 2.5f * s), c.y + std::sin(al) * (r + 2.5f * s)), 2.5f * s, theme::col::Text);
    }
    // Nom sur deux lignes au plus
    ImGui::PushClipRect(ImVec2(p.x, p.y + size), ImVec2(p.x + size, p.y + cellH), true);
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, false, size);
    DL()->AddText(nullptr, 0.f, ImVec2(p.x + std::max(0.f, (size - ts.x) * 0.5f), p.y + size), theme::col::TextDim, label, nullptr, size);
    ImGui::PopClipRect();

    // Connexion du modulateur affiché à ce paramètre (glisser : profondeur avec Alt)
    Connection* mine = nullptr;
    for (const Ring& rg : rings) if (rg.slot == m_sel) mine = rg.conn;

    bool edited = false;
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f))
    {
        const float dy = -ImGui::GetIO().MouseDelta.y;
        const float k = (ImGui::GetIO().KeyShift ? 0.001f : 0.005f) * dy;
        if (ImGui::GetIO().KeyAlt && mine)
        {
            mine->depth = std::clamp(mine->depth + k * 2.f, -1.f, 1.f);
            m_changed = true;
        }
        else if (k != 0.f)
        {
            const double v = std::clamp(rest + k, 0.0, 1.0);
            for (const Ring& rg : rings) rg.conn->base = (float)v;   // les Macro Knobs partent de la nouvelle valeur
            MediaTrack* tr = m_track;
            deferred::Post([tr, t, v] { modrp::SetRestValue(tr, t, v); });
            m_changed = !rings.empty();
        }
        edited = true;
    }
    if (edited) m_knobEdited = true;
    if (ImGui::IsItemDeactivated() && m_knobEdited)
    {
        m_knobEdited = false;
        m_done = true;
        m_undo = "rvfCubaseLayout: set parameter";
    }

    // Ajout d'une connexion à la fin seulement : il invaliderait les pointeurs de rings
    int addSlot = -1;
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kPayload)) addSlot = *(const int*)pl->Data;
        ImGui::EndDragDropTarget();
    }
    if (hov)
    {
        std::string tip = std::string(label) + "\n" + modrp::FormatValue(m_track, t, rest);
        for (const Ring& rg : rings)
        {
            char b[96];
            std::snprintf(b, sizeof(b), "\n%s: %+.0f %% %s", SlotTitle(m_mods.slot[(size_t)rg.slot], rg.slot).c_str(),
                          rg.conn->depth * 100.f, rg.conn->bipolar ? "bipolar" : "unipolar");
            tip += b;
        }
        tip += mine ? "\nDrag: value. Alt+drag: depth of the shown modulator." : "\nDrag: value. Drop a modulator slot here to connect it.";
        ui::Tooltip("%s", tip.c_str());
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##knobctx");
    if (ImGui::BeginPopup("##knobctx"))
    {
        const Modulator& sel = m_mods.slot[(size_t)m_sel];
        if (sel.used && !mine)
        {
            const std::string l = "Connect " + SlotTitle(sel, m_sel);
            if (ImGui::MenuItem(l.c_str())) addSlot = m_sel;
        }
        for (const Ring& rg : rings)
        {
            ImGui::PushID(rg.conn);
            const std::string base = SlotTitle(m_mods.slot[(size_t)rg.slot], rg.slot);
            if (ImGui::MenuItem((base + ": bipolar").c_str(), nullptr, rg.conn->bipolar))
            {
                rg.conn->bipolar = !rg.conn->bipolar;
                m_done = true;
                m_undo = "rvfCubaseLayout: modulation polarity";
            }
            if (ImGui::MenuItem((base + ": remove").c_str()))
            {
                auto& v = m_mods.slot[(size_t)rg.slot].conns;
                for (size_t k = 0; k < v.size(); ++k)
                    if (&v[k] == rg.conn) { v.erase(v.begin() + (std::ptrdiff_t)k); break; }
                m_done = true;
                m_undo = "rvfCubaseLayout: remove modulation";
                ImGui::PopID();
                break;   // les pointeurs ne sont plus valables
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    if (addSlot >= 0) AddConnection(addSlot, t);
    return edited;
}

// --- Liste des paramètres de la piste -------------------------------------------------------------
void ModulatorsView::Parameters(float W, float H)
{
    const float s = ui::S();
    bool open = true;
    ui::SectionHeader("Parameters", &open);
    ImGui::SetNextItemWidth(W);
    ImGui::InputTextWithHint("##psearch", "Search parameters", m_search, sizeof(m_search));
    const float top = ImGui::GetCursorScreenPos().y;
    const float h = std::max(80.f * s, H - (top - ImGui::GetWindowPos().y) - 4.f * s);
    ImGui::BeginChild("##params", ImVec2(W, h), ImGuiChildFlags_None);
    const float size = std::floor(58.f * s), gap = std::floor(6.f * s);
    const int perRow = std::max(1, (int)((ImGui::GetContentRegionAvail().x + gap) / (size + gap)));

    std::string needle = m_search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
    auto matches = [&](const std::string& name) {
        if (needle.empty()) return true;
        std::string l = name;
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
        return l.find(needle) != std::string::npos;
    };
    auto grid = [&](int i) { if (i % perRow) ImGui::SameLine(0.f, gap); };

    // Piste : volume et pan (formes générées, Macro Knob)
    ImGui::TextDisabled("Track");
    int n = 0;
    Target vol; vol.kind = TargetKind::TrackVolume;
    Target pan; pan.kind = TargetKind::TrackPan;
    if (matches("Volume")) { grid(n++); ImGui::PushID("vol"); ParamKnob(vol, "Volume", size); ImGui::PopID(); }
    if (matches("Pan"))    { grid(n++); ImGui::PushID("pan"); ParamKnob(pan, "Pan", size); ImGui::PopID(); }

    for (int fx = 0, nfx = modrp::FxCount(m_track); fx < nfx; ++fx)
    {
        ImGui::PushID(fx);
        const std::string name = modrp::FxName(m_track, fx);
        if (ImGui::CollapsingHeader(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            const std::string guid = modrp::FxGuid(m_track, fx);
            const int np = modrp::ParamCount(m_track, fx);
            const ParamNames& names = ParamNamesOf(m_track, fx, guid, np);   // en cache (relus toutes les 2 s)
            int k = 0;
            for (int p = 0; p < np; ++p)
            {
                if (names.host[(size_t)p] || (!needle.empty() && names.lower[(size_t)p].find(needle) == std::string::npos)) continue;
                Target t;
                t.fxGuid = guid;
                t.param = p;
                grid(k++);
                ImGui::PushID(p);
                ParamKnob(t, names.names[(size_t)p].c_str(), size);
                ImGui::PopID();
            }
            if (k == 0) ImGui::TextDisabled(np ? "No parameter matches" : "No parameter");
        }
        ImGui::PopID();
    }
    if (modrp::FxCount(m_track) == 0)
    {
        ImGui::Spacing();
        ImGui::TextDisabled("No plug-in on this track: add one to modulate its parameters.");
    }
    ImGui::EndChild();
}

// --- Fenêtre ------------------------------------------------------------------------------------
void ModulatorsView::Draw(float /*scale*/)
{
    const float s = ui::S();
    MediaTrack* tr = trk::Current();
    if (tr != m_track)
    {
        m_track = tr;
        m_stateCount = -1;
        m_dragStep = m_dragNode = -1;
        modrp::CancelLearn();
    }
    if (!tr)
    {
        m_mods = TrackMods{};
        ImGui::Dummy(ImVec2(0.f, 20.f * s));
        ui::HintText("Select a track to show its modulators");
        return;
    }
    // Projet changé (annuler, autre fenêtre...) : relu, sauf pendant un geste
    const int sc = GetProjectStateChangeCount(nullptr);
    if (sc != m_stateCount && !ImGui::IsAnyItemActive() && m_dragStep < 0 && m_dragNode < 0)
    {
        m_mods = modrp::Load(tr);
        m_stateCount = sc;
    }
    m_wasPlaying = (GetPlayState() & 1) != 0;
    m_changed = m_done = false;

    const float W = ImGui::GetContentRegionAvail().x;
    const float H = ImGui::GetContentRegionAvail().y;
    Header(W);
    SlotRow(W);

    Modulator& m = m_mods.slot[(size_t)m_sel];
    if (!m.used)
    {
        ImGui::Dummy(ImVec2(0.f, 12.f * s));
        ui::HintText("Click + to add a modulator: LFO, Envelope Follower, Random, Macro Knob, Step, Shaper...");
    }
    else
    {
        // Deux colonnes : réglages et forme à gauche, connexions et paramètres à droite
        const float gap = std::floor(10.f * s);
        const float leftW = std::floor(std::max(220.f * s, std::min(360.f * s, W * 0.42f)));
        const float rightW = W - leftW - gap;
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const float bodyH = H - (top.y - ImGui::GetWindowPos().y) + ImGui::GetStyle().WindowPadding.y * 0.f;

        ImGui::BeginChild("##left", ImVec2(leftW, std::max(100.f * s, bodyH - 4.f * s)), ImGuiChildFlags_None);
        {
            ImGui::PushID(m_sel);
            const ImU32 col = kSlotCol[m_sel];
            const std::string t = SlotTitle(m, m_sel);
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            ImGui::PushFont(theme::Bold());
            ImGui::TextUnformatted(t.c_str());
            ImGui::PopFont();
            ImGui::PopStyleColor();
            Preview(m, ImGui::GetContentRegionAvail().x, std::floor(110.f * s));
            ImGui::Dummy(ImVec2(0.f, 2.f * s));
            Settings(m, ImGui::GetContentRegionAvail().x);
            ImGui::PopID();
        }
        ImGui::EndChild();

        if (rightW > 120.f * s)
        {
            ImGui::SetCursorScreenPos(ImVec2(top.x + leftW + gap, top.y));
            ImGui::BeginChild("##right", ImVec2(rightW, std::max(100.f * s, bodyH - 4.f * s)), ImGuiChildFlags_None);
            Connections(ImGui::GetContentRegionAvail().x);
            ImGui::Dummy(ImVec2(0.f, 4.f * s));
            Parameters(ImGui::GetContentRegionAvail().x, ImGui::GetWindowSize().y);
            ImGui::EndChild();
        }
    }

    // Learn : le paramètre touché devient une connexion du modulateur affiché
    if (modrp::LearnArmed() && m.used)
    {
        Target t;
        if (modrp::PollLearn(tr, &t)) AddConnection(m_sel, t);
    }

    if (m_done) Commit(true, m_undo.empty() ? "rvfCubaseLayout: modulators" : m_undo.c_str());
    else if (m_changed) Commit(false, nullptr);
}

} // namespace rvf
