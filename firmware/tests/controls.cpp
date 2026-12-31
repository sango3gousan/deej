#include "../deej_ble/PotPower.h"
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

  // Both CCCD writes occur between publish calls, so polling sees no edge.
  publisher.onCccdWrite(0);
  publisher.onCccdWrite(1);
  assert(publisher.publish(controls, state, true));
  assert(state.notifications == 4 && state.sent == 60);
  assert(publisher.publish(controls, state, true));
  assert(state.notifications == 4);

  publisher.onCccdWrite(0);
  state.enabled = false;
  assert(publisher.publish(controls, state, true));
  assert(state.notifications == 4);
  publisher.onCccdWrite(1);
  state.enabled = true;
  state.busy = true;
  assert(!publisher.publish(controls, state, true));
  state.busy = false;
  assert(publisher.publish(controls, state, true));
  assert(state.notifications == 5);
}

static void testEndpoint(bool high) {
  Controls controls;
  Publisher publisher;
  MockState state;
  state.enabled = true;
  Sample s = {};
  uint8_t frame[FrameSize];
  auto sample = [&](int distance, uint32_t now) {
    s.volume[0] = static_cast<uint16_t>(high ? 1023 - distance : distance);
    if (controls.update(s, now)) publisher.markChanged();
    assert(publisher.publish(controls, state, true));
    controls.encode(frame);
    return frame[0] + 256 * frame[1];
  };

  assert(sample(3, 0) == (high ? 1020 : 3));
  const int before = state.notifications;
  for (int n = 0; n <= 100; ++n) {
    assert(sample(2 + n % 2, 10 + n * 10) == (high ? 1023 : 0));
  }
  assert(state.notifications == before + 1);
  assert(controls.interval(1010) == 200);
  assert(sample(4, 1210) == (high ? 1023 : 0));
  assert(sample(5, 1410) == (high ? 1018 : 5));
  assert(controls.interval(1410) == 10);
}

static void testPotPower() {
  Sample sample = {};
  int phase = 0;
  int reads = 0;
  readPots(sample, [&](bool on) {
    if (on) {
      assert(phase == 0);
      phase = 1;
    } else {
      assert(phase == 2 && reads == 4 * Channels);
      phase = 3;
    }
  }, [&](unsigned us) {
    assert(phase == 1 && us == 1000);
    phase = 2;
  }, [&](int channel) {
    assert(phase == 2 && channel == reads / 4);
    const int values[] = {0, 500, 1000, 1023, 250};
    ++reads;
    return values[channel] + (channel == 1 ? (reads % 2 ? -10 : 10) : 0);
  });
  assert(phase == 3);
  const int expected[] = {0, 512, 1023, 1023, 256};
  for (int i = 0; i < Channels; ++i) assert(sample.volume[i] == expected[i]);
}

int main() {
  testPotPower();
  testEndpoint(false);
  testEndpoint(true);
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
  s.volume[0] = 5;
  s.volume[4] = 1018;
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
