#include "../deej_ble/Publisher.h"
#include <cassert>
#include <fstream>

using namespace deej;

struct MockState {
  bool enabled = false;
  bool busy = false;
  int notifications = 0;
  uint8_t readable = 0;
  uint8_t sent = 0;

  int write(const uint8_t* data, int size) {
    readable = data[0];
    return size;
  }
  bool notifyEnabled() { return enabled; }
  bool notify(const uint8_t* data, int size) {
    assert(size == FrameSize);
    if (busy) return false;
    ++notifications;
    sent = data[0];
    return true;
  }
};

static void testPublisher() {
  Controls controls;
  Publisher publisher;
  MockState state;
  Sample s = {{42, 0, 0, 0, 0}, 0};
  controls.update(s, 0);
  assert(publisher.publish(controls, state, false));
  assert(state.readable == 42 && state.notifications == 0);
  state.enabled = true;
  assert(publisher.publish(controls, state, true));
  assert(publisher.publish(controls, state, true));
  assert(state.sent == 42 && state.notifications == 1);
  state.busy = true;
  for (int v = 50; v <= 60; v += 10) {
    s.volume[0] = static_cast<uint16_t>(v);
    assert(controls.update(s, v));
    publisher.markChanged();
    assert(!publisher.publish(controls, state, true));
    assert(state.readable == v && state.sent == 42);
  }
  state.busy = false;
  assert(publisher.publish(controls, state, true));
  assert(state.sent == 60 && state.notifications == 2);
  assert(publisher.publish(controls, state, false));
  assert(publisher.publish(controls, state, true));
  assert(state.notifications == 3);
}

int main() {
  testPublisher();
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
