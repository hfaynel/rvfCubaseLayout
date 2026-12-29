#pragma once
// Inspector façon Cubase : réglages de la piste (boutons, volume/pan/délai, routing, notes).
// Les outils à venir s'ajoutent ici comme nouvelles sections.
#include "core/ReaperApi.h"
#include <string>

namespace rvf {

class InspectorPane
{
public:
    InspectorPane();
    void Draw(MediaTrack* tr);
    // Lignes Entrée / Sortie (aussi dans les tranches de la MixConsole)
    // alignRows : ligne du canal MIDI toujours réservée (tranches de la MixConsole alignées)
    static void DrawRouting(MediaTrack* tr, bool alignRows = false);

private:
    enum Section { Routing, Notepad, Channels, DrumMap, SectionCount };

    // Mode « événement » (item ouvert dans le rvf Editor), comme l'Inspector de Cubase
    void DrawItem(MediaItem* item);
    void DrawHitpoints(MediaItem* item, MediaItem_Take* take);
    void DrawVariAudio(MediaItem* item, MediaItem_Take* take);
    void DrawDefinition(MediaItem* item, MediaItem_Take* take);
    void DrawAudioWarp(MediaItem* item, MediaItem_Take* take);
    void DrawRanges(MediaItem* item, MediaItem_Take* take);
    void DrawProcess(MediaItem* item, MediaItem_Take* take);
    // Sections par type d'item (table dans InspectorPane.cpp), une seule ouverte à la fois comme
    // Cubase ; la section ouverte (lowerzone::OpenModule) décide de ce que montre l'éditeur.
    using ItemDrawFn = void (InspectorPane::*)(MediaItem*, MediaItem_Take*);
    struct ItemSectionDef { int module; const char* label; const char* id; ItemDrawFn draw; };

    void DrawButtons(MediaTrack* tr);
    void DrawLevels(MediaTrack* tr);
    void DrawChannels(MediaTrack* tr);
    void DrawNotepad(MediaTrack* tr);
    void DrawDrumMap(MediaTrack* tr);   // éditeur Key / Drum des items MIDI de la piste, noms des sons
    void Load();
    void Save();

    bool        m_open[SectionCount] = { true, false, true, true };
    MediaTrack* m_notesTrack = nullptr;
    float       m_delayEdit = 0.f;   // saisie du délai (Ctrl+clic)
    std::string m_notes;
    // DrawChannels : plus grand nombre de canaux des items de la piste (parcours de tous ses items).
    // Recalculé quand la piste ou le compteur d'état du projet change, et au moins chaque seconde.
    MediaTrack*   m_itemChTrack = nullptr;
    int           m_itemChPsc = -1;
    unsigned long m_itemChTick = 0;
    int           m_itemCh = 0;
};

} // namespace rvf
