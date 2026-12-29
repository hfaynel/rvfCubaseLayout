# Architecture de rvfCubaseLayout

~10 000 lignes de C++17, une DLL chargée par REAPER (`ReaperPluginEntry` dans `src/main.cpp`).

## Vue d'ensemble

```
REAPER ── API (ReaperApi.h : REAPERAPI_WANT_*) ──► reaper_rvfCubaseLayout.dll
                                                     │
   main.cpp : actions, hooks de commandes, timers, ControlSurface
                                                     │
   DockWindow (une fenêtre Win32 + swap chain D3D11 + contexte ImGui par vue)
      ├─ docké (DockWindowAddEx) : Left Zone, MixConsole, Transport, Settings
      ├─ overlay (fenêtre enfant posée sur l'arrange de REAPER) : ArrangeView
      └─ popup flottant (WS_POPUP au-dessus de REAPER) : FxPickerView
                                                     │
   View (Draw(scale) en ImGui) ──► ui::Widgets / theme ──► API REAPER
```

## Code commun (`rvf_ui`)

La bibliothèque statique `rvf_ui` (cible CMake) regroupe `core/Host`, `core/ReaperApi`, `core/CrashLog`,
`platform/D3D`, `platform/DockWindow`, `ui/Theme`, `ui/Widgets` et `ui/EditorToolbar`. Elle ne dépend pas du
reste du layout : `host::Set` lui donne au chargement le nom de l'extension, sa section ExtState, la taille de
l'interface et le compteur de redessin.

## Dossiers

| Dossier | Contenu |
|---|---|
| `src/core/` | API REAPER (`ReaperApi.h/.cpp`), `ControlSurface` (callbacks REAPER → génération pour redessiner), `CrashLog` (crash recorder + minidump), `Deferred.h` (actions après la frame), `Settings` (taille d'interface, taille du mixer, meter auto), `FxSlots` / `SlotLogic` (inserts numérotés façon Cubase, catalogue des plugins installés) |
| `src/ptx/` | Lecture des sessions Pro Tools (cible `ptx_core`, portage d'OpenPT, sans REAPER) : `PtxReader` (fichier), `Arrange` (dossiers, routage, clips, rapport), `RppWriter` (texte RPP). Branchement : `core/PtxImport` (`projectimport`). Fichier traité comme non sûr : lectures bornées, aucune exception ne remonte dans REAPER. Tests : cible `ptx_tests` |
| `src/platform/mac/` | macOS : SWELL + Metal, compléments Win32 (`WinCompat`), voir `docs/MAC.md` |
| `src/platform/` | `DockWindow` (fenêtres, rendu, DPI, trous de région, plein écran, popups), `D3D` (device, swap chains), `ReaperWindows` (trouver l'arrange / la règle / la TCP de REAPER, sous-classement pour suivre ses repeints) |
| `src/ui/` | `Theme` (couleurs, métriques, polices, police d'icônes externe Steinberg, registre de réglages), `Widgets` (boutons, faders, vu-mètres, sections, onglets, grilles de boutons...), `IconsData.h` (icônes Lucide intégrées, générées par `tools/build_icons.py`) |
| `src/views/` | Les vues (tableau ci-dessous) et leurs aides |

## Vues

| Vue | Fichiers | Rôle |
|---|---|---|
| Left Zone | `LeftZoneView`, `ChannelPane`, `InspectorPane`, `VisibilityPane`, `FxChainUI` | Channel (tranche) + Inspector (onglets Inspector / Visibility) de la piste sélectionnée |
| Tracks + Timeline | `ArrangeView`, `TrackHeaders`, `TrackLayout`, `PeaksCache`, `Automation`, `TempoMap` | Liste de pistes et timeline dessinées par-dessus l'arrange de REAPER |
| MixConsole | `MixConsoleView` (+ `ChannelPane` par tranche, `VisibilityPane` en modes Mixer / Zones) | Mixer façon Cubase : zones gauche / centre / droite, master épinglé, panneau Visibility / Zones |
| Transport | `TransportView` | Barre de transport en bas, remplace celle de REAPER |
| Zone basse | `LowerZone` (`LowerZoneView`) | Éditeur d'échantillon de l'item audio ouvert (double-clic), fenêtre flottante ou dockée |
| Settings | `SettingsView` | Taille d'interface, taille du mixer, hauteurs, couleurs, police d'icônes, couleurs des vu-mètres |
| Toolbar | `ToolbarView` | Toolbar du projet en haut (docker du haut) : Undo / Redo, M S, R W (override d'automation), outils de la souris, Snap + grille, fenêtres rvfCubaseLayout à droite |
| Audio Connections | `AudioConnectionsView`, `core/AudioIO` | Bus d'entrée / de sortie nommés sur les ports de la carte son, External Effects (ReaInsert) |
| Sélecteur de plugins | `FxPickerView` | Fenêtre flottante pour ajouter / remplacer un insert (filtres format / nature / type) |
| Export Audio Mixdown | `ExportView`, `core/ExportMix` | Export façon Cubase : master / pistes (stems), plage, format, temps réel, Constrain Delay Compensation relâché pendant l'export |
| Delay Compensation | `DelayCompView`, `core/DelayComp` | Latence de chaque plugin, Constrain Delay Compensation (bypass des plugins à forte latence), alerte ReaInsert + Fix |
| Palette | `PaletteView` | Palette de couleurs flottante sous le bouton de la Toolbar (portage de `rvf_ColorPalette.lua`) |
| Hub | `HubView` | Fenêtre de démarrage façon Cubase (projets récents, modèles) |
| Aides | `TrackUtil` | Couleur de piste, icône de type, entrée / sortie, mute / solo-defeat, zones du mixer, types de piste, canaux, pan, meters... |

## Mécanismes clés

### Rendu et redessin
- Chaque `DockWindow` a son timer (16 ms demandés, ~25 ms en pratique). `Render(false)` ne redessine que
  si quelque chose a changé : entrée récente, `ControlSurface::Generation()`, `View::NeedsRender()`
  (toujours appelé : certaines vues y font un suivi), ou toutes les 250 ms (filet de sécurité).
- Animation (`View::IsAnimating()` : lecture, vu-mètres) : à la cadence de l'écran, plafonnée à ~60-72 images/s.
  `Pacer` (`DockWindow.cpp`) : un thread attend `DwmFlush` et poste un seul message à la fois au thread de
  REAPER, qui dessine toutes les vues animées ; il dort sans animation. Si l'ensemble dépasse 8 ms par image en
  moyenne : une image sur deux (retour sous 5 ms). Tant que la cadence ne tourne pas : échéances de 33 ms (timer).
- REAPER réduit dans la barre des tâches : aucun rendu. GPU perdu (`Present` → DEVICE_REMOVED/RESET) :
  `DockWindow::RecoverDevice` recrée le device et les ressources de toutes les fenêtres.
- Mesure : `DockWindow::Stats` (temps CPU de chaque `Render`), affichée dans Settings > Performance ;
  `core/Prof.h` (`RVF_PROF("nom")`) mesure des sections ; API ReaScript `rvf_PerfReset` /
  `rvf_PerfReport(chemin)` pour les bancs de mesure.
- `ArrangeView::NeedsRender()` fait un hash : vue horizontale, état du projet, curseur, positions et
  hauteurs des pistes.
- Le timer Windows est repoussé quand REAPER est inondé de messages (molette, contrôleur MIDI) : on
  redessine aussi l'arrange quand REAPER repeint sa règle / son arrange (`rw::WatchPaint`), à l'arrêt
  seulement, 16 ms minimum entre deux rendus.
- `SetMaximumFrameLatency(fenêtres ouvertes + 1)` (`D3D.cpp`) : la limite est commune à toutes les fenêtres du
  device ; à 1, chaque `Present` attendait le GPU pour une autre fenêtre. `Present(0, 0)` (jamais de vsync
  sur le thread UI de REAPER).

### Overlay de l'arrange (ArrangeView)
- Fenêtre enfant de la fenêtre principale, posée exactement sur l'arrange de REAPER.
- Souris « traversante » (`WM_NCHITTEST` → `HTTRANSPARENT`) sur la timeline : REAPER garde l'édition
  native des items, sélections, etc. `View::PassThrough()` décide.
- **Trous** (`View::Holes()` → `SetWindowRgn`) : la règle et les lanes d'automation sont dessinées et
  éditées par REAPER lui-même. **Solids** : popups / info-bulles ImGui restent visibles par-dessus.
- La région est refaite si la fenêtre change de taille (sinon REAPER apparaît dans la partie ajoutée).

- Menu contextuel des pistes (`TrackHeaders::TrackMenu`) : sur un dossier, « Color children » donne sa
  couleur à tous ses descendants (sous-dossiers compris), sauf les pistes MIDI (items MIDI,
  instrument, ou type Instrument), en une annulation.

### Zone basse (`views/LowerZone`)
- Fenêtre à part (`LowerZoneView`, Ident `rvfStudio_Editor`, titre « rvf Editor »), placée la première fois dans un
  docker **flottant** (`PreferredDockSide() = 4`) ; ensuite flottante ou dockée où l'on veut, REAPER
  mémorise sa place.
- Pas sous l'arrange automatiquement : REAPER ne permet pas de changer la hauteur d'un docker par
  l'API (`dockheight` n'est lu que dans reaper.ini, `get_config_var` ne le trouve pas), et le docker du
  bas contient le Transport (deux fenêtres d'un même docker = onglets, deux dockers du bas = côte à côte).
- Éditeur : sa propre vue (début, pixels / seconde, zoom vertical), son `PeaksCache`, règle en
  mesures, échelle en dB par canal (amplitude linéaire par 1/8, comme Cubase), curseurs, barre de
  défilement. Il montre toujours l'item sélectionné dans la vue projet (audio : forme d'onde ;
  MIDI : éditeur MIDI `views/MidiEditor`, voir plus bas).
- Double-clic sur un item : lier `RVF_STUDIO_EDIT_ITEM` dans Preferences > Mouse modifiers > Media
  item > Double click (audio = zone basse, MIDI = éditeur MIDI de REAPER).

### Éditeur MIDI (`views/MidiEditor`, dans le rvf Editor)
- Inspiré du Key Editor de Cubase : clavier à gauche (do numérotés en notation Cubase), grille
  (touches noires plus sombres, lignes d'octave, mesures / temps / doubles-croches), règle, notes
  colorées selon la vélocité, sélection en contour blanc, curseurs.
- Molette = défilement vertical, Maj = horizontal, Ctrl = zoom horizontal, Alt = zoom vertical,
  bouton du milieu = défilement 2D ; Fit recadre temps et hauteurs.
- Lane Velocity en bas (séparation réglable, `midi_vel_h`) : glisser = « peindre » les vélocités des
  notes balayées, écrites au relâchement (`MIDI_SetNote`, point d'annulation).
- Survol du clavier : touche éclairée, étiquette « nom  numéro » (0..127), rangée éclairée.
- Outils (barre du rvf Editor, icônes Cubase, `midi_tools`) : Object Selection (clic, Ctrl = basculer,
  Maj = ajouter, cadre ; glisser une note = déplacer, son bord = redimensionner, avec fantôme), Draw
  (clic = note de la longueur Q, glisser = l'allonger ; sur une note = comme la flèche, jamais d'effacement), Erase (clic /
  balayage), Trim (couteau : coupe la fin des notes à la souris, Alt = le début), Split (ciseaux :
  coupe en deux), Glue (colle à la note suivante de même hauteur, ou les notes sélectionnées), Mute,
  Line (lane Velocity : ligne d'interpolation des vélocités) ; Snap ; Q (1/1..1/64, triolets) + bouton
  Quantize (début des notes sélectionnées, ou toutes, sur la valeur Q, durée gardée) ; Move Up / Down (demi-ton) et Move Up / Down
  More (octave) sur les notes sélectionnées. Barre en catégories encadrées, comme Cubase. Écritures après la frame (`MIDI_SetNote` / `MIDI_InsertNote` / `MIDI_DeleteNote`),
  annulables.
- Suppr / Retour arrière : supprime les notes sélectionnées. Ces deux touches restent dans la fenêtre
  (`View::WantsKey`) au lieu d'aller à REAPER, qui supprimait l'item sélectionné ; les autres raccourcis
  vont toujours à REAPER.
- Lane du bas : menu du libellé (comme Cubase) : Velocity, Pitchbend, Aftertouch, CC 1/2/4/7/8/10/11/64,
  Other CC (0..127), Program Change ; * = la lane contient des données (`midi_lane`). Contrôleurs :
  courbe en escalier ; crayon = peindre un point par pas (Q si Snap, sinon 1/32), Line = rampe,
  gomme = effacer la plage balayée, flèche = sélection des points (clic, Ctrl / Maj, cadre) et
  déplacement de la sélection (temps aimanté + valeur) ; Suppr efface les points sélectionnés. Les points de la plage peinte sont
  remplacés (`MIDI_DeleteCC` / `MIDI_InsertCC`), canal 1, annulable.
- Écoute des notes (`views/MidiPreview`, bouton Acoustic Feedback) : une source MIDI d'une note
  (`PCM_Source_CreateFromType("MIDI")` + `LoadState`) jouée en aperçu de piste (`PlayTrackPreview2Ex`,
  `preview_track`), donc par l'instrument de la piste, sans l'armer ; clic sur le clavier, sur une
  note, crayon, déplacement en hauteur.
- Presse-papiers des notes : Ctrl+C / X, Ctrl+V au curseur d'édition, Ctrl+D juste après la
  sélection (aimanté), Ctrl+A ; touches gardées par la fenêtre quand elle montre un item MIDI.
- Lanes empilées (jusqu'à 4, `midi_lanes`) dans la zone du bas : chacune a son menu de type ; − retire
  la lane, + (sous la dernière) en ajoute une. Un geste n'est traité que par la lane où il a commencé
  (`g_activeLane`).

### MIDI Map et forme des notes (`views/DrumMap`, `views/MidiEditor`)
Pas de mode Key / Drum séparé (comme REAPER : noms et forme des notes sont des réglages indépendants).
- **MIDI Map** (Inspector, section MIDI Map, pistes MIDI : items MIDI, instrument ou entrée MIDI ;
  `P_EXT:rvf_midimap` = none / gm / track) : No MIDI Map = clavier ; GM Map / Track names = liste des sons
  à gauche (236 px) : M | Pitch | Instrument | Snap. Noms = noms de notes de la piste de REAPER
  (`GetTrackMIDINoteNameEx`, vus aussi par l'éditeur natif), plus la table GM (affichée seulement) avec
  GM Map. Menu : charger / sauver un fichier de noms REAPER (.txt « 36 Kick »), charger / exporter une Drum
  Map de Cubase (.drm, XML : `Map` = INote / ONote / Name / QuantizeIndex, `Quantize` = Grid 0..6 (1/1..1/64)
  + Type 1 = triolet ; le 1er quantize = défaut, les sons qui l'utilisent suivent la barre ; O-Note, Mute,
  Order, canal / sortie ignorés), écrire les noms GM dans la piste, effacer. Exports proposés dans
  `<ressources REAPER>/MIDINoteNames` (fenêtre Windows `GetSaveFileNameW`).
  Mêmes menus dans l'éditeur (`drum::MapMenuItems` / `RowsMenuItems`) : avec la liste, panneau Map / Rows
  en bas à gauche (comme Cubase, 120 px, libellés des lanes à sa droite) ; avec le clavier (colonne de 120 px),
  champ Map en bas à gauche, dans la dernière lane entre son libellé et les boutons − / + (lane trop basse : en haut à gauche). Rows = toutes les notes ou seulement les sons nommés (une note présente garde sa rangée).
- Rangées : `rows` (hauteurs dans l'ordre d'affichage, **aigu en haut partout**) et `rowOf[128]` ; la vue
  garde `g_topRow` (rangée au bord haut). Glisser vertical = par rangées (`shiftPitch`).
- Liste : clic = sélectionner le son (rangée claire) et l'écouter ; double-clic sur Pitch = sélectionner ses
  notes ; double-clic sur le nom = le renommer sur place (`g_renamePitch`, nom de note de la piste via
  `drum::SetName`, vide = l'effacer ; les touches de l'éditeur sont ignorées pendant la saisie) ;
  M = rendre muettes / rétablir ses notes de la prise (`MIDI_SetNote` muted : REAPER n'a pas de mute par
  son) ; Snap = menu du Q du son (`P_EXT:rvf_drumq`), utilisé par le crayon / la baguette, le déplacement
  (Q du son saisi) et Quantize (`g_qnByPitch`) ; la grille suit le Snap du son sélectionné (`g_drumSel`).
  Sans valeur propre, un son suit le Q de la barre (affiché normalement) ; valeur propre en orange.
- **Forme des notes** (barre, bouton Show Note Length de Cubase, `g_diamonds`, 7e champ de `midi_tools`,
  icônes `#noteLengthOn` E295 / `#noteLength` E393), avec ou sans map : longueurs (redimensionnables,
  crayon) ou losanges sans durée centrés sur le début (la longueur reste dans les données). En losanges,
  l'outil Draw devient la baguette de Cubase (`#toolDrumstick` E056) : clic dans le vide = note (longueur =
  Q du son), glisser = une note par pas ; sur une note = la déplacer (effacer = gomme).
- Pas faits (REAPER ne sait pas sans plugin) : remap I-Note → O-Note en lecture, solo par son, sortie /
  canal par son.
- Écoute (`views/MidiPreview`) : piste sans instrument (`TrackFX_GetInstrument` < 0), ni sortie MIDI
  matérielle (`I_MIDIHWOUT` < 0), ni send qui transmet le MIDI (`I_MIDIFLAGS & 31 != 31`), ni dossier
  parent qui joue le MIDI → `SineSource` (PCM_source à nous : sinusoïdes, attaque 6 ms,
  décroissance) jouée en aperçu de piste, au lieu du MIDI qui ne ferait aucun son.

### Barre d'outils des éditeurs (`ui/EditorToolbar`)
- Barre générique du rvf Editor, posée de droite à gauche dans la barre du haut : boutons carrés à icône
  (`Tool` : clé d'icône externe « #... » ou glyphe Lucide ; `ToolCustom` : dessin libre), widgets quelconques
  (`Place(w)`), catégories encadrées (`Group`), cadres dessinés par `End`. Utilisée par l'éditeur MIDI
  (`midied::DrawToolbar`), Hitpoints (`DrawHitpointTools`) et PitchLab (`DrawPitchLabTools`) dans `LowerZone.cpp`.
  Un nouvel éditeur ajoute ses groupes dans le bloc « Barre d'outils de l'éditeur ouvert ».

### Inspector en mode événement + Hitpoints (`core/Hitpoints`, `InspectorPane::DrawItem`)
- L'Inspector suit la sélection (`lowerzone::PollInspectorContext`, timer de REAPER) : sélectionner
  ou cliquer un item audio / MIDI (vue projet ou rvf Editor) = Inspector de l'événement (premier item
  sélectionné) ; changer la sélection de pistes, ou désélectionner tous les items = Inspector de piste.
  Item et pistes changés ensemble (option « sélectionner la piste de l'item ») : l'item gagne. Le
  bouton « Track » revient aussi à la piste ; fermer l'éditeur ne change rien.
  `lowerzone::InspectorGeneration` fait redessiner la Left Zone.
- Hitpoints (repris de l'ancien script Lua, en C++) : analyse par `CreateTakeAudioAccessor` (montée
  d'énergie, maxima locaux, affinage au passage par zéro), en cache par GUID de prise ; filtre
  Threshold / Intensity / Minimum Length / Beats (Threshold 0 % = Off, défaut : aucun hitpoint détecté ni affiché
  dans la vue projet) ; hitpoints = take markers « HP ». La détection
  s'active à la première ouverture de la section pour la prise. Pendant un glisser (Threshold...),
  réglages en mémoire seulement (`hp::SetLive`, aperçu `hp::Preview`), marqueurs écrits au relâchement
  (`hp::Commit`). Create : Slices, Groove, Markers, Regions, Events, Warp Markers, MIDI Notes.
- Hitpoints manuels : take markers « HPm » (ajoutés, ou détectés puis déplacés). La détection ne
  réécrit que les « HP » ; couleurs réglables dans Settings (groupe Editor).
- Barre d'outils du rvf Editor en mode hitpoints : lane de vélocité (tiers bas : une barre par
  hitpoint, glisser = vélocité réglée à la main, `P_EXT:rvf_hp_vel`, sinon déduite de la force de
  l'attaque), bouton Fixed + champ Vel (même vélocité pour toutes les notes), champ Note. Options
  mémorisées (`hp_midi`, `hp_vel_lane`) ; MIDI Notes et Groove (Inspector) les utilisent.
- Sections audio de l'événement (ordre de Cubase ; VariAudio : voir plus bas) :
  Definition (Musical Mode = timebase Beats position/longueur/rate + auto-stretch, timebase,
  longueur en temps), AudioWarp (playrate, preserve pitch, pitch, algorithme `I_PITCHMODE` listé par
  `EnumPitchShiftModes` / `EnumPitchShiftSubModes`, warp markers = stretch markers), Hitpoints,
  Ranges (position, longueur, start / snap offset, sélection = événement, crop / split, mute, lock),
  Process (gain, Normalize 40108, fondus et formes, Reverse 41051, Invert Phase = volume de prise
  négatif, Apply FX 40209, Glue 40362). Écritures après la frame, annulation au relâchement.
- Sections de l'événement = **modules de l'éditeur**, génériques par type d'item
  (`lowerzone::ItemKind` Audio / Midi, `lowerzone::Module`). Chaque type a sa table de sections dans
  `InspectorPane::DrawItem` (module, libellé, fonction de dessin) ; accordéon, une seule ouverte par
  type, mémorisée par nom (`insp_item_section` pour l'audio, `insp_midi_section` pour le MIDI ; l'ancien
  index numérique est relu). L'éditeur n'affiche et n'édite que ce qui appartient à la section ouverte :
  `lowerzone::ModuleActive(Module::Hitpoints)` → hitpoints, lignes de threshold, lane de vélocité et
  barre d'outils hitpoints ; section fermée = rien de tout cela (les hitpoints restent visibles dans la
  vue projet). La section ouverte entre dans la signature de l'éditeur (redessin). Nouveau module :
  l'ajouter à `Module`, à `kModuleNames` (LowerZone.cpp), à la table du type, puis tester
  `ModuleActive` dans l'éditeur. Le MIDI n'a pas encore de section. Tout clic dans le rvf Editor, ou le
  focus clavier, met l'Inspector en mode événement.
- Lignes de threshold (orange) dans le rvf Editor ; hitpoints en traits discrets sur tous les items
  de la vue projet qui en ont.

### Audio Connections (`core/AudioIO`, `views/AudioConnectionsView`)
- Comme la fenêtre F4 de Cubase : bus nommés (mono / stéréo) sur les ports de la carte son. REAPER ne
  permet pas d'écrire ses alias de canaux par l'API : les bus sont à nous (`io_in`, `io_out`) et leurs
  noms s'affichent dans nos fenêtres seulement (les menus natifs de REAPER gardent ses noms).
- Stéréo = paire de ports consécutifs (REAPER) : en dépliant le bus, Left / Right ; changer un côté
  déplace la paire.
- Bus d'entrée = une valeur de `I_RECINPUT` (mono : port, stéréo : `1024 | port`) : listés en tête du
  menu Input, et `trk::FormatRecInput` affiche leur nom.
- Bus de sortie = envoi matériel de la piste (`CreateTrackSend(tr, nullptr)`, `I_DSTCHAN` = port,
  `| 1024` en mono) ; le choisir dans le menu Output coupe l'envoi au Master / à une piste (une seule
  sortie, comme Cubase) ; choisir Master / une piste retire l'envoi vers un bus. Reconnu par son port :
  changer le port d'un bus laisse les anciens envois matériels tels quels.
- Master (MixConsole) : sortie = ses envois matériels ; choisir un bus les remplace tous (sinon la
  sortie 1/2 par défaut resterait active). Libellé : bus, sinon ports bruts (« Output 1 / Output 2 »).
  Les menus Output proposent aussi « Audio Connections... » (`audioio::OpenWindow`).
- « Audio Settings... » ouvre les Préférences de REAPER (action 40016).
- **External Effects** (`audioio::ExtFx`, `io_fx`) : appareil analogique = ports d'envoi (sorties),
  de retour (entrées), délai (ms), gains d'envoi / retour (dB). Dans le sélecteur de plugins, section
  « External Effects » en tête : `audioio::InsertExternalEffect` insère **ReaInsert** (plugin de
  REAPER, compense la latence), le règle et le renomme (`renamed_name`).
- État interne de ReaInsert (relevé par sonde, 56 octets) : `uint32 0x0DDDEEEE`, `uint32 24`, `int32`
  sortie G, sortie D, entrée G, entrée D (0 = premier canal de la carte ; mono : D = -1, non vérifié),
  `int32 -1`, `uint32` drapeaux, puis `double` délai (**samples / 200000**), volume d'envoi, volume de retour
  (linéaires). Les ports ne sont pas des paramètres : bloc réécrit par `vst_chunk`
  (`TrackFX_SetNamedConfigParm`), sinon dans l'état de la piste (ligne base64 `7u7dDRgAAAA...` du bloc
  `<VST` qui précède `FXID`). Gains aussi en paramètres (1 = envoi, 2 = retour, 0..2 linéaire).
- Délai = compensation **additionnelle** de ReaInsert (en plus de la latence annoncée par le pilote,
  « Automatic device latency adjustment ») : quelques samples, éventuellement négatifs. Affiché comme
  Cubase, « -0.04 ms (-2) » (samples à `GetAudioDeviceInfo("SRATE")`). « Get Delay from Ping » relit
  le paramètre 0 (délai, samples / 200000) d'un ReaInsert du projet renommé avec le nom de l'appareil.

### Toolbar (`views/ToolbarView`)
- Dockée en haut (`PreferredDockSide 2`, docker du haut ; hauteur réglée à la souris, REAPER la garde).
- Undo / Redo (40029 / 40030, info-bulle = `Undo_CanUndo2`), M / S allumés si une piste est mute /
  solo (clic : 40339 / 40340), R / W = override global d'automation (`SetGlobalAutomationOverride` :
  1 = Read, 4 = Latch, -1 = aucun), Snap (1157), grille du projet (`GetSetProjectGrid`, menu Windows
  natif : une barre basse ne peut pas contenir un menu ImGui), fenêtres à droite par leurs actions
  (`NamedCommandLookup("_RVF_STUDIO_...")`, état coché = `GetToggleCommandState`). Les actions passent par
  `PostMessage(GetMainHwnd(), WM_COMMAND, cmd)` (traité hors rendu, comme un raccourci : fermer une
  fenêtre pendant le rendu d'une autre a planté). Icônes Steinberg : `#undo`, `#redo`, `#grid`,
  `#zoneLeft`, `#editorWin` (rvf Editor, flottant), `#zoneBottom` (Transport), `#mixer`, `#audioConn`,
  `#settings`.
- Fenêtres indépendantes (`View::IsStandalone`, Settings) : fenêtre à elles, propriétaire REAPER, jamais
  dockées ; position / taille dans `<Ident>_rect` (ExtState), remise dans l'écran à l'ouverture.
- Outils de la souris façon Cubase (`core/MouseTools`) : Object Selection, Range, Split, Glue, Erase, Zoom,
  Mute, Draw. REAPER n'a pas d'outil global : un outil réécrit quelques mouse modifiers (sans touche,
  et Alt pour le Zoom) dans `MM_CTX_ITEM`, `MM_CTX_ITEM_CLK`, `MM_CTX_TRACK`, `MM_CTX_TRACK_CLK`
  (`SetMouseModifier`, libellés non localisés relevés dans reaper.exe : « Select razor edit area »,
  « Marquee zoom », « Draw an empty MIDI item », « No action »). Les clics de Split / Glue / Erase / Mute /
  Zoom lancent nos actions `_RVF_STUDIO_TOOLDO_*`, qui agissent sous la souris (`GetItemFromPoint`, temps =
  début de la vue + x client de l'arrange / `GetHZoomLevel`, aimanté par `SnapToGrid` si Snap). Glue =
  item cliqué + item suivant de la piste, puis « Glue items, ignoring time selection » (identifiant vérifié
  par son nom). Les réglages de l'utilisateur sont lus (`GetMouseModifier`) en quittant Object Selection,
  gardés dans l'ExtState `mouse_tool_saved` et rétablis avant chaque outil ; outil courant : `mouse_tool`.
  Icônes Steinberg : `#toolSelect`, `#toolRange` (E049), `#toolSplit`, `#toolGlue`, `#erase`, `#toolZoom`
  (E050), `#toolMute`, `#toolDraw`.

### Add Instrument Track (`views/AddTrackView`) et sorties d'instrument (`core/InstrumentOutputs`)
- Bouton piano de la toolbar → action `RVF_STUDIO_ADD_INSTRUMENT_TRACK` → dialogue indépendant façon
  Cubase (`IsStandalone`, `DefaultSize` 470×450) : Instrument (instruments de `slots::Installed()`, menu
  Windows natif par éditeur : `ui::NativeMenu`, `platform/NativeMenu.h`, jamais coupé), Input Routing
  (`I_RECINPUT` MIDI : toutes les entrées, clavier virtuel, chaque entrée, None), Output Routing (Master,
  bus de sortie d'Audio Connections, pistes Group / FX puis toutes : `trk::SetOutputTo` /
  `SetOutputToBus`), Name, Track Color (`GR_SelectColor`, clic droit = aucune), Count. Pas d'« Event
  Type » : REAPER n'a qu'un seul type d'item MIDI. Création après la frame : après la dernière piste
  sélectionnée, instrument en tête de chaîne, type « instrument », monitoring, 1re piste armée et
  sélectionnée. Dernier instrument retenu (ExtState `addtrack_fx`).
- Icône sorties (en-tête des pistes instrument dont le plugin a plus de 2 sorties) : menu « Out 3/4... »
  coché = actif. Activer la paire k : `I_NCHAN` ≥ 2k+2, broches de sortie 2k, 2k+1 du plugin sur ces
  canaux (`TrackFX_SetPinMappings`), envoi au master / parent limité à 1/2 (`C_MAINSEND_NCH` = 2, et le
  send « Output » à 1/2), nouvelle piste « <nom> 3/4 » après l'instrument (après son dossier s'il en est
  un) avec une réception post-FX pré-fader, sans MIDI ; marquée `P_EXT:rvf_outof` / `rvf_outpair`.
  Désactiver = supprimer cette piste.
- Les pistes de sortie sont des **enfants dessinés**, pas un dossier REAPER : dans un dossier, l'audio des
  enfants entre dans la piste parente AVANT ses effets (l'instrument l'écraserait) et formerait une
  boucle parent → réception → enfant → parent. `BuildTrackLayout` les décale sous l'instrument
  (`TrackRow::outputOf`, bande de couleur de l'instrument) tant qu'elles le suivent. Clic sur l'icône de
  l'instrument = replier / déplier (`P_EXT:rvf_outfold`) : `SyncFolderVisibility` les masque comme les
  enfants d'un dossier replié (`B_SHOWINTCP`, marque `rvf_foldhid`). Activer une sortie déplie.

### VariAudio maison (`core/VariAudio`, section « PitchLab » de l'Inspector — nom affiché, VariAudio reste le nom dans le code, `DrawVariAudio` dans `views/LowerZone`)
- Module de l'éditeur (`lowerzone::Module::VariAudio`, nom mémorisé « variaudio ») pour les items audio. Section ouverte =
  l'éditeur montre la vue VariAudio à la place de la forme d'onde (qui reste en filigrane).
- Analyse : source lue en mono à 11025 Hz sur le thread principal (`PCM_source::GetSamples`, plage utilisée par l'item),
  puis thread de fond : YIN (fenêtre 384, période 10..230 échantillons = 48..1100 Hz, seuil 0,15, interpolation
  parabolique), niveau long (35 ms) et court (12 ms), lissage médian 5 trames + sauts d'octave, segments = voisé continu,
  coupé sur écart durable > 0,8 demi-ton (4 trames) ou attaque (niveau court + 6 dB après un creux), > 50 ms. Cache par
  GUID de prise, en temps de la SOURCE ; refait si la source ou la plage change. `vari::Shutdown` attend les threads.
  Vérifié hors de REAPER sur signaux synthétiques (erreur < 1,2 cent de 82 à 880 Hz, legato et vibrato bien découpés).
- Édition : par segment `{shift, quant, straight}` (`P_EXT:rvf_vari` de la prise, segment repéré par son début dans la
  source à 30 ms près), gamme dans `P_EXT:rvf_vari_scale`. Décalage = shift + quant × (note juste − hauteur décalée) ;
  par trame + straight × (hauteur moyenne − hauteur de la trame). Glisser / flèches = shift accroché (demi-ton ou gamme
  avec Snap Pitch Editing), quant remis à 0. Réglages en mémoire pendant un geste, `vari::Commit` au relâchement
  (après la frame) : P_EXT, enveloppe « Pitch » de la prise (créée par la commande « Take: Toggle take pitch envelope »,
  item seul sélectionné le temps de la commande), points en temps de l'item, retour à 0 (8 ms) autour des segments
  corrigés, un point toutes les 2 trames si Straighten ; algorithme élastique Soloist (`I_PITCHMODE`). Annulable.
- Amount (slider de la section, comme Correct Pitch : sélection ou tous) : `Edit::amount` (6e champ de `rvf_vari`,
  défaut 1) multiplie le résultat du segment (shift, Correct Pitch, Straighten) ; glisser / flèches le remettent à 1.
- Coupes : Alt+clic sur un segment = coupe à la souris (chaque partie > 50 ms) ; Alt+clic sur une coupe manuelle =
  recoller. Coupes en temps de la source dans `P_EXT:rvf_vari_cuts`, appliquées aux notes détectées (`baseNotes`) par
  `SyncCuts` dans `vari::Get` (hauteur des parties recalculée sur leurs trames) ; la seconde partie reprend les réglages.
- Comparaison : « Bypass All » / « Bypass Selected » (barre d'outils de l'éditeur, icône power, et dans la section) = enveloppe Pitch inactive
  (ligne `ACT` de son état, points gardés), `P_EXT:rvf_vari_off` ; « Bypass Selected » = `Edit::off` par segment
  (5e champ de `rvf_vari`), segment sauté par `Commit`. Segments désactivés en gris, à leur hauteur d'origine ;
  glisser / flèches réactivent le segment. Coin blanc = hauteur réglée à la main.
- Vue : échelle verticale en pixels par demi-ton (`g_vaRowH`, 3 à 40 px × échelle, la même pour tous les items ;
  0 = cadrage auto, rétabli par Fit). Alt+molette = zoom autour de la note sous la souris ; Maj+molette et glisser au
  bouton du milieu = défilement dans 0..127. Zoom horizontal borné à 2 px/s minimum (sauf cadrage d'un très long item).
- Touches gardées par le rvf Editor quand VariAudio est ouvert (`LowerZoneView::WantsKey`) : flèches haut / bas, Suppr,
  Retour arrière, Échap, Ctrl+A. La Left Zone se redessine sur `vari::Signature` (analyse, réglages, sélection).

### Inserts (`views/FxChainUI`, `core/FxSlots`)
- Slots numérotés façon Cubase (`P_EXT:rvf_slots`), mêmes gestes dans le Channel et la MixConsole :
  glisser = déplacer (slot occupé : échange), **Ctrl+glisser = copier**, glisser sur **une autre piste**
  (autre tranche de la même fenêtre) = copier (`slots::CopyToSlot`, `TrackFX_CopyToTrack`, réglages
  compris ; après la frame), relâché hors des slots = retirer. L'état du glisser est partagé par les
  tranches (`FxChainUI::m_drag`, statique) et lié à la fenêtre d'origine (contexte ImGui) : la même
  piste affichée ailleurs ne le traite pas. Pas de glisser entre deux fenêtres (Channel → MixConsole).

### Side-chain (`core/SideChain`, `views/SideChainView`)
- Bouton side-chain sur les slots des plugins qui ont des entrées auxiliaires (`TrackFX_GetIOSize`,
  plus de 2 entrées) : orange quand des sources arrivent, sinon visible au survol. Il ouvre la fenêtre
  « Side-Chain Routing » façon Cubase (aussi par le menu du slot) : une ligne par source (on/off =
  `B_MUTE`, type pré / post-fader = `I_SENDMODE`, niveau, aller à la piste, supprimer) et « Add
  Side-Chain Source » (liste des pistes avec recherche ; ni la piste elle-même ni ses dossiers parents).
- Routage REAPER, sans plugin ajouté : la piste passe à assez de canaux (`I_NCHAN`, `C_MAINSEND_NCH = 2`
  si elle était stéréo), les broches auxiliaires 3/4 du plugin vont sur une paire libre (3/4, 5/6...
  selon les autres plugins et les sorties d'instrument), chaque source est un envoi vers cette paire
  (`I_DSTCHAN`, `|1024` = mono si le plugin n'a qu'une entrée auxiliaire, pré-fader, sans MIDI). Les
  autres plugins ne lisent ni n'écrivent plus cette paire (broches retirées) ; un plugin VST3 ouvert en
  multicanal par « Auto » (Pro-Q 4 en 5.1 sur une piste à 6 canaux) repasse en stéréo
  (`channel_config`). Broches side-chain repérées par leur nom (`in_pin_X` : « Sidechain », « Aux »,
  « SC »), sinon celles qui suivent l'entrée principale. La fenêtre affiche le problème éventuel
  (`sidechain::Problem`) en rouge ; clic = réparer. Paire notée dans
  `P_EXT:rvf_sc_<GUID du FX>` ; les sources = les réceptions de la piste vers cette paire.

### Modulators (`core/Modulators`, `core/ReaperModulation`, `views/ModulatorsView`)
- Modèle orienté source (un modulateur, N connexions), noms des
  Modifiers de Tracktion, sans API REAPER ; enregistré par piste dans `P_EXT:rvf_mods`.
- `modrp::Commit` traduit vers REAPER (orienté destination) : `param.X.lfo/acs/mod.*` (LFO, Random,
  Envelope Follower), valeur de repos (Macro Knob), automation items « rvf mod ... » en boucle (Step,
  Shaper, Attack Decay, Morph, Wavefold, et LFO sur le volume / pan). Appelé hors du dessin
  (`deferred::Post`) : sans point d'annulation pendant un réglage, avec à la fin du geste.

### Charge audio et latence (`core/AudioPerf`, `core/DelayComp`)
- Charge temps réel par `Audio_RegHardwareHook`, charge moyenne des threads audio de REAPER, dropouts
  par `GetUnderrunTime` (indicateur du Transport).
- Latence des plugins : `TrackFX_GetNamedConfigParm "pdc"` ; Prevent Anticipative FX = `I_PERFFLAGS & 2`
  (indispensable pour un ReaInsert). Le master ne sauvegarde pas ce drapeau dans le .RPP : ligne
  `RVF_MASTER_PERF` écrite par l'extension (`projectconfig` dans main.cpp).

### Channel EQ (`core/ChannelEq`, `views/ChannelEqView`)
- EQ de voie façon Cubase sur un ReaEQ d'origine (pas de plugin maison) placé en tête de chaîne et renommé
  « Channel EQ » : 6 bandes (LO, LMF, HMF, HI, HP, LP à 12 dB/oct), Global Gain = Gain du Pre. Créé au
  premier réglage ; état lu dans `vst_chunk` (valeurs exactes), écrit par les paramètres (dichotomie sur
  le texte formaté). Hors des slots d'inserts : `slots::Assign` lui donne le slot 0 (`pinned`).
- Vignette en haut du Channel (`ceqview::DrawThumb`), fenêtre autonome `rvfStudio_ChannelEq`.

### Actions différées
`deferred::Post(std::function<void()>)` : tout ce qui modifie le projet depuis le dessin (supprimer,
déplacer, menus) est exécuté après la frame.

### Caches du dessin (performances)
Ce qui est relu à chaque image est mis en cache, invalidé par `GetProjectStateChangeCount` (et l'onglet
de projet) ou par une empreinte légère :
- `ceq::Read` : état du Channel EQ relu seulement si un paramètre de ReaEQ, le bypass ou le projet change.
- `FxChainUI` : slots, noms et side-chain des inserts par piste (le bypass reste lu en direct).
- `core/MidiCache` : notes MIDI d'une prise (clé `MIDI_GetHash` + état du projet), en temps projet.
- `trk::OutputTrack` / `InputTrack`, `instout::ActiveMask`,
  `exportmix::HasHardwareInserts` (au plus 1 fois/s).
- `PeaksCache` : formes d'onde oubliées après 10 s sans affichage, recalculées si la source change.
- Hitpoints : analyse gardée tant que source, début, vitesse et longueur de la prise ne changent pas.

### Formes d'automation (`core/ShapeLogic`, `core/ShapeStore`)
- `ShapeLogic` (pur, sans REAPER) : formes normalisées (t, v entre 0 et 1, forme de segment REAPER,
  tension), formes d'usine générées, `Evaluate` / `Resample` (vignettes), `ToEnvelope` / `FromEnvelope`
  (temps projet, plage de l'enveloppe ; l'échelle fader est appliquée par l'appelant), JSON.
- `ShapeStore` : formes utilisateur dans `<ressources>/rvfReaperLayout/Shapes/<catégorie>/<nom>.json`.
- `views/ShapesView` : fenêtre indépendante « Automation Shapes » (navigateur : recherche, catégories,
  vignettes, menu clic droit), action `RVF_STUDIO_SHAPES`, bouton de la Toolbar.
- Glisser d'une forme vers une lane : état partagé `views/ShapeDrag.h` (ShapesView le démarre et dépose,
  `ArrangeView::DragShapeGhost` trouve la lane et dessine le fantôme), création par `core/AutoItems`
  (`InsertShape`, plage de l'enveloppe par `Range`).
- Automation items dans la vue : barres de titre (`ArrangeView::DrawAutoItemBars`) et gestes / poignées
  (`views/ArrangeAutoItems.cpp`), zones pleines au milieu du trou de la lane.
- Panneau de l'item sélectionné en bas de `ShapesView` ; fonctions d'item (trouver, sélectionner, copier,
  remplacer la forme, tension, enregistrer) dans `core/AutoItems`.
- Fonction optionnelle `AUTOITEMS`.

### Données d'extension (`core/ExtData`)
`ext::Get(piste ou prise, "P_EXT:...")` lit la valeur par le pointeur de REAPER (`GetSetMediaTrackInfo`,
`GetSetMediaItemTakeInfo`) : jamais `GetSetMediaTrackInfo_String(..., false)` dans un tampon de taille
fixe (REAPER copie sans limite → débordement, crash 0xC0000409). `ext::Flag` pour les drapeaux « 1 »,
`ext::Set` pour écrire.

### Utilitaires communs (`core/ActionLookup`, `core/ChunkUtil`, `core/Guids`, `core/PathUtil`)
À utiliser plutôt que d'en recopier une version locale (relecture du 09/12/2026) :
- `actions::Known(id, "English name")` : action native par son identifiant numérique, vérifié par son nom
  anglais (indépendant du pack de langue) ; `actions::FirstContaining({...})` : recherche par morceaux de
  nom, dans une table construite une fois.
- `chunk::Base64Encode / Base64Decode`, `chunk::GetTrackChunk`.
- `guid::FxGuid / FxIndex / TrackGuid / TrackByGuid`.
- `path::Wide / Narrow` (UTF-8 ⇄ UTF-16).
- Menu natif différé : `platform/NativeMenu.h` (paramètre `align` pour un menu au-dessus de la souris).

### Thème et réglages
- `theme::col::X` et `theme::metric::X` sont des `inline` modifiables. Le registre
  (`ColorSettings()`, `MetricSettings()`) les expose dans Settings et les sauvegarde (ExtState
  `theme_colors`, `theme_metrics`). `theme::Generation()` déclenche le restyle (polices rechargées
  quand l'échelle change).
- Police d'icônes externe (Steinberg Icons, fichier choisi par l'utilisateur) : `ExternalGlyph` fait
  la correspondance icône Lucide / libellé / clé `#nom` → code Steinberg. Sans elle, icônes Lucide.
- Tranches de la MixConsole : `StripTint` surcharge temporairement des couleurs du thème avec une
  teinte de la couleur de piste (proportions mesurées sur Cubase), puis les rétablit.

### Hooks de commandes REAPER (`main.cpp`, `hookcommand2`)
- « View: Toggle track zoom to minimum height » : remplacé par notre hauteur minimale (hauteurs
  précédentes dans `P_EXT:rvf_prevh`).
- « Insert virtual instrument on new track » : la piste créée est marquée instrument.
- Les actions natives sont retrouvées par leur nom (`kbd_getTextFromCmd`), pas par numéro.

### Crash recorder (`core/CrashLog`)
`SetUnhandledExceptionFilter` + gestionnaire vectorisé ; log écrit d'abord, minidump écrit par un
thread créé à l'avance (`rvfCubaseLayout_crash.log` / `.dmp` dans le dossier de ressources REAPER, copies
`.prev.*`). `crash::Note(...)` garde les dernières actions, `crash::Phase` la phase de rendu.
Le Release produit un `.pdb` (`build/Release`, `/Zi` + `/DEBUG /OPT:REF /OPT:ICF` : même code machine) :
l'« Offset » du log est une RVA de la DLL, à résoudre avec dbghelp (`SymFromAddr` /
`SymGetLineFromAddr64`, module chargé à une base quelconque + offset) tant que la DLL n'a pas été
recompilée.
- Piège : une vue ne doit pas appeler ImGui hors de son contexte. `DockWindow::Render` met le contexte
  de la fenêtre avant `IsAnimating` / `NeedsRender` (ArrangeView lit `ImGui::GetTime`) ; après la
  fermeture d'une fenêtre, le contexte courant peut être nul.

## Données sauvegardées

### Identifiants gardés de l'ancien nom (compatibilité)

Le projet s'appelait rvfStudio. Ces identifiants enregistrés par REAPER ont **gardé l'ancien nom**
pour ne pas perdre les réglages, raccourcis et positions de fenêtres déjà en place :
- section ExtState **`rvfStudio`** (fichier `reaper-extstate.ini`) ;
- identifiants de fenêtres `rvfStudio_LeftZone`, `rvfStudio_Arrange`, `rvfStudio_MixConsole`...
  (positions de docking dans `reaper.ini`) ;
- identifiants d'actions `RVF_STUDIO_*` (raccourcis clavier, barres d'outils).
Les clés `P_EXT:rvf_*` des pistes ne contiennent pas le nom. Tout le reste (DLL, actions affichées,
annulations, journal de crash, projet CMake) s'appelle rvfCubaseLayout, sauf deux dossiers qui gardent un ancien
nom : `rvfReaperLayout\Shapes` et `FXChains\rvfReaperLayout`.

### Réglages globaux (ExtState section `rvfStudio`, persistants)

| Clé | Contenu |
|---|---|
| `ui_scale`, `mix_scale` | taille d'interface, taille propre à la MixConsole |
| `theme_colors`, `theme_metrics`, `meter_stops`, `icon_font` | couleurs, métriques, zones des vu-mètres, police d'icônes |
| `meter_follow` | mode des vu-mètres qui suit le nombre de canaux |
| `wave_outline` | formes d'onde en contour (`1`) ou pleines |
| `midi_vel_h`, `midi_tools`, `midi_lanes` (`midi_lane` : ancienne clé) | éditeur MIDI : part de la lane Velocity ; outil, Snap, Q |
| `hp_midi`, `hp_vel_lane` | hitpoints -> MIDI : `fixe vélocité note longueur destination`, lane de vélocité affichée |
| `lz_panes`, `lz_channel_w`, `lz_tab`, `ch_sections`, `ch_heights`, `insp_sections`, `insp_item_section`, `insp_midi_section` | Left Zone : panneaux, largeur, onglet, sections ouvertes, hauteurs |
| `mix_show`, `mix_open`, `mix_heights`, `mix_master_w`, `mix_rack_h`, `mix_panel` | MixConsole : sections, hauteurs, largeur du master, séparateur rack / fader, panneau |
| `mix_zone_strip`, `mix_zone_w` | MixConsole : largeur des tranches par zone, largeur des zones gauche / droite (-1 = automatique) |
| `rvfStudio_MixConsole_fullscreen`, `..._fullscreen_rect` | plein écran de la MixConsole et son écran |
| `io_in`, `io_out` | bus d'Audio Connections : `canaux|port|nom;...` (nom échappé `%XX` pour `% ; |`) |
| `io_fx` | External Effects : `canaux|envoi|retour|délai ms|gain envoi|gain retour|nom;...` |
| `audioconn_tab`, `audioconn_sized` | Audio Connections : onglet, taille de première ouverture faite |
| `picker_filters` | filtres du sélecteur de plugins |
| `transport_modes` | formats de temps du transport |
| `<Ident de la vue>` | fenêtre ouverte (rouverte au lancement) |

### Par projet (ProjExtState section `rvfStudio`, et ligne d'extension)

| Clé | Contenu |
|---|---|
| `cdc_fx` | GUID des plugins bypassés par Constrain Delay Compensation (`|`) |
| `export` | réglages de la fenêtre Export Audio Mixdown |
| `RVF_MASTER_PERF n` | ligne du .RPP (pas un ExtState) : `I_PERFFLAGS` du master |

Palette : section ExtState `rvf_ColorPalette` (clés `palette`, `pal_*`), partagée avec l'ancien script.

### Par piste, dans le projet (`P_EXT:` de la piste)

| Clé | Contenu |
|---|---|
| `rvf_slots` | position des inserts dans les slots numérotés |
| `rvf_sends_bypass` | état des sends coupés |
| `rvf_notes` | Notepad (Inspector et MixConsole) |
| `rvf_midimap`, `rvf_drum_rows`, `rvf_drumq` | MIDI Map de la piste (`none` / `gm` / `track` ; absente : anciennes clés `rvf_drum`, `rvf_drum_names`), `named` = rangées des sons nommés, Snap par son (`hauteur:indexQ ...`) |
| `rvf_type`, `rvf_type_was` | type de piste choisi (instrument / fx / group), ancien type après suppression du dernier instrument |
| `rvf_in`, `rvf_out` | GUID de la piste source / cible quand l'entrée / la sortie est une autre piste (réalisées par des sends) |
| `rvf_mixzone` | zone de la tranche dans la MixConsole (`L` / `R`, absent = centre) |
| `rvf_foldhid` | piste masquée parce que son dossier est replié |
| `rvf_prevh` | hauteur avant « hauteur minimale » |
| `rvf_sc_<GUID du FX>` | canal (0-based) de la paire side-chain de ce plugin |
| `rvf_eq` | GUID du ReaEQ « Channel EQ » de la piste |

### Par prise, dans le projet (`P_EXT:` de la prise)

| Clé | Contenu |
|---|---|
| `rvf_hp` | Hitpoints : `actif threshold intensity minlen beats edit note` |
| `rvf_hp_off` | positions (relatives à l'item) de hitpoints détectés déplacés ou supprimés à la main : la détection ne les recrée plus |
| `rvf_hp_vel` | vélocités réglées à la main dans la lane de vélocité : `temps vélocité ...` |

## Actions enregistrées

| Identifiant | Nom dans la liste d'actions |
|---|---|
| `RVF_STUDIO_LEFTZONE` | rvfCubaseLayout: Show/hide Left Zone (Channel + Inspector) |
| `RVF_STUDIO_CHANNEL` / `RVF_STUDIO_INSPECTOR` | rvfCubaseLayout: Show/hide Channel / Inspector |
| `RVF_STUDIO_TRACKLIST` | rvfCubaseLayout: Show/hide Tracks + Timeline (arrange view) |
| `RVF_STUDIO_MIXCONSOLE` | rvfCubaseLayout: Show/hide MixConsole (replaces REAPER's mixer) |
| `RVF_STUDIO_TRANSPORT` | rvfCubaseLayout: Show/hide Transport (replaces REAPER's) |
| `RVF_STUDIO_SETTINGS` | rvfCubaseLayout: Settings (UI size, heights, colors) |
| `RVF_STUDIO_TOGGLE_MONITOR` | rvfCubaseLayout: Toggle input monitoring for selected tracks (marche / arrêt, état coché = 1re piste sélectionnée) |
| `RVF_STUDIO_UI_BIGGER` / `_SMALLER` / `_RESET` | taille d'interface |
| `RVF_STUDIO_LOWERZONE` | rvfCubaseLayout: Show/hide Editor (rvf Editor window) |
| `RVF_STUDIO_AUDIOCONNECTIONS` | rvfCubaseLayout: Show/hide Audio Connections (input / output buses) |
| `RVF_STUDIO_TOOLBAR` | rvfCubaseLayout: Show/hide Toolbar (top) |
| `RVF_STUDIO_EDIT_ITEM` | rvfCubaseLayout: Edit item (open in the rvf Editor) : mise sur le double-clic d'un item tant que Tracks + Timeline est ouverte (`tools::SyncDoubleClick`, case dans Settings) |
| `RVF_STUDIO_TOOL_OBJECT` ... `_DRAW` | rvfCubaseLayout: Tool - Object Selection / Range Selection / Split / Glue / Erase / Zoom / Mute / Draw (état coché = outil courant ; Cubase : touches 1 à 8, à assigner) |
| `RVF_STUDIO_TOOLDO_SPLIT` / `_GLUE` / `_ERASE` / `_MUTE` / `_ZOOMIN` / `_ZOOMOUT` | actions sous la souris, posées sur le clic d'un item par les outils |
| `RVF_STUDIO_SPLIT_HOVERED` | rvfCubaseLayout: Split event under mouse at mouse position (S key) — à assigner à S / Alt+X à la place de 40012 ; partie gauche sélectionnée |
| `RVF_STUDIO_IMPORT_PTX` | rvfCubaseLayout: Import Pro Tools session (.ptx, experimental)... |
| `RVF_STUDIO_REMOVE_SILENCE` / `_SETTINGS` | rvfCubaseLayout: Remove silence from selected events / Remove silence settings... (icône de la Toolbar : clic / clic droit) |
