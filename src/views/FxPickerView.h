#pragma once
// Sélecteur de plugins (ajouter / remplacer un insert) dans sa propre petite fenêtre flottante,
// au-dessus de tout REAPER : une popup ImGui serait coupée aux bords du docker. Échap, la croix
// ou un clic ailleurs la ferment sans rien faire.
#include "platform/DockWindow.h"
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf {

namespace fxpicker {
// Ouvre (ou rouvre) le sélecteur pour le slot donné ; replaceFx >= 0 : remplacer ce plugin
void Open(MediaTrack* tr, int slot, int replaceFx);
// Ouvre le sélecteur pour ajouter un plugin à une voie d'un M/S Inserts (0 = Mid, 1 = Side)
void OpenLane(MediaTrack* tr, const std::string& rackGuid, int lane);
void Shutdown();   // à la fermeture de l'extension
}

class FxPickerView : public View
{
public:
    const char* Title() const override { return "rvf Plug-ins"; }
    const char* Ident() const override { return "rvfStudio_FxPicker"; }
    float Padding() const override { return 8.f; }
    bool  IsFloatingPopup() const override { return true; }
    bool  PopupRect(RECT* out) const override { *out = m_rect; return true; }
    bool  WantsAllKeys() const override { return true; }   // Échap, flèches, Entrée : pour nous
    void  Draw(float scale) override;

    FxPickerView();   // filtres relus (ExtState persistant, pour toute la session REAPER et les suivantes)
    void Setup(MediaTrack* tr, int slot, int replaceFx, RECT rect, const std::string& rackGuid = {}, int lane = -1);

private:
    MediaTrack* m_track = nullptr;
    int  m_slot = 0, m_replaceFx = -1, m_selected = 0;
    std::string m_rackGuid;   // ajout dans une voie d'un M/S Inserts (m_lane : 0 = Mid, 1 = Side)
    int  m_lane = -1;
    bool m_focus = false;
    RECT m_rect{};
    char m_filter[128] = {};
    // filtres (allumé = affiché) : format VST3 / CLAP / JS, nature Effects / Instruments, type
    bool m_format[4] = { true, true, true, true };   // VST3, CLAP, JS, VST (VST2 sans autre version)
    bool m_kind[2] = { true, true };
    int  m_category = -1;
    void SaveFilters() const;
    std::string      m_cacheKey;
    std::vector<int> m_results;   // indices dans slots::Installed()
    // Section rvf : nos plugins parmi les résultats, par type (filtres et recherche compris)
};

} // namespace rvf
