#include <bluefruit.h>
#include <Adafruit_TinyUSB.h>
#include "Controls.h"

using namespace deej;

const uint8_t pots[Channels] = {A0, A1, A2, A3, A4};
const uint8_t switches[Channels] = {D5, D6, D7, D8, D9};

BLEService mixer(ServiceUUID);
BLECharacteristic snapshot(StateUUID);
Controls controls;
uint8_t frame[FrameSize];
bool dirty = true;
bool pending = false;
bool subscribed = false;

static void sampleInputs() {
  Sample sample = {};
  for (int i = 0; i < Channels; ++i) {
    uint32_t sum = 0;
    for (int j = 0; j < 4; ++j) sum += analogRead(pots[i]);
    sample.volume[i] = (sum + 2) / 4;
    if (digitalRead(switches[i]) == LOW) sample.mute |= 1u << i;
  }
  if (controls.update(sample, millis())) dirty = true;
}

static void publish() {
  // Keep Read current even with no central or while notifications are blocked.
  if (dirty) {
    controls.encode(frame);
    if (snapshot.write(frame, FrameSize) != FrameSize) return;
    dirty = false;
    pending = true;
  }
  const bool enabled = Bluefruit.connected() && snapshot.notifyEnabled();
  if (enabled && !subscribed) pending = true;
  subscribed = enabled;
  if (enabled && pending && snapshot.notify(frame, FrameSize)) pending = false;
}

static void requireSuccess(bool ok) {
  if (!ok) {
    while (true) {
      digitalToggle(LED_BUILTIN);
      delay(150);
    }
  }
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  analogReference(AR_VDD4); // full scale tracks the supply to the pots
  analogReadResolution(10);
  for (uint8_t pin : switches) pinMode(pin, INPUT_PULLUP);

  Bluefruit.autoConnLed(false);
  requireSuccess(Bluefruit.begin());
  Bluefruit.setName("deej Wireless");
  requireSuccess(mixer.begin() == ERROR_NONE);
  snapshot.setProperties(CHR_PROPS_READ | CHR_PROPS_NOTIFY);
  snapshot.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
  snapshot.setFixedLen(FrameSize);
  requireSuccess(snapshot.begin() == ERROR_NONE);

  // Settle the initial switch positions before exposing the first Read.
  for (int i = 0; i < 5; ++i) {
    sampleInputs();
    delay(10);
  }
  publish();
  requireSuccess(!dirty);
  requireSuccess(Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE));
  requireSuccess(Bluefruit.Advertising.addService(mixer));
  requireSuccess(Bluefruit.ScanResponse.addName());
  Bluefruit.Advertising.restartOnDisconnect(true);
  requireSuccess(Bluefruit.Advertising.start(0));
}

void loop() {
  const uint32_t start = millis();
  sampleInputs();
  publish();
  const uint32_t period = (dirty || (subscribed && pending)) ? 10 : controls.interval(millis());
  const uint32_t elapsed = millis() - start;
  delay(elapsed < period ? period - elapsed : 1);
}
