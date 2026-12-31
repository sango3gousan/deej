#pragma once

#include <atomic>
#include "Controls.h"

namespace deej {
// Only the latest complete state matters, even after a full transmit queue.
class Publisher {
  uint8_t frame[FrameSize] = {};
  bool dirty = true;
  bool pending = false;
  bool subscribed = false;
  std::atomic<bool> resync{false};

public:
  // The BLE event task must not touch the loop's frame or pending state.
  void onCccdWrite(uint16_t value) {
    if (value & 1u) resync.store(true);
  }

  void markChanged() { dirty = true; }

  template<class Characteristic>
  bool publish(const Controls& controls, Characteristic& snapshot, bool connected) {
    // Keep Read current even with no central or while notifications are blocked.
    if (dirty) {
      controls.encode(frame);
      if (snapshot.write(frame, FrameSize) != FrameSize) return false;
      dirty = false;
      pending = true;
    }
    // A disable/enable pair can occur entirely between two samples.
    if (resync.exchange(false)) pending = true;
    const bool enabled = connected && snapshot.notifyEnabled();
    if (enabled && !subscribed) pending = true;
    subscribed = enabled;
    if (enabled && pending) {
      if (!snapshot.ready()) return true; // Keep only the newest frame.
      if (!snapshot.notify(frame, FrameSize)) return false;
      pending = false;
    }
    return true;
  }
};
} // namespace deej
