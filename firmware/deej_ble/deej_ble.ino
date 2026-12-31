#include <bluefruit.h>
#include <Adafruit_TinyUSB.h>
#include "Publisher.h"
#include "PotPower.h"

using namespace deej;

const uint8_t pots[Channels] = {A0, A1, A2, A3, A4};
const uint8_t switches[Channels] = {D5, D6, D7, D8, D9};

BLEService mixer(ServiceUUID);
BLECharacteristic snapshot(StateUUID);
Controls controls;
Publisher publisher;

static void onSubscription(uint16_t, BLECharacteristic*, uint16_t value) {
  publisher.onCccdWrite(value);
}

static void sampleInputs() {
  Sample sample = {};
  readPots(sample,
           [](bool on) { digitalWrite(D10, on ? LOW : HIGH); },
           [](unsigned us) { delayMicroseconds(us); },
           [](int i) { return analogRead(pots[i]); });
  for (int i = 0; i < Channels; ++i) {
    if (digitalRead(switches[i]) == LOW) sample.mute |= 1u << i;
  }
  if (controls.update(sample, millis())) publisher.markChanged();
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
  // Preload OFF before enabling the output. External pull-up holds OFF at reset.
  digitalWrite(D10, HIGH);
  pinMode(D10, OUTPUT_H0S1);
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
  snapshot.setCccdWriteCallback(onSubscription, false);
  requireSuccess(snapshot.begin() == ERROR_NONE);

  // Settle the initial switch positions before exposing the first Read.
  for (int i = 0; i < 5; ++i) {
    sampleInputs();
    delay(10);
  }
  requireSuccess(publisher.publish(controls, snapshot, false));
  requireSuccess(Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE));
  requireSuccess(Bluefruit.Advertising.addService(mixer));
  requireSuccess(Bluefruit.ScanResponse.addName());
  Bluefruit.Advertising.restartOnDisconnect(true);
  requireSuccess(Bluefruit.Advertising.start(0));
}

void loop() {
  const uint32_t start = millis();
  sampleInputs();
  const bool ok = publisher.publish(controls, snapshot, Bluefruit.connected());
  const uint32_t period = ok ? controls.interval(millis()) : 10;
  const uint32_t elapsed = millis() - start;
  delay(elapsed < period ? period - elapsed : 1);
}
