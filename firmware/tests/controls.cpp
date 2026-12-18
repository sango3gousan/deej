#include "../deej_ble/Controls.h"
#include <cassert>
#include <fstream>

using namespace deej;

int main() {
  Controls c;
  Sample s = {{0, 256, 512, 768, 1023}, 5};
  uint8_t frame[FrameSize];
  assert(c.update(s, 0));
  assert(!c.update(s, 29));
  assert(c.update(s, 30));
  c.encode(frame);
  std::ifstream vector("testdata/ble-v1.hex");
  for (auto byte : frame) {
    unsigned expected;
    assert(vector >> std::hex >> expected);
    assert(byte == expected);
  }
  assert(!c.update(s, 1030));
  assert(c.interval(1030) == 200);
  s.volume[2] = 514;
  assert(!c.update(s, 1230));
  s.volume[2] = 510;
  assert(!c.update(s, 1430));
  s.volume[2] = 509;
  assert(c.update(s, 1630));
  c.encode(frame);
  assert(frame[4] == 253 && frame[5] == 1);
  s.volume[0] = 3;
  s.volume[4] = 1020;
  assert(c.update(s, 1640));
  s.volume[0] = 2;
  s.volume[4] = 1021;
  assert(c.update(s, 1650));
  c.encode(frame);
  assert(frame[0] == 0 && frame[8] == 255 && frame[9] == 3);

  s.mute = 0xff;
  assert(!c.update(s, 3000));
  assert(c.interval(3000) == 10);
  s.mute = 15;
  assert(!c.update(s, 3010));
  s.mute = 31;
  assert(!c.update(s, 3020));
  assert(c.update(s, 3030));
  c.encode(frame);
  assert(frame[10] == 15);
  assert(c.update(s, 3050));
  c.encode(frame);
  assert(frame[10] == 31);
  s.mute = 0;
  assert(!c.update(s, UINT32_MAX - 15));
  assert(!c.update(s, 13));
  assert(c.update(s, 14));
  c.encode(frame);
  assert(frame[10] == 0);
}
