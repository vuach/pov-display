#pragma once

#include <stddef.h>
#include <stdint.h>

// Real turns at 30 Hz are about 33,333 us. Reject the observed short retriggers.
constexpr uint32_t hallMinPeriodUs = 10000;

struct HallPeriodStats {
  static constexpr size_t shortestCount = 8;
  static constexpr uint32_t upperUs[] = {10000, 20000, 30000, 36000, 45000, 55000, 75000, 120000};
  static constexpr size_t boundaryCount = sizeof(upperUs) / sizeof(upperUs[0]);

  uint32_t shortestUs[shortestCount]{};
  uint32_t longestUs = 0;
  uint32_t bins[boundaryCount + 1]{};

  void add(uint32_t periodUs) {
    size_t bin = 0;
    while (bin < boundaryCount && periodUs >= upperUs[bin]) ++bin;
    ++bins[bin];
    if (periodUs > longestUs) longestUs = periodUs;
    for (auto& stored : shortestUs) {
      if (!stored || periodUs < stored) {
        const uint32_t displaced = stored;
        stored = periodUs;
        periodUs = displaced;
        if (!periodUs) break;
      }
    }
  }
};
