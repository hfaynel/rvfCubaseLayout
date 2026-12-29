# rvfCubaseLayout

A REAPER extension (C++17, Dear ImGui; Direct3D 11 on Windows, Metal on macOS) that gives REAPER a different look and workflow
(track list, inspector, mixer, transport, editors) while keeping REAPER's behaviour. REAPER remains the engine (audio, plugins, routing, project)
and the only source of truth. Every control reads REAPER's state and writes through its API. No JSFX or custom
plugin is ever added to your tracks.

![Tracks + Timeline, with the Left Zone, the Toolbar and the Transport](docs/images/tracks-timeline.jpg)
*Tracks + Timeline, with the Left Zone, the Toolbar and the Transport.*

**Unofficial and independent:** not affiliated with Cockos (REAPER), Steinberg, Avid or any other DAW maker.
Cubase is a trademark of Steinberg Media Technologies GmbH. Pro Tools is a trademark of Avid Technology, Inc. The REAPER name and logo belong to Cockos Incorporated.
How the code is built: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) (in French).

---

## Installation

Requirements: REAPER 7 on Windows 10/11 (64-bit), or on macOS 11 or later (Apple Silicon and Intel, experimental).

Download the files from the [Releases](https://github.com/hfaynel/rvfCubaseLayout/releases) page.

### Windows

1. **Close REAPER.**
2. Run `rvfCubaseLayout_setup_<version>.exe`, or copy `reaper_rvfCubaseLayout.dll` into REAPER's `UserPlugins` folder yourself:
   - standard install: `%APPDATA%\REAPER\UserPlugins`;
   - any install: in REAPER, *Options > Show REAPER resource path in explorer/finder*, then open
     `UserPlugins`;
   - portable install: `<REAPER folder>\UserPlugins`.
3. Start REAPER and follow the first steps below.

The files are not signed, so Windows may show a SmartScreen warning. If you prefer, [build it from source](#build-windows-visual-studio-2022).

### macOS (experimental)

1. **Quit REAPER.**
2. Unzip `rvfCubaseLayout_mac_<version>.zip` and copy `reaper_rvfCubaseLayout.dylib` into
   `~/Library/Application Support/REAPER/UserPlugins` (in the Finder: *Go > Go to Folder*).
3. The build is not notarized by Apple, so macOS blocks it after a download. If you trust it, run this in Terminal:

   ```sh
   xattr -d com.apple.quarantine ~/Library/Application\ Support/REAPER/UserPlugins/reaper_rvfCubaseLayout.dylib
   ```

   Or [build it from source](#build-macos).
4. Start REAPER and follow the first steps below.

What is different on macOS: animations run at about 30 frames per second (60 on Windows). It has been checked on one Mac only
(Apple Silicon), by automated tests: windows, drawing, playback, project loading. The mouse and keyboard have not been tested by hand
yet, so please report what does not work.

## First steps

Every action name starts with `rvfCubaseLayout:`, so type `rvfCubaseLayout` in the filter of the Action List (press `?` in REAPER) to see them all.

1. **Start REAPER.** The Hub opens. Click *Create Empty Project*, or pick a recent project.
2. **Open the main windows.** In the Action List, run these five actions, once each (running one again hides its window):
   - `rvfCubaseLayout: Show/hide Tracks + Timeline (arrange view)`
   - `rvfCubaseLayout: Show/hide Transport (replaces REAPER's)`
   - `rvfCubaseLayout: Show/hide MixConsole (replaces REAPER's mixer)`
   - `rvfCubaseLayout: Show/hide Toolbar (top)`
   - `rvfCubaseLayout: Show/hide Left Zone (Channel + Inspector)`
3. **Use the Toolbar from now on.** The buttons at its right end show and hide the other windows, including the Editor. A lit button means the window is open.
4. **Put the windows in place.** On a new REAPER, they open as tabs at the bottom, and a message in the console reminds you to move them:
   - drag the *rvf Left Zone* tab out, then right-click its tab and choose *Docker position > left*;
   - do the same with *rvf Toolbar* and choose *top*.
5. **Double-click an item** to open it in the rvf Editor, audio or MIDI. If you prefer REAPER's own double-click, untick it in *Settings > Interface*. An action you assigned yourself in REAPER's Mouse Modifiers is kept.
6. **Adjust the size** if everything looks too small or too big: run **Increase UI size** or **Decrease UI size**, or open *Settings* with the last button of the Toolbar.

You only do this once: REAPER remembers the positions, and the windows come back at the next start.

To go back to REAPER's own look, run the same *Show/hide* actions again.

| To open | Run this action |
|---|---|
| Toolbar | `Show/hide Toolbar (top)` |
| Track list and timeline | `Show/hide Tracks + Timeline (arrange view)` |
| Channel strip and Inspector | `Show/hide Left Zone (Channel + Inspector)` |
| Transport | `Show/hide Transport (replaces REAPER's)` |
| Mixer | `Show/hide MixConsole (replaces REAPER's mixer)` |
| Audio and MIDI editor | `Show/hide Editor (rvf Editor window)` |
| Start window | `Show Hub (open recent project, template...)` |
| Settings | `Settings (UI size, heights, colors)` |

Optional: assign the mouse tool actions (*Tool - Object Selection* ... *Tool - Draw*) to keys 1 to 8.

### Icons

The extension uses its own **rvf icons**, built into the DLL (sources in `tools/icons/`). In
**"rvfCubaseLayout: Settings"**, section **Icons**, **Icon size** scales every icon and **Button letters**
scales the M, S, R, W and e letters on the buttons.

### Building from source

See [Build](#build-windows-visual-studio-2022) below.

---

## Main windows

### Tracks + Timeline
Action "Show/hide Tracks + Timeline (arrange view)". The view sits pixel-exact on top of REAPER's
TCP, ruler and arrange view.
- **REAPER's behaviour is kept.** The timeline, the ruler and the scrollbars pass the mouse through.
  Moving, trimming, fades, zoom and snapping follow your REAPER mouse modifiers and shortcuts.
- **Automation lanes** are drawn and edited by REAPER itself, through a hole in our view.
- **Track list:**
  - grouped headers: [M S] name, [volume] [arm / monitor], [R W];
  - track icon and number, mini volume fader, track colour;
  - folders with colour bars;
  - dragging a header moves tracks into a folder, or before or after a track;
  - pinned tracks, Visibility, height by mouse, "All tracks to minimum / normal height".
- **Track types** (audio, instrument, MIDI, FX, Group, folder): an icon and a "Track type" menu.
- **Instrument tracks:**
  - a keyboard button opens the plugin;
  - multiple outputs (Out 3/4...) appear as output tracks drawn under the instrument.
- **Global tracks** (Signature / Tempo), shown on REAPER's master track.
- **Items:**
  - waveform, MIDI notes and fades;
  - a per-item mini volume fader;
  - the event volume curve (Draw: points or freehand; Erase);
  - hitpoints, and a PitchLab badge.
- **Rubber-band selection** with a right-click drag.
- **Ruler:** bars, cycle band, markers and regions.
- **Cursors:** the edit cursor and the play cursor.
- **Scrollbars** driven by the extension.
- **Track context menu:**
  - Color children;
  - Move to new folder;
  - Disable / Enable track;
  - Freeze Channel (with Tail Size);
  - Prevent Anticipative FX;
  - Export track.

### Left Zone: Channel + Inspector + Visibility
Action "Show/hide Left Zone". It is docked on the left. There are also separate
Channel and Inspector actions.
- **Channel** (the strip of the selected track):
  - **Channel EQ** thumbnail;
  - **Pre** section: High-Cut, Low-Cut, Gain, Phase;
  - **Inserts:**
    - 16 numbered slots, gaps allowed;
    - drag to move; Ctrl+drag to copy; drag to another track to copy it there; drop outside to remove;
    - bypass, Ctrl+click, Alt+click;
    - a side-chain button on plugins with auxiliary inputs;
    - **Inserts presets**: right-click the power button of the Inserts section to save, load or add a preset
      (the slot numbers are kept);
    - **M/S Inserts** (right-click an empty slot, or the plugin picker): a REAPER container with the stock JS
      Mid/Side Encoder and Decoder, a Mid chain and a Side chain (own green colour; click the rack to fold it, drag a plugin onto another to swap them), shown one under the
      other below the slot: each chain grows by one slot per plugin (+ to add; click, Ctrl / Alt+click,
      power and menu work as on an insert slot).
  - **Sends**: orange = post-fader, blue = pre-fader, level shown as the box fill;
  - M S, arm / monitor, R W, pan;
  - fader, meter, peak hold.
- **Track Inspector:**
  - M S R W, arm, monitor, phase, insert bypass;
  - volume, pan, track delay;
  - **Routing:**
    - input: audio, or MIDI with a channel row;
    - output: Master, a bus or a track;
  - Notepad;
  - Freeze (snowflake);
  - **MIDI Map** (MIDI tracks), described under the MIDI editor.
- **Event Inspector:** selecting an item shows its sections, with one open at a time:
  - **Definition:** Musical Mode, timebase.
  - **AudioWarp:** playrate, pitch, algorithm, warp markers.
  - **Hitpoints:**
    - detection: Threshold, Intensity, Minimum Length, Beats;
    - creates slices, groove, markers, regions, events, warp markers or MIDI notes.
  - **Ranges.**
  - **Process:** gain, Normalize, fades, Reverse, Invert Phase, Apply FX, Glue.
  - **PitchLab**.
- **Visibility:** the track tree; a checkbox shows or hides a track in the track list.

<p>
  <img src="docs/images/inspector-hitpoints.png" alt="Inspector: Hitpoints" height="560">
  <img src="docs/images/meter-colors.png" alt="Meter colors" height="560">
</p>

*Inspector: Hitpoints. Channel: meter colors.*

### MixConsole
Action "Show/hide MixConsole". It replaces REAPER's mixer, which stays hidden while the MixConsole is open.
- One strip per track, with everything the Channel has:
  - tinted with the track colour;
  - bands show the parent folders.
- Sections fold or show on every strip at once: Routing, Pre, Inserts, Sends, Notepad,
  Anticipative FX / Real-time FX.
- Left, centre and right pinned zones, each with its own strip width. The Visibility / Zones panel sets them.
- The master is pinned on the right:
  - channel count;
  - Mid / Side / L-R flip: quick listening checks, the mix itself is not changed.
- **Link Selected Channels** (right-click a strip): volume, pan, mute, solo, record, monitor and selection, as you choose.
  Uses REAPER's track groups.
- Toolbar:
  - global M S R W;
  - number of visible strips;
  - full screen;
  - "Mixer size" (0.75x by default).

### Transport
Action "Show/hide Transport". A bar docked at the bottom, in place of REAPER's transport.
- Record modes.
- Locators, loop, punch in/out, pre-roll.
- Cycle / Stop / Play / Rec.
- Two position displays: click to change the format, double-click to type a value.
- Tempo at the cursor, metronome, playback rate, master meter.
- **Audio performance**: real-time load, average load and a dropout counter.

### Toolbar
Action "Show/hide Toolbar". A bar docked at the top.
- Export (far left), Open Hub, Undo / Redo.
- **Project Bundle**: the project and its media in a `.zip`; right-click to load one.
- Global M S.
- **Q-Link**: a change on a selected track applies to all selected tracks.
- R W: global automation override.
- **Mouse tools:** Object Selection, Range, Split, Glue, Erase, Zoom, Mute, Draw.
  - REAPER has no global tool, so each tool rewrites a few mouse modifiers.
  - The mouse cursor shows the tool icon.
  - There is one action per tool, plus actions that act under the mouse.
- **Remove Silence**: click to cut the silences out of the selected audio items, right-click for the settings.
- Automation Follows Events.
- Snap and project grid.
- Add Instrument Track, Delay Compensation, Auto Fades, colour palette.
- The block from M S to the palette is centred in the bar.
- Buttons that open the extension's windows; a button is lit while its window is open.

### rvf Editor (lower zone)
Action "Show/hide Editor". The window can float or dock.
- **Audio:** sample editor with waveform, bar ruler and a dB scale per channel.
- **Hitpoints:**
  - threshold lines;
  - hitpoint velocity lane;
  - Fixed / Vel / Note settings.
- **PitchLab** (pitch editing):
  - analyses the voice into segments;
  - drag a segment by semitones or within the scale;
  - Correct Pitch / Straighten with Amount;
  - Alt+click cuts or joins segments;
  - Bypass All / Selected;
  - Scale Assistant;
  - Extract MIDI;
  - under the hood: a take Pitch envelope with the élastique Soloist algorithm.
- **MIDI editor** (see below).
- A shared editor toolbar, grouped into framed categories.

### MIDI editor

![MIDI editor in the rvf Editor](docs/images/midi-editor.jpg)

- **Grid and keyboard:** notes coloured by velocity; wheel zoom and scroll, Fit.
- **Tools:**
  - Object Selection, Draw, Erase, Trim, Split, Glue, Mute, Line;
  - Snap, Q (1/1 to 1/64, triplets), Quantize;
  - Move Up / Down by a semitone or an octave.
- **Clipboard:** Ctrl+C / X / V / D / A, Delete.
- **Controller lanes** (up to 4 stacked):
  - Velocity, Pitchbend, Aftertouch, CC, Program Change;
  - pencil, Line, eraser, point selection.
- **Acoustic Feedback:** notes play through the track's instrument, or a sine tone if there is none.
- **MIDI Map and diamond notes**:
  - sound list: M | Pitch | Instrument | Snap, with GM names or the track's note names;
  - per-sound Snap;
  - per-sound mute;
  - diamonds with the drumstick tool.

---

## Other windows and tools

| Feature | What it does |
|---|---|
| **Plugin picker** | Floating window to add or replace an insert. Multi-word search; filters: VST3 / CLAP / JS / VST, Effects / Instruments, effect type. A VST2 is listed only when no VST3 / CLAP version exists. External Effects are listed first |
| **Add Instrument Track** | Dialog: instrument, MIDI input, output, name, colour, track count |
| **Settings** | UI size (also Increase / Decrease / Reset UI size actions), heights, every theme colour, icon size, meter colours, per-window draw time, About page |
| **Channel EQ** | Channel EQ on a stock ReaEQ at the top of the chain: 4 bands, HP / LP, Pre gain, draggable curve, bypass. Floating 600 × 400 window that closes when the mouse leaves |
| **Side-Chain Routing** | Side-chain sources of a plugin (pre / post-fader, level). The REAPER routing (channels, pins, sends) is set up automatically |
| **Audio Connections** | Named input / output buses: mono, stereo, multichannel up to 7.1.4. External Effects through ReaInsert: ports, delay, gains |
| **Delay Compensation** | Latency of each plugin. Constrain Delay Compensation bypasses plugins above a threshold and restores them afterwards. Warning, with a Fix button, for a ReaInsert in anticipative mode |
| **Auto Fades** | Window for the fades of new items: auto fade-in / fade-out when editing, importing, recording, length, shape; auto crossfades, crossfade on split (length, position), crossfade shape, Equal Gain / Equal Power. Drives REAPER's own (global) settings. Apply to selected events, crossfade overlapping events |
| **Export Audio Mixdown** | Master or tracks (stems), range. Formats: WAV 16 / 24 / 32-bit float, or MP3 CBR / VBR. Real-time or offline. Constrain is released during the export |
| **Automation Shapes** | A library of automation shapes: Rises, Falls, LFO, Pumps, Gates, Swells, plus your own. Dropping a shape on a lane creates an automation item. Title bars, pools, handles, settings panel, Save to Shapes |
| **Modulators** | LFO, Envelope Follower, Step, Shaper, Macro and others on the plugin parameters of the selected track. Uses REAPER's parameter modulation and automation items |
| **Auto-Quantize (AQ)** | Action: recorded MIDI is quantized to the project grid (REAPER's input quantize on the armed tracks) |
| **Colour palette** | Palettes of 16 editable colours. Drop a colour on tracks, items, the track list or the MixConsole. Free colour: wheel, eyedropper, hex |
| **Hub** | Start window: recent projects, templates, search, Create Empty Project, Choose File, audio driver, "Show Hub at startup". Its size is remembered (1000 × 700 by default) |
| **DAWproject import** | Imports a `.dawproject` file (Cubase, Bitwig...), from the Hub or by action |
| **Pro Tools import** (experimental) | Opens `.ptx` / `.ptxt` sessions (Pro Tools 10 and later) from the Hub, by action or with *File > Open*: tracks, folders, audio clips, volume, pan, sends, tempo, markers. Not imported: fades, automation, MIDI notes, plugin settings, mutes. Tested on synthetic sessions only. See the report in the console |

---

## Miscellaneous

- **Keyboard.** REAPER shortcuts keep working on our windows. A window keeps only the keys it needs:
  Delete in editors, Esc / Enter in dialogs, arrows in PitchLab.
- **Rendering:**
  - full frame rate while you interact;
  - about 30 fps during playback;
  - almost nothing at rest;
  - never vsync on REAPER's UI thread;
  - the GPU device is recreated if it is lost.
- **Crash recorder.** `rvfCubaseLayout_crash.log` and `.dmp` are written in REAPER's resource folder. The log
  lists the last actions and the view being drawn.
- **ReaScript API:**
  - `rvf_ImportDAWproject`;
  - `rvf_PerfReset` / `rvf_PerfReport`: benchmarking.
- **Stored data:**
  - global settings: ExtState section `rvfStudio` (the extension's former name, kept for compatibility);
  - per project: ProjExtState;
  - per track or take: `P_EXT:rvf_*`. These follow projects and templates.
- **Icons:** the rvf icon font is built in (`tools/icons/`), with [Lucide](https://lucide.dev) icons for
  the rest (ISC license, `tools/LUCIDE_LICENSE.txt`).

## Build (Windows, Visual Studio 2022)

```bat
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The first command is needed only once. CMake fetches Dear ImGui (v1.91.9) and the REAPER SDK. The DLL is
`build\Release\reaper_rvfCubaseLayout.dll`. To copy it to `%APPDATA%\REAPER\UserPlugins` after each build, add
`-DRVF_DEPLOY=ON` to the first command and **close REAPER first**. For a portable REAPER, also add
`-DRVF_USERPLUGINS="D:/REAPER/UserPlugins"`.

## Build (macOS)

Needs Xcode and CMake 3.20 or later.

```sh
cmake -B build-mac -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-mac --target reaper_rvfCubaseLayout -j 8
```

The result is `build-mac/reaper_rvfCubaseLayout.dylib` (universal, signed ad hoc). Copy it to
`~/Library/Application Support/REAPER/UserPlugins`. Tested on Apple Silicon (REAPER 7.86, macOS 27). Details: [docs/MAC.md](docs/MAC.md) (in French).

## Automated test

```powershell
powershell -ExecutionPolicy Bypass -File tools\test\run_tests.ps1
```

On macOS: `tools/test/run_tests_mac.sh`.

Starts a separate REAPER with its own settings folder (`test-reaper` in the build folder), loads the built extension, runs the checks of
`tools/test/rvf_tests.lua` and prints a report. Your own REAPER settings are not used or changed.

## License

MIT, see [LICENSE](LICENSE). Third-party software: [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Source tree

```
src/main.cpp     entry point, actions, hooks, ReaScript API
src/ptx/         Pro Tools session reader (port of OpenPT, no REAPER dependency)
src/core/        logic and REAPER access (slots, EQ, export, PitchLab, hitpoints, shapes...)
src/platform/    Win32 + D3D11 windows, docking, arrange overlay; mac/ = SWELL + Metal
src/ui/          theme, widgets, editor toolbar, icons
src/views/       the windows (Arrange, Left Zone, MixConsole, Transport, rvf Editor, MIDI...)
tools/           icon generation, drawing time measurement, automated test
```
