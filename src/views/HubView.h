#pragma once
// Fenêtre d'accueil façon Cubase Hub : au lancement de REAPER, on choisit le projet à ouvrir (récents,
// modèles, fichier, projet vide) au lieu de recharger automatiquement le dernier projet.
// Pour que REAPER ne recharge rien lui-même : Preferences > General > Open project(s) on startup =
// « New project ». Le Hub ne s'affiche au démarrage que si aucun projet enregistré n'est ouvert
// (REAPER lancé en double-cliquant un .rpp : pas de Hub).
#include "platform/DockWindow.h"

#include <string>
#include <vector>

namespace rvf {

namespace hub {
void Open();
void Poll();       // timer de REAPER : affichage au démarrage (une seule fois)
void Shutdown();   // à la fermeture de l'extension
}

class HubView : public View
{
public:
    const char* Title() const override { return "rvfCubaseLayout Hub"; }
    const char* Ident() const override { return "rvfStudio_Hub"; }
    bool  IsStandalone() const override { return true; }
    void  DefaultSize(int* w, int* h) const override { *w = 1000; *h = 700; }   // à 100 %, agrandie selon le DPI
    float Padding() const override { return 0.f; }
    bool  WantsKey(int vk) const override { return vk == VK_ESCAPE || vk == VK_RETURN; }
    void  Draw(float scale) override;

    void Refresh();   // relit les projets récents et les modèles

    struct Entry
    {
        std::string path, name, date;
        bool exists = true;
    };

private:
    bool DrawList(const char* id, const char* title, std::vector<Entry>& list, int listIndex,
                  float x0, float y0, float x1, float y1, bool* open);
    void OpenEntry(const Entry& e, bool asTemplate);
    void LoadRecent();     // projets récents de reaper.ini, dans l'ordre de REAPER
    void PollRecent();     // relit la liste quand reaper.ini change (projet ouvert ou enregistré)

    std::vector<Entry> m_recent, m_templates;
    char m_search[128] = {};
    int  m_selList = -1, m_selIndex = -1;   // 0 = Recent, 1 = Templates
    bool m_recentOpen = true, m_templatesOpen = true;
    bool m_focusSearch = true;
    bool m_hideMissing = true;   // projets récents introuvables cachés (réglage mémorisé)
    long long m_iniTime = 0;     // date de reaper.ini à la dernière lecture des récents
    double m_iniCheck = 0.0;     // dernière vérification (secondes ImGui)
};

} // namespace rvf
