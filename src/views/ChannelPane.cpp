#include "core/ClipLatch.h"
#include "core/LinkGroups.h"
#include "views/ChannelPane.h"
#include "views/ChannelEqView.h"
#include "views/ThemeTint.h"
#include "core/ChannelEq.h"
#include "core/Deferred.h"
#include "views/TrackUtil.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <string>

namespace rvf {

using namespace rvf::theme;

namespace {
float DbToPos(float db) { return trk::DbToPos(db); }
float MeterPos(float db) { return ui::MeterDbToPos(db); }

constexpr double kMaxVol = 3.981071705534973;   // +12 dB, haut du fader
double ToDb(double v) { return v > 1e-8 ? 20.0 * std::log10(v) : -150.0; }
double FromDb(double db) { return db <= -150.0 ? 0.0 : std::min(kMaxVol, std::pow(10.0, db / 20.0)); }

// Q-Link pendant un glisser : au premier changement, valeurs de départ (piste touchée et pistes liées) ;
// ensuite chaque piste liée reçoit sa valeur de départ + le décalage de la piste touchée (en dB pour le
// volume) : les écarts entre pistes sont gardés. before = valeur de tr avant ce changement.
template <class Drag>
void LinkedDrag(Drag& d, MediaTrack* tr, const char* key, double before, bool db)
{
    if (!d.active)
    {
        d.active = true;
        d.ref = before;
        d.start.clear();
        for (MediaTrack* o : trk::QLinked(tr))
            if (!(link::NativeKey(key) && link::Shares(tr, o, key)))   // déjà suivie par le groupe de REAPER du Link
                d.start.emplace_back(o, GetMediaTrackInfo_Value(o, key));
    }
    const double now = GetMediaTrackInfo_Value(tr, key);
    for (const auto& [o, v0] : d.start)
    {
        if (!ValidatePtr2(nullptr, o, "MediaTrack*")) continue;
        const double v = db ? FromDb(ToDb(v0) + ToDb(now) - ToDb(d.ref)) : std::clamp(v0 + now - d.ref, -1.0, 1.0);
        trk::SetTrackParam(o, key, v, false);   // pas de groupe : la piste liée suit déjà Q-Link
    }
}
// Fin du geste (dernier élément dessiné) : on oublie les valeurs de départ. Tant que le contrôle est
// tenu, la piste touchée et les pistes liées sont « tenues » pour l'automation Touch.
template <class Drag>
void LinkedEnd(Drag& d, MediaTrack* tr, const char* key)
{
    if (ImGui::IsItemActive())
    {
        trk::Hold(tr, key);
        for (const auto& lt : d.start) trk::Hold(lt.first, key);
    }
    if (ImGui::IsItemDeactivated()) { d.active = false; d.start.clear(); }
}
}

ChannelPane::ChannelPane() { Load(); }

void ChannelPane::Load()
{
    if (const char* v = GetExtState("rvfStudio", "ch_sections"); v && *v)
    {
        const int m = std::atoi(v);
        m_open[0] = m & 1;
        m_open[1] = (m >> 1) & 1;
        m_open[2] = (m & 8) ? ((m >> 2) & 1) != 0 : true;   // bit 8 : la section Pre est notée
    }
    if (const char* h = GetExtState("rvfStudio", "ch_heights"); h && *h)
        std::sscanf(h, "%f,%f", &m_height[0], &m_height[1]);
}

void ChannelPane::Save()
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d", (m_open[0] ? 1 : 0) | (m_open[1] ? 2 : 0) | (m_open[2] ? 4 : 0) | 8);
    SetExtState("rvfStudio", "ch_sections", buf, true);
    std::snprintf(buf, sizeof(buf), "%.0f,%.0f", m_height[0], m_height[1]);
    SetExtState("rvfStudio", "ch_heights", buf, true);
}

void ChannelPane::Draw(MediaTrack* tr)
{
    m_meterActive = false;
    const float s = ui::S();

    DrawTitle(tr);
    ImGui::Dummy(ImVec2(0, 1.f * s));
    // Vue EQ (comme en haut du Channel de Cubase) : courbe du Channel EQ, clic = fenêtre EQ
    {
        ceqview::DrawThumb(tr, ImGui::GetContentRegionAvail().x, std::floor(64.f * s));
        ImGui::Dummy(ImVec2(0, 2.f * s));
    }

    // Piste désactivée (Disable Track) : tout est bloqué et voilé sous le titre
    const bool disabledTrack = trk::IsDisabled(tr);
    const ImVec2 veil0 = ImGui::GetCursorScreenPos();
    const float veilW = ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(disabledTrack);
    struct VeilEnd
    {
        bool on; ImVec2 a; float w;
        ~VeilEnd() { ImGui::EndDisabled(); if (on) ui::DisabledVeil(a, ImVec2(a.x + w, ImGui::GetCursorScreenPos().y)); }
    } veilEnd{ disabledTrack, veil0, veilW };

    bool save = false;
    // Section Pre (High-Cut, Low-Cut, Gain, Phase) : Channel EQ en tête de chaîne, comme Cubase
    {
        const ceq::State eq = ceq::Read(tr);
        const bool preOn = eq.exists && !eq.preBypassed;
        switch (ui::SectionHeaderPower("Pre", &m_open[2], nullptr, preOn ? 1 : 0, "#preSec"))
        {
        case 1: save = true; break;
        case 2: deferred::Post([tr, preOn] { ceq::SetPreBypassed(tr, preOn); ceq::UndoPoint(); }); break;
        }
        if (m_open[2]) { ui::BeginSectionBody("pre"); ceqview::DrawPreSection(tr); ui::EndSectionBody(); }
        ImGui::Dummy(ImVec2(0, 2.f * s));
    }
    save |= m_fx.DrawInsertsSection(tr, &m_open[0], &m_height[0]);
    save |= m_fx.DrawSendsSection(tr, &m_open[1], &m_height[1]);
    if (save) Save();
    m_fx.DrawPopups(tr);

    ImGui::Dummy(ImVec2(0, 2.f * s));
    DrawStateButtons(tr, true);
    ImGui::Dummy(ImVec2(0, 2.f * s));
    DrawPan(tr);
    DrawFaderArea(tr);
}

void ChannelPane::DrawTitle(MediaTrack* tr)
{
    // Nom de la piste (couleur de piste, double-clic = renommer) ; master : pas de numéro
    char name[512] = {}, newName[512];
    const int num = (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER");
    if (num < 0) std::snprintf(name, sizeof(name), "MASTER");
    else GetTrackName(tr, name, sizeof(name));
    if (ui::TrackTitle("chtitle", name, trk::Color(tr), num, newName, sizeof(newName)) && num >= 0)
    {
        GetSetMediaTrackInfo_String(tr, "P_NAME", newName, true);
        trk::UndoPoint("rvfCubaseLayout: rename track");
    }
}

void ChannelPane::DrawStateButtons(MediaTrack* tr, bool automation)
{
    // Grille 2 x 2 façon Cubase : [M S] / [● spk], traits noirs entre les boutons
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float bw = std::floor(w * 0.5f), bh = 20.f * s;
    const ImVec2 left(bw, bh), right(w - bw, bh);

    const bool arm  = GetMediaTrackInfo_Value(tr, "I_RECARM") != 0.0;
    const bool mon  = GetMediaTrackInfo_Value(tr, "I_RECMON") != 0.0;
    const bool master = GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER") < 0;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.f, 0.f));
    ui::PushButtonGrid();
    const bool mute = GetMediaTrackInfo_Value(tr, "B_MUTE") != 0.0;
    if (ui::ToggleButton("mute", "M", mute, col::Mute, left, "Mute"))
    {
        SetMediaTrackInfo_Value(tr, "B_MUTE", mute ? 0 : 1);
        trk::CopyToQLinked(tr, "B_MUTE");
        trk::UndoPoint("rvfCubaseLayout: mute");
    }
    ImGui::SameLine();
    if (ui::ToggleButton("solo", trk::SoloLabel(tr), trk::SoloOn(tr), trk::SoloColor(tr), right, trk::SoloTip(tr)))
    {
        trk::SoloClick(tr);
        trk::CopyToQLinked(tr, "I_SOLO");
        trk::CopyToQLinked(tr, "B_SOLO_DEFEAT");
    }

    if (master) ImGui::Dummy(ImVec2(w, bh));   // master : ni armement ni monitoring (rangée gardée pour l'alignement)
    else
    {
        if (ui::ToggleButton("arm", "", arm, col::Arm, left, "Record enable"))
        {
            SetMediaTrackInfo_Value(tr, "I_RECARM", arm ? 0 : 1);
            trk::CopyToQLinked(tr, "I_RECARM");
            trk::UndoPoint("rvfCubaseLayout: record enable");
        }
        ImGui::SameLine();
        if (ui::ToggleButton("mon", ICON_VOLUME_2, mon, col::Monitor, right, "Input monitoring"))
        {
            SetMediaTrackInfo_Value(tr, "I_RECMON", mon ? 0 : 1);
            trk::CopyToQLinked(tr, "I_RECMON");
            trk::UndoPoint("rvfCubaseLayout: monitoring");
        }
    }
    ui::PopButtonGrid();
    ImGui::PopStyleVar();
    ui::ButtonGridFrame(p, ImVec2(w, master ? bh : 2.f * bh), 2, master ? 1 : 2);
    if (automation) { ImGui::Dummy(ImVec2(0.f, 3.f * s)); DrawAutomationButtons(tr); }
}

void ChannelPane::DrawAutomationButtons(MediaTrack* tr)
{
    // [R W] en grille, comme M S
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float bw = std::floor(w * 0.5f), bh = 20.f * s;
    const int am = (int)GetMediaTrackInfo_Value(tr, "I_AUTOMODE");   // 0 trim, 1 read, 2 touch, 3 write, 4 latch
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.f, ImGui::GetStyle().ItemSpacing.y));
    ui::PushButtonGrid();
    if (ui::ToggleButton("read", "R", am >= 1, col::Read, ImVec2(bw, bh), "Read automation"))
    {
        SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 1 ? 0 : 1);
        trk::CopyToQLinked(tr, "I_AUTOMODE");
        trk::UndoPoint("rvfCubaseLayout: automation mode");
    }
    ImGui::SameLine();
    if (ui::ToggleButton("write", "W", am >= 2, col::Write, ImVec2(w - bw, bh), "Write automation (Touch)"))
    {
        SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 2 ? 1 : 2);
        trk::CopyToQLinked(tr, "I_AUTOMODE");
        trk::UndoPoint("rvfCubaseLayout: automation mode");
    }
    ui::PopButtonGrid();
    ImGui::PopStyleVar();
    ui::ButtonGridFrame(p, ImVec2(w, bh), 2, 1);
}

void ChannelPane::DrawPan(MediaTrack* tr)
{
    // Pan (pleine largeur, valeur dessous) selon le mode de pan de REAPER ; clic droit = mode
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const int panMode = trk::PanMode(tr);
    char pt[32];
    auto caption = [&](const char* text) {
        ImGui::PushFont(theme::Bold());
        const float tw = ImGui::CalcTextSize(text).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - tw) * 0.5f);
        ImGui::TextDisabled("%s", text);
        ImGui::PopFont();
    };
    auto modeMenu = [&](const char* popup) {
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup(popup);
        if (ImGui::BeginPopup(popup)) { trk::PanModeMenuItems(tr); ImGui::EndPopup(); }
    };
    if (panMode == 6)   // dual pan : L et R
    {
        float l = (float)GetMediaTrackInfo_Value(tr, "D_DUALPANL"), r = (float)GetMediaTrackInfo_Value(tr, "D_DUALPANR");
        const double l0 = l, r0 = r;
        if (ui::RangePan("##dualpan", &l, &r, w, 20.f * s, false))
        {
            trk::SetTrackParam(tr, "D_DUALPANL", l);
            trk::SetTrackParam(tr, "D_DUALPANR", r);
            LinkedDrag(m_linkPanL, tr, "D_DUALPANL", l0, false);
            LinkedDrag(m_linkPanR, tr, "D_DUALPANR", r0, false);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: pan");
        LinkedEnd(m_linkPanL, tr, "D_DUALPANL");
        LinkedEnd(m_linkPanR, tr, "D_DUALPANR");
        if (ImGui::IsItemHovered()) ui::Tooltip("Dual pan - drag L, R or the range | right-click: pan mode");
        modeMenu("##panmode");
        trk::FormatPanRange(l, r, pt, sizeof(pt));
        caption(pt);
    }
    else
    {
        float pan = (float)GetMediaTrackInfo_Value(tr, "D_PAN");
        const double pan0 = pan;
        if (ui::HPan("##pan", &pan, w))
        {
            trk::SetTrackParam(tr, "D_PAN", pan);
            LinkedDrag(m_linkPan, tr, "D_PAN", pan0, false);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: pan");
        LinkedEnd(m_linkPan, tr, "D_PAN");
        if (ImGui::IsItemHovered()) ui::Tooltip("Pan | right-click: pan mode");
        modeMenu("##panmode");
        trk::FormatPan(pan, pt, sizeof(pt));
        if (panMode == 5)   // stereo pan : + largeur
        {
            caption(pt);
            float width = (float)GetMediaTrackInfo_Value(tr, "D_WIDTH");
            const double width0 = width;
            if (ui::HPan("##width", &width, w))
            {
                trk::SetTrackParam(tr, "D_WIDTH", width);
                LinkedDrag(m_linkWidth, tr, "D_WIDTH", width0, false);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: width");
            LinkedEnd(m_linkWidth, tr, "D_WIDTH");
            if (ImGui::IsItemHovered()) ui::Tooltip("Stereo width | right-click: pan mode");
            modeMenu("##panmode2");
            std::snprintf(pt, sizeof(pt), "W %d%%", (int)std::lround(width * 100.0));
        }
        caption(pt);
    }
}

void ChannelPane::DrawPhase(MediaTrack* tr)
{
    // Phase (comme le bouton « Phase 0° » de Cubase), pleine largeur
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const bool phase = GetMediaTrackInfo_Value(tr, "B_PHASE") != 0.0;
    if (ui::ToggleButton("phase", phase ? "Phase 180\xC2\xB0" : "Phase 0\xC2\xB0", phase, col::Accent,
                         ImVec2(w, 20.f * s), "Invert phase (polarity)"))
    {
        SetMediaTrackInfo_Value(tr, "B_PHASE", phase ? 0 : 1);
        trk::CopyToQLinked(tr, "B_PHASE");
        trk::UndoPoint("rvfCubaseLayout: phase");
    }
}

void ChannelPane::DrawFaderArea(MediaTrack* tr, float reserveBottom)
{
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float readoutH = 20.f * s;
    const float faderH = std::max(80.f * s, ImGui::GetContentRegionAvail().y - readoutH - 6.f * s - reserveBottom);

    // Colonnes (comme Cubase) : fader | vu-mètre | chiffres de graduation, groupe centré
    // Vu-mètre : une barre par canal de la piste (élargi en multicanal, dans la place disponible)
    const int nch = std::clamp(trk::MeterChannels(tr), 1, kMaxMeterCh);
    float faderW = 32.f * s;
    const float scaleW = 18.f * s, gap = 3.f * s;   // chiffres du vu-mètre (0, 6... 50)
    const float boxPad = 3.f * s;   // marge du cadre vu-mètre + graduations
    // Chiffres du fader (6, 0, 5, 10...) seulement s'il y a la place (inspecteur) ; le mixer n'a que les traits
    const bool faderLabels = w >= faderW + ui::FaderLabelWidth() + gap + boxPad + 16.f * s + scaleW + 30.f * s;
    if (faderLabels) faderW += ui::FaderLabelWidth();
    const float meterW = std::clamp(nch * 4.f * s, 16.f * s, std::max(16.f * s, w - faderW - gap - scaleW - boxPad - 4.f * s));
    const float groupW = faderW + gap + boxPad + meterW + scaleW;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float x0 = o.x + std::max(0.f, std::floor((w - groupW) * 0.5f));

    ImGui::SetCursorScreenPos(ImVec2(x0, o.y));
    const double vol = GetMediaTrackInfo_Value(tr, "D_VOL");
    float pos = trk::VolToPos(vol);
    if (ui::VFader("##vfader", &pos, faderW, faderH, trk::DbToPos(0.f), &DbToPos, faderLabels))
    {
        trk::SetTrackParam(tr, "D_VOL", trk::PosToVol(pos));   // automation Touch / Latch / Write, groupes
        LinkedDrag(m_linkVol, tr, "D_VOL", vol, true);   // Q-Link : même décalage en dB
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: volume");
    LinkedEnd(m_linkVol, tr, "D_VOL");

    // Vu-mètre sur la même course que le fader mais avec sa propre échelle (comme Cubase), crêtes 1,5 s
    const double now = ImGui::GetTime();
    float cur[kMaxMeterCh];
    float peak = 0.f;
    bool active = false;
    for (int ch = 0; ch < nch; ++ch)
    {
        cur[ch] = (float)Track_GetPeakInfo(tr, ch);
        peak = std::max(peak, cur[ch]);
        if (cur[ch] >= m_hold[ch] || now - m_holdTime[ch] > 1.5) { m_hold[ch] = cur[ch]; m_holdTime[ch] = now; }
        if (cur[ch] > 1e-4f || m_hold[ch] > 1e-4f) active = true;
    }
    // Cadre du vu-mètre et des graduations, aussi haut que celui du fader (comme Cubase)
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x0 + faderW + gap, o.y), ImVec2(x0 + groupW, o.y + faderH),
                                              col::FaderZone, 2.f * s);
    ImGui::SetCursorScreenPos(ImVec2(x0 + faderW + gap + boxPad, o.y));
    {
        const Untinted plain;   // son menu (clic droit) enregistre le thème : pas les couleurs de la tranche
        ui::VMeter(cur, m_hold, nch, meterW, faderH, &MeterPos, clip::Clipped(tr));
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) clip::ResetFromClick(tr, ImGui::GetIO().KeyAlt);
    ImGui::SetCursorScreenPos(ImVec2(x0 + faderW + gap + boxPad + meterW, o.y));
    ui::DbScale(scaleW, faderH, &MeterPos);
    m_meterActive = active;

    // Crête maintenue
    if (m_peakTrack != tr) { m_peakTrack = tr; m_peakDb = -150.f; for (float& h : m_hold) h = 0.f; }
    if (peak > 1e-7f) m_peakDb = std::max(m_peakDb, 20.f * std::log10(peak));

    // Lectures : volume du fader | crête maintenue (clic = remise à zéro)
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + faderH + 4.f * s));
    const float gapR = 3.f * s;
    const ImVec2 half((w - gapR) * 0.5f, readoutH);
    char vt[32], pk[32];
    trk::FormatDb(vol, vt, sizeof(vt), false);
    if (m_peakDb <= -149.f) std::snprintf(pk, sizeof(pk), "-inf");
    else                    std::snprintf(pk, sizeof(pk), "%.1f", m_peakDb);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto readout = [&](const char* id, const char* text, ImU32 color) -> bool
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, half);
        dl->AddRectFilled(p, ImVec2(p.x + half.x, p.y + half.y), col::Groove, 2.f * s);
        const ImVec2 ts = ImGui::CalcTextSize(text);
        dl->AddText(ImVec2(p.x + (half.x - ts.x) * 0.5f, p.y + (half.y - ts.y) * 0.5f), color, text);
        return clicked;
    };
    if (m_volEdit == tr)
    {
        // Saisie en dB : Entrée = appliquer, Échap ou clic ailleurs = annuler ; « -inf » ou « off » = silence
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemWidth(half.x);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.f * s, std::max(0.f, (readoutH - ImGui::GetFontSize()) * 0.5f)));
        if (m_volFocus) { ImGui::SetKeyboardFocusHere(); m_volFocus = false; }
        const bool enter = ImGui::InputText("##voledit", m_volBuf, sizeof(m_volBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopStyleVar();
        if (enter)
        {
            std::string t(m_volBuf);
            for (char& c : t) c = (char)std::tolower((unsigned char)c);
            double v = -1.0;
            if (t.find("inf") != std::string::npos || t.find("off") != std::string::npos) v = 0.0;
            else
            {
                char* end = nullptr;
                const double db = std::strtod(t.c_str(), &end);
                if (end != t.c_str()) v = db <= -150.0 ? 0.0 : std::pow(10.0, std::min(db, 12.0) / 20.0);   // +12 dB = haut du fader
            }
            if (v >= 0.0)
            {
                // Q-Link : les pistes liées prennent le même décalage en dB
                const double before = GetMediaTrackInfo_Value(tr, "D_VOL");
                for (MediaTrack* lt : trk::QLinked(tr))
                    trk::SetTrackParam(lt, "D_VOL", FromDb(ToDb(GetMediaTrackInfo_Value(lt, "D_VOL")) + ToDb(v) - ToDb(before)), false);
                trk::SetTrackParam(tr, "D_VOL", v);
                trk::UndoPoint("rvfCubaseLayout: volume");
            }
            m_volEdit = nullptr;
        }
        else if (ImGui::IsItemDeactivated()) m_volEdit = nullptr;   // Échap / clic ailleurs
        ImGui::SetCursorScreenPos(ImVec2(p.x + half.x, p.y));
        ImGui::Dummy(ImVec2(0.f, half.y));
    }
    else
    {
        readout("##volread", vt, col::Text);
        if (ImGui::IsItemHovered()) ui::Tooltip("Fader volume (dB)\nDouble-click: type a value");
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            m_volEdit = tr;
            m_volFocus = true;
            std::snprintf(m_volBuf, sizeof(m_volBuf), "%s", vt);
        }
    }
    ImGui::SameLine(0.f, gapR);
    if (readout("##peakread", pk, m_peakDb > 0.f ? col::MeterHigh : col::Text)) { m_peakDb = -150.f; clip::Reset(tr); }
    if (ImGui::IsItemHovered()) ui::Tooltip("Peak hold (click to reset)");
}

} // namespace rvf
