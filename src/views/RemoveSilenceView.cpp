#include "views/RemoveSilenceView.h"
#include "core/Deferred.h"
#include "core/ReaperApi.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace rvf::theme;

namespace rvf {

namespace {

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

constexpr ImU32 kBox    = IM_COL32(0x1A, 0x1B, 0x1D, 255);
constexpr ImU32 kFrame  = IM_COL32(0x50, 0x52, 0x55, 255);
constexpr ImU32 kWave   = IM_COL32(0x9A, 0x9C, 0xA0, 255);
constexpr ImU32 kKeep   = IM_COL32(0x4C, 0xC0, 0x5A, 70);
constexpr ImU32 kKeepEdge = IM_COL32(0x4C, 0xC0, 0x5A, 220);
constexpr ImU32 kThresh = IM_COL32(0xF0, 0x8A, 0x24, 255);
constexpr float kMinDb = -90.f;   // bas de l'aperçu

RemoveSilenceView* s_view = nullptr;
std::unique_ptr<DockWindow> s_wnd;

// Premier item audio sélectionné (prise active non MIDI), ou nullptr
MediaItem* FirstAudioItem()
{
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i)
    {
        MediaItem* it = GetSelectedMediaItem(nullptr, i);
        MediaItem_Take* tk = GetActiveTake(it);
        if (tk && !TakeIsMIDI(tk)) return it;
    }
    return nullptr;
}

// Curseur avec saisie (Ctrl+clic) ; renvoie true si la valeur a changé
bool Slider(const char* label, double* v, double lo, double hi, const char* fmt, bool log, const char* tip)
{
    const float s = ui::S();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(std::floor(118.f * s));
    ImGui::SetNextItemWidth(-1.f);
    float f = (float)*v;
    const bool changed = ImGui::SliderFloat((std::string("##") + label).c_str(), &f, (float)lo, (float)hi, fmt,
                                            log ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None);
    if (ImGui::IsItemHovered() && tip) ui::Tooltip("%s", tip);
    if (changed) *v = std::clamp((double)f, lo, hi);
    return changed;
}

} // namespace

// =============================================================================================
namespace rmsilview {

void Toggle(RECT button)
{
    if (!s_wnd)
    {
        auto v = std::make_unique<RemoveSilenceView>();
        s_view = v.get();
        s_wnd = std::make_unique<DockWindow>(std::move(v));
    }
    if (s_wnd->IsOpen()) { s_wnd->Close(false); return; }
    // Sous le bouton ; taille à 100 % (la fenêtre l'agrandit selon le DPI), hauteur ajustée au contenu
    const int w = 380, h = 360;
    s_view->Place(RECT{ button.left, button.bottom + 2, button.left + w, button.bottom + 2 + h });
    s_wnd->Open();
}

void OpenAtMouse()
{
    POINT p{};
    GetCursorPos(&p);
    if (IsOpen()) s_wnd->Close(false);
    Toggle(RECT{ p.x, p.y, p.x + 1, p.y + 1 });
}

bool IsOpen() { return s_wnd && s_wnd->IsOpen(); }

void Shutdown()
{
    if (s_wnd) s_wnd->Close(false);
    s_wnd.reset();
    s_view = nullptr;
}

} // namespace rmsilview

// =============================================================================================
bool RemoveSilenceView::NeedsRender()
{
    // Sélection ou item modifié : l'aperçu est à refaire
    return GetProjectStateChangeCount(nullptr) != m_stateCount || FirstAudioItem() != m_item;
}

void RemoveSilenceView::FitHeight(float contentBottom)
{
    const float want = std::ceil(contentBottom + Padding() * ui::S());
    if (std::fabs(want - m_lastH) < 2.f) return;
    m_lastH = want;
    HWND root = GetAncestor(m_host, GA_ROOT);
    RECT wr{}, cr{};
    GetWindowRect(root, &wr);
    GetClientRect(m_host, &cr);
    const int extra = (wr.bottom - wr.top) - (cr.bottom - cr.top);   // bords de la fenêtre
    const int h = (int)want + extra;
    if (std::abs(h - (wr.bottom - wr.top)) > 2)
        deferred::Post([root, h] { RECT r{}; if (IsWindow(root) && GetWindowRect(root, &r)) SetWindowPos(root, nullptr, 0, 0, r.right - r.left, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); });
}

void RemoveSilenceView::Preview(float w, float h)
{
    const float s = ui::S();
    // Enveloppe relue seulement quand l'item ou le projet a changé (lecture du son : pas à chaque image)
    MediaItem* item = FirstAudioItem();
    const int sc = GetProjectStateChangeCount(nullptr);
    if (item != m_item || sc != m_stateCount)
    {
        m_item = item;
        m_stateCount = sc;
        m_len = item ? GetMediaItemInfo_Value(item, "D_LENGTH") : 0.0;
        m_env = item ? rmsil::Envelope(GetActiveTake(item), m_len) : std::vector<float>{};
    }

    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::Dummy(ImVec2(w, h));
    DL()->AddRectFilled(a, b, kBox, 3.f * s);
    if (m_env.empty() || m_len <= 0.0)
    {
        const char* t = "Select an audio event to preview";
        const ImVec2 ts = ImGui::CalcTextSize(t);
        DL()->AddText(ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor((a.y + b.y - ts.y) * 0.5f)), col::TextDim, t);
        DL()->AddRect(a, b, kFrame, 3.f * s);
        return;
    }
    const auto yOf = [&](float db) { return b.y - (std::clamp(db, kMinDb, 0.f) - kMinDb) / -kMinDb * (h - 2.f * s) - 1.f * s; };
    const auto xOf = [&](double t) { return a.x + (float)(t / m_len) * w; };

    // Zones gardées
    const std::vector<std::pair<double, double>> keep = rmsil::Regions(m_env, m_len, m_set);
    double kept = 0.0;
    for (const auto& k : keep)
    {
        kept += k.second - k.first;
        DL()->AddRectFilled(ImVec2(xOf(k.first), a.y), ImVec2(xOf(k.second), b.y), kKeep);
        DL()->AddLine(ImVec2(xOf(k.first), a.y), ImVec2(xOf(k.first), b.y), kKeepEdge);
        DL()->AddLine(ImVec2(xOf(k.second), a.y), ImVec2(xOf(k.second), b.y), kKeepEdge);
    }
    // Niveau (dB), une colonne par pixel : maximum des valeurs qu'elle couvre
    const int cols = std::max(1, (int)w);
    const size_t n = m_env.size();
    for (int x = 0; x < cols; ++x)
    {
        const size_t i0 = (size_t)((double)x / cols * n), i1 = std::max(i0 + 1, (size_t)((double)(x + 1) / cols * n));
        float m = -150.f;
        for (size_t i = i0; i < std::min(i1, n); ++i) m = std::max(m, m_env[i]);
        if (m <= kMinDb) continue;
        DL()->AddLine(ImVec2(a.x + (float)x + 0.5f, b.y - 1.f * s), ImVec2(a.x + (float)x + 0.5f, yOf(m)), kWave);
    }
    // Seuil
    const float ty = std::floor(yOf((float)m_set.thresholdDb)) + 0.5f;
    DL()->AddLine(ImVec2(a.x, ty), ImVec2(b.x, ty), kThresh, 1.f);
    DL()->AddRect(a, b, kFrame, 3.f * s);

    char info[128];
    std::snprintf(info, sizeof(info), "%d piece%s kept, %.0f%% removed", (int)keep.size(), keep.size() == 1 ? "" : "s",
                  100.0 * (1.0 - kept / m_len));
    ImGui::TextDisabled("%s", info);
}

void RemoveSilenceView::Draw(float /*scale*/)
{
    const float s = ui::S();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { RequestClose(); return; }

    ImGui::PushFont(theme::Bold());
    ImGui::TextUnformatted("Remove Silence");
    ImGui::PopFont();
    ImGui::TextDisabled("Click on the toolbar icon applies these settings to the selected events");
    ImGui::Dummy(ImVec2(0, 4.f * s));

    bool changed = false;
    changed |= Slider("Threshold", &m_set.thresholdDb, -90.0, -10.0, "%.1f dB", false,
                      "Below this level (RMS, 10 ms) the audio counts as silence");
    changed |= Slider("Min. silence", &m_set.minSilenceMs, 10.0, 5000.0, "%.0f ms", true,
                      "Shorter silences are kept (no cut)");
    changed |= Slider("Min. sound", &m_set.minSoundMs, 0.0, 2000.0, "%.0f ms", false,
                      "Shorter sounds count as silence (clicks, noises)");
    changed |= Slider("Pre-roll", &m_set.preRollMs, 0.0, 1000.0, "%.0f ms", false, "Kept before each sound");
    changed |= Slider("Post-roll", &m_set.postRollMs, 0.0, 2000.0, "%.0f ms", false, "Kept after each sound (note tails)");
    changed |= Slider("Fades", &m_set.fadeMs, 0.0, 200.0, "%.0f ms", false, "Fade-in / fade-out at each cut");
    if (changed) rmsil::Save(m_set);

    ImGui::Dummy(ImVec2(0, 4.f * s));
    Preview(ImGui::GetContentRegionAvail().x, std::floor(70.f * s));
    ImGui::Dummy(ImVec2(0, 4.f * s));

    const float bw = std::floor((ImGui::GetContentRegionAvail().x - 8.f * s) * 0.5f);
    if (ImGui::Button("Defaults", ImVec2(bw, 0.f)))
    {
        m_set = rmsil::Defaults();
        rmsil::Save(m_set);
    }
    ImGui::SameLine(0.f, 8.f * s);
    ImGui::BeginDisabled(!m_item);
    if (ImGui::Button("Apply to selected events", ImVec2(bw, 0.f)))
    {
        const rmsil::Settings st = m_set;
        deferred::Post([st] { rmsil::Apply(st); });
    }
    ImGui::EndDisabled();
    FitHeight(ImGui::GetCursorPosY());
}

} // namespace rvf
