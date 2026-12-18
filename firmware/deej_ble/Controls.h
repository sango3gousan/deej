#pragma once

#include <stdint.h>

namespace deej {
constexpr char ServiceUUID[] = "438776a4-8746-449d-b5ac-005c4ad85bb5";
constexpr char StateUUID[]   = "438776a5-8746-449d-b5ac-005c4ad85bb5";
constexpr int Channels = 5;
constexpr int FrameSize = 12;

struct Sample {
  uint16_t volume[Channels];
  uint8_t mute;
};

class Controls {
  Sample state = {};
  uint8_t candidate = 0;
  uint32_t since[Channels] = {};
  uint32_t lastActivity = 0;
  bool initialized = false;

public:
  bool update(const Sample& sample, uint32_t now) {
    bool changed = !initialized;
    for (int i = 0; i < Channels; ++i) {
      const uint8_t bit = 1u << i;
      if ((candidate ^ sample.mute) & bit) {
        candidate ^= bit;
        since[i] = now;
      }
      if ((candidate ^ state.mute) & bit) {
        lastActivity = now; // keep sampling quickly during debounce
        if (now - since[i] >= 30) {
          state.mute ^= bit;
          changed = true;
        }
      }

      int v = sample.volume[i];
      // Enter an endpoint within two counts, leave it five counts away.
      // Ignore zero-initialized state when sampling for the first time.
      if (v <= 2 || (initialized && state.volume[i] == 0 && v < 5)) v = 0;
      if (v >= 1021 || (initialized && state.volume[i] == 1023 && v > 1018)) v = 1023;
      const int delta = v - state.volume[i];
      if (!initialized || delta >= 3 || delta <= -3) {
        state.volume[i] = static_cast<uint16_t>(v);
        changed = true;
      }
    }
    initialized = true;
    if (changed) lastActivity = now;
    return changed;
  }

  uint32_t interval(uint32_t now) const {
    return now - lastActivity < 1000 ? 10 : 200;
  }

  void encode(uint8_t (&frame)[FrameSize]) const {
    for (int i = 0; i < Channels; ++i) {
      frame[2*i] = state.volume[i] & 0xff;
      frame[2*i+1] = state.volume[i] >> 8;
    }
    frame[10] = state.mute;
    frame[11] = 0xff; // battery not measured
  }
};
} // namespace deej
