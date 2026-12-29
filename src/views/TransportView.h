#pragma once
// Barre de transport façon Cubase, dockée en bas, à la place du transport de REAPER
// (masqué à l'ouverture, rétabli à la fermeture). Tout pilote REAPER.
#include "platform/DockWindow.h"
#include "imgui.h"
#include <cstdint>

namespace rvf {

class TransportView : public View
{
public:
    TransportView();
    const char* Title() const override { return "rvf Transport"; }
    const char* Ident() const override { return "rvfStudio_Transport"; }
    float Padding() const override { return 0.f; }
    int   PreferredDockSide() const override { return 0; }   // en bas
    void  OnOpen() override;
    void  OnClose() override;
    bool  IsAnimating() const override;
    bool  NeedsRender() override;
    void  Draw(float scale) override;

private:
    // Champ [icône | valeur] : clic = onClick, double-clic = saisie (parse -> onEdit)
    enum class Edit { None, LoopStart, LoopEnd, PunchIn, PunchOut, Primary, Secondary, Tempo, Rate };
    bool  Field(Edit id, float w, const char* text, bool active, int iconKind, bool iconOn, const char* tip,
                bool* iconClicked = nullptr);
    void  CommitEdit(Edit id, const char* text);
    void  TransportBlock();
    void  MasterMeter(float w);
    void  PerfMeter(float w);   // charge temps réel / moyenne et dropouts (Audio Performance de Cubase)

    float  m_x = 0.f, m_y0 = 0.f, m_h = 0.f;   // curseur de mise en page
    Edit   m_edit = Edit::None;
    char   m_editBuf[64] = {};
    int    m_editFrames = 0;
    int    m_primaryMode = 2, m_secondaryMode = 0;   // formats REAPER (2 = mesures, 0 = temps)
    float  m_hold[64] = {};   // crêtes maintenues par canal du master
    bool   m_meterLive = false;
    bool   m_hidReaperTransport = false;
    uint64_t m_lastSig = 0;
};

} // namespace rvf
