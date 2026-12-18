# lessampler-ng (subset)

The parts of [lessampler-ng](https://github.com/dorayakito/lessampler-ng) that the
Tainah engine uses: the WORLD audio model (`AudioModel`, `Synthesis`, `WorldModule`),
its configuration header, and the logging/timer helpers.

- Upstream revision: `9acdea90da8bb7eb8b2e83f302070364fd838a10`
- License: LGPL-3.0 (`LICENSE`). Original copyright headers are kept in every file.
- Tainah patches already applied: `src/ConfigUnit/lessConfigure.h` comes from
  Tainah's `patches/TainahConfig.h`, and `src/AudioModel/WorldModule/WorldModule.cpp`
  from `patches/WorldModule.cpp`.
- UTAU-RT patch: engine logging (`Utils/LOG.h`, `StaticCast.h`) is off unless built with
  `-DLESSAMPLER_VERBOSE=1`, so playback does not flood stdout.
- `lib/ColorCout/ColorCout.hpp` (WTFPL, `lib/ColorCout/LICENSE`) is the header used by
  `Utils/LOG.h`, patched with `#include <cstdint>` for C++20.
