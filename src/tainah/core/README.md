# Tainah core

The audio-model layer of the Tainah engine: WORLD analysis and synthesis wrappers
(`AudioModel`, `Synthesis`, `WorldModule`), the engine configuration
(`ConfigUnit/TainahConfigure.h`) and the logging/timer helpers.

- License: LGPL-3.0 (`LICENSE`). The original copyright headers (YuzukiTsuru) are kept
  in every file, as the license requires; this code derives from lessampler-ng
  revision `9acdea90da8bb7eb8b2e83f302070364fd838a10`.
- Changes for Tainah/UTAU-RT: renamed types and headers, Tainah configuration and
  WorldModule patches applied, thread-safe logging that is compiled out unless built
  with `-DTAINAH_VERBOSE=1`.
- `lib/ColorCout/ColorCout.hpp` (WTFPL, `lib/ColorCout/LICENSE`) is the header used by
  `Utils/LOG.h`, patched with `#include <cstdint>` for C++20.
