#pragma once

#include "Controls.h"

namespace deej {
// Allow for the PNP voltage drop. Check full travel again under five-pot load.
constexpr uint16_t PotFullScale = 1000;

template<class Power, class Wait, class Read>
void readPots(Sample& sample, Power power, Wait waitUs, Read read) {
  uint16_t sums[Channels] = {};
  power(true);
  waitUs(1000);
  for (int i = 0; i < Channels; ++i) {
    for (int j = 0; j < 4; ++j) sums[i] += read(i);
  }
  power(false);

  for (int i = 0; i < Channels; ++i) {
    const uint32_t avg = (sums[i] + 2) / 4;
    sample.volume[i] = avg >= PotFullScale ? 1023 :
        (avg * 1023 + PotFullScale / 2) / PotFullScale;
  }
}
} // namespace deej
