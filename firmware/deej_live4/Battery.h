#pragma once
#include <stdint.h>

namespace deej {
// Nominal 1 MOhm / 510 kOhm divider, 1.8 V full scale, 12-bit ADC.
// Calibrate against the actual board before relying on the warning.
inline uint16_t packMv(uint16_t raw) {
  const uint32_t denominator = 4096UL * 510;
  return uint16_t((uint64_t(raw) * 1800 * 1510 + denominator / 2) / denominator);
}

// Advisory only. A missing/invalid sample is not evidence of recovery.
struct BatteryWarning {
  bool low = false;
  uint8_t consecutive = 0;
  void update(uint16_t mv, bool usb) {
    if (usb) {
      low = false;
      consecutive = 0;
      return;
    }
    if (mv < 2000 || mv > 4400 || (low ? mv < 3650 : mv > 3500)) {
      consecutive = 0;
      return;
    }
    if (++consecutive == 3) {
      low = !low;
      consecutive = 0;
    }
  }
};
}
