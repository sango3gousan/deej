#include <bluefruit.h>
#include <Adafruit_TinyUSB.h>
#include "Publisher.h"
#include "PotPower.h"
#include "MixerBLE.h"
#include "SwitchScan.h"
#include "Battery.h"
#include <nrf_soc.h>

using namespace deej;

const uint8_t pots[Channels] = {A0, A1, A2, A3};
const uint8_t switches[Channels] = {D5, D6, D7, D8};
static SwitchScan sw;

BLEService mixer(ServiceUUID);
BLECharacteristic snapshot(StateUUID);
Controls controls;
Publisher publisher;
MixerBLE transport(snapshot);

#if !defined(ARDUINO_Seeed_XIAO_nRF52840) || defined(TARGET_SEEED_XIAO_NRF52840_SENSE)
#error Select Seeed XIAO nRF52840 (standard, non-mbed), Seeeduino nRF52 1.1.13
#endif

// USB-only test: set to 1 to demonstrate two warning flashes using fake mV.
#define DEEJ_LED_TEST 0
#ifdef DEEJ_LOCAL_VARIANT
extern "C" void deejVerifyVariant();
#endif
static BatteryWarning warning;
static uint32_t lastCheck, lastFlash;
static bool ledOnNow;

static uint16_t readBatteryMv() {
  analogReference(AR_INTERNAL_1_8);
  analogReadResolution(12);
  analogSampleTime(40);
  (void)analogRead(PIN_VBAT);
  uint32_t total = 0;
  for (int i = 0; i < 8; ++i) total += analogRead(PIN_VBAT);
  analogReference(AR_VDD4);
  analogReadResolution(10);
  analogSampleTime(3);
  return packMv((total + 4) / 8);
}

static void updateWarning(uint32_t now) {
  if (now - lastCheck >= 2000) {
    lastCheck = now;
    uint32_t status = 0;
    const bool usb = sd_power_usbregstatus_get(&status) != NRF_SUCCESS ||
                     (status & POWER_USBREGSTATUS_VBUSDETECT_Msk);
    const uint16_t mv = readBatteryMv();
    const bool wasLow = warning.low;
#if DEEJ_LED_TEST
    static uint8_t steps = 0;
    if (usb && steps < 6) {
      warning.update(steps < 3 ? 3400 : 3750, false);
      ++steps;
    } else
#endif
    warning.update(mv, usb);
    if (!wasLow && warning.low) lastFlash = now - 4000;
  }
  if (ledOnNow && (!warning.low || now - lastFlash >= 200)) {
    digitalWrite(D9, LOW);
    ledOnNow = false;
  }
  if (warning.low && now - lastFlash >= 4000) {
    lastFlash = now;
    digitalWrite(D9, HIGH);
    ledOnNow = true;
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
#ifdef DEEJ_LOCAL_VARIANT
  deejVerifyVariant(); // Link failure if the builder used the stock variant.
#endif
  // Also set LOW in the project-specific initVariant build. Neither
  // application code nor initVariant controls reset or the bootloader.
  digitalWrite(VBAT_ENABLE, LOW);
  pinMode(VBAT_ENABLE, OUTPUT);
  nrf_gpio_cfg_default(g_ADigitalPinMap[PIN_VBAT]);
  digitalWrite(D9, LOW);
  pinMode(D9, OUTPUT);
  // Preload OFF before enabling the output. External pull-up holds OFF at reset.
  digitalWrite(D10, HIGH);
  pinMode(D10, OUTPUT_H0S1);
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  analogReference(AR_VDD4); // full scale tracks the supply to the pots
  analogReadResolution(10);
  SwitchScan::release(switches);
  nrf_gpio_cfg_default(g_ADigitalPinMap[A4]);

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
  lastCheck = millis();
}

void loop() {
  const uint32_t start = millis();
  sampleInputs();
  publisher.publish(controls, transport, Bluefruit.connected());
  updateWarning(millis());
  const uint32_t now = millis();
  const uint32_t period = controls.interval(now);
  const uint32_t elapsed = now - start;
  delay(elapsed < period ? period - elapsed : 1);
}
