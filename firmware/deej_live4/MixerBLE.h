#pragma once
#include <bluefruit.h>
#include <atomic>
#include "Controls.h"

// Single peripheral connection, one notification source. Use SoftDevice
// directly for ALL notifications. Never mix with Bluefruit notify() here:
// its independent packet semaphore can wait for 100 ms.
struct MixerBLE {
  BLECharacteristic& chr;
  std::atomic<bool> busy{false};
  uint32_t lastAttempt = 0;
  bool backoff = false;
  explicit MixerBLE(BLECharacteristic& c) : chr(c) {}

  void event(uint16_t type) {
    if (type == BLE_GATTS_EVT_HVN_TX_COMPLETE) {
      busy.store(false);
    } else if (type == BLE_GAP_EVT_DISCONNECTED || type == BLE_GAP_EVT_CONNECTED) {
      busy.store(false);
    }
  }
  bool ready() {
    const uint32_t age = millis() - lastAttempt;
    if (busy.load() && age < 250) return false;
    return !backoff || age >= 100;
  }
  uint16_t write(uint8_t* frame, uint16_t n) {
    const uint16_t written = chr.write(frame, n);
    return written;
  }
  bool notifyEnabled() { return chr.notifyEnabled(); }

  bool notify(uint8_t* frame, uint16_t n) {
    static_assert(deej::FrameSize <= 20, "One ATT packet required");
    lastAttempt = millis();
    backoff = true;
    const uint16_t id = Bluefruit.connHandle();
    if (id == BLE_CONN_HANDLE_INVALID || !chr.notifyEnabled(id)) {
      return false;
    }
    ble_gatts_hvx_params_t params = {};
    params.handle = chr.handles().value_handle;
    params.type = BLE_GATT_HVX_NOTIFICATION;
    params.p_len = &n;
    params.p_data = frame;
    busy.store(true); // Arm before the call so an early completion is not lost.
    const uint32_t status = sd_ble_gatts_hvx(id, &params);
    if (status != NRF_SUCCESS) {
      busy.store(false);
      return false;
    }
    backoff = false;
    return true;
  }
};
