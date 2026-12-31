#pragma once

#include "Controls.h"

namespace deej {
// Keep the tested PNP compensation. Verify endpoints under four-pot load.
constexpr uint16_t PotFullScale = 1000;

template<class Power, class Wait, class Read>
void readPots(Sample& sample, Power power, Wait waitUs, Read read) {
  uint16_t raw[Channels][4];
  power(true);
  waitUs(1000);
  for (int i = 0; i < Channels; ++i) {
    for (int j = 0; j < 4; ++j) raw[i][j] = read(i);
  }
  power(false);

  for (int i = 0; i < Channels; ++i) {
    // Filter after power-off. Discard one low and one high, even for ties.
    uint16_t lo = raw[i][0], hi = lo, sum = lo;
    for (int j = 1; j < 4; ++j) {
      const uint16_t v = raw[i][j];
      if (v < lo) lo = v;
      if (v > hi) hi = v;
      sum += v;
    }
    const uint32_t avg = (sum - lo - hi + 1) / 2;
    sample.volume[i] = avg >= PotFullScale ? 1023 :
        (avg * 1023 + PotFullScale / 2) / PotFullScale;
  }
}
} // namespace deej
