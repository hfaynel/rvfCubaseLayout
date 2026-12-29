#pragma once
// Dialogue « Add Track - Instrument » façon Cubase : instrument, entrée MIDI, sortie (Master, bus
// de sortie, piste de groupe...), nom, couleur, nombre. Fenêtre indépendante au-dessus de REAPER ;
// Add Track crée les pistes (après la frame), Cancel / Échap / la croix ferment sans rien faire.
#include "platform/DockWindow.h"

#include <string>

namespace rvf {

namespace addtrack {
void Open();
void Shutdown();   // à la fermeture de l'extension
}

class AddTrackView : public View
{
public:
    AddTrackView();
    const char* Title() const override { return "Add Track"; }
    const char* Ident() const override { return "rvfStudio_AddTrack"; }
    bool  IsStandalone() const override { return true; }
    void  DefaultSize(int* w, int* h) const override { *w = 470; *h = 450; }
    bool  WantsAllKeys() const override { return true; }   // Entrée = Add Track, Échap = Cancel
    float Padding() const override { return 0.f; }
    void  Draw(float scale) override;

    void Reset();   // à chaque ouverture : nom vidé, nombre à 1

private:
    void InstrumentMenu();
    void InputMenu();
    void OutputMenu();
    void Create();

    std::string m_fxName;        // nom REAPER du plugin (« VST3i: ... »), "" = aucun
    std::string m_fxIdent;
    std::string m_fxLabel;       // affiché
    int  m_input = 4096 | (63 << 5);   // I_RECINPUT : toutes les entrées MIDI, tous les canaux
    std::string m_outGuid;       // "" = Master
    int  m_outBus = -1;          // bus de sortie (Audio Connections), -1 = aucun
    char m_name[128] = {};
    int  m_color = 0;            // couleur native, 0 = aucune
    int  m_count = 1;
};

} // namespace rvf
