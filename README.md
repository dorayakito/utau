# UTAU-RT

**UTAU-RT** is a Free and Open Source (FOSS) vocal synthesizer built natively for Linux in **C++20** and **Qt 6**, paying homage to the classic legacy UTAU interface and workflow.

> Originally started back in **2018** and left frozen in time for years, this project is now being revived and rebuilt from scratch with modern Linux tooling while keeping its classic UTAU roots.

## Features

- **Classic UTAU Workflow & Piano Roll:**
  - 2-row compact toolbar, OpenGL-accelerated Piano Roll, playhead click/scrubbing, and multi-selection with batch editing and full Undo/Redo history.
  - **Pitch & Expression:** Mode1 freehand pitch drawing, Mode2 pitch control points (`PBS`/`PBW`/`PBY`/`PBM`) with automatic note-to-note portamento connections, Vibrato (`VBR`), Volume Envelope (`p1..p5`, `v1..v5`) rendered directly on notes, and Auto Crossfade (`ACPT`) using real `oto.ini` overlap/preutterance values.
  - **Parameter Lanes:** Intensity, Modulation, Velocity, and Resampler Flags (`g`, `B`, `Y`, `C`, `D`, `N`, etc.).
- **Multitrack Arrangement Layers:**
  - Multiple arrangement layers with ghost note preview, Mute/Solo/Ghost toggles, drag-and-drop reordering, customizable color and opacity, and right-click Volume and Stereo Pan controls.
  - All layers and their settings are saved in the `.ust` file, and Undo/Redo covers the whole project (every layer, tempo, flags and layer settings).
- **Voicebank, `.ust`, and Phonemizer Compatibility:**
  - Automatic **Shift-JIS (CP932) / UTF-8** decoding via `iconv`.
  - `.ust` import/export, recursive `oto.ini` loading, `.frq` frequency tables, `prefix.map` editor (`Tools -> Prefix Map...`), and clickable Voicebank Profile (`character.txt` + `readme.txt`).
  - Built-in Japanese **Romaji / Hiragana / CV / VCV** phonemizer with an **Auto VCV** toggle (`Tools -> Auto VCV`).
  - Built-in **Oto Editor** with draggable waveform markers, slice auditioning, and `Q/W/E/R/T` keyboard shortcuts.
- **Legacy UTAU Plugin Support:**
  - Discovers `plugin.txt` plugins and exchanges `#SETTING`, `#PREV`, `#0000`.., `#NEXT`, `#DELETE`, and `#INSERT` sections (supporting Linux scripts/binaries and Windows `.exe` plugins via Wine).
- **Real-Time Linux Audio & Pluggable Engines:**
  - Stereo playback via `miniaudio` (PulseAudio / PipeWire / ALSA) and 16-bit mono/stereo WAV export.
  - The **Tainah** resampler (WORLD-based) is built into UTAU-RT and runs in-process, with no external binary or library. **wavtool-yawu** is the default wavtool. External classic UTAU resamplers and wavtools are also supported.

## Architecture

- `src/core/`: Models, `.ust` parser/writer, `oto.ini` parser, `prefix.map`, `.frq` codec, Shift-JIS/UTF-8 encoding, Japanese phonemizer, Mode2 pitch/envelope evaluation, and UTAU plugin protocol.
- `src/tainah/`: the Tainah engine, compiled in-tree as the `tainah_engine` static library (C ABI in `tainah.h`), on top of `third_party/lessampler-ng` (WORLD audio model subset) and `third_party/world` (WORLD core).
- `src/audio/`: `SynthEngine` (multitrack stereo mixing, proportional short-note timing, note cache), `VoicebankCache`, `Resampler` (`Tainah-rt` / TD-PSOLA / external), `Wavtool` (`wavtool-yawu` / external), and `AudioPlayer` (`miniaudio`).
- `src/ui/`: `MainWindow` (split into `MainWindow.cpp` core/editing, `MainWindowSetup.cpp` menus/toolbar/layout, `MainWindowLayers.cpp` layers panel, `MainWindowProject.cpp` file I/O and undo history), `PianoRollWidget`, `OtoEditorWidget`, `SettingsDialog`, and `VoicebankDialogs`.

### Multitrack `.ust` layout

The first layer is written as a classic UTAU track, so classic UTAU can still open the file. Extra layers and per-layer settings come after the first `[#TRACKEND]` as `[#UTAURT_TRACK]` sections (`Index`, `Name`, `Flags`, `Volume`, `Pan`, `Color`, `Opacity`, `Muted`, `Solo`, `Visible`), each followed by that layer's notes and its own `[#TRACKEND]`. A single-layer project with default settings is saved as a plain classic `.ust`.

## Credits & Licenses

- **Tainah** by Studio Pomar (LGPL-3.0-or-later), built in natively: https://github.com/studiopomar/Tainah-rt
- **lessampler-ng** by YuzukiTsuru and contributors (LGPL-3.0), WORLD audio model subset used by Tainah: https://github.com/dorayakito/lessampler-ng
- **WORLD** by M. Morise (modified BSD): https://github.com/mmorise/World
- **wavtool-yawu** by StarBrilliant / m13253 (`Copyright (C) 2015 StarBrilliant`, LGPL-3.0, see `third_party/wavtool-yawu/COPYING`): https://github.com/m13253/wavtool-yawu
- **miniaudio** by David Reid / mackron (MIT-0 / Unlicense): https://github.com/mackron/miniaudio
- **Qt 6** by The Qt Company (LGPL-3.0 / GPL-3.0): https://www.qt.io/
- **OpenUTAU** by stakira (MIT, phonemizer & crossfade architecture reference): https://github.com/stakira/OpenUtau
- **UTAU** by Ameya/Ayame (classic `.ust` / `oto.ini` / plugin format inspiration): https://utau2008.xrea.jp/

## Build & Run

### Dependencies
- C++20 compiler (`g++` or `clang++`)
- CMake (3.21+) & Ninja
- Qt 6 (`Core`, `Gui`, `Widgets`, `OpenGL`, `OpenGLWidgets`, `Test`)
- `iconv` (included in `glibc` on Linux)

### Get the source
`third_party/wavtool-yawu` is a git submodule:
```bash
git clone --recursive <repo-url>
# or, in an existing clone:
git submodule update --init
```

### Compile
```bash
cmake -S . -B build -G Ninja
cmake --build build
```

#### Tainah engine
Tainah is compiled together with the app, from `src/tainah`, `third_party/lessampler-ng` and `third_party/world`. It works on any architecture and needs no download, Python or prebuilt library. Its own ABI and timing tests run with `ctest`.

To see the engine's internal logs while debugging, configure with `-DCMAKE_CXX_FLAGS=-DLESSAMPLER_VERBOSE=1`.

### Install
```bash
cmake --install build --prefix /usr/local
```
This installs `bin/utau-rt`, the desktop entry and icon, and the third-party licenses under `share/licenses/utau-rt/`.

### Run Tests
```bash
ctest --test-dir build --output-on-failure
```

### Launch
```bash
./build/utau-rt
```

For development, `scripts/run-latest.sh` rebuilds incrementally and then opens the fresh build. If the build fails, it offers to open the previous binary. You can point a desktop launcher at it.
