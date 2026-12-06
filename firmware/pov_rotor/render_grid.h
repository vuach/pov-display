#pragma once
#include <stdint.h>

struct RenderGrid {
  static constexpr uint16_t options[] =
      {64, 96, 128, 160, 176, 192, 208, 224, 240, 256, 272, 288, 304, 320};
  static constexpr unsigned count = sizeof(options) / sizeof(options[0]);
  unsigned limit = 5;
  uint8_t badTurns = 0, cleanTurns = 0;

  void reset() {
    limit = 5;
    badTurns = cleanTurns = 0;
  }

  void observe(uint16_t columns, uint16_t missed) {
    if (!columns) return;
    if (missed >= 4) {
      cleanTurns = 0;
      if (++badTurns >= 3) {
        // Drop one usable step even when the scene is capped below limit.
        unsigned used = 0;
        while (used + 1 < count && options[used + 1] <= columns) ++used;
        limit = used ? used - 1 : 0;
        badTurns = 0;
      }
    } else {
      badTurns = 0;
      if (missed == 0 && limit + 1 < count) {
        if (++cleanTurns >= 32) {
          ++limit;
          cleanTurns = 0;
        }
      } else {
        cleanTurns = 0;
      }
    }
  }

  uint16_t choose(uint16_t native, uint32_t periodUs, uint32_t writeUs) const {
    for (int i = int(limit); i >= 0; --i) {
      const uint16_t cols = options[i];
      if (cols <= native && periodUs / cols >= writeUs + 25) return cols;
    }
    return 0;
  }
};
