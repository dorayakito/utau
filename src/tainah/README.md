# Tainah engine (native)

Tainah, the WORLD-based resampler by Studio Pomar, built directly into UTAU-RT as a
static library (`tainah_engine`). UTAU-RT calls its C ABI (`tainah.h`) in-process: no
external executable, shared library or download is involved.

- Origin: [Tainah-rt](https://github.com/studiopomar/Tainah-rt), revision
  `4900f1d768ea59067a675f9757d91570cab6fc29`
- License: LGPL-3.0-or-later (`LICENSE`, `NOTICE.md`)
- Layout: `tainah.cpp` (render pipeline and C ABI), `core/` (audio-model layer, LGPL-3.0)
  and the WORLD vocoder in `third_party/world` (BSD)
- `Tainah.yaml` documents the engine flags. The ABI and timing tests live in `tests/tainah/`.
