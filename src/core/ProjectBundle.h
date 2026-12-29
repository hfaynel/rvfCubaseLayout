#pragma once
// « Project Bundle » façon Sonar : le projet et ses médias regroupés dans un .zip, prêt à être
// envoyé ou archivé.
//
// Le zip contient un dossier <projet>\ avec :
//   <projet>.rpp  copie de l'état en mémoire (Main_SaveProjectEx), chemins des médias réécrits en
//                 relatif ; le projet ouvert n'est pas modifié ;
//   médias        les fichiers des sources des items (audio, MIDI, vidéo, prises inactives, sections,
//                 inversés). Un fichier du dossier du projet garde son chemin relatif (Audio\prise.wav) :
//                 un aller-retour entre machines ne crée pas de doublons. Les autres vont dans Media\
//                 (noms en double suffixés _2, _3...) ;
//   bundle.txt    date, fichiers, fichiers introuvables, plugins utilisés (non inclus).
// Les fichiers chargés à l'intérieur des plugins (ReaSamplOmatic5000, ReaVerb...) ne sont pas repris :
// leur chemin est dans l'état binaire du plugin. bundle.txt le signale.
//
// Préparation dans un dossier caché à côté du zip (liens physiques quand le volume est le même, sinon
// copie), compression par tar.exe de Windows (format zip), en arrière-plan ; Poll() affiche le bilan.
//
// Load : un bundle met à jour le projet du même nom (celui ouvert) ou, sinon, un dossier à côté du
// zip. Extraction (tar.exe) dans un dossier caché à côté du zip, puis fusion : le .rpp et les médias
// qui ont changé remplacent les fichiers locaux, dont l'ancienne version est d'abord copiée dans
// Backups\rvfBundle_<date>\ ; rien n'est supprimé ; fichiers identiques non recopiés. REAPER recharge
// ensuite le projet.

namespace rvf::bundle {

void Create();       // action : demande le zip à créer et lance la préparation (hors du dessin)
void Load();         // action : demande le zip à charger et lance l'extraction (hors du dessin)
bool Busy();         // préparation ou compression en cours
float Progress();    // 0..1 pendant Busy()
void Poll();         // timer : fin du travail -> bilan ; au premier appel, reprise / ménage d'une session interrompue
void Shutdown();     // fermeture de REAPER : tar.exe arrêté, thread attendu (dossiers de travail rangés)

} // namespace rvf::bundle
