#include "core/ClipLatch.h"
#include "core/ExtData.h"
#include "views/TrackHeaders.h"
#include "views/LowerZone.h"
#include "core/Deferred.h"
#include "views/ExportView.h"
#include "views/Automation.h"
#include "views/TempoMap.h"
#include "views/TrackUtil.h"
#include "core/InstrumentOutputs.h"
#include "platform/NativeMenu.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {
// Commandes REAPER natives (agissent sur les pistes sélectionnées)
constexpr int kCmdDuplicate      = 40062;   // Track: Duplicate tracks
constexpr int kCmdDeleteTracks   = 40005;   // Track: Remove tracks
constexpr int kCmdCustomColor    = 40357;   // Track: Set to custom color...

ImU32 Mix(ImU32 a, ImU32 b, float t)   // t = part de b
{
    const ImVec4 va = ImGui::ColorConvertU32ToFloat4(a), vb = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImLerp(va, vb, t));
}

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

// Hauteur de piste changée par une poignée : appliquée après la frame (les pistes dessinées après
// celle-ci gardent la disposition calculée en début de frame)
void SetHeightLater(MediaTrack* tr, float h)
{
    deferred::Post([tr, h] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
        SetMediaTrackInfo_Value(tr, "I_HEIGHTOVERRIDE", h);
        TrackList_AdjustWindows(true);
    });
}

// Drapeau d'enveloppe (« ACTIVE », « ARM ») changé après la frame
void SetEnvFlagLater(TrackEnvelope* env, const char* key, bool on, const char* undo)
{
    deferred::Post([env, key, on, undo] {
        if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
        char v[2] = { on ? '1' : '0', 0 };
        GetSetEnvelopeInfo_String(env, key, v, true);
        TrackList_AdjustWindows(true);
        trk::UndoPoint(undo);
    });
}

void TextClipped(ImFont* f, ImVec2 pos, ImU32 color, const char* t, float right)
{
    const float fs = ImGui::GetFontSize();
    const ImVec4 clip(pos.x, pos.y - 2.f, right, pos.y + fs + 2.f);
    DL()->AddText(f, fs, pos, color, t, nullptr, 0.f, &clip);
}

void IconAt(ImVec2 center, ImU32 color, const char* icon, float scale = 1.f)
{
    if (ui::ExternalIcon(DL(), center, color, icon, scale)) return;   // police d'icônes externe
    icon = trk::FallbackIcon(icon);   // clés « # » (icônes de la police externe) : icône intégrée
    // Centrage sur le dessin réel du glyphe (comme ui::IconCentered)
    ImFont* f = theme::Regular();
    const float fs = ImGui::GetFontSize() * scale;
    unsigned int c = 0;
    ImTextCharFromUtf8(&c, icon, nullptr);
    const ImFontGlyph* g = f->FindGlyph((ImWchar)c);
    if (!g) return;
    const float k = fs / f->FontSize;
    DL()->AddText(f, fs, ImVec2(std::floor(center.x - (g->X1 - g->X0) * k * 0.5f - g->X0 * k + 0.5f),
                                std::floor(center.y - (g->Y1 - g->Y0) * k * 0.5f - g->Y0 * k + 0.5f)), color, icon);
}

const char* TrackIcon(MediaTrack* tr, bool folder, int compact) { return trk::TypeIcon(tr, folder, compact); }
// Nouveau dossier contenant les pistes sélectionnées (ou un dossier vide en fin de liste)
void NewFolderFromSelection()
{
    Undo_BeginBlock2(nullptr);
    int first = -1;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
        if (IsTrackSelected(GetTrack(nullptr, i))) { first = i; break; }
    const int at = first >= 0 ? first : CountTracks(nullptr);
    InsertTrackAtIndex(at, true);
    MediaTrack* folder = GetTrack(nullptr, at);
    trk::SetTimeTimebase(folder);
    char name[] = "Folder";
    GetSetMediaTrackInfo_String(folder, "P_NAME", name, true);
    if (first >= 0) ReorderSelectedTracks(at + 1, 1);   // les pistes sélectionnées deviennent ses enfants
    else SetOnlyTrackSelected(folder);
    TrackList_AdjustWindows(false);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: new folder", -1);
}

} // namespace

// =============================================================================================
void TrackHeaders::DrawToolbar(float height, float width)
{
    const float s = ui::S();
    const ImVec2 p = ImGui::GetWindowPos();
    DL()->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col::PanelBg);
    DL()->AddLine(ImVec2(p.x, p.y + height - 0.5f), ImVec2(p.x + width, p.y + height - 0.5f), col::Border, 1.f);

    const float b = std::min(22.f * s, height - 6.f * s);
    const float y = p.y + std::floor((height - b) * 0.5f);
    float x = p.x + 6.f * s;
    auto button = [&](const char* id, const char* icon, bool on, const char* tip) -> bool
    {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        const bool clicked = ui::ToggleButton(id, icon, on, col::Accent, ImVec2(b, b), tip);
        x += b + 3.f * s;
        return clicked;
    };

    if (button("##add", ICON_PLUS, false, "Add track"))
        deferred::Post([] { trk::AddTrackAtEnd(); });
    if (button("##folder", ICON_FOLDER, false, "New folder\n(contains the selected tracks)")) deferred::Post(NewFolderFromSelection);
    x += 4.f * s;
    // Toutes les pistes à la hauteur minimale (une ligne : icône, M S, nom) / à la hauteur normale
    auto setAllHeights = [](bool minimum)
    {
        trk::ExitReaperMinZoom();   // le mode « hauteur minimale » de REAPER imposerait ses hauteurs
        const float minH = MinTrackHeight();
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            SetMediaTrackInfo_Value(GetTrack(nullptr, i), "I_HEIGHTOVERRIDE", minimum ? std::ceil(minH) : NormalTrackHeight());
        TrackList_AdjustWindows(false);
        UpdateArrange();
        trk::UndoPoint(minimum ? "rvfCubaseLayout: all tracks to minimum height" : "rvfCubaseLayout: all tracks to normal height");
    };
    if (button("##collapse", ICON_CHEVRONS_DOWN_UP, false, "All tracks to minimum height")) deferred::Post([=] { setAllHeights(true); });
    if (button("##expand", ICON_CHEVRONS_UP_DOWN, false, "All tracks to normal height"))   deferred::Post([=] { setAllHeights(false); });
    x += 4.f * s;
    const bool globals = (GetMasterTrackVisibility() & 1) != 0;
    if (button("##globals", ICON_TIMER, globals, "Global tracks (signature, tempo)\nShown on REAPER's master track"))
        deferred::Post([globals] { SetMasterTrackVisibility(globals ? (GetMasterTrackVisibility() & ~1) : (GetMasterTrackVisibility() | 1)); TrackList_AdjustWindows(false); });

    // Nombre de pistes (visibles / total), à droite
    char t[32];
    std::snprintf(t, sizeof(t), "%d tracks", CountTracks(nullptr));
    const ImVec2 ts = ImGui::CalcTextSize(t);
    if (p.x + width - ts.x - 8.f * s > x)
        DL()->AddText(ImVec2(p.x + width - ts.x - 8.f * s, p.y + std::floor((height - ts.y) * 0.5f)), col::TextDim, t);
}

// =============================================================================================
void TrackHeaders::DrawTrack(const TrackRow& r, float width)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos();
    MediaTrack* tr = r.tr;
    const ImU32 color = r.master ? col::NoTrackColor : trk::Color(tr);
    const bool selected = IsTrackSelected(tr);

    const float stripeW = 6.f * s, colorW = 46.f * s;   // bloc de couleur : icône + numéro
    const float x0 = wp.x, y0 = wp.y + r.y, y1 = y0 + r.h;
    const float bodyX = x0 + r.depth * stripeW + colorW;

    // --- Fond ---------------------------------------------------------------------------
    // Bandes de couleur des dossiers parents (elles forment des barres continues d'une piste à l'autre)
    // Comme Cubase : un trait sombre à droite de chaque niveau, pour lire la hiérarchie même
    // quand tous les dossiers ont la même couleur.
    for (int d = 0; d < (int)r.ancestors.size(); ++d)
    {
        const float sx0 = x0 + d * stripeW, sx1 = sx0 + stripeW, sy1 = wp.y + r.y + r.wndH;
        DL()->AddRectFilled(ImVec2(sx0, y0), ImVec2(sx1, sy1), r.ancestors[d]);
        DL()->AddRectFilled(ImVec2(sx1 - 1.f, y0), ImVec2(sx1, sy1), Mix(r.ancestors[d], IM_COL32(0, 0, 0, 255), 0.55f));
    }
    // Bloc de couleur de la piste
    const float cx0 = x0 + r.depth * stripeW;
    DL()->AddRectFilled(ImVec2(cx0, y0), ImVec2(bodyX, y1), color);
    // Corps : couleur de la piste fondue dans le fond (plus clair si sélectionnée, comme Cubase)
    ImU32 body = col::TrackBody;   // gris neutre de Cubase (la couleur reste dans le bloc de gauche)
    if (selected) body = col::TrackSelected;   // sélection : gris clair de Cubase, encre noire
    else if (trk::IsFrozen(tr)) body = Mix(body, col::FrozenTint, 0.22f);   // piste gelée : en-tête teinté « glace »
    ui::SetLightBackground(selected);
    struct LightReset { ~LightReset() { ui::SetLightBackground(false); } } lightReset;
    const ImU32 textCol = selected ? IM_COL32(0x1D, 0x1D, 0x1D, 255) : col::Text;
    const ImU32 dimCol  = selected ? IM_COL32(0x3A, 0x3B, 0x3B, 255) : col::TextDim;
    DL()->AddRectFilled(ImVec2(bodyX, y0), ImVec2(x0 + width, y1), body);
    DL()->AddRectFilled(ImVec2(cx0, y1 - 1.f), ImVec2(x0 + width, y1), col::TrackSeparator);   // séparateur net (1 px)
    // Piste désactivée (Disable Track) : contrôles bloqués et voilés ; le corps (sélection, menu) reste actif
    const bool disabledTrack = !r.master && trk::IsDisabled(tr);
    ImGui::BeginDisabled(disabledTrack);

    // Vu-mètre stéréo collé au bord droit, sur toute la hauteur de la piste (comme Cubase)
    // Une barre par canal de la piste : plus large en multicanal
    const int meterCh = trk::MeterChannels(tr);
    const float meterW = std::clamp(2.f * s + meterCh * 3.f * s, 10.f * s, 40.f * s);
    const float contentRight = x0 + width - meterW;
    {
        const ImVec2 m0(contentRight, y0), m1(x0 + width, y1 - 1.f);
        DL()->AddRectFilled(m0, m1, IM_COL32(0, 0, 0, 255));
        ImGui::SetCursorScreenPos(m0);
        ImGui::InvisibleButton("##meter", ImVec2(std::max(1.f, m1.x - m0.x), std::max(1.f, m1.y - m0.y)), ImGuiButtonFlags_MouseButtonRight);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) clip::ResetFromClick(tr, ImGui::GetIO().KeyAlt);
        ui::MeterContextMenu("##metercolors");
        const float pad = 1.f * s;
        float gapW = 1.f * s;
        if ((meterW - 2.f * pad - gapW * (meterCh - 1)) / meterCh < 2.f) gapW = 0.f;
        const float barW = std::max(1.f, (meterW - 2.f * pad - gapW * (meterCh - 1)) / meterCh);
        const float top = m0.y + pad, bot = m1.y - pad;
        for (int c = 0; c < meterCh; ++c)
        {
            const double pk = Track_GetPeakInfo(tr, c);
            const float db = pk > 1e-8 ? (float)(20.0 * std::log10(pk)) : -150.f;
            if (db <= -60.f) continue;
            m_metersMoving = true;
            const float bx = std::floor(m0.x + pad + c * (barW + gapW));
            ui::MeterFillV(DL(), bx, std::max(bx + 1.f, std::floor(m0.x + pad + c * (barW + gapW) + barW)), bot, top, db, [](float d) { return (d + 60.f) / 66.f; });   // -60 .. +6 dB
        }
        // Clip mémorisé (comme Cubase) : haut du vu-mètre rouge jusqu'au clic
        if (clip::Clipped(tr))
        {
            const float zoneH = std::max(3.f * s, (bot - top) * (6.f / 66.f));
            DL()->AddRectFilled(ImVec2(m0.x + pad, top), ImVec2(m1.x - pad, top + zoneH), theme::MeterColorAt(6.f));
        }
    }

    // Icône du type de piste + numéro, dans le bloc de couleur
    const ImU32 onColor = IM_COL32(0x10, 0x10, 0x10, 255);   // icône et numéro en noir, comme Cubase
    // Comme Cubase : [icône  numéro] sur une ligne, en haut du bloc
    const float iconY = y0 + std::min(4.f * s, std::max(0.f, (r.h - 18.f * s) * 0.5f)) + 9.f * s;
    // Icône à +50 % (1,35 au lieu de 0,9) ; sur une piste basse, réduite pour garder 2 px en haut et en bas
    // (dessin d'environ 15 px à l'échelle 1 et à 100 %)
    const float iconScale = std::clamp((r.h - 4.f * s) / (15.f * s), 0.9f, 1.35f);
    IconAt(ImVec2(cx0 + 13.f * s, iconY), onColor, r.master ? ICON_MONITOR_SPEAKER : TrackIcon(tr, r.folder, r.compact), iconScale);
    if (!r.master)
    {
        char num[8];
        std::snprintf(num, sizeof(num), "%02d", r.index + 1);   // 01, 02...
        const float nfs = ImGui::GetFontSize();
        const ImVec2 ns = theme::Bold()->CalcTextSizeA(nfs, FLT_MAX, 0.f, num);
        DL()->AddText(theme::Bold(), nfs, ImVec2(std::floor(cx0 + colorW - 5.f * s - ns.x), std::floor(iconY - ns.y * 0.5f)), onColor, num);
    }

    // --- Disposition façon Cubase : contrôles regroupés dans des cadres ---------------------
    //   ligne 1 : [M S]  Nom
    //   ligne 2 :        [◢ volume ......... dB] [● haut-parleur]
    //   ligne 3 :        [R W]
    // Les lignes 2 et 3 s'alignent sous le nom (comme Cubase).
    const float btn = 18.f * s, gap = 4.f * s, fpad = 1.f;
    const float ly = y0 + std::min(4.f * s, std::max(0.f, (r.h - btn) * 0.5f));
    float x = bodyX + 6.f * s;
    auto frame = [&](float fx, float fy, float fw)
    { ui::GroupFrame(ImVec2(fx - fpad, fy - fpad), ImVec2(fx + fw + fpad, fy + btn + fpad), body); };
    auto flat = [&](float& fx, float fy, const char* id, const char* label, bool on, ImU32 c, const char* tip) -> bool
    {
        ImGui::SetCursorScreenPos(ImVec2(fx, fy));
        const bool clicked = ui::FlatToggle(id, label, on, c, ImVec2(btn, btn), tip);
        fx += btn;
        return clicked;
    };

    // Instrument avec des sorties activées : clic sur l'icône = replier / déplier ces sorties
    if (!r.folder && !r.master && !r.outputOf && trk::UserType(tr) == "instrument" && instout::ActiveMask(tr) != 0)
    {
        const bool foldedOuts = ext::Flag(tr, "P_EXT:rvf_outfold");
        ImGui::SetCursorScreenPos(ImVec2(cx0 + 2.f * s, iconY - 9.f * s));
        if (ImGui::InvisibleButton("##foldouts", ImVec2(20.f * s, 18.f * s)))
            deferred::Post([tr, foldedOuts] {
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                char v[4] = { foldedOuts ? '\0' : '1', 0 };
                GetSetMediaTrackInfo_String(tr, "P_EXT:rvf_outfold", v, true);
                TrackList_AdjustWindows(false);
            });
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(foldedOuts ? "Show the instrument outputs" : "Hide the instrument outputs");
            DL()->AddRect(ImVec2(cx0 + 2.f * s, iconY - 9.f * s), ImVec2(cx0 + 22.f * s, iconY + 9.f * s), onColor, 2.f * s);
        }
        if (foldedOuts)   // petit triangle : il y a des pistes repliées dessous
        {
            const float tx = cx0 + 12.f * s, ty = iconY + 12.f * s, k = 3.f * s;
            DL()->AddTriangleFilled(ImVec2(tx - k, ty - k * 0.5f), ImVec2(tx + k, ty - k * 0.5f), ImVec2(tx, ty + k * 0.6f), onColor);
        }
    }

    // Dossier : clic sur l'icône (dossier ouvert / fermé) du bloc de couleur = replier / déplier.
    // Ainsi pistes et dossiers ont exactement la même disposition.
    if (r.folder)
    {
        ImGui::SetCursorScreenPos(ImVec2(cx0 + 2.f * s, iconY - 9.f * s));
        if (ImGui::InvisibleButton("##fold", ImVec2(20.f * s, 18.f * s)))
            deferred::Post([tr, expand = r.compact == 2] {   // après la frame : la liste des pistes change
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                SetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT", expand ? 0 : 2);
                TrackList_AdjustWindows(false);
                trk::UndoPoint(expand ? "rvfCubaseLayout: expand folder" : "rvfCubaseLayout: collapse folder");
            });
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(r.compact == 2 ? "Expand folder" : "Collapse folder");
            DL()->AddRect(ImVec2(cx0 + 2.f * s, iconY - 9.f * s), ImVec2(cx0 + 22.f * s, iconY + 9.f * s), onColor, 2.f * s);
        }
    }

    const bool mute = GetMediaTrackInfo_Value(tr, "B_MUTE") != 0.0;
    frame(x, ly, r.master ? btn : 2.f * btn);
    if (flat(x, ly, "##m", "M", mute, col::Mute, "Mute"))
    { SetMediaTrackInfo_Value(tr, "B_MUTE", mute ? 0 : 1); trk::CopyToLinked(tr, "B_MUTE"); trk::UndoPoint("rvfCubaseLayout: mute"); }
    if (!r.master && flat(x, ly, "##s", trk::SoloLabel(tr), trk::SoloOn(tr), trk::SoloColor(tr), trk::SoloTip(tr))) trk::SoloClick(tr);
    x += gap + 4.f * s;
    const float rowX = x - 2.f * s;   // début des lignes 2 et 3 : sous le nom

    // Nom (double-clic = renommer en place)
    char name[256] = {};
    if (r.master) std::snprintf(name, sizeof(name), "MASTER");
    else GetTrackName(tr, name, sizeof(name));
    const float nameX = x, nameRight = contentRight - 6.f * s;
    const float fs = ImGui::GetFontSize();
    if (m_renameTrack == tr && m_renameState != 0)
    {
        ImGui::SetCursorScreenPos(ImVec2(nameX, ly - 1.f * s));
        ImGui::SetNextItemWidth(std::max(40.f * s, nameRight - nameX));
        const ImGuiID inputId = ImGui::GetID("##rename");
        if (ImGui::GetActiveID() != inputId && m_renameState > 0) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##rename", m_renameBuf, sizeof(m_renameBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const bool away = ImGui::IsItemDeactivatedAfterEdit() && !escape;
        if (ImGui::IsItemActive()) m_renameState = -1;
        else if (m_renameState > 0 && ++m_renameState > 90) m_renameState = 0;
        if (enter || away)
        {
            GetSetMediaTrackInfo_String(tr, "P_NAME", m_renameBuf, true);
            trk::UndoPoint("rvfCubaseLayout: rename track");
            m_renameState = 0;
        }
        else if (escape || (m_renameState == -1 && ImGui::IsItemDeactivated())) m_renameState = 0;
        if (m_renameState == 0) m_renameTrack = nullptr;
    }
    else
    {
        TextClipped(theme::Regular(), ImVec2(nameX, std::floor(ly + (btn - fs) * 0.5f)), textCol, name, nameRight);
    }

    // --- Lignes 2 et 3 : positions fixes (comme Cubase, agrandir la piste ne déplace rien) ---
    // Une ligne qui ne tient pas dans la hauteur de la piste n'est simplement pas dessinée.
    if (!r.master)
    {
        const float lineH = btn + 6.f * s;
        const float y2 = ly + lineH, y3 = y2 + lineH;
        const float right = contentRight - 6.f * s;
        const bool arm = GetMediaTrackInfo_Value(tr, "I_RECARM") != 0.0;
        const bool mon = GetMediaTrackInfo_Value(tr, "I_RECMON") != 0.0;
        const int  am  = (int)GetMediaTrackInfo_Value(tr, "I_AUTOMODE");

        if (y2 + btn <= y1 - 2.f * s)
        {
            // [◢ volume ..... dB] : largeur fixe (réduite seulement si la colonne est trop étroite)
            float x2 = rowX;
            const float volW = std::min(128.f * s, right - x2 - 2.f * btn - 2.f * gap);
            if (volW >= 70.f * s)
            {
                frame(x2, y2, volW);
                const float valueW = std::min(std::max(56.f * s, ImGui::CalcTextSize("-33.98 dB").x + 8.f * s), volW * 0.5f);
                const double vol = GetMediaTrackInfo_Value(tr, "D_VOL");
                float pos = trk::VolToPos(vol);
                ImGui::SetCursorScreenPos(ImVec2(x2 + 3.f * s, y2));
                if (ui::MiniSlider("##vol", &pos, volW - valueW - 4.f * s, trk::DbToPos(0.f)))
                    trk::SetTrackParam(tr, "D_VOL", trk::PosToVol(pos));
                if (ImGui::IsItemActive()) trk::Hold(tr, "D_VOL");   // automation Touch
                if (ImGui::IsItemHovered() || ImGui::IsItemActive()) m_overFader = true;
                if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: volume");
                char db[32];
                trk::FormatDb(vol, db, sizeof(db));
                const float tw = ImGui::CalcTextSize(db).x;
                DL()->AddText(ImVec2(x2 + volW - tw - 4.f * s, std::floor(y2 + (btn - fs) * 0.5f)), dimCol, db);
                x2 += volW + gap;
            }
            // [● haut-parleur]
            if (x2 + 2.f * btn <= right + 1.f)
            {
                frame(x2, y2, 2.f * btn);
                if (flat(x2, y2, "##arm", "", arm, col::Arm, "Record enable"))
                { SetMediaTrackInfo_Value(tr, "I_RECARM", arm ? 0 : 1); trk::CopyToLinked(tr, "I_RECARM"); trk::UndoPoint("rvfCubaseLayout: record enable"); }
                if (flat(x2, y2, "##mon", ICON_VOLUME_2, mon, col::Monitor, "Monitor"))
                { SetMediaTrackInfo_Value(tr, "I_RECMON", mon ? 0 : 1); trk::CopyToLinked(tr, "I_RECMON"); trk::UndoPoint("rvfCubaseLayout: monitoring"); }
            }
        }
        if (y3 + btn <= y1 - 2.f * s)
        {
            // [R W]
            float x3 = rowX;
            frame(x3, y3, 2.f * btn);
            if (flat(x3, y3, "##r", "R", am >= 1, col::Read, "Read automation"))
            { SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 1 ? 0 : 1); trk::UndoPoint("rvfCubaseLayout: automation mode"); }
            if (flat(x3, y3, "##w", "W", am >= 2, col::Write, "Write automation (Touch)"))
            { SetMediaTrackInfo_Value(tr, "I_AUTOMODE", am >= 2 ? 1 : 2); trk::UndoPoint("rvfCubaseLayout: automation mode"); }

            // Piste instrument : [clavier] ouvre / ferme la fenêtre du plugin instrument (comme Cubase)
            if (!r.master && trk::UserType(tr) == "instrument" && TrackFX_GetCount(tr) > 0)
            {
                x3 += 4.f * s;
                const int fxi = std::max(0, TrackFX_GetInstrument(tr));
                const bool open = TrackFX_GetFloatingWindow(tr, fxi) != nullptr;
                frame(x3, y3, btn);
                if (flat(x3, y3, "##inst", ICON_PIANO, open, col::GlobalOn, open ? "Close instrument" : "Open instrument"))
                    deferred::Post([tr, fxi, open] {
                        if (ValidatePtr2(nullptr, tr, "MediaTrack*")) TrackFX_Show(tr, fxi, open ? 2 : 3);
                    });

                // Instrument multi-sorties : [sorties] active / désactive ses sorties (Activate Outputs de Cubase)
                const int pairs = instout::Pairs(tr);
                if (pairs > 1)
                {
                    const unsigned long long mask = instout::ActiveMask(tr);
                    int active = 0;
                    for (int k = 1; k < pairs && k < 64; ++k) if (mask & (1ull << k)) ++active;
                    x3 += 4.f * s;
                    frame(x3, y3, btn);
                    char tip[96];
                    std::snprintf(tip, sizeof(tip), "Activate Outputs (%d of %d stereo outputs active)", active + 1, pairs);
                    if (flat(x3, y3, "##outs", ICON_LOG_OUT, active > 0, col::GlobalOn, tip))
                    {
                        std::vector<ui::MenuItem> items;
                        items.push_back({ "Out 1/2 (this track)", true, nullptr, false });
                        for (int k = 1; k < pairs; ++k)
                        {
                            const bool on = k < 64 && (mask & (1ull << k));
                            char label[48];
                            std::snprintf(label, sizeof(label), "Out %d/%d", 2 * k + 1, 2 * k + 2);
                            items.push_back({ label, on, [tr, k, on] { instout::SetActive(tr, k, !on); } });
                        }
                        items.push_back({ "-" });
                        items.push_back({ "Activate all outputs", false, [tr] { instout::SetAll(tr, true); }, active < pairs - 1 });
                        items.push_back({ "Deactivate all outputs", false, [tr] { instout::SetAll(tr, false); }, active > 0 });
                        ui::NativeMenu(GetMainHwnd(), std::move(items));
                    }
                }
            }
        }
    }

    // --- Afficher / masquer les lanes d'automation (flèche en bas du bloc de couleur) -------
    // Invisible au repos : le bouton n'apparaît que quand la souris est dessus (zone un peu plus
    // grande que le disque, pour le trouver facilement).
    if (r.h >= 58.f * s)
    {
        const bool expanded = !r.lanes.empty();
        const float d = 12.f * s, hit = 18.f * s;
        const ImVec2 c(cx0 + 11.f * s, y1 - 4.f * s - d * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(c.x - hit * 0.5f, c.y - hit * 0.5f));
        if (ImGui::InvisibleButton("##autom", ImVec2(hit, hit)))
            deferred::Post([tr, expanded] { autom::ToggleLanes(tr, expanded); });
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        {
            ImGui::SetTooltip(expanded ? "Hide automation" : "Show automation");
            // Comme Cubase : disque blanc translucide, chevron noir
            DL()->AddCircleFilled(c, d * 0.5f, IM_COL32(255, 255, 255, 210), 20);
            const float a = 2.6f * s, k = 1.4f * s * (expanded ? -1.f : 1.f);   // vers le bas (replié) / le haut
            const ImVec2 pts[3] = { ImVec2(c.x - a, c.y - k), ImVec2(c.x, c.y + k), ImVec2(c.x + a, c.y - k) };
            DL()->AddPolyline(pts, 3, IM_COL32(0, 0, 0, 255), 0, 1.6f * s);
        }
    }

    ImGui::EndDisabled();
    if (disabledTrack) ui::DisabledVeil(ImVec2(cx0, y0), ImVec2(x0 + width, y1 - 1.f));

    // --- Poignée de hauteur (bas de la piste) -----------------------------------------------
    const float gripH = 4.f * s;
    ImGui::SetCursorScreenPos(ImVec2(bodyX, y1 - gripH));
    ImGui::InvisibleButton("##grip", ImVec2(std::max(1.f, contentRight - bodyX), gripH));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActivated()) { m_resizeTrack = tr; m_resizeStartH = r.h; m_resizeAccum = 0.f; deferred::Post(trk::ExitReaperMinZoom); }
    if (ImGui::IsItemActive() && m_resizeTrack == tr && ImGui::GetIO().MouseDelta.y != 0.f)
    {
        m_resizeAccum += ImGui::GetIO().MouseDelta.y;
        SetHeightLater(tr, std::clamp(m_resizeStartH + m_resizeAccum, MinTrackHeight(), 1200.f));
    }
    if (ImGui::IsItemDeactivated() && m_resizeTrack == tr)
    {
        TrackList_AdjustWindows(false);
        trk::UndoPoint("rvfCubaseLayout: track height");
        m_resizeTrack = nullptr;
    }

    // --- Corps : sélection, double-clic = renommer, clic droit = menu (soumis en dernier) ---
    // Le corps couvre aussi les bandes des dossiers parents (dépôt à gauche = sortir du dossier)
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::InvisibleButton("##body", ImVec2(std::max(1.f, width), std::max(1.f, r.h - gripH)));
    // Clic simple sur une piste déjà sélectionnée : la sélection multiple reste en place jusqu'au
    // relâchement (pour pouvoir glisser toutes les pistes) ; sans glisser, seule celle-ci reste
    // sélectionnée au relâchement (comme Cubase et l'explorateur)
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
    {
        const ImGuiIO& io = ImGui::GetIO();
        lowerzone::ReleaseInspector();   // clic sur l'en-tête (même déjà sélectionnée) : Inspector de piste
        if (!r.master && !io.KeyCtrl && !io.KeyShift && IsTrackSelected(tr)) m_pendingSelect = tr;
        else HandleSelection(r);
    }
    if (ImGui::IsItemDeactivated() && m_pendingSelect == tr)
    {
        m_pendingSelect = nullptr;
        HandleSelection(r);
    }
    if (!r.master && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        ImGui::GetMousePos().x >= nameX)
    {
        std::snprintf(m_renameBuf, sizeof(m_renameBuf), "%s", name);
        m_renameTrack = tr;
        m_renameState = 1;
    }
    if (!r.master && ImGui::BeginPopupContextItem("##menu")) { TrackMenu(r); ImGui::EndPopup(); }

    // Glisser l'en-tête : déplace les pistes sélectionnées (comme dans Cubase)
    if (!r.master && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        if (!IsTrackSelected(tr)) SetOnlyTrackSelected(tr);
        m_pendingSelect = nullptr;   // glissé : on garde toute la sélection
        ImGui::SetDragDropPayload("RVF_TRACKS", &r.index, sizeof(int));
        ImGui::EndDragDropSource();
    }
    if (!r.master && ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("RVF_TRACKS",
                ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
            // Zone visée : avant / après la piste, ou dans le dossier (milieu d'une piste dossier)
            const float frac = (ImGui::GetMousePos().y - y0) / std::max(1.f, r.h);
            // Comme dans REAPER, n'importe quelle piste peut devenir parente d'un dossier :
            // haut = avant, bas = après, milieu = dedans.
            enum { Before, After, Into } zone = frac < 0.25f ? Before : (frac > 0.75f ? After : Into);
            if (r.folder && r.compact != 2 && zone == After) zone = Into;   // dossier ouvert : « après » = 1re place dedans
            const bool self = IsTrackSelected(tr);

            // Après la dernière piste d'un dossier : comme dans la TCP de REAPER, la position
            // horizontale décide. Souris au niveau des bandes du dossier (à gauche) = sortir du
            // dossier ; plus à droite = rester dedans.
            const bool lastInFolder = GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH") < 0.0;
            const bool outdent = zone == After && lastInFolder && ImGui::GetMousePos().x < cx0;

            const ImU32 c = col::Accent;
            if (self) {}
            else if (zone == Into) DL()->AddRect(ImVec2(cx0 + 1.f, y0 + 1.f), ImVec2(x0 + width - 1.f, y1 - 1.f), c, 2.f * s, 0, 2.f * s);
            else
            {
                const float dy = zone == Before ? y0 : wp.y + r.y + r.wndH;
                const float lx = outdent ? std::max(x0, cx0 - stripeW) : cx0;   // niveau visé, visible
                DL()->AddRectFilled(ImVec2(lx, dy - 1.5f * s), ImVec2(x0 + width, dy + 1.5f * s), c);
            }

            if (p->IsDelivery() && !self)
            {
                int before = r.index, mode = 0;
                if (zone == Into) { before = r.index + 1; mode = 1; }   // enfants de cette piste (devient dossier si besoin)
                else if (zone == After)
                {
                    if (r.folder) before = r.childLast + 1;   // après le dossier replié
                    else
                    {
                        before = r.index + 1;
                        if (lastInFolder && !outdent) mode = 2;   // reste dans le dossier (sinon : en sort)
                    }
                }
                deferred::Post([before, mode] {
                    Undo_BeginBlock2(nullptr);
                    ReorderSelectedTracks(before, mode);
                    TrackList_AdjustWindows(false);
                    Undo_EndBlock2(nullptr, "rvfCubaseLayout: move tracks", -1);
                });
            }
        }
        ImGui::EndDragDropTarget();
    }
}

// =============================================================================================
// Pistes globales (comme Cubase) : la piste master de REAPER porte la signature et le tempo.
//   [icône]  Signature / Tempo        [4/4] [120.000 BPM]
//            [+ Signature]  [Tempo lane]
void TrackHeaders::DrawGlobal(const TrackRow& r, float width)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float colorW = 46.f * s;
    const float x0 = wp.x, y0 = wp.y + r.y, y1 = y0 + r.h, bodyX = x0 + colorW;
    const ImU32 block = col::GlobalBlock;   // gris bleuté des pistes globales de Cubase
    const ImU32 body = col::PanelBg;
    DL()->AddRectFilled(ImVec2(x0, y0), ImVec2(bodyX, y1), block);
    DL()->AddRectFilled(ImVec2(bodyX, y0), ImVec2(x0 + width, y1), body);
    DL()->AddRectFilled(ImVec2(x0, y1 - 1.f), ImVec2(x0 + width, y1), col::TrackSeparator);

    const float btn = 18.f * s, gap = 4.f * s, fs = ImGui::GetFontSize();
    const float ly = y0 + std::min(4.f * s, std::max(0.f, (r.h - btn) * 0.5f));
    const ImU32 ink = IM_COL32(0x10, 0x10, 0x10, 255);
    // Icône : métronome stylisé (triangle + aiguille)
    {
        const float cx = x0 + 14.f * s, cy = ly + btn * 0.5f;
        // Même taille que les icônes de type de piste (+35 %), réduite si la piste est basse
        const float iconScale = std::clamp((r.h - 4.f * s) / (15.f * s), 1.f, 1.35f);
        if (!ui::ExternalIcon(DL(), ImVec2(cx, cy), ink, "#tempo", iconScale))
        {
            DL()->AddTriangle(ImVec2(cx - 5.f * s, cy + 6.f * s), ImVec2(cx + 5.f * s, cy + 6.f * s), ImVec2(cx, cy - 6.f * s), ink, 1.5f * s);
            DL()->AddLine(ImVec2(cx, cy + 3.f * s), ImVec2(cx + 5.f * s, cy - 5.f * s), ink, 1.5f * s);
        }
    }

    float x = bodyX + 6.f * s;
    ImGui::PushFont(theme::Bold());
    DL()->AddText(ImVec2(x, std::floor(ly + (btn - fs) * 0.5f)), col::Text, "Signature / Tempo");
    ImGui::PopFont();

    // Valeurs à la position de lecture (ou du curseur d'édition), à droite
    const double t = (GetPlayState() & 1) ? GetPlayPosition() : GetCursorPosition();
    int num = 4, den = 4;
    tempo::SignatureAt(t, &num, &den);
    char sig[16], bpm[32];
    std::snprintf(sig, sizeof(sig), "%d/%d", num, den);
    std::snprintf(bpm, sizeof(bpm), "%.3f BPM", tempo::BpmAt(t));
    const float right = x0 + width - 6.f * s;
    const float bw = ImGui::CalcTextSize(bpm).x + 12.f * s, sw = ImGui::CalcTextSize(sig).x + 12.f * s;
    const float bx = right - bw, sx = bx - gap - sw;
    if (sx > x + ImGui::CalcTextSize("Signature / Tempo").x + 8.f * s)
    {
        ui::GroupFrame(ImVec2(sx, ly - 1.f), ImVec2(sx + sw, ly + btn + 1.f), body);
        ui::GroupFrame(ImVec2(bx, ly - 1.f), ImVec2(bx + bw, ly + btn + 1.f), body);
        DL()->AddText(ImVec2(sx + 6.f * s, std::floor(ly + (btn - fs) * 0.5f)), col::Text, sig);
        DL()->AddText(ImVec2(bx + 6.f * s, std::floor(ly + (btn - fs) * 0.5f)), col::Text, bpm);
    }

    // Ligne 2 : ajouter une signature au curseur, afficher la lane de tempo
    const float y2 = ly + btn + 6.f * s;
    if (y2 + btn <= y1 - 2.f * s)
    {
        float x2 = x;
        const float w1 = ImGui::CalcTextSize("+ Signature").x + 14.f * s;
        ImGui::SetCursorScreenPos(ImVec2(x2, y2));
        if (ui::ToggleButton("##addsig", "+ Signature", false, col::Accent, ImVec2(w1, btn), "Add a time signature change at the edit cursor"))
        {
            m_newSig = tempo::Signature{};
            m_newSig.time = GetCursorPosition();
            tempo::SignatureAt(m_newSig.time, &m_newSig.num, &m_newSig.den);
            ImGui::OpenPopup("##newsig");
        }
        x2 += w1 + gap;
        const bool lane = tempo::TempoLaneShown();
        const float w2 = ImGui::CalcTextSize("Tempo lane").x + 14.f * s;
        ImGui::SetCursorScreenPos(ImVec2(x2, y2));
        if (ui::ToggleButton("##tempolane", "Tempo lane", lane, col::Accent, ImVec2(w2, btn), "Show / hide the tempo envelope (edit the tempo there)"))
            tempo::ToggleTempoLane();
    }
    if (ImGui::BeginPopup("##newsig"))
    {
        tempo::Signature s2 = m_newSig;
        s2.marker = -1;
        tempo::SignatureMenu(s2, false);
        ImGui::EndPopup();
    }

    // Poignée de hauteur
    const float gripH = 4.f * s;
    ImGui::SetCursorScreenPos(ImVec2(bodyX, y1 - gripH));
    ImGui::InvisibleButton("##grip", ImVec2(std::max(1.f, x0 + width - bodyX), gripH));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActivated()) { m_resizeTrack = r.tr; m_resizeStartH = r.h; m_resizeAccum = 0.f; deferred::Post(trk::ExitReaperMinZoom); }
    if (ImGui::IsItemActive() && m_resizeTrack == r.tr && ImGui::GetIO().MouseDelta.y != 0.f)
    {
        m_resizeAccum += ImGui::GetIO().MouseDelta.y;
        SetHeightLater(r.tr, std::clamp(m_resizeStartH + m_resizeAccum, GlobalTrackMinHeight(), 1200.f));
    }
    if (ImGui::IsItemDeactivated() && m_resizeTrack == r.tr)
    {
        TrackList_AdjustWindows(false);
        m_resizeTrack = nullptr;
    }

    // Clic droit : masquer les pistes globales (= la piste master dans la TCP)
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::InvisibleButton("##globalbody", ImVec2(std::max(1.f, width), std::max(1.f, r.h - gripH)));
    if (ImGui::BeginPopupContextItem("##globalmenu"))
    {
        if (ImGui::MenuItem("Hide global tracks")) deferred::Post([] { SetMasterTrackVisibility(GetMasterTrackVisibility() & ~1); });
        ImGui::EndPopup();
    }
}

// Hauteur « normale » : juste ce qu'il faut pour les trois lignes de l'en-tête (nom, volume, R W).
// Valeur fixe : 0 (« hauteur par défaut » de REAPER) dépend du zoom vertical et peut être énorme.
float TrackHeaders::NormalTrackHeight()
{
    const float s = ui::S(), btn = 18.f * s, lineH = btn + 6.f * s;
    return std::ceil(4.f * s + 2.f * lineH + btn + 2.f * s + 1.f);
}

// Piste globale Signature / Tempo : au moins la hauteur du drapeau de signature de la timeline
// (ArrangeView::DrawSignatureLane : 4 px + police + 6 px), plus 2 px de marge et la ligne de séparation.
float TrackHeaders::GlobalTrackMinHeight()
{
    const float s = ui::S();
    return std::max(MinTrackHeight(), std::ceil(4.f * s + ImGui::GetFontSize() + 6.f * s + 2.f * s + 1.f));
}

float TrackHeaders::MinTrackHeight()
{
    // bouton 18 px (échelle comprise) + 1 px de cadre de chaque côté + 2 px de marge de chaque côté
    return std::ceil(18.f * ui::S() + 2.f + 4.f);
}

void TrackHeaders::HandleSelection(const TrackRow& r)
{
    const ImGuiIO& io = ImGui::GetIO();
    MediaTrack* tr = r.tr;
    if (r.master) { SetOnlyTrackSelected(tr); return; }
    if (io.KeyCtrl) SetTrackSelected(tr, !IsTrackSelected(tr));
    else if (io.KeyShift && m_lastClicked && ValidatePtr2(nullptr, m_lastClicked, "MediaTrack*"))
    {
        const int a = (int)GetMediaTrackInfo_Value(m_lastClicked, "IP_TRACKNUMBER") - 1;
        const int b = r.index;
        for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
            SetTrackSelected(GetTrack(nullptr, i), i >= std::min(a, b) && i <= std::max(a, b));
    }
    else SetOnlyTrackSelected(tr);
    if (!io.KeyShift) m_lastClicked = tr;
}

void TrackHeaders::TrackMenu(const TrackRow& r)
{
    // Les commandes natives agissent sur la sélection : on s'assure que la piste en fait partie
    // Tout est différé après la frame (cf. core/Deferred.h) : supprimer ou insérer des pistes
    // pendant le dessin ferait dessiner la suite de la liste avec des pistes détruites.
    MediaTrack* const tr = r.tr;
    auto ensureSelected = [tr] {
        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return false;
        if (!IsTrackSelected(tr)) SetOnlyTrackSelected(tr);
        return true;
    };
    auto command = [=](int cmd) { deferred::Post([=] { if (ensureSelected()) Main_OnCommand(cmd, 0); }); };
    if (ImGui::MenuItem(ICON_SQUARE_PEN "  Rename"))
    {
        char name[256] = {};
        GetTrackName(r.tr, name, sizeof(name));
        std::snprintf(m_renameBuf, sizeof(m_renameBuf), "%s", name);
        m_renameTrack = r.tr;
        m_renameState = 1;
    }
    if (ImGui::MenuItem(ICON_PALETTE "  Color...")) command(kCmdCustomColor);
    // Dossier : sa couleur sur tous ses enfants (sous-dossiers compris), sauf les pistes MIDI
    // (items MIDI, instrument, ou type Instrument choisi à la main) qui gardent la leur
    if (!r.master && GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH") > 0.0 && ImGui::MenuItem(ICON_PALETTE "  Color children"))
        deferred::Post([tr] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            const int color = GetTrackColor(tr);   // 0 = couleur par défaut : les enfants y reviennent aussi
            const int idx = (int)GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER") - 1;
            int depth = 1;
            Undo_BeginBlock2(nullptr);
            for (int i = idx + 1, count = CountTracks(nullptr); i < count && depth > 0; ++i)
            {
                MediaTrack* c = GetTrack(nullptr, i);
                const bool midi = trk::HasMidiItems(c) || TrackFX_GetInstrument(c) >= 0 || trk::UserType(c) == "instrument";
                if (!midi) SetMediaTrackInfo_Value(c, "I_CUSTOMCOLOR", color);
                depth += (int)GetMediaTrackInfo_Value(c, "I_FOLDERDEPTH");
            }
            TrackList_AdjustWindows(false);
            UpdateArrange();
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: color folder children", -1);
        });
    // Type affiché (icône) : comme les types de pistes de Cubase. Dossier et MIDI sont détectés ;
    // Instrument passe avant tout, même sur un dossier. Appliqué à la sélection si la piste en fait partie.
    if (!r.master && ImGui::BeginMenu(ICON_AUDIO_WAVEFORM "  Track type"))
    {
        const std::string cur = trk::UserType(tr);
        struct T { const char* label; const char* type; };
        static const T kTypes[] = { { "Automatic (audio / MIDI / folder)", "" }, { "FX channel", "fx" },
                                    { "Group channel", "group" }, { "Instrument", "instrument" } };
        for (const T& t : kTypes)
            if (ImGui::MenuItem(t.label, nullptr, cur == t.type))
            {
                const bool sel = IsTrackSelected(tr);
                for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
                {
                    MediaTrack* o = GetTrack(nullptr, i);
                    if (o == tr || (sel && IsTrackSelected(o))) trk::SetUserType(o, t.type);
                }
                trk::UndoPoint("rvfCubaseLayout: track type");
            }
        ImGui::EndMenu();
    }
    // Épingler en haut de la vue (B_TCPPIN, REAPER 7) : la piste ne défile plus. Appliqué à la
    // sélection si la piste en fait partie.
    if (!r.master)
    {
        const bool pin = !r.pinned;
        if (ImGui::MenuItem(pin ? ICON_PIN "  Pin to Top" : ICON_PIN_OFF "  Unpin"))
            deferred::Post([tr, pin] {
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                const bool sel = IsTrackSelected(tr);
                Undo_BeginBlock2(nullptr);
                // Piste globale (master) : hauteur figée avant que REAPER ne la réduise dans la zone épinglée
                if (MediaTrack* m = GetMasterTrack(nullptr); pin && m && GetMediaTrackInfo_Value(m, "I_HEIGHTOVERRIDE") <= 0.0)
                    if (const double mh = GetMediaTrackInfo_Value(m, "I_TCPH"); mh > 0.0) SetMediaTrackInfo_Value(m, "I_HEIGHTOVERRIDE", mh);
                for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
                {
                    MediaTrack* o = GetTrack(nullptr, i);
                    if (o == tr || (sel && IsTrackSelected(o))) SetMediaTrackInfo_Value(o, "B_TCPPIN", pin ? 1.0 : 0.0);
                }
                TrackList_AdjustWindows(false);
                Undo_EndBlock2(nullptr, pin ? "rvfCubaseLayout: pin tracks to top" : "rvfCubaseLayout: unpin tracks", -1);
            });
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_PLUS "  Insert track"))
        deferred::Post([=] { if (ensureSelected()) trk::InsertTrackNative(); });
    if (ImGui::MenuItem(ICON_LAYERS "  Duplicate"))  command(kCmdDuplicate);
    if (ImGui::MenuItem(ICON_FOLDER "  Move to new folder"))
        deferred::Post([=] { if (ensureSelected()) NewFolderFromSelection(); });
    if (MediaTrack* parent = GetParentTrack(r.tr))
        if (ImGui::MenuItem(ICON_LOG_OUT "  Move out of folder"))
            deferred::Post([=] {
                if (!ensureSelected() || !ValidatePtr2(nullptr, parent, "MediaTrack*")) return;
                // Fin du dossier parent : première piste où la profondeur cumulée revient à zéro
                const int pidx = (int)GetMediaTrackInfo_Value(parent, "IP_TRACKNUMBER") - 1;
                int depth = 0, end = pidx;
                for (int i = pidx, n = CountTracks(nullptr); i < n; ++i)
                {
                    depth += (int)GetMediaTrackInfo_Value(GetTrack(nullptr, i), "I_FOLDERDEPTH");
                    end = i;
                    if (i > pidx && depth <= 0) break;
                }
                Undo_BeginBlock2(nullptr);
                ReorderSelectedTracks(end + 1, 0);
                TrackList_AdjustWindows(false);
                Undo_EndBlock2(nullptr, "rvfCubaseLayout: move out of folder", -1);
            });
    ImGui::Separator();
    // Export de la piste (fenêtre Export Audio Mixdown, piste déjà cochée)
    if (!r.master && ImGui::MenuItem(ICON_SEND "  Export track..."))
        deferred::Post([tr] { if (ValidatePtr2(nullptr, tr, "MediaTrack*")) exportview::OpenForTrack(tr); });
    // Calcul anticipatif des FX (REAPER) : à couper sur une piste qui contient une insertion matérielle
    if (ImGui::MenuItem(ICON_TIMER "  Prevent Anticipative FX", nullptr, trk::PreventsAnticipative(tr)))
        deferred::Post([tr] { if (ValidatePtr2(nullptr, tr, "MediaTrack*") || tr == GetMasterTrack(nullptr)) trk::TogglePreventAnticipative(tr); });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Process this track's FX in real time only (no render-ahead).\nNeeded for hardware inserts (ReaInsert): otherwise REAPER\ncompensates its whole render-ahead, with a long start delay");
    if (!r.master && ImGui::MenuItem(trk::IsDisabled(tr) ? ICON_POWER "  Enable Track" : ICON_POWER "  Disable Track"))
        deferred::Post([tr] { trk::ToggleDisabled(tr); });
    if (ImGui::MenuItem(ICON_TRASH_2 "  Delete"))    command(kCmdDeleteTracks);
}

// =============================================================================================
// Lanes d'automation (enveloppes affichées dans leur propre lane sous la piste)
void TrackHeaders::DrawEnvelopes(const TrackRow& r, float width)
{
    const float s = ui::S();
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImU32 color = r.master ? col::NoTrackColor : trk::Color(r.tr);
    const float stripeW = 6.f * s, colorW = 46.f * s;   // bloc de couleur : icône + numéro
    const float x0 = wp.x, cx0 = x0 + r.depth * stripeW, bodyX = cx0 + colorW;
    const double t = (GetPlayState() & 1) ? GetPlayPosition() : GetCursorPosition();
    const float fs = ImGui::GetFontSize();

    for (int e = 0; e < (int)r.lanes.size(); ++e)
    {
        TrackEnvelope* env = r.lanes[e].env;
        const float eh = r.lanes[e].h;
        const float y0 = wp.y + r.lanes[e].y, y1 = y0 + eh;
        ImGui::PushID(e);

        // Comme Cubase : bloc de la couleur de la piste, avec seulement une bande verticale plus
        // sombre à gauche (décalage qui montre que la lane dépend de la piste)
        const float indentW = 10.f * s;
        DL()->AddRectFilled(ImVec2(cx0, y0), ImVec2(bodyX, y1), color);
        DL()->AddRectFilled(ImVec2(cx0, y0), ImVec2(cx0 + indentW, y1), Mix(color, col::WindowBg, 0.45f));
        DL()->AddRectFilled(ImVec2(bodyX, y0), ImVec2(x0 + width, y1), col::TrackBody);
        DL()->AddRectFilled(ImVec2(cx0, y1 - 1.f), ImVec2(x0 + width, y1), col::TrackSeparator);
        // Icône façon Cubase : courbe à nœuds (trois points reliés)
        {
            const ImU32 ink = IM_COL32(0x10, 0x10, 0x10, 255);
            const float cy = y0 + std::min(eh * 0.5f, 11.f * s), cx = cx0 + indentW + 12.f * s;
            if (!ui::ExternalIcon(DL(), ImVec2(cx, cy), ink, "#automation"))
            {
                const ImVec2 pts[3] = { ImVec2(cx - 6.f * s, cy + 4.f * s), ImVec2(cx, cy - 4.f * s), ImVec2(cx + 6.f * s, cy + 4.f * s) };
                DL()->AddPolyline(pts, 3, ink, 0, 1.5f * s);
                for (const ImVec2& q : pts) DL()->AddCircleFilled(q, 2.f * s, ink, 10);
            }
        }

        // Comme Cubase : [R W]  [Paramètre ........ ▼]  valeur
        const float btn = 18.f * s, gap = 4.f * s;
        const float ly = y0 + std::min(4.f * s, std::max(0.f, (eh - btn) * 0.5f));
        float x = bodyX + 6.f * s;
        const ImU32 laneBody = col::TrackBody;

        char buf[64] = {};
        GetSetEnvelopeInfo_String(env, "ACTIVE", buf, false);
        const bool active = buf[0] != '0';
        buf[0] = 0;
        GetSetEnvelopeInfo_String(env, "ARM", buf, false);
        const bool armed = buf[0] == '1';

        ui::GroupFrame(ImVec2(x - 1.f, ly - 1.f), ImVec2(x + 2.f * btn + 1.f, ly + btn + 1.f), laneBody);
        ImGui::SetCursorScreenPos(ImVec2(x, ly));
        // R = l'enveloppe est lue (ACTIVE de REAPER) ; éteint = enveloppe en bypass
        const bool actClicked = ui::FlatToggle("##r", "R", active, col::Read, ImVec2(btn, btn),
                                               active ? "Read: envelope active (click: bypass)" : "Read: envelope bypassed (click: activate)");
        if (actClicked) SetEnvFlagLater(env, "ACTIVE", !active, "rvfCubaseLayout: envelope read");
        ImGui::SetCursorScreenPos(ImVec2(x + btn, ly));
        if (ui::FlatToggle("##w", "W", armed, col::Write, ImVec2(btn, btn), "Write: arm envelope"))
            SetEnvFlagLater(env, "ARM", !armed, "rvfCubaseLayout: envelope arm");
        x += 2.f * btn + gap + 2.f * s;

        // Paramètre (menu déroulant : choisir quel paramètre cette lane affiche) + valeur
        char name[128] = {}, val[64] = {};
        GetEnvelopeName(env, name, sizeof(name));
        double v = 0.0;
        Envelope_Evaluate(env, t, 0.0, 0, &v, nullptr, nullptr, nullptr);
        Envelope_FormatValue(env, v, val, sizeof(val));
        const float right = x0 + width - 6.f * s;
        const float valueW = std::max(ImGui::CalcTextSize(val).x, 50.f * s);
        const float fieldW = std::min(150.f * s, right - x - valueW - gap);
        const float ty = std::floor(ly + (btn - fs) * 0.5f);
        if (fieldW > 40.f * s)
        {
            ImGui::SetCursorScreenPos(ImVec2(x, ly));
            if (ImGui::InvisibleButton("##param", ImVec2(fieldW, btn)))
            {
                m_paramSearch[0] = 0;
                ImGui::OpenPopup("##envparams");
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetTooltip("Choose the parameter shown in this lane");
            ui::GroupFrame(ImVec2(x - 1.f, ly - 1.f), ImVec2(x + fieldW + 1.f, ly + btn + 1.f),
                           hov ? Mix(laneBody, IM_COL32(255, 255, 255, 255), 0.08f) : laneBody);
            const float ax = x + fieldW - 8.f * s, a = 3.2f * s, cy = ly + btn * 0.5f;
            TextClipped(theme::Regular(), ImVec2(x + 5.f * s, ty), active ? col::Text : col::TextDim, name, ax - 6.f * s);
            DL()->AddTriangleFilled(ImVec2(ax - a, cy - a * 0.6f), ImVec2(ax + a, cy - a * 0.6f), ImVec2(ax, cy + a * 0.7f), col::TextDim);
            x += fieldW + gap;
        }
        if (ImGui::BeginPopup("##envparams"))
        {
            autom::ParameterMenu(r.tr, env, m_paramSearch, (int)sizeof(m_paramSearch));
            ImGui::EndPopup();
        }
        const float vw = ImGui::CalcTextSize(val).x;
        DL()->AddText(ImVec2(std::max(x, right - vw), ty), col::TextDim, val);

        // « - » en haut = masquer cette lane, « + » en bas = ajouter une lane (comme Cubase).
        // Invisibles au repos : chacun n'apparaît que quand la souris est dessus.
        auto roundButton = [&](const char* id, ImVec2 c, bool plus, const char* tip) -> bool
        {
            const float d = 12.f * s, hit = 18.f * s;
            ImGui::SetCursorScreenPos(ImVec2(c.x - hit * 0.5f, c.y - hit * 0.5f));
            const bool clicked = ImGui::InvisibleButton(id, ImVec2(hit, hit));
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            {
                ImGui::SetTooltip("%s", tip);
                DL()->AddCircleFilled(c, d * 0.5f, IM_COL32(255, 255, 255, 210), 20);
                const float a = 2.8f * s;
                DL()->AddLine(ImVec2(c.x - a, c.y), ImVec2(c.x + a, c.y), IM_COL32(0, 0, 0, 255), 1.6f * s);
                if (plus) DL()->AddLine(ImVec2(c.x, c.y - a), ImVec2(c.x, c.y + a), IM_COL32(0, 0, 0, 255), 1.6f * s);
            }
            return clicked;
        };
        {
            const float d = 12.f * s, bx = bodyX - 11.f * s;
            if (roundButton("##hidelane", ImVec2(bx, y0 + std::min(eh * 0.5f, 11.f * s)), false, "Hide automation track"))
                autom::HideLane(env);
            if (eh >= 40.f * s &&   // lane assez haute pour les deux boutons
                roundButton("##addlane", ImVec2(bx, y1 - 4.f * s - d * 0.5f), true, "Append automation track") &&
                !autom::AppendNext(r.tr))
            {
                m_paramSearch[0] = 0;
                ImGui::OpenPopup("##addparams");
            }
        }
        if (ImGui::BeginPopup("##addparams"))
        {
            autom::ParameterMenu(r.tr, nullptr, m_paramSearch, (int)sizeof(m_paramSearch));
            ImGui::EndPopup();
        }

        // Poignée de hauteur (bas de la lane), comme pour les pistes
        const float gripH = 4.f * s;
        ImGui::SetCursorScreenPos(ImVec2(cx0, y1 - gripH));
        ImGui::InvisibleButton("##envgrip", ImVec2(std::max(1.f, x0 + width - cx0), gripH));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActivated()) { m_envResize = env; m_envStartH = eh; m_envAccum = 0.f; m_envLastH = (int)eh; }
        if (ImGui::IsItemActive() && m_envResize == env && ImGui::GetIO().MouseDelta.y != 0.f)
        {
            m_envAccum += ImGui::GetIO().MouseDelta.y;
            const int nh = (int)std::clamp(m_envStartH + m_envAccum, 20.f, 1000.f);
            if (nh != m_envLastH)
            {
                m_envLastH = nh;
                deferred::Post([env, nh] {   // état de l'enveloppe réécrit : après la frame
                    if (!ValidatePtr2(nullptr, env, "TrackEnvelope*")) return;
                    autom::SetLaneHeight(env, nh);
                    TrackList_AdjustWindows(true);
                });
            }
        }
        if (ImGui::IsItemDeactivated() && m_envResize == env)
        {
            TrackList_AdjustWindows(false);
            trk::UndoPoint("rvfCubaseLayout: envelope lane height", -1);
            m_envResize = nullptr;
        }

        ImGui::PopID();
    }
}

} // namespace rvf
