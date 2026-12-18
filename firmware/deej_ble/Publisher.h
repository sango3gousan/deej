#pragma once

#include "Controls.h"

namespace deej {
// Only the latest complete state matters, even after a full transmit queue.
class Publisher {
  uint8_t frame[FrameSize] = {};
  bool dirty = true;
  bool pending = false;
  bool subscribed = false;

public:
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
    const bool enabled = connected && snapshot.notifyEnabled();
    if (enabled && !subscribed) pending = true;
    subscribed = enabled;
    if (enabled && pending) {
      if (!snapshot.notify(frame, FrameSize)) return false;
      pending = false;
    }
    return true;
  }
};
} // namespace deej
