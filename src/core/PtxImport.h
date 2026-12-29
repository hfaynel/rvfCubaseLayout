#pragma once
// Import des sessions Pro Tools (.ptx, .ptxt, Pro Tools 10 et suivants), expérimental. Lecture et mise en
// forme : src/ptx (portage d'OpenPT, sans REAPER). Ici, seulement le branchement : REAPER appelle LoadProject à
// l'ouverture d'un .ptx (File > Open, notre action) et reçoit un projet au format RPP. La session d'origine
// n'est jamais modifiée.
struct reaper_plugin_info_t;

namespace rvf::ptximport {

void Init(reaper_plugin_info_t* rec);
void Shutdown();
void Open();   // action : demande la session et l'ouvre (nouvel onglet si le projet courant n'est pas vide)

} // namespace rvf::ptximport
