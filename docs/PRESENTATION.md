# rvfCubaseLayout: a Cubase-style layout for REAPER

rvfCubaseLayout is a free, open-source extension that gives REAPER a layout inspired by Cubase: track list, inspector, channel strip, mixer, transport and editors.

I like how Cubase is laid out, and I like how REAPER works. This extension puts the two together.

![Tracks + Timeline, with the Left Zone, the Toolbar and the Transport](images/tracks-timeline.jpg)
*Tracks + Timeline, with the Left Zone, the Toolbar and the Transport.*

## REAPER stays in charge

Only the windows change. Audio, plugins, routing, shortcuts and project files are still REAPER's. Every button and fader controls REAPER directly, and no plugin or script is added to your tracks to make the layout work.

Your projects stay normal REAPER projects. You can close the windows or remove the extension and keep working.

## What you get

- **Tracks + Timeline:** a new track list and item display on top of REAPER's arrange view. Your mouse modifiers, zoom and snapping still apply.
- **Left Zone:** the selected track's channel strip, with 16 numbered insert slots, sends and EQ, next to an Inspector for the track or the selected item.
- **MixConsole:** a full mixer with sections you can fold, pinned zones on the left and right, and linked channels.
- **Transport and Toolbar:** locators, punch, tempo, audio load, and mouse tools such as Split, Glue, Erase and Draw.
- **Editors:** a MIDI editor with controller lanes and drum maps, and an audio editor with hitpoints and pitch correction.
- **Hub:** a start window with your recent projects and templates. It also imports DAWproject files and, as an experiment, Pro Tools sessions.
- **Also included:** stem export, audio connections, side-chain routing, automation shapes, modulators, and project bundles (the project and its media in one zip).

You can open only the windows you want, dock them where you like, and change sizes and colours in Settings.

![MIDI editor in the rvf Editor](images/midi-editor.jpg)

<p>
  <img src="images/inspector-hitpoints.png" alt="Inspector: Hitpoints" height="560">
  <img src="images/meter-colors.png" alt="Meter colors" height="560">
</p>

*Inspector: Hitpoints. Channel: meter colors.*

## Requirements

- REAPER 7
- Windows 10 or 11, 64-bit
- or macOS 11 or later, Apple Silicon or Intel (experimental)

## Installation

**Windows:** close REAPER and run the installer, or copy `reaper_rvfCubaseLayout.dll` into REAPER's `UserPlugins` folder. The files are not signed, so Windows may show a warning.

**macOS:** quit REAPER and copy `reaper_rvfCubaseLayout.dylib` into `~/Library/Application Support/REAPER/UserPlugins`. The build is not notarized by Apple, so macOS blocks it after a download: `INSTALL.txt`, in the zip, gives the command that allows it.

In REAPER, *Options > Show REAPER resource path* opens the folder that contains `UserPlugins`.

To uninstall, close REAPER and delete the DLL or the dylib. If you used the installer, uninstall it from the Windows settings.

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

## Before you start

- This is a first public version. Try it on a copy of your project, or in a portable REAPER, before using it on important work.
- The mouse tools change some of REAPER's mouse modifiers while they are active. Go back to *Object Selection* to get your own settings back.
- The Pro Tools import has only been tested on generated sessions, not yet on real ones. It does not bring in fades, automation, MIDI notes or plugin settings.

## Feedback

Found a bug or have an idea? Open an issue on GitHub with your REAPER version, your system and the steps to reproduce the problem. Pull requests are welcome.

---

Made by Herve Faynel / RVFAudio. MIT license.

*This is an independent project. It is not affiliated with or endorsed by Cockos or Steinberg. REAPER is a trademark of Cockos Incorporated. Cubase is a trademark of Steinberg Media Technologies GmbH. Pro Tools is a trademark of Avid Technology, Inc.*
