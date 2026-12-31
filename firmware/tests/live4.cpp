#include "../deej_live4/PotPower.h"
#include <cassert>
using namespace deej;

int main() {
  static_assert(Channels == 4 && FrameSize == 12, "BLE v1 compatibility");
  for (unsigned a = 0; a < 16; ++a) {
    for (unsigned b = 0; b < 16; ++b) {
      Controls controls;
      Sample s = {};
      uint8_t frame[FrameSize];
      auto step = [&](unsigned mask, uint32_t t, unsigned expected) {
        s.mute = mask;
        controls.update(s, t);
        frame[8] = frame[9] = 99;
        controls.encode(frame);
        assert(frame[8] == 0 && frame[9] == 0);
        assert(frame[10] == expected && frame[11] == 255);
      };
      for (int i = 0; i < 5; ++i) step(a, i * 10, i < 3 ? 0 : a);
      step(b, 2000, a);
      step(b, 2029, a);
      step(b, 2030, b);
      step(b, 3040, b);
      assert(controls.interval(3040) == 200);
    }
  }

  Controls controls;
  Sample sample = {};
  for (int x = 0; x <= 1000; x += 10) {
    int reads = 0;
    bool powered = false, settled = false;
    readPots(sample, [&](bool on) { powered = on; },
             [&](unsigned us) { assert(powered && us == 1000); settled = true; },
             [&](int i) {
               assert(i == reads / 4 && i < 4 && powered && settled);
               ++reads;
               return x;
             });
    assert(!powered && reads == 16);
    controls.update(sample, x);
    uint8_t frame[FrameSize];
    controls.encode(frame);
    for (int i = 0; i < 4; ++i)
      assert(frame[2*i] + 256 * frame[2*i+1] == (x * 1023 + 500) / 1000);
  }
}
