#pragma once
// Fenêtre « Audio Connections » façon Cubase (F4) : bus d'entrée et de sortie nommés sur les ports
// de la carte son (préamplis, consoles, matériel analogique...). Les noms s'affichent dans nos
// fenêtres (Input / Output de l'Inspector et de la MixConsole). Données : core/AudioIO.
// External Effects : appareils analogiques (envoi / retour, délai, gains), insérés avec ReaInsert.
#include "platform/DockWindow.h"

#include <string>
#include <vector>

namespace rvf {

class AudioConnectionsView : public View
{
public:
    const char* Title() const override { return "Audio Connections"; }
    const char* Ident() const override { return "rvfStudio_AudioConnections"; }
    int         PreferredDockSide() const override { return 4; }   // flottante au premier lancement
    void        OnOpen() override;
    bool        RestoreAtStartup() const override { return false; }   // jamais rouverte au démarrage
    void        Draw(float scale) override;

private:
    void DrawBuses(int dir);
    void DrawEffects();
    void Load();

    int  m_tab = 0;                  // Inputs, Outputs, External Effects
    bool m_loaded = false;
    bool m_sized = false;
    int  m_sel[3] = { -1, -1, -1 };  // ligne sélectionnée : entrées, sorties, effets externes
    std::vector<char> m_expanded[3]; // lignes dépliées (Left / Right, Send / Return)
    int  m_editDir = -1, m_editIdx = -1;   // renommage en cours
    bool m_editFocus = false;
    char m_editBuf[128] = {};
    std::string m_pingMsg;           // résultat de « Get Delay from Ping »
};

} // namespace rvf
