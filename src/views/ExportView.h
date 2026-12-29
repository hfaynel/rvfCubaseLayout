#pragma once
// Fenêtre « Export Audio Mixdown » façon Cubase (core/ExportMix) : canaux (master, pistes), plage
// (locators, régions, projet), emplacement, format, rendu temps réel et Constrain Delay Compensation.
#include "platform/DockWindow.h"
#include "core/ExportMix.h"

#include <set>
#include <vector>
#include <string>

namespace rvf {

namespace exportview {
void Toggle();
// Ouvre la fenêtre avec cette piste cochée (ou toutes les pistes sélectionnées si elle en fait partie)
void OpenForTrack(MediaTrack* tr);
bool IsOpen();
void Shutdown();
}

class ExportView : public View
{
public:
    const char* Title() const override { return "Export Audio Mixdown"; }
    const char* Ident() const override { return "rvfStudio_ExportMixdown"; }
    bool  IsStandalone() const override { return true; }
    bool  RestoreAtStartup() const override { return false; }   // boîte de dialogue : jamais rouverte au lancement
    void  DefaultSize(int* w, int* h) const override { *w = 1000; *h = 640; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE; }
    bool  WantsAllKeys() const override { return true; }   // saisie du nom et du dossier
    void  OnOpen() override;
    void  Draw(float scale) override;

    void SetPath(const std::string& p) { m_path = p; Save(); }
    void Preselect(const std::vector<std::string>& guids);   // pistes cochées, master décoché

private:
    std::string m_preview;          // nom d'aperçu (calcul coûteux : fichiers existants)
    DWORD       m_previewTick = 0;
    void Load();
    void Save() const;
    exportmix::Settings Current() const;
    void DrawChannels(float w, float h);
    void DrawRange(float w);
    void DrawFile(float w);

    bool  m_multiple = false;
    bool  m_master = true;
    std::set<std::string> m_tracks;   // GUID des pistes cochées
    int   m_range = exportmix::Locators;
    char  m_name[256] = {};
    std::string m_path;
    char  m_pathBuf[1024] = {};
    bool  m_unique = false;
    int   m_rate = 0, m_bits = 24, m_channels = 2;
    int   m_type = exportmix::Wav, m_mp3Mode = exportmix::Mp3Cbr, m_mp3Bitrate = 320, m_mp3Quality = 9;
    bool  m_mp3Best = false;
    bool  m_realtime = false;
    bool  m_releaseCdc = true;
    int   m_after = exportmix::DoNothing;
    bool  m_keepOpen = false;
    char  m_search[128] = {};
};

} // namespace rvf
