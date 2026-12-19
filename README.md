# UTAU-RT

**UTAU-RT** is a Free and Open Source (FOSS) vocal synthesizer built natively for Linux in **C++20** and **Qt 6**, paying homage to the classic legacy UTAU interface and workflow.

> Originally started back in **2018** and left frozen in time for years, this project is now being revived and rebuilt from scratch with modern Linux tooling while keeping its classic UTAU roots.

## Features

- **Classic UTAU Workflow & Piano Roll:**
  - 2-row compact toolbar, OpenGL-accelerated Piano Roll, playhead click/scrubbing, and multi-selection with batch editing and full Undo/Redo history.
  - **Pitch & Expression:** Mode1 freehand pitch drawing, Mode2 pitch control points (`PBS`/`PBW`/`PBY`/`PBM`) with automatic note-to-note portamento connections, Volume Envelope (`p1..p5`, `v1..v5`) rendered directly on notes, and the classic envelope buttons: `ACPT` (writes the preutterance, overlap and STP in use into the notes), `P2P3` and `P1P4` (crossfades), `OPT` (crossfade lengths in proportion to the notes, within what the `oto.ini` allows) and `RESET` (everything back to automatic). The `Crossfade` menu sets lengths (longer, shorter, fixed, percentage) and envelope shapes, and the `Crossfade` lane shows the envelope points of each transition. The buttons and the menu act on the selected notes when two or more are selected, and on the whole layer otherwise.
  - **Vibrato:** OpenUtau-style vibrato (length, period, depth, fade in/out, phase shift, drift) plus **Volume Link**, which makes the volume follow the vibrato. The vibrato is drawn on the pitch curve exactly as it is rendered.
  - **Parameter Lanes (footer):** Intensity, Velocity, Modulation, Envelope, PitchBend (smooth freehand strokes), **Crossfade** (drag each transition's length, shown in ms, so the notes stay uncluttered) and Resampler Flags (`g`, `B`, `T`, `A`, `W`, `F`, `C`, etc.). The lane selector sits in the footer, next to the lanes.
  - **Navigation:** `Ctrl` + wheel (or pinch) zooms horizontally, `Alt` + wheel changes the row height of the notes and keyboard, `Shift` + wheel scrolls sideways.
  - **Minimap:** an overview above the piano roll with the notes of every visible layer, the part on screen and the playhead. Click or drag to move, drag the sides of the box to zoom (`View -> Minimap` hides it).
  - **Lyrics from the keyboard:** `Enter` edits the selected note, `Tab` / `Shift+Tab` go on to the next / previous one, and the `Lyric` field shows the lyrics of the whole selection for batch editing. Typing a lyric suggests aliases from the `oto.ini` (kana or romaji); `V` lists every alias related to the selected note.
  - **Aliases:** the `oto.ini` entries that sing each note (VC transitions included) appear under it, with the sample file in the tooltip and in the inspector (`View -> Aliases Under Notes`).
  - **Note Inspector:** knobs and number boxes for every per-note value, with the preutterance, overlap and STP in use.
- **Multitrack Arrangement Layers:**
  - Multiple arrangement layers with ghost note preview, Mute/Solo/Ghost toggles, drag-and-drop reordering, opacity, a click on the color square to recolor a layer, and right-click Volume and Stereo Pan controls.
  - All layers and their settings are saved in the `.ust` file, and Undo/Redo covers the whole project (every layer, tempo, flags and layer settings).
- **Voicebank, `.ust`, and Phonemizer Compatibility:**
  - Automatic **Shift-JIS (CP932) / UTF-8** decoding via `iconv`.
  - `.ust` import/export and **OpenUtau `.ustx` import** (`File -> Import .ustx`): every voice part becomes a layer, with notes, lyrics, tempo, pitch points and vibrato (Volume Link included). Features `.ust` cannot hold (tempo changes, expression curves, singer) are listed in a report after the import.
  - Recursive `oto.ini` loading, `.frq` frequency tables, `prefix.map` editor (`Tools -> Prefix Map...`), and clickable Voicebank Profile (`character.txt` + `readme.txt`).
  - Built-in Japanese **Romaji / Hiragana / CV / VCV** phonemizer with an **Auto VCV** toggle (`Tools -> Auto VCV`).
  - Built-in **Oto Editor** with draggable waveform markers, slice auditioning, and `Q/W/E/R/T` keyboard shortcuts (hold the key and the marker follows the mouse).
- **Legacy UTAU Plugin Support:**
  - Discovers `plugin.txt` plugins and exchanges `#SETTING`, `#PREV`, `#0000`.., `#NEXT`, `#DELETE`, and `#INSERT` sections (supporting Linux scripts/binaries and Windows `.exe` plugins via Wine). Every run asks for confirmation first.
- **Real-Time Linux Audio & Pluggable Engines:**
  - Stereo playback via `miniaudio` (PulseAudio / PipeWire / ALSA) and 16-bit mono/stereo WAV export.
  - The **Tainah** resampler (WORLD-based) is built into UTAU-RT and runs in-process, with no external binary or library. The classic **world4utau (w4u)** and **macres** resamplers are built in the same way: they run in memory, in parallel, and write no analysis files next to the voicebank. A built-in **TD-PSOLA** resampler is also available. **wavtool-yawu** is the default wavtool. External classic UTAU resamplers and wavtools are also supported. Tainah evens out the volume between samples; the `P` flag sets how much (0 to 100, 86 by default, as in world4utau).
  - Rendered notes are cached in memory (LRU with a size budget) and voice analysis is cached on disk under `~/.cache/utau-rt`, with a size cap.
  - Recordings at other sample rates are converted with **r8brain** (band-limited, no aliasing).
- **Tools and optional features:**
  - **Features** window: installs optional tools on demand, with checksums verified. Nothing is downloaded unless you ask for it.
  - **AutoPitch:** a neural model draws a natural pitch curve over the notes. A preview dialog with presets lets you tone it down before applying it.
  - **Harmony Generator:** detects the key and chords of a layer and writes harmony voices as new layers.
- **Themes and languages:** piano roll color themes compatible with UTAU Colours and legacy `setting.ini`, and an interface in English, Brazilian Portuguese and Japanese.
- **Settings in tabs:**
  - **Appearance:** language and color theme.
  - **Rendering:** resampler, F0 method, wavtool, PSOLA maximum stretch (longer notes fall back to Tainah), optional minimum crossfade (by default crossfades follow the overlap of the `oto.ini`).
  - **Audio:** output device and playback pre-buffer.
  - **Editor:** default tempo and flags, audition on click, undo history depth, autosave interval.
  - **Paths:** singers folder.
  - **Advanced:** memory and disk cache limits.

## Security

- Temporary files (resampler, wavtool and plugin exchange files) live in a private per-process folder (`0700`), removed on exit, so other users cannot read or swap them.
- Voicebank `oto.ini` entries cannot point outside the voicebank folder (absolute paths and `..` are rejected).
- `.frq` files and `.ustx` projects are size-checked before parsing, so corrupt or hostile files cannot cause overflows or exhaust memory.
- UTAU plugins only load from the app and user plugin folders, never from a voicebank, and each run needs the user's confirmation.

## Architecture

- `src/core/`: Models, `.ust` parser/writer, `.ustx` importer (`UstxParser`, via yaml-cpp), `oto.ini` parser, `prefix.map`, `.frq` codec, Shift-JIS/UTF-8 encoding, Japanese phonemizer, Mode2 pitch/envelope evaluation, vibrato (`Vibrato.hpp`, shared by the renderer and the piano roll), private temporary files (`TempFiles`), and UTAU plugin protocol.
- `src/tainah/`: the Tainah engine, compiled in-tree as the `tainah_engine` static library (C ABI in `tainah.h`), built on the WORLD vocoder in `third_party/world`.
- `src/classic/`: world4utau and macres, ported from WORLD 0.0.4 as the `classic_engines` static library (GPL-3.0). The analysis they share is in `world004.cpp`.
- `src/audio/`: `SynthEngine` (multitrack stereo mixing and note cache; note scheduling and pitch curves in `SynthSchedule.cpp`, fallback vowel synthesis in `SynthFallback.cpp`), `VoicebankCache`, `Resampler` (`Tainah-rt` / world4utau / macres / TD-PSOLA / external), `Wavtool` (`wavtool-yawu` / external), and `AudioPlayer` (`miniaudio`).
- `src/ui/`: `MainWindow` (split into `MainWindow.cpp` core/editing, `MainWindowSetup.cpp` menus/toolbar/layout, `MainWindowLayers.cpp` layers panel, `MainWindowProject.cpp` file I/O and undo history, `MainWindowVoicebank.cpp` voicebank and oto, `MainWindowPlugins.cpp` UTAU plugins), `PianoRollWidget` (split into `PianoRollPaint.cpp` drawing, `PianoRollInput.cpp` mouse/keyboard, `PianoRollEnvelope.cpp` crossfades and envelopes), `OtoEditorWidget`, `SettingsDialog`, and `VoicebankDialogs`.

### Multitrack `.ust` layout

The first layer is written as a classic UTAU track, so classic UTAU can still open the file. Extra layers and per-layer settings come after the first `[#TRACKEND]` as `[#UTAURT_TRACK]` sections (`Index`, `Name`, `Flags`, `Volume`, `Pan`, `Color`, `Opacity`, `Muted`, `Solo`, `Visible`), each followed by that layer's notes and its own `[#TRACKEND]`. A single-layer project with default settings is saved as a plain classic `.ust`.

## License

UTAU-RT is free software: its own code is under the **GNU General Public License, version 3 or (at your option) any later version** (`GPL-3.0-or-later`). The full text is in [`LICENSE`](LICENSE). It comes with absolutely no warranty.

The program as a whole is distributed under the **GPL, version 3**, because it includes world4utau and macres. Third-party parts keep their own licenses, listed below; each source file names its license in an SPDX line or in its own header. Songs you make with UTAU-RT are yours: the license does not apply to them. Voicebanks have their own terms.

## Credits & Third-Party Licenses

- **Tainah** by Studio Pomar (LGPL-3.0-or-later), built in natively: https://github.com/studiopomar/Tainah-rt
- **WORLD** by M. Morise (modified BSD): https://github.com/mmorise/World
- **world4utau** by Ameya (GPL-3.0, see `src/classic/LICENSE`), built in natively: https://github.com/studiopomar/w4u-rt
- **macres** by titinko, from tn_fnds (GPL-3.0), built in natively: https://github.com/studiopomar/macres-rt
- **libpyin** and **libgvps** by Kanru Hua (3-clause BSD), F0 estimation in macres: https://github.com/Sleepwalking
- **r8brain-free-src** by Aleksey Vaneev (MIT), sample rate conversion: https://github.com/avaneev/r8brain-free-src
- **wavtool-yawu** by StarBrilliant / m13253 (`Copyright (C) 2015 StarBrilliant`, LGPL-3.0, see `third_party/wavtool-yawu/COPYING`): https://github.com/m13253/wavtool-yawu
- **miniaudio** by David Reid / mackron (MIT-0 / Unlicense): https://github.com/mackron/miniaudio
- **yaml-cpp** by Jesse Beder (MIT), fetched at build time for `.ustx` import: https://github.com/jbeder/yaml-cpp
- **UtauV** / **OpenUtau** (MIT, Copyright (c) 2014 StAkira, see `third_party/utauv/LICENSE`): the harmony generator and the AutoPitch pipeline are ported from it: https://github.com/emeraldsingers/UtauV
- **ONNX Runtime** by Microsoft (MIT): only its headers are included; the library is downloaded with AutoPitch: https://github.com/microsoft/onnxruntime
- **AutoPitch Curve** model by asoqwer: not included, downloaded on request; its author states no license: https://github.com/emeraldsingers/UtauV_Packages
- **UTAU Colours 2023** by HowlingFoxRouko, based on **utaucolors** by Ameya-P (theme file format only): https://github.com/HowlingFoxRouko/UtauColours2023
- **Qt 6** by The Qt Company (LGPL-3.0 / GPL-3.0): https://www.qt.io/
- **UTAU** by Ameya/Ayame (classic `.ust` / `oto.ini` / plugin format inspiration): https://utau2008.xrea.jp/
