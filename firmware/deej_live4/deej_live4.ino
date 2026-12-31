#include <bluefruit.h>
#include <Adafruit_TinyUSB.h>
#include "Publisher.h"
#include "PotPower.h"
#include "MixerBLE.h"
#include "SwitchScan.h"

using namespace deej;

const uint8_t pots[Channels] = {A0, A1, A2, A3};
const uint8_t switches[Channels] = {D5, D6, D7, D8};
static SwitchScan sw;

BLEService mixer(ServiceUUID);
BLECharacteristic snapshot(StateUUID);
Controls controls;
Publisher publisher;
MixerBLE transport(snapshot);

#if !defined(PIN_LSM6DS3TR_C_POWER) || !defined(PIN_PDM_PWR) || !defined(PIN_WIRE1_SDA)
#error Select Seeed XIAO nRF52840 Sense (non-mbed) with Seeeduino nRF52 1.1.13
#endif

static void disableUnusedSensors() {
  // Dedicated internal sensor lines only. D5 is a mute switch, not Wire1.
  const uint8_t signalPins[] = {PIN_WIRE1_SDA, PIN_WIRE1_SCL,
    PIN_LSM6DS3TR_C_INT1, PIN_PDM_CLK, PIN_PDM_DIN};
  for (uint8_t pin : signalPins) nrf_gpio_cfg_default(g_ADigitalPinMap[pin]);
  const uint8_t powerPins[] = {PIN_LSM6DS3TR_C_POWER, PIN_PDM_PWR};
  for (uint8_t pin : powerPins) {
    digitalWrite(pin, LOW);
    pinMode(pin, OUTPUT);
  }
}

static void onBleEvent(ble_evt_t* evt) {
  transport.event(evt->header.evt_id);
}

static void onSubscription(uint16_t, BLECharacteristic*, uint16_t value) {
  publisher.onCccdWrite(value);
}

static void sampleInputs() {
  Sample sample = {};
  readPots(sample,
           [](bool on) {
             digitalWrite(D10, on ? LOW : HIGH);
           },
           [](unsigned us) { delayMicroseconds(us); },
           [](int i) { return analogRead(pots[i]); });
  sample.mute = sw.read(switches);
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
  disableUnusedSensors();
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  analogReference(AR_VDD4); // full scale tracks the supply to the pots
  analogReadResolution(10);
  SwitchScan::release(switches);
  nrf_gpio_cfg_default(g_ADigitalPinMap[A4]);
  nrf_gpio_cfg_default(g_ADigitalPinMap[D9]);

  Bluefruit.autoConnLed(false);
  requireSuccess(Bluefruit.begin());
  Bluefruit.setEventCallback(onBleEvent);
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
  requireSuccess(publisher.publish(controls, transport, false));
  requireSuccess(Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE));
  requireSuccess(Bluefruit.Advertising.addService(mixer));
  requireSuccess(Bluefruit.ScanResponse.addName());
  Bluefruit.Advertising.restartOnDisconnect(true);
  requireSuccess(Bluefruit.Advertising.start(0));
}

void loop() {
  const uint32_t start = millis();
  sampleInputs();
  publisher.publish(controls, transport, Bluefruit.connected());
  const uint32_t now = millis();
  const uint32_t period = controls.interval(now);
  const uint32_t elapsed = now - start;
  delay(elapsed < period ? period - elapsed : 1);
}
