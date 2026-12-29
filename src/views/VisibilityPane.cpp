#include "views/VisibilityPane.h"
#include "core/ExtData.h"
#include "views/TrackUtil.h"
#include "core/Deferred.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace rvf {

using namespace rvf::theme;

namespace {
constexpr int kScrollSelectedIntoView = 40913;   // Track: Vertical scroll selected tracks into view

struct Row
{
    MediaTrack* tr;
    int  index, depth;
    bool folder;
    int  last;          // dossier : index de sa dernière piste
    bool lastChild;     // dernière piste de son dossier (trait vertical qui s'arrête)
};

bool ShownIn(MediaTrack* tr, bool mixer) { return GetMediaTrackInfo_Value(tr, mixer ? "B_SHOWINMIXER" : "B_SHOWINTCP") != 0.0; }
bool Shown(MediaTrack* tr) { return ShownIn(tr, false); }

// Masquée parce que dans un dossier replié (voir ArrangeView::SyncFolderVisibility) : visible pour
// l'utilisateur, mais on ne la touche pas d'ici
bool HiddenByFold(MediaTrack* tr)
{
    return ext::Flag(tr, "P_EXT:rvf_foldhid");
}

void Check(ImDrawList* dl, ImVec2 c, float s, ImU32 color)
{
    const ImVec2 pts[3] = { ImVec2(c.x - 4.f * s, c.y), ImVec2(c.x - 1.f * s, c.y + 3.5f * s), ImVec2(c.x + 4.5f * s, c.y - 4.f * s) };
    dl->AddPolyline(pts, 3, color, 0, 1.8f * s);
}
} // namespace

void VisibilityPane::Draw()
{
    const float s = ui::S();
    const int n = CountTracks(nullptr);

    // Toutes les pistes, avec profondeur et fin de dossier
    std::vector<Row> all;
    all.reserve((size_t)n);
    {
        std::vector<int> open;   // index (dans all) des dossiers ouverts
        for (int i = 0; i < n; ++i)
        {
            MediaTrack* tr = GetTrack(nullptr, i);
            const int fd = (int)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH");
            all.push_back({ tr, i, (int)open.size(), fd == 1, i, false });
            if (fd == 1) open.push_back((int)all.size() - 1);
            else if (fd < 0)
            {
                all.back().lastChild = true;
                for (int k = 0; k < -fd && !open.empty(); ++k) { all[(size_t)open.back()].last = i; open.pop_back(); }
            }
        }
        for (int o : open) all[(size_t)o].last = n - 1;
    }
    // Lignes affichées : on saute le contenu des dossiers repliés dans cet arbre
    std::vector<const Row*> rows;
    for (int i = 0; i < n; ++i)
    {
        rows.push_back(&all[(size_t)i]);
        if (all[(size_t)i].folder && m_collapsed.count(all[(size_t)i].tr)) i = all[(size_t)i].last;
    }

    const float rowH = 20.f * s, indent = 14.f * s;
    const bool zones = m_mode == Mode::Zones, mixer = m_mode == Mode::Mixer;
    const float checkX = 10.f * s, barX = (zones ? 44.f : 24.f) * s, treeX = barX + 10.f * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x;
    ImGuiListClipper clip;
    clip.Begin((int)rows.size(), rowH);
    while (clip.Step())
        for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k)
        {
            const Row& r = *rows[(size_t)k];
            MediaTrack* tr = r.tr;
            ImGui::PushID(tr);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float cy = p.y + rowH * 0.5f;
            const bool sel = IsTrackSelected(tr);
            // Liste de pistes : une piste cachée par son dossier replié reste « visible »
            const bool byFold = !mixer && !zones && !Shown(tr) && HiddenByFold(tr);
            const bool visible = zones ? ShownIn(tr, true) : (ShownIn(tr, mixer) || byFold);
            const ImU32 ink = sel ? col::TextDark : col::Text;

            if (sel) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), col::TrackSelected);

            if (zones)
            {
                // Trois pastilles : zone gauche / centre / droite de la MixConsole (un dossier entraîne son contenu)
                const int zone = trk::MixZone(tr);
                static const char* kTips[3] = { "Left zone (pinned)", "Center zone (scrolls)", "Right zone (pinned)" };
                for (int z = 0; z < 3; ++z)
                {
                    const float zx = p.x + (8.f + z * 12.f) * s;
                    ImGui::SetCursorScreenPos(ImVec2(zx - 6.f * s, p.y));
                    ImGui::PushID(z);
                    ImGui::InvisibleButton("##zone", ImVec2(12.f * s, rowH));
                    const bool hov = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked() && z != zone)
                    {
                        const int first = r.index, last = r.folder ? r.last : r.index;
                        deferred::Post([first, last, z] {
                            for (int i = first; i <= last && i < CountTracks(nullptr); ++i) trk::SetMixZone(GetTrack(nullptr, i), z);
                            trk::UndoPoint("rvfCubaseLayout: mixer zone");
                        });
                    }
                    if (hov) ui::Tooltip("%s", kTips[z]);
                    ImGui::PopID();
                    const bool on = z == zone;
                    dl->AddCircleFilled(ImVec2(zx + 0.5f, cy), (on ? 3.2f : 2.f) * s,
                                        on ? ink : (hov ? col::Text : (sel ? IM_COL32(60, 60, 60, 160) : col::TextDim)));
                }
            }
            else
            {
                // Coche : afficher / masquer (un dossier entraîne tout son contenu)
                ImGui::SetCursorScreenPos(p);
                ImGui::InvisibleButton("##vis", ImVec2(barX - 2.f * s, rowH));
                const bool hovCheck = ImGui::IsItemHovered();
                if (ImGui::IsItemClicked() && !byFold)
                {
                    const bool show = !visible;
                    const int first = r.index, last = r.folder ? r.last : r.index;
                    deferred::Post([first, last, show, mixer] {
                        for (int i = first; i <= last && i < CountTracks(nullptr); ++i)
                        {
                            MediaTrack* t = GetTrack(nullptr, i);
                            if (mixer) { SetMediaTrackInfo_Value(t, "B_SHOWINMIXER", show ? 1.0 : 0.0); continue; }
                            if (show && HiddenByFold(t)) continue;   // reste masquée par son dossier replié
                            SetMediaTrackInfo_Value(t, "B_SHOWINTCP", show ? 1.0 : 0.0);
                        }
                        TrackList_AdjustWindows(false);
                        UpdateArrange();
                        trk::UndoPoint(show ? "rvfCubaseLayout: show tracks" : "rvfCubaseLayout: hide tracks");
                    });
                }
                if (hovCheck)
                {
                    dl->AddRectFilled(ImVec2(p.x + 2.f * s, p.y + 2.f * s), ImVec2(p.x + barX - 4.f * s, p.y + rowH - 2.f * s),
                                      IM_COL32(255, 255, 255, 30), 2.f * s);
                    ui::Tooltip(byFold ? "Inside a collapsed folder"
                                      : visible ? (mixer ? "Hide in MixConsole" : "Hide in track list")
                                                : (mixer ? "Show in MixConsole" : "Show in track list"));
                }
                if (visible) Check(dl, ImVec2(p.x + checkX, cy), s, byFold ? col::TextDim : ink);
            }

            // Barre de couleur
            dl->AddRectFilled(ImVec2(p.x + barX, p.y), ImVec2(p.x + barX + 4.f * s, p.y + rowH), trk::Color(tr));

            // Traits de hiérarchie : un par niveau ; le dernier enfant d'un dossier arrête le trait
            const ImU32 line = sel ? IM_COL32(40, 40, 40, 200) : col::TextDim;
            for (int d = 0; d < r.depth; ++d)
            {
                const float lx = std::floor(p.x + treeX + d * indent + 5.f * s) + 0.5f;
                const bool own = d == r.depth - 1;
                dl->AddRectFilled(ImVec2(lx - 0.5f, p.y), ImVec2(lx + 0.5f, own && r.lastChild ? cy : p.y + rowH), line);
            }

            // Triangle des dossiers (replier / déplier dans cet arbre)
            float tx = p.x + treeX + r.depth * indent;
            if (r.folder)
            {
                const bool closed = m_collapsed.count(tr) != 0;
                ImGui::SetCursorScreenPos(ImVec2(tx - 2.f * s, p.y));
                if (ImGui::InvisibleButton("##tri", ImVec2(14.f * s, rowH)))
                {
                    if (closed) m_collapsed.erase(tr); else m_collapsed.insert(tr);
                }
                const float a = 5.f * s, c = tx + 5.f * s;
                if (closed) dl->AddTriangleFilled(ImVec2(c - a * 0.5f, cy - a), ImVec2(c - a * 0.5f, cy + a), ImVec2(c + a * 0.7f, cy), ink);
                else        dl->AddTriangleFilled(ImVec2(c - a, cy - a * 0.6f), ImVec2(c + a, cy - a * 0.6f), ImVec2(c, cy + a * 0.7f), ink);
                tx += 16.f * s;
            }

            // Nom : clic = sélection (Ctrl = ajouter / retirer) puis défilement jusqu'à la piste
            char name[256] = {}, num[16];
            GetTrackName(tr, name, sizeof(name));
            std::snprintf(num, sizeof(num), "%02d", r.index + 1);
            ImGui::SetCursorScreenPos(ImVec2(tx, p.y));
            ImGui::InvisibleButton("##name", ImVec2(std::max(1.f, p.x + w - tx), rowH));
            if (ImGui::IsItemClicked())
            {
                const bool ctrl = ImGui::GetIO().KeyCtrl;
                deferred::Post([tr, ctrl] {
                    if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                    if (ctrl) SetTrackSelected(tr, !IsTrackSelected(tr)); else SetOnlyTrackSelected(tr);
                    if (Shown(tr)) Main_OnCommand(kScrollSelectedIntoView, 0);
                    UpdateArrange();
                });
            }
            if (ImGui::IsItemHovered() && !sel)
                dl->AddRectFilled(ImVec2(tx - 2.f * s, p.y + 1.f * s), ImVec2(p.x + w, p.y + rowH - 1.f * s), IM_COL32(255, 255, 255, 18));
            const float fs = ImGui::GetFontSize();
            const ImU32 nameC = visible ? ink : (sel ? col::TextDark : col::TextDim);
            const ImU32 numC  = sel ? col::TextDark : col::TextDim;
            if (m_mode == Mode::TrackList)
            {
                // Numéro de piste (gras, plus discret) puis nom
                const ImVec4 clipR(tx, p.y, p.x + w - 4.f * s, p.y + rowH);
                dl->AddText(theme::Bold(), fs, ImVec2(tx, std::floor(cy - fs * 0.5f)), numC, num, nullptr, 0.f, &clipR);
                ImGui::PushFont(theme::Bold());
                const float numW = ImGui::CalcTextSize(num).x + 6.f * s;
                ImGui::PopFont();
                dl->AddText(theme::Regular(), fs, ImVec2(tx + numW, std::floor(cy - fs * 0.5f)), nameC, name, nullptr, 0.f, &clipR);
            }
            else
            {
                // MixConsole, comme Cubase : nom à gauche ; à droite l'icône du type de piste et le numéro
                char nb[16];
                std::snprintf(nb, sizeof(nb), "%d", r.index + 1);
                const float numW = std::max(ImGui::CalcTextSize("000").x, ImGui::CalcTextSize(nb).x);
                const float numX = p.x + w - 6.f * s - numW;
                const float iconC = numX - 15.f * s;
                // Icône à +50 % (comme la liste des pistes), réduite si la ligne est trop basse
                const float iconScale = std::clamp((rowH - 4.f * s) / (15.f * s), 0.9f, 1.35f);
                dl->AddText(ImVec2(numX + numW - ImGui::CalcTextSize(nb).x, std::floor(cy - fs * 0.5f)), numC, nb);
                const char* icon = trk::TypeIcon(tr, r.folder, (int)GetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT"));
                if (!ui::ExternalIcon(dl, ImVec2(iconC, cy), nameC, icon, iconScale))
                {
                    const char* fb = trk::FallbackIcon(icon);
                    const ImVec2 ts = ImGui::CalcTextSize(fb);
                    dl->AddText(ImVec2(std::floor(iconC - ts.x * 0.5f), std::floor(cy - ts.y * 0.5f)), nameC, fb);
                }
                const ImVec4 clipR(tx, p.y, iconC - 14.f * s, p.y + rowH);
                dl->AddText(theme::Regular(), fs, ImVec2(tx, std::floor(cy - fs * 0.5f)), nameC, name, nullptr, 0.f, &clipR);
            }

            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
            ImGui::Dummy(ImVec2(w, 0.f));
            ImGui::PopID();
        }
    clip.End();

    // Clic droit sur le fond : tout afficher
    if (ImGui::BeginPopupContextWindow("##vismenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (!zones && ImGui::MenuItem("Show all tracks"))
            deferred::Post([mixer] {
                for (int i = 0, c = CountTracks(nullptr); i < c; ++i)
                {
                    MediaTrack* t = GetTrack(nullptr, i);
                    if (mixer) SetMediaTrackInfo_Value(t, "B_SHOWINMIXER", 1.0);
                    else if (!HiddenByFold(t)) SetMediaTrackInfo_Value(t, "B_SHOWINTCP", 1.0);
                }
                TrackList_AdjustWindows(false);
                trk::UndoPoint("rvfCubaseLayout: show all tracks");
            });
        if (zones && ImGui::MenuItem("All tracks to center zone"))
            deferred::Post([] {
                for (int i = 0, c = CountTracks(nullptr); i < c; ++i) trk::SetMixZone(GetTrack(nullptr, i), 1);
                trk::UndoPoint("rvfCubaseLayout: mixer zones");
            });
        if (ImGui::MenuItem("Expand all"))   m_collapsed.clear();
        if (ImGui::MenuItem("Collapse all"))
            for (const Row& r : all) if (r.folder) m_collapsed.insert(r.tr);
        ImGui::EndPopup();
    }
    if (n == 0) ui::HintText("No tracks");
}

} // namespace rvf
