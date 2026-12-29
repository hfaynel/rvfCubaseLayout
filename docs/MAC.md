# rvfCubaseLayout sur macOS

Étape 1 du portage : `reaper_rvfCubaseLayout.dylib` universelle (arm64 + x86_64), chargée par REAPER Mac
(testée avec REAPER 7.86, macOS 27, Mac mini M4), fenêtres ImGui rendues par Metal. Le build Windows est
inchangé (mêmes cibles, mêmes options).

## Compiler (sur le Mac)

Il faut Xcode (licence acceptée) et CMake 3.20 ou plus récent (binaire officiel de cmake.org, par exemple
dans `~/dev/tools`).

```
cmake -B build-mac -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-mac --target reaper_rvfCubaseLayout -j 10
```

- Sous macOS, CMake règle tout seul les architectures (`arm64;x86_64`) et la version minimale (macOS 11).
- La dylib est signée ad hoc (`codesign --sign -`) : aucun compte Apple Developer n'est nécessaire pour une
  extension chargée par REAPER.
- Pour la copier après chaque build dans `~/Library/Application Support/REAPER/UserPlugins/`, ajouter
  `-DRVF_DEPLOY=ON` à la première commande (sinon, la copier à la main). Fermer REAPER avant. Rien n'est copié si
  l'extension sous son ancien nom (`reaper_rvfReaperLayout.dylib`) est dans ce dossier : mêmes actions.
- Tests de la lecture des `.ptx`, sans REAPER : `cmake --build build-mac --target ptx_tests && ./build-mac/ptx_tests`.
- Test automatique dans un REAPER à part (ses réglages dans `build-mac/test-reaper`, sans toucher à ceux de
  l'utilisateur ni à un REAPER ouvert) : `tools/test/run_tests_mac.sh`, environ une minute et demie. Il photographie
  chaque fenêtre et répond aux boîtes de dialogue grâce à une extension de test (`tools/test/shot_mac.mm`, jamais livrée).
- Paquet à télécharger : `tools/package_mac.sh` → `dist/rvfCubaseLayout_mac_<version>.zip` (dylib, licences, `installer/INSTALL_mac.txt`).
- Compilation locale uniquement, comme sous Windows : pas de CI.

## Comment c'est construit

- **SWELL** (émulation Win32 de Cockos, dépôt WDL récupéré par CMake) fournit fenêtres, messages, timers,
  menus et docker. Les fonctions SWELL sont celles de REAPER (`swell-modstub.mm`, `SWELL_PROVIDED_BY_APP`).
- **`src/platform/mac/include/`** : sur macOS seulement, `windows.h`, `shellapi.h`, `commdlg.h` et
  `commctrl.h` y renvoient vers `platform/mac/WinCompat.h`. Les sources gardent leurs `#include <windows.h>`.
- **`platform/mac/WinCompat.h/.mm`** : ce qui manque à SWELL.
  - Fonctions « W » : `wchar_t` vaut de l'UTF-32 sur macOS ; il est converti en UTF-8.
  - Chemins : « `\` » devient « `/` » dans les fonctions de fichiers ; `%APPDATA%` devient
    `~/Library/Application Support`.
  - Temps (`QueryPerformanceCounter`...), boîtes de fichiers (vers `BrowseForFiles`), écrans
    (`MonitorFromRect`...).
  - `SetWindowSubclass` / `DefSubclassProc`, par chaînage de `GWL_WNDPROC`.
  - **Coordonnées écran** : SWELL garde celles de Cocoa (y vers le haut, `GetWindowRect` d'une vue enfant
    avec bottom < top). `platform/mac/SwellRename.h` renomme les fonctions SWELL concernées (`GetCursorPos`,
    `ClientToScreen`, `ScreenToClient`, `GetWindowRect`, `WindowFromPoint`, `TrackPopupMenu`, `SetWindowPos`,
    `GetMonitorInfo`) et `WinCompat` les redonne sous leur nom Win32 en y vers le bas, comme Windows. Le
    code commun n'a rien à changer. Les messages qui portent un point écran (`WM_NCHITTEST`,
    `WM_CONTEXTMENU`) sont retournés par `MacDlgProc` (`FlipScreenLParam`) ; la molette garde le sien, car
    elle est renvoyée telle quelle à REAPER.
  - `SetWindowPos` gère aussi `SWP_SHOWWINDOW` / `SWP_HIDEWINDOW`, que SWELL ignore.
- **`platform/mac/Metal.h/.mm`** : équivalent de `D3D.h`. Chaque fenêtre SWELL (une NSView) reçoit une
  sous-vue dont la couche est une `CAMetalLayer`. Cette sous-vue est transparente à la souris : clics et
  touches restent des messages SWELL pour `DockWindow`.
- **`DockWindow`**
  - Chaque fenêtre est un dialogue SWELL sans ressource (`CreateDialogParam`, `MacDlgProc`). SWELL lui
    envoie `WM_CREATE` et pas `WM_INITDIALOG` : le lien vers `DockWindow` est posé juste après la création.
    `WM_NCHITTEST` répond `HTCLIENT` (sinon SWELL change les clics en messages de cadre). Une vue
    dockée est une fenêtre enfant remise dans un docker par `DockWindowAddEx`. Une fenêtre autonome est
    une fenêtre Cocoa à elle.
  - `MacInput` traduit les messages SWELL en événements ImGui. Molette : HIWORD(wp) / 60. Touches :
    FVIRTKEY ou caractère. Cmd vaut Ctrl, comme le fait SWELL.
  - Vues posées sur l'arrange (Tracks + Timeline) : les trous (règle, lanes d'automation) sont un masque
    de la couche Metal (`Surface::SetHoles`, rôle de `SetWindowRgn`). La souris y traverse grâce à une
    sous-classe de la vue SWELL dont `hitTest:` demande `WM_NCHITTEST` (`metal::EnablePassThrough`). La
    vue est rendue non opaque, sinon Cocoa ne montre pas REAPER dessous.
  - Retina : ImGui travaille en points. Les polices sont rendues à 2x puis ramenées par `FontGlobalScale`.
- **`platform/mac/MacExtras.h/.mm`** : ce qui n'a pas d'équivalent dans SWELL, appelé par le code commun sous
  `#ifndef _WIN32`. `RunProcess` (`posix_spawn` de `/usr/bin/tar`, noms en UTF-8, sans fichiers « ._nom ») pour
  Project Bundle et l'import DAWproject ; `GlyphCursor` (curseurs des outils, NSCursor en Retina) ;
  `SampleScreenColor` (pipette de la palette : NSColorSampler, sans permission) ; `RevealInFinder`.
- **Journal de crash** : `platform/mac/CrashLog_mac.cpp` écrit `rvfCubaseLayout_crash.log` dans le dossier
  de ressources de REAPER sur un signal fatal (dernières notes, phase de rendu). Il n'y a ni minidump ni
  détecteur de gel.
- **Polices** : Arial remplace Segoe UI (`ui/Theme.cpp`).

## Différent sur macOS (pour l'instant)

| Fonction | État | Suite |
|---|---|---|
| Charge CPU moyenne du Transport | temps CPU de tout le processus REAPER (getrusage) | threads audio de REAPER |
| Barres de défilement de l'arrange | via `CoolSB_*` seulement | à vérifier |

## À vérifier ou faire ensuite

- **Vues une par une** : leur affichage est vérifié par les photos du test ; restent la souris et le clavier dans
  chacune, et les popups (sélecteur de plugins).
- **Pipette de la palette** : compilée, pas encore essayée à la souris.
- **Tracks + Timeline** : affichage, règle de REAPER dans son trou et items et lanes d'automation vérifiés (décembre 2026). Reste
  à essayer : glisser d'items, défilement et zoom, menus par-dessus un trou.
- **Docker flottant** : redimensionnable (vérifié au coin). Pas de curseur de redimensionnement au bord,
  comme pour les fenêtres natives de REAPER sur Mac (fenêtre Actions) : comportement de REAPER, pas un défaut.
- **Import Pro Tools** : essayé avec la session synthétique du test ; reste à essayer avec de vraies sessions.
- **Clavier** : la saisie dans les champs ImGui passe par le hook `accelerator` de REAPER Mac. Vérifier
  aussi Cmd et Ctrl dans les raccourcis de nos vues.
