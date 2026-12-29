#pragma once
// Fenêtre « Modulators » façon Cubase 15 : 8 modulateurs par piste (la piste
// sélectionnée), le panneau du modulateur choisi, ses connexions (Learn, Select), et la liste des
// paramètres des plugins de la piste avec leurs anneaux de modulation (on y dépose un modulateur,
// comme dans Bitwig). Le rendu dans REAPER est fait par core/ReaperModulation.
#include "platform/DockWindow.h"
#include "core/Modulators.h"

#include <string>

class MediaTrack;

namespace rvf {

class ModulatorsView : public View
{
public:
    const char* Title() const override { return "Modulators"; }
    const char* Ident() const override { return "rvfStudio_Modulators"; }
    int   PreferredDockSide() const override { return 4; }   // flottante au premier lancement
    bool  IsAnimating() const override;
    bool  NeedsRender() override;
    void  OnClose() override;
    void  Draw(float scale) override;

private:
    void Header(float W);
    void SlotRow(float W);
    void Settings(mods::Modulator& m, float W);
    void Preview(mods::Modulator& m, float W, float H);
    void Connections(float W);
    void Parameters(float W, float H);
    bool ParamKnob(const mods::Target& t, const char* label, float size);
    void AddConnection(int slot, const mods::Target& t);
    void Commit(bool undo, const char* desc);

    MediaTrack*     m_track = nullptr;
    mods::TrackMods m_mods;
    int   m_sel = 0;                 // modulateur affiché
    int   m_stateCount = -1;         // GetProjectStateChangeCount au dernier chargement
    bool  m_changed = false;         // réglage en cours cette frame (écrit sans point d'annulation)
    bool  m_done = false;            // fin d'un geste (point d'annulation)
    std::string m_undo;              // libellé du point d'annulation
    std::string m_message;           // refus d'une connexion (conflit), affiché un moment
    double      m_messageTime = 0.0;
    char  m_search[64] = {};
    int   m_dragStep = -1;           // Step Modulator : pas en cours de dessin
    int   m_dragNode = -1;           // Shaper : nœud déplacé
    bool  m_wasPlaying = false;
    bool  m_knobEdited = false;      // bouton de paramètre glissé depuis le clic
};

} // namespace rvf
