#pragma once
// Inserts (slots virtuels) et sends d'une piste, façon Cubase.
// Utilisé par le Channel ; réutilisable ailleurs (Inspector, MixConsole...).
#include "core/ReaperApi.h"
#include "imgui.h"

#include <string>
#include <vector>

namespace rvf {

class FxChainUI
{
public:
    // Section Inserts complète (en-tête avec bouton global + slots). open : état replié.
    // height : hauteur du corps en pixels (0 = auto). Renvoie true si l'état est à sauvegarder.
    bool DrawInsertsSection(MediaTrack* tr, bool* open, float* height);
    bool DrawSendsSection(MediaTrack* tr, bool* open, float* height);

    // Popups (sélecteur de plugins, destinations de send) : à appeler une fois par frame.
    void DrawPopups(MediaTrack* tr);

private:
    void DrawInsertSlots(MediaTrack* tr);
    void DrawSendSlots(MediaTrack* tr);
    void DrawSendTargetMenu(MediaTrack* tr);
    // Presets d'inserts : menu du clic droit sur le bouton d'activation global des Inserts
    void OpenInsertPresetsMenu();
    void DrawInsertPresetsMenu(MediaTrack* tr, int insertCount);

    // Glisser d'un insert (relâché hors d'un slot = retiré, comme Cubase). Partagé par toutes les
    // tranches (Channel, MixConsole) : on peut déposer sur une autre piste.
    struct DragState
    {
        bool        active = false, dropped = false;
        std::string guid;
        MediaTrack* track = nullptr;
        int         lastFrame = 0;
        ImVec2      homeMin, homeMax;   // slot d'origine : y relâcher = annuler
        ImGuiContext* ctx = nullptr;    // fenêtre où le glisser a commencé (Channel, MixConsole...)
    };
    static DragState m_drag;   // défini dans FxChainUI.cpp (clang refuse « static inline » ici)
    // Un slot a reçu le dépôt. Lu APRÈS la frame : la tranche de destination peut être dessinée
    // après celle d'origine (piste à droite), qui croyait sinon à un « relâché hors des slots »
    static inline bool s_dropped = false;


    bool        m_openSendMenu = false;
    MediaTrack* m_sendMenuTrack = nullptr;
    int         m_sendReplace = -1;   // send dont on change la destination (-1 : nouveau send)
};

} // namespace rvf
