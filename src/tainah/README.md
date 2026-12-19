# Tainah engine (native)

Tainah, the WORLD-based resampler by Studio Pomar, built directly into UTAU-RT as a
static library (`tainah_engine`). UTAU-RT calls its C ABI (`tainah.h`) in-process: no
external executable, shared library or download is involved.

- Origin: [Tainah-rt](https://github.com/studiopomar/Tainah-rt), revision
  `f5c4338172b9b32991bc9597afb04b7ed010a22d`
- License: `LICENSE`, `NOTICE.md`
- Layout, as in Tainah-rt: `abi.cpp` (C ABI), `options.*` (optional ABI fields and
  validation), `render.*` (render pipeline), `timing.h`, `pitch_curve.*`,
  `formants.*`, `analysis_cache.*` and `world_model.*` (WORLD analysis/synthesis), on
  the WORLD vocoder in `third_party/world` (BSD)
- Differences from Tainah-rt, for UTAU-RT: notes render in parallel (WORLD's random
  state is per thread, so there is no global WORLD lock); the analysis caches are
  bounded (memory LRU by bytes, disk capped at 2 GB) and `lt_cache_disk_usage` /
  `lt_cache_clear_disk` back Tools > Clear Cache
- `Tainah.yaml` documents the engine flags. The `P` flag (volume leveling between samples) is applied
  by UTAU-RT to the engine's output, in `src/audio/Resampler.cpp`
