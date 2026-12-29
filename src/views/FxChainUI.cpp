#include "views/FxChainUI.h"
#include "core/CrashLog.h"
#include "core/ChannelEq.h"
#include "views/TrackUtil.h"
#include "views/FxPickerView.h"
#include "core/FxSlots.h"
#include "core/InsertPresets.h"
#include "core/MsRack.h"
#include "core/DelayComp.h"
#include "core/SideChain.h"
#include "views/SideChainView.h"
#include "core/Deferred.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"

#include "imgui_internal.h"   // état du glisser-déposer (cible survolée), ImRect
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rvf {

FxChainUI::DragState FxChainUI::m_drag{};

using namespace rvf::theme;

namespace {
constexpr int kSendSlots = 8;   // emplacements de sends affichés (comme Cubase)

// Nom affiché dans un slot : sans le préfixe de type ni l'éditeur, comme Cubase
// ("VST3: Pro-Q 4 (FabFilter)" -> "Pro-Q 4"). Un FX renommé dans REAPER est gardé tel quel.
void ShortFxName(char* name)
{
    const char* colon = std::strstr(name, ": ");
    if (colon && colon - name <= 6) std::memmove(name, colon + 2, std::strlen(colon + 2) + 1);
    const size_t n = std::strlen(name);
    if (n > 2 && name[n - 1] == ')')
        if (char* open = std::strrchr(name, '('); open && open > name && open[-1] == ' ')
            open[-1] = 0;
}

// Corps de section redimensionnable ; renvoie true quand la hauteur est à sauvegarder.
template <class F> bool Body(const char* id, float* height, F&& draw)
{
    const float sc = ui::S();
    float h = *height * sc;
    ui::BeginSectionBody(id, &h);
    draw();
    const bool released = ui::EndSectionBody(&h);
    *height = h / sc;
    return released;
}

// Inserts d'une piste : slots, noms et état du side-chain, relus seulement quand le projet ou la
// chaîne changent (sinon des centaines d'appels à REAPER par tranche et par image). L'état
// bypass reste lu en direct (il change sans point d'annulation pendant l'automation).
struct InsertCache
{
    int psc = -1, count = -1, routing = -1;
    std::vector<slots::Entry> entries;
    std::vector<std::string> names;   // par indice de plugin, nom court
    std::vector<int> sc;              // état du side-chain par indice (-1 : sans entrée side-chain)
    std::vector<msrack::Info> racks;  // M/S Inserts par indice (voies Mid / Side)
    std::vector<std::string> guids;   // GUID par indice (M/S Inserts : retrouvé après la frame)
};
std::unordered_map<MediaTrack*, InsertCache> s_inserts;
std::unordered_set<std::string> s_rackFolded;   // M/S Inserts repliés (GUID), le temps de la session

// Contenu du glisser d'un plugin d'une voie de M/S Inserts
struct LanePayload { MediaTrack* tr; int lane, idx; char rack[64]; };

// Ouvre la fenêtre flottante d'un plugin (adresse simple ou de container). Après un déplacement
// (glisser entre les voies M/S...), REAPER peut croire la fenêtre déjà ouverte alors qu'elle n'existe
// plus : TrackFX_Show(..., 3) ne fait rien. On la remontre si elle existe, sinon on referme puis rouvre.
void OpenFxWindow(MediaTrack* tr, int fx)
{
    if (fx < 0) { crash::Note("fx open: no address"); return; }
    if (HWND w = TrackFX_GetFloatingWindow(tr, fx))
    {
        ShowWindow(w, SW_SHOW);
        SetForegroundWindow(w);
        return;
    }
    TrackFX_Show(tr, fx, 3);
    if (!TrackFX_GetFloatingWindow(tr, fx))
    {
        TrackFX_Show(tr, fx, 2);   // état « ouverte » oublié : fermer puis rouvrir
        TrackFX_Show(tr, fx, 3);
    }
    crash::Note("fx open: 0x%X -> %s", (unsigned)fx, TrackFX_GetFloatingWindow(tr, fx) ? "window" : "no window");
}

const InsertCache& Inserts(MediaTrack* tr)
{
    const int psc = GetProjectStateChangeCount(nullptr);
    const int count = TrackFX_GetCount(tr);
    if (s_inserts.size() > 1024) s_inserts.clear();   // pistes supprimées : on repart de zéro
    InsertCache& c = s_inserts[tr];
    const int routing = sidechain::RoutingStamp();   // envois créés par un plugin, sans point d'annulation
    if (c.psc == psc && c.count == count && c.routing == routing) return c;
    // Plugin ajouté (par nous ou par REAPER) sur une piste à side-chain : il garde la stéréo et laisse
    // les paires de side-chain tranquilles (après la frame)
    if (c.count >= 0 && count > c.count)
        deferred::Post([tr] { if (ValidatePtr2(nullptr, tr, "MediaTrack*")) sidechain::KeepPairs(tr); });
    c.psc = psc;
    c.routing = routing;
    c.count = count;
    c.entries = slots::Resolve(tr);
    c.names.assign((size_t)count, std::string());
    c.sc.assign((size_t)count, -1);
    c.racks.assign((size_t)count, msrack::Info{});
    c.guids.assign((size_t)count, std::string());
    char name[256];
    for (int fx = 0; fx < count; ++fx)
    {
        name[0] = 0;
        TrackFX_GetFXName(tr, fx, name, sizeof(name));
        ShortFxName(name);
        c.names[(size_t)fx] = name;
        c.sc[(size_t)fx] = sidechain::State(tr, fx);
        c.racks[(size_t)fx] = msrack::Read(tr, fx);
        if (c.racks[(size_t)fx].rack)
        {
            for (msrack::Lane& l : c.racks[(size_t)fx].lane)
                for (std::string& n : l.names)
                {
                    std::snprintf(name, sizeof(name), "%s", n.c_str());
                    ShortFxName(name);
                    n = name;
                }
            if (fx < (int)c.entries.size()) c.guids[(size_t)fx] = c.entries[(size_t)fx].guid;
            // Ancien nom (créé avant le renommage) : affiché sous le nouveau
            if (c.names[(size_t)fx] == "M/S Rack") c.names[(size_t)fx] = "M/S Inserts";
        }
    }
    return c;
}

// Voies d'un M/S Inserts, sous son slot : deux sous-containers l'un sous l'autre, Mid (mono) puis Side
// (stéréo). Chacun a une ligne d'en-tête (clic = sa chaîne, « + » = ajouter un plugin, clic droit =
// menu) puis une ligne par plugin, comme un slot d'insert : la voie s'agrandit à chaque ajout.
void DrawRackLanes(MediaTrack* tr, const msrack::Info& info, const std::string& rackGuid, bool rackOff)
{
    const float s = ui::S();
    const float h = (metric::RowHeight - 2.f) * s;
    const float indent = std::floor(h * 0.6f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    static const char* kTitle[2] = { "Mid", "Side" };

    // Action sur un plugin de la voie, après la frame (la chaîne est relue : les adresses ont pu changer)
    auto post = [&](int l, int i, int what) {
        deferred::Post([tr, rackGuid, l, i, what] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
            if (what == 0)   // chaîne de la voie
            {
                if (const int a = msrack::LaneAddr(tr, rackGuid, l); a >= 0) TrackFX_Show(tr, a, 3);
                return;
            }
            const int a = msrack::LaneFx(tr, rackGuid, l, i);
            if (a < 0) { crash::Note("M/S lane %d fx %d: not found", l, i); return; }
            if (what == 1) { OpenFxWindow(tr, a); return; }
            if (what == 2)
            {
                TrackFX_SetEnabled(tr, a, !TrackFX_GetEnabled(tr, a));
                trk::UndoPoint("rvfCubaseLayout: bypass FX", trk::kUndoFx);
                return;
            }
            Undo_BeginBlock2(nullptr);
            TrackFX_Delete(tr, a);
            Undo_EndBlock2(nullptr, "rvfCubaseLayout: remove plug-in from M/S Inserts", trk::kUndoFx);
        });
    };

    for (int l = 0; l < 2; ++l)
    {
        const msrack::Lane& lane = info.lane[l];
        ImGui::PushID(100 + l);

        // --- En-tête de la voie --------------------------------------------------------------------
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float x0 = start.x + indent, x1 = start.x + w;
        const float wAdd = h;
        ImGui::SetCursorScreenPos(ImVec2(x1 - wAdd, p.y));
        const bool add = ImGui::InvisibleButton("##add", ImVec2(wAdd, h));
        const bool hovAdd = ImGui::IsItemHovered();
        if (hovAdd) ui::Tooltip(l == 0 ? "Add a plug-in to the Mid chain" : "Add a plug-in to the Side chain");
        ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
        const bool clicked = ImGui::InvisibleButton("##lane", ImVec2(std::max(1.f, x1 - wAdd - x0), h));
        const bool hov = ImGui::IsItemHovered();
        if (hov)
            ui::Tooltip(l == 0 ? "Mid (L+R): the center\nClick or +: add a plug-in   Right-click: menu"
                               : "Side (L-R): the stereo sides\nClick or +: add a plug-in   Right-click: menu");
        if (ImGui::BeginPopupContextItem("lanectx"))
        {
            if (ImGui::MenuItem(l == 0 ? ICON_PLUS "  Add Plug-in to Mid..." : ICON_PLUS "  Add Plug-in to Side..."))
                fxpicker::OpenLane(tr, rackGuid, l);
            if (ImGui::MenuItem(ICON_SQUARE_PEN "  Open chain")) post(l, 0, 0);
            ImGui::EndPopup();
        }
        ImU32 bg = Lighten(col::SlotEmpty, 0.03f);
        if (hov || hovAdd) bg = Lighten(bg, 0.08f);
        dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + h), bg, 2.f * s);
        const float ty = std::floor(p.y + (h - ImGui::GetFontSize()) * 0.5f);
        dl->PushClipRect(ImVec2(x0, p.y), ImVec2(x1 - wAdd, p.y + h), true);
        dl->AddText(ImVec2(x0 + 6.f * s, ty), rackOff ? col::TextDim : col::Text, kTitle[l]);
        dl->PopClipRect();
        const ImVec2 ps = ImGui::CalcTextSize(ICON_PLUS);
        dl->AddText(ImVec2(std::floor(x1 - wAdd * 0.5f - ps.x * 0.5f), ty), hovAdd ? col::Text : col::TextDim, ICON_PLUS);
        if (add || clicked) fxpicker::OpenLane(tr, rackGuid, l);   // en-tête entier = « + »
        // Plugin d'une voie déposé sur l'en-tête : à la fin de cette voie
        ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
        ImGui::Dummy(ImVec2(std::max(1.f, x1 - x0), h));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("RVF_MSFX"))
            {
                const LanePayload d = *(const LanePayload*)pl->Data;
                if (d.tr == tr && rackGuid == d.rack)
                    deferred::Post([tr, rackGuid, d, l, n = (int)lane.names.size()] {
                        if (ValidatePtr2(nullptr, tr, "MediaTrack*")) msrack::Move(tr, rackGuid, d.lane, d.idx, l, n);
                    });
            }
            ImGui::EndDragDropTarget();
        }
        float y = p.y + h + 1.f * s;

        // --- Une ligne par plugin, comme un slot d'insert (en retrait sous l'en-tête) ----------------
        for (int i = 0; i < (int)lane.names.size(); ++i)
        {
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(ImVec2(x0 + indent, y));
            const int state = TrackFX_GetEnabled(tr, lane.fx[(size_t)i]) ? 1 : 2;
            const char* name = lane.names[(size_t)i].c_str();
            const ui::SlotHit hit = ui::InsertSlot("fx", name, state, rackOff, 0, -1, col::SlotRack);
            if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
                ImGui::SetItemTooltip("%s\nClick: open editor   Ctrl+click: bypass   Alt+click: remove\nRight-click: menu\nDrag onto another plug-in of the rack: swap   onto Mid / Side: move to the end", name);
            // Glisser-déposer entre les plugins des voies : intervertir (même voie ou Mid <-> Side)
            if (ImGui::BeginDragDropSource())
            {
                LanePayload d{ tr, l, i, {} };
                std::snprintf(d.rack, sizeof(d.rack), "%s", rackGuid.c_str());
                ImGui::SetDragDropPayload("RVF_MSFX", &d, sizeof(d));
                ImGui::TextUnformatted(name);
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("RVF_MSFX"))
                {
                    const LanePayload d = *(const LanePayload*)pl->Data;
                    if (d.tr == tr && rackGuid == d.rack && !(d.lane == l && d.idx == i))
                        deferred::Post([tr, rackGuid, d, l, i] {
                            if (ValidatePtr2(nullptr, tr, "MediaTrack*")) msrack::Swap(tr, rackGuid, d.lane, d.idx, l, i);
                        });
                }
                ImGui::EndDragDropTarget();
            }
            bool menu = hit == ui::SlotHit::Menu;
            if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) menu = true;
            switch (hit)
            {
            case ui::SlotHit::Power: post(l, i, 2); break;
            case ui::SlotHit::Name:
                if (ImGui::GetIO().KeyAlt)       post(l, i, 3);
                else if (ImGui::GetIO().KeyCtrl) post(l, i, 2);
                else                             post(l, i, 1);
                break;
            default: break;
            }
            if (menu) ImGui::OpenPopup("fxctx");
            if (ImGui::BeginPopup("fxctx"))
            {
                if (ImGui::MenuItem(ICON_SQUARE_PEN "  Open editor")) post(l, i, 1);
                if (ImGui::MenuItem(state == 1 ? ICON_POWER "  Bypass" : ICON_POWER "  Activate")) post(l, i, 2);
                ImGui::Separator();
                if (ImGui::MenuItem(ICON_TRASH_2 "  Remove")) post(l, i, 3);
                ImGui::EndPopup();
            }
            ImGui::PopID();
            y += h + 1.f * s;
        }

        // Trait de la voie, à gauche de ses plugins : le sous-container se lit comme un bloc
        if (!lane.names.empty())
            dl->AddRectFilled(ImVec2(x0 + std::floor(indent * 0.5f) - 1.f * s, p.y + h + 1.f * s),
                              ImVec2(x0 + std::floor(indent * 0.5f), y - 1.f * s), rackOff ? col::SlotOff : col::SlotRack);
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(start.x, y));
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::SetCursorScreenPos(ImVec2(start.x, y));
    }
}
} // namespace

// =============================================================================================
// Inserts
// =============================================================================================
bool FxChainUI::DrawInsertsSection(MediaTrack* tr, bool* open, float* height)
{
    const bool chainOn = GetMediaTrackInfo_Value(tr, "I_FXEN") != 0.0;
    char badge[16];
    // Le Channel EQ (ReaEQ en tête de chaîne) n'est pas un insert
    const int eqCount = ceq::Read(tr).exists ? 1 : 0;   // lecture en cache
    std::snprintf(badge, sizeof(badge), "%d", TrackFX_GetCount(tr) - eqCount);

    bool save = false;
    switch (ui::SectionHeaderPower("Inserts", open, badge, chainOn ? 1 : 0, "#insertsSec", "Right-click: save / load inserts preset"))
    {
    case 1: save = true; break;
    case 2:
        SetMediaTrackInfo_Value(tr, "I_FXEN", chainOn ? 0.0 : 1.0);
        trk::UndoPoint(chainOn ? "rvfCubaseLayout: bypass inserts" : "rvfCubaseLayout: activate inserts", trk::kUndoFx);
        break;
    case 3: OpenInsertPresetsMenu(); break;
    }
    DrawInsertPresetsMenu(tr, TrackFX_GetCount(tr) - eqCount);
    if (*open) save |= Body("inserts", height, [&] { DrawInsertSlots(tr); });
    return save;
}

// --- Presets d'inserts (clic droit sur le bouton d'activation global) ----------------------------
namespace {
char s_presetName[128] = {};
std::vector<std::string> s_presetList;   // relue à l'ouverture du menu
}

void FxChainUI::OpenInsertPresetsMenu()
{
    s_presetList = fxpresets::List();
    s_presetName[0] = 0;
    ImGui::OpenPopup("##insertPresets");
}

void FxChainUI::DrawInsertPresetsMenu(MediaTrack* tr, int insertCount)
{
    if (!ImGui::BeginPopup("##insertPresets")) return;
    const bool frozen = trk::IsFrozen(tr);
    ImGui::TextDisabled("Inserts Preset");
    ImGui::Separator();
    if (ImGui::BeginMenu(ICON_PLUS "  Save Inserts Preset...", insertCount > 0 && !frozen))
    {
        ImGui::SetNextItemWidth(220.f * ui::S());
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##presetName", "Preset name", s_presetName, sizeof(s_presetName),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
        const bool exists = std::find(s_presetList.begin(), s_presetList.end(), std::string(s_presetName)) != s_presetList.end();
        ImGui::BeginDisabled(s_presetName[0] == 0);
        if ((ImGui::Button(exists ? "Replace" : "Save") || enter) && s_presetName[0])
        {
            const std::string name = s_presetName;
            deferred::Post([tr, name] {
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                if (!fxpresets::Save(tr, name)) ShowMessageBox("Could not save the inserts preset.", "rvfCubaseLayout", 0);
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        if (exists) { ImGui::SameLine(); ImGui::TextDisabled("(already exists)"); }
        ImGui::EndMenu();
    }
    // Charger : remplacer les inserts, ou les ajouter après ceux de la piste
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool append = mode == 1;
        if (ImGui::BeginMenu(append ? ICON_PLUS "  Add Inserts Preset" : ICON_FOLDER_OPEN "  Load Inserts Preset (replace)",
                             !s_presetList.empty() && !frozen))
        {
            for (const std::string& name : s_presetList)
                if (ImGui::MenuItem(name.c_str()))
                    deferred::Post([tr, name, append] {
                        if (!ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                        if (!fxpresets::Load(tr, name, append)) ShowMessageBox("Could not load the inserts preset.", "rvfCubaseLayout", 0);
                    });
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FOLDER "  Show Presets Folder")) deferred::Post([] { fxpresets::OpenFolder(); });
    if (frozen) ImGui::TextDisabled("Channel frozen: unfreeze to load a preset");
    ImGui::EndPopup();
}

// Piste gelée : les plugins mis de côté par le gel, en filigrane (rien n'est modifiable)
static void DrawFrozenInsertSlots(MediaTrack* tr)
{
    const std::vector<std::string>& names = trk::FrozenFxNames(tr);
    const float s = ui::S();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = (metric::RowHeight - 2.f) * s;
    const int shown = std::max(16, (int)names.size());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 faint = (col::TextDim & 0x00FFFFFFu) | (0x78u << IM_COL32_A_SHIFT);
    char buf[256];
    for (int slot = 1; slot <= shown; ++slot)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(slot);
        ImGui::InvisibleButton("##frozen", ImVec2(std::max(1.f, w), h));
        if (ImGui::IsItemHovered()) ui::Tooltip("Channel frozen: unfreeze to edit the inserts");
        ImGui::PopID();
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::SlotEmpty, 2.f * s);
        if (slot <= (int)names.size())
        {
            std::snprintf(buf, sizeof(buf), "%s", names[slot - 1].c_str());
            ShortFxName(buf);
            dl->PushClipRect(p, ImVec2(p.x + w - 4.f * s, p.y + h), true);
            dl->AddText(ImVec2(p.x + h + 2.f * s, std::floor(p.y + (h - ImGui::GetFontSize()) * 0.5f)), faint, buf);
            dl->PopClipRect();
            ui::FreezeIcon(p, ImVec2(p.x + h, p.y + h), faint);
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 1.f * s));
    }
}

void FxChainUI::DrawInsertSlots(MediaTrack* tr)
{
    if (trk::IsFrozen(tr)) { DrawFrozenInsertSlots(tr); return; }
    const InsertCache& cache = Inserts(tr);
    const std::vector<slots::Entry>& entries = cache.entries;
    const int shown = slots::DisplayCount(entries);
    const bool chainOff = GetMediaTrackInfo_Value(tr, "I_FXEN") == 0.0;

    enum class Act { None, Open, Bypass, Move, Copy, Pick, Replace, Remove, SideChain };
    Act act = Act::None;
    int actFx = -1, actSlot = 0;
    MediaTrack* actSrc = nullptr;   // Copy : piste d'origine
    // Contenu du glisser : piste et plugin d'origine (une autre tranche peut le recevoir)
    struct FxPayload { MediaTrack* tr; int fx; };
    bool dragging = false;

    char name[256], id[16];
    for (int slot = 1; slot <= shown; ++slot)
    {
        ImGui::PushID(slot);
        const int fx = slots::FxAtSlot(entries, slot);
        const bool filled = fx >= 0;
        int state = 0;
        name[0] = 0;
        if (filled && fx < cache.count)
        {
            std::snprintf(name, sizeof(name), "%s", cache.names[(size_t)fx].c_str());
            state = TrackFX_GetEnabled(tr, fx) ? 1 : 2;
        }
        std::snprintf(id, sizeof(id), "s%d", slot);

        const int sc = filled && fx < cache.count ? cache.sc[(size_t)fx] : -1;
        const bool isRack = filled && fx < cache.count && cache.racks[(size_t)fx].rack;
        const bool folded = isRack && s_rackFolded.count(cache.guids[(size_t)fx]) > 0;
        // M/S Inserts : boîte façon en-tête de section (flèche, nom en gras), en vert
        const ui::SlotHit slotHit = isRack ? ui::GroupSlot(id, name, state, chainOff, !folded, col::SlotRack)
                                           : ui::InsertSlot(id, name, state, chainOff, slot, sc);
        switch (slotHit)
        {
        case ui::SlotHit::SideChain: act = Act::SideChain; actFx = fx; break;
        case ui::SlotHit::Power: act = Act::Bypass; actFx = fx; break;
        case ui::SlotHit::Edit:  act = Act::Open;   actFx = fx; break;
        case ui::SlotHit::Name:  // clic sur le nom = interface du plugin ; slot vide = choisir un plugin
            // Alt+clic = supprimer, Ctrl+clic = désactiver / réactiver
            if (filled && ImGui::GetIO().KeyAlt)       { act = Act::Remove; actFx = fx; }
            else if (filled && ImGui::GetIO().KeyCtrl) { act = Act::Bypass; actFx = fx; }
            else if (isRack)   // M/S Inserts : replier / déplier ses voies (la fenêtre du container ne sert à rien)
            {
                const std::string& g = cache.guids[(size_t)fx];
                if (!s_rackFolded.erase(g)) s_rackFolded.insert(g);
            }
            else if (filled) { act = Act::Open; actFx = fx; }
            else             { act = Act::Pick; actSlot = slot; }
            break;
        case ui::SlotHit::Menu:  ImGui::OpenPopup("ctx"); break;
        default: break;
        }
        const ImRect slotRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());   // zone du nom
        // Plugin coupé par Constrain Delay Compensation : trait orange sous le nom
        double cdcMs = 0.0;
        const bool constrained = filled && dcomp::IsConstrained(tr, fx, &cdcMs);
        if (constrained)
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(slotRect.Min.x, slotRect.Max.y - 2.f * ui::S()), slotRect.Max, IM_COL32(0xF0, 0x8A, 0x24, 255));
        char lat[96] = "";
        if (filled && ImGui::IsItemHovered())
            if (const double ms = constrained ? cdcMs : dcomp::LatencyMs(tr, fx); ms > 0.0)
                std::snprintf(lat, sizeof(lat), constrained ? "\nLatency %.0f ms - bypassed by Constrain Delay Compensation" : "\nLatency %.1f ms", ms);
        if (isRack && ImGui::IsItemHovered() && !ImGui::IsItemActive())
            ImGui::SetItemTooltip("M/S Inserts: Mid / Side processing\nClick: fold / unfold   Ctrl+click: bypass   Alt+click: remove\nDrag: move   Ctrl+drag: copy");
        else if (filled && ImGui::IsItemHovered() && !ImGui::IsItemActive())
            ImGui::SetItemTooltip("%s%s\nClick: open editor   Ctrl+click: bypass   Alt+click: remove\nRight-click: replace, remove...\nDrag: move   Ctrl+drag: copy   Drag to another track: copy\n(drop outside the slots to remove)", name, lat);

        // Glisser-déposer : vers un slot libre = déplacer, occupé = échanger, ailleurs = retirer
        if (filled && ImGui::BeginDragDropSource())
        {
            if (!m_drag.active) s_dropped = false;   // nouveau glisser
            const FxPayload pl{ tr, fx };
            ImGui::SetDragDropPayload("RVF_FX", &pl, sizeof(pl));
            m_drag.active    = true;
            m_drag.guid      = entries[fx].guid;
            m_drag.track     = tr;
            m_drag.lastFrame = ImGui::GetFrameCount();
            m_drag.homeMin   = slotRect.Min;
            m_drag.homeMax   = slotRect.Max;
            m_drag.ctx       = ImGui::GetCurrentContext();
            dragging = true;

            ImGui::TextUnformatted(name);
            if (ImGui::GetIO().KeyCtrl) ImGui::TextDisabled(ICON_PLUS " Copy");
            const bool overTarget = ImGui::GetCurrentContext()->DragDropAcceptIdPrev != 0 ||
                                    slotRect.Contains(ImGui::GetMousePos());
            if (!overTarget)
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(col::Arm), ICON_TRASH_2 " Release to remove the insert");
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("RVF_FX"))
            {
                // Comme REAPER : même piste = déplacer (Ctrl = copier), autre piste = copier
                const FxPayload pl = *(const FxPayload*)p->Data;
                m_drag.dropped = true;
                s_dropped = true;
                if (pl.tr == tr && !ImGui::GetIO().KeyCtrl) { act = Act::Move; actFx = pl.fx; actSlot = slot; }
                else { act = Act::Copy; actSrc = pl.tr; actFx = pl.fx; actSlot = slot; }
            }
            ImGui::EndDragDropTarget();
        }

        // Slot libre, clic droit : ajouter un plugin ou un M/S Inserts
        if (!filled && ImGui::BeginPopupContextItem("ctxe"))
        {
            if (ImGui::MenuItem(ICON_PLUS "  Add Plug-in...")) { act = Act::Pick; actSlot = slot; }
            if (ImGui::MenuItem(ICON_PLUS "  Add M/S Inserts (Mid / Side processing)"))
                deferred::Post([tr, slot] { if (ValidatePtr2(nullptr, tr, "MediaTrack*")) msrack::Insert(tr, slot); });
            ImGui::EndPopup();
        }

        // Clic droit ou bouton menu
        if (filled && ImGui::BeginPopupContextItem("ctx"))
        {
            if (ImGui::MenuItem(ICON_SQUARE_PEN "  Open editor")) { act = Act::Open; actFx = fx; }
            if (ImGui::MenuItem(state == 1 ? ICON_POWER "  Bypass" : ICON_POWER "  Activate")) { act = Act::Bypass; actFx = fx; }
            if (sc >= 0 && ImGui::MenuItem(ICON_LOG_IN "  Side-Chain Routing...")) { act = Act::SideChain; actFx = fx; }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_REFRESH_CW "  Replace...")) { act = Act::Replace; actFx = fx; actSlot = slot; }
            if (ImGui::MenuItem(ICON_TRASH_2 "  Remove"))       { act = Act::Remove; actFx = fx; }
            ImGui::EndPopup();
        }

        // M/S Inserts : ses voies Mid / Side, sous le slot
        if (isRack && !folded)
            DrawRackLanes(tr, cache.racks[(size_t)fx], cache.guids[(size_t)fx], chainOff || state != 1);
        ImGui::PopID();
    }

    // Fin d'un glisser non déposé sur un slot : on retire l'insert (sauf retour au point de départ)
    // Tranche d'origine seulement, dans sa fenêtre (la même piste peut être affichée dans une autre)
    if (m_drag.active && m_drag.track == tr && m_drag.ctx == ImGui::GetCurrentContext() && !dragging)
    {
        const bool endedNow = m_drag.lastFrame == ImGui::GetFrameCount() - 1 &&
                              !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool backHome = ImRect(m_drag.homeMin, m_drag.homeMax).Contains(ImGui::GetMousePos());
        if (endedNow && !backHome && act == Act::None)
        {
            // Retirer seulement si aucun slot (de n'importe quelle tranche) n'a reçu le dépôt :
            // vérifié après la frame, quand toutes les tranches sont passées
            const std::string guid = m_drag.guid;
            deferred::Post([tr, guid] {
                if (s_dropped || !ValidatePtr2(nullptr, tr, "MediaTrack*")) return;
                const std::vector<slots::Entry> cur = slots::Resolve(tr);
                for (int i = 0; i < (int)cur.size(); ++i)
                    if (cur[i].guid == guid) { slots::Remove(tr, i); break; }
            });
        }
        m_drag = DragState{};
    }

    switch (act)
    {
    case Act::Open:   OpenFxWindow(tr, actFx); break;   // fenêtre flottante
    case Act::Bypass:   // après la frame : on ne modifie pas le projet pendant le dessin
        deferred::Post([tr, fx = actFx] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*") || fx < 0 || fx >= TrackFX_GetCount(tr)) return;
            TrackFX_SetEnabled(tr, fx, !TrackFX_GetEnabled(tr, fx));
            trk::UndoPoint("rvfCubaseLayout: bypass FX", trk::kUndoFx);
        });
        break;
    case Act::Move:   // après la frame, comme la copie
        deferred::Post([tr, fx = actFx, slot = actSlot] {
            if (ValidatePtr2(nullptr, tr, "MediaTrack*")) slots::MoveToSlot(tr, fx, slot);
        });
        break;
    case Act::Copy:   // après la frame : la chaîne d'une autre piste change
        deferred::Post([src = actSrc, fx = actFx, tr, slot = actSlot] {
            if (ValidatePtr2(nullptr, src, "MediaTrack*") && ValidatePtr2(nullptr, tr, "MediaTrack*")) slots::CopyToSlot(src, fx, tr, slot);
        });
        break;
    case Act::Remove:   // après la frame : les tranches dessinées ensuite verraient des indices décalés
        deferred::Post([tr, fx = actFx] {
            if (ValidatePtr2(nullptr, tr, "MediaTrack*") && fx >= 0 && fx < TrackFX_GetCount(tr)) slots::Remove(tr, fx);
        });
        break;
    case Act::SideChain: sidechainview::Open(tr, actFx); break;
    case Act::Pick:
    case Act::Replace:
        // Fenêtre flottante, au-dessus de tout REAPER (une popup ImGui resterait dans le docker)
        fxpicker::Open(tr, actSlot, act == Act::Replace ? actFx : -1);
        break;
    case Act::None: break;
    }
}

// =============================================================================================
// Sends
// =============================================================================================
bool FxChainUI::DrawSendsSection(MediaTrack* tr, bool* open, float* height)
{
    const int globalOn = trk::SendsGlobalState(tr);
    char badge[16];
    std::snprintf(badge, sizeof(badge), "%d", GetTrackNumSends(tr, 0));

    bool save = false;
    switch (ui::SectionHeaderPower("Sends", open, badge, globalOn, "#sendsSec"))
    {
    case 1: save = true; break;
    case 2: trk::ToggleSendsGlobal(tr); break;
    }
    if (*open) save |= Body("sends", height, [&] { DrawSendSlots(tr); });
    return save;
}

void FxChainUI::DrawSendSlots(MediaTrack* tr)
{
    const int n = GetTrackNumSends(tr, 0);
    const float reset = trk::DbToPos(0.f);
    int removeIdx = -1;

    char name[256], val[32], id[16];
    for (int i = 0; i < n; ++i)
    {
        ImGui::PushID(i);
        GetTrackSendName(tr, i, name, sizeof(name));
        const bool muted = GetTrackSendInfo_Value(tr, 0, i, "B_MUTE") != 0.0;
        const double vol = GetTrackSendInfo_Value(tr, 0, i, "D_VOL");
        float pos = trk::VolToPos(vol);
        trk::FormatDb(vol, val, sizeof(val), false);
        std::snprintf(id, sizeof(id), "snd%d", i);

        bool changed = false;
        const int sendMode = (int)GetTrackSendInfo_Value(tr, 0, i, "I_SENDMODE");   // 0 post-fader, 1 pré-FX, 3 pré-fader (post-FX)
        const ui::SlotHit hit = ui::SendSlot(id, name, !muted, &pos, reset, val, &changed, sendMode);
        if (hit == ui::SlotHit::Power)
        {
            SetTrackSendInfo_Value(tr, 0, i, "B_MUTE", muted ? 0.0 : 1.0);
            trk::UndoPoint("rvfCubaseLayout: toggle send");
        }
        else if (hit == ui::SlotHit::Menu) { m_openSendMenu = true; m_sendMenuTrack = tr; m_sendReplace = i; }
        else if (hit == ui::SlotHit::Context) ImGui::OpenPopup("ctx");
        else if (hit == ui::SlotHit::Pre)
        {
            // Bouton Pre : post-fader <-> pré-fader (le pré-FX revient en post-fader)
            SetTrackSendInfo_Value(tr, 0, i, "I_SENDMODE", sendMode == 0 ? 3.0 : 0.0);
            trk::UndoPoint("rvfCubaseLayout: send pre / post-fader");
        }
        if (changed) SetTrackSendInfo_Value(tr, 0, i, "D_VOL", trk::PosToVol(pos));
        if (ImGui::IsItemDeactivatedAfterEdit()) trk::UndoPoint("rvfCubaseLayout: send level");

        if (ImGui::BeginPopup("ctx"))
        {
            const int mode = (int)GetTrackSendInfo_Value(tr, 0, i, "I_SENDMODE");   // 0 post-fader, 1 pré-FX, 3 post-FX
            struct { const char* label; int v; } modes[] = {
                { "Post-fader", 0 }, { "Pre-fader (post-FX)", 3 }, { "Pre-FX", 1 } };
            for (auto& m : modes)
                if (ImGui::MenuItem(m.label, nullptr, mode == m.v))
                {
                    SetTrackSendInfo_Value(tr, 0, i, "I_SENDMODE", m.v);
                    trk::UndoPoint("rvfCubaseLayout: send mode");
                }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_TRASH_2 "  Remove send")) removeIdx = i;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    // Emplacements libres : clic = choisir la piste de destination
    const int empty = std::max(1, kSendSlots - n);
    for (int e = 0; e < empty; ++e)
    {
        char eid[16];
        std::snprintf(eid, sizeof(eid), "##empty%d", e);
        if (ui::EmptySendSlot(eid)) { m_openSendMenu = true; m_sendMenuTrack = tr; m_sendReplace = -1; }
    }

    if (removeIdx >= 0)   // après la frame : les sends des autres tranches restent cohérents
        deferred::Post([tr, removeIdx] {
            if (!ValidatePtr2(nullptr, tr, "MediaTrack*") || removeIdx >= GetTrackNumSends(tr, 0)) return;
            RemoveTrackSend(tr, 0, removeIdx);
            trk::UndoPoint("rvfCubaseLayout: remove send");
        });
}

void FxChainUI::DrawSendTargetMenu(MediaTrack* tr)
{
    if (m_openSendMenu) { ImGui::OpenPopup("##sendtarget"); m_openSendMenu = false; }
    if (!ImGui::BeginPopup("##sendtarget")) return;
    if (m_sendMenuTrack != tr) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }

    ImGui::TextDisabled(m_sendReplace >= 0 ? ICON_SEND "  Change destination..." : ICON_SEND "  Send to...");
    ImGui::Separator();
    const int count = CountTracks(nullptr);
    char name[256], label[300];
    for (int t = 0; t < count; ++t)
    {
        MediaTrack* dest = GetTrack(nullptr, t);
        if (dest == tr) continue;
        GetTrackName(dest, name, sizeof(name));
        std::snprintf(label, sizeof(label), "%d  %s##t%d", t + 1, name, t);
        // Petite pastille de la couleur de la piste
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float sz = ImGui::GetFontSize() * 0.6f;
        ImGui::Dummy(ImVec2(sz, ImGui::GetFontSize()));
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + sz * 0.4f), ImVec2(p.x + sz, p.y + sz * 1.4f),
                                                  trk::Color(dest), 2.f);
        ImGui::SameLine();
        if (ImGui::MenuItem(label))
            deferred::Post([tr, dest, replace = m_sendReplace] {   // après la frame : la liste des sends change
                if (!ValidatePtr2(nullptr, tr, "MediaTrack*") || !ValidatePtr2(nullptr, dest, "MediaTrack*")) return;
                if (replace >= 0 && replace < GetTrackNumSends(tr, 0))
                {
                    // Nouvelle destination : REAPER ne change pas la piste d'un send ; on en crée un autre
                    // avec les mêmes réglages, puis on retire l'ancien (il passe en fin de liste)
                    const int old = replace;
                    const int ni = CreateTrackSend(tr, dest);
                    if (ni >= 0)
                    {
                        static const char* keys[] = { "D_VOL", "D_PAN", "B_MUTE", "B_PHASE", "B_MONO", "I_SENDMODE",
                                                      "I_SRCCHAN", "I_DSTCHAN", "I_MIDIFLAGS", "D_PANLAW", "I_AUTOMODE" };
                        for (const char* k : keys) SetTrackSendInfo_Value(tr, 0, ni, k, GetTrackSendInfo_Value(tr, 0, old, k));
                        RemoveTrackSend(tr, 0, old);
                        trk::UndoPoint("rvfCubaseLayout: change send destination");
                    }
                }
                else
                {
                    CreateTrackSend(tr, dest);
                    trk::UndoPoint("rvfCubaseLayout: create send");
                }
            });
    }
    ImGui::EndPopup();
}

// =============================================================================================
// Sélecteur de plugins
// =============================================================================================
void FxChainUI::DrawPopups(MediaTrack* tr)
{
    DrawSendTargetMenu(tr);
}


} // namespace rvf
