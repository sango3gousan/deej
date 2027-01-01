#pragma once
#include <Arduino.h>
#include <nrf_gpio.h>
#include "Controls.h"

namespace deej {
struct SwitchScan {
  static void release(const uint8_t (&pins)[Channels]) {
    // Nordic HAL takes physical GPIO numbers. Do not use Arduino INPUT:
    // that mode leaves the digital input buffer connected.
    for (uint8_t pin : pins) nrf_gpio_cfg_default(g_ADigitalPinMap[pin]);
  }

  uint8_t read(const uint8_t (&pins)[Channels]) {
    for (uint8_t pin : pins) pinMode(pin, INPUT_PULLUP);
    delayMicroseconds(100);
    uint8_t mask = 0;
    for (int i = 0; i < Channels; ++i) {
      if (digitalRead(pins[i]) == LOW) mask |= 1u << i;
    }
    release(pins);
    return mask;
  }

};
} // namespace deej
