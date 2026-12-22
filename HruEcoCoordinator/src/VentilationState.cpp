#include "VentilationState.hpp"
#include "DeviceData.hpp"
#include "LittleFS.hpp"

#include <Wire.h>
#include <esp_mac.h>
#include <mutex>

static constexpr int hru_sda = 16;
static constexpr int hru_scl = 15;
static IthoHru350 remote(Wire1);
static bool remote_ready = false;
// Serialize web requests with automatic writes, including the HRU's reply.
static std::mutex remote_mutex;
static requested_ventilation_state last_handled_demand = requested_ventilation_state_undefined;
static unsigned long last_send_time = 0;

static requested_ventilation_state get_highest_ventilation_state() {
    // keep in mind that this data may be changed by another thread..
    // but consindering it's just a few bools/ints and the sensors array doesn't 
    // get modified with new entries there should be no real race condition 
    // (I mean, there WILL be a race condition but the negative impact is 'almost' zero)
    // best case a too high ventilation state will be selected
    // worst case medium ventilation state by error..
    requested_ventilation_state state = requested_ventilation_state_low;

    bool has_any_associated_devices = false;
    for (const auto& sensor : sensors) {
        if (sensor.is_associated()) {
            has_any_associated_devices = true;
            state = max(sensor.get_highest_ventilation_state(), state);
        }
    }

    // !! safety !! - Occupants present = medium is required. Low is "no occupants".
    if (!has_any_associated_devices) {
        state = requested_ventilation_state_medium;
    }

    return state;
}

static bool ensure_remote_ready() {
    if (remote_ready) {
        return true;
    }
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK) {
        return false;
    }
    // The device-specific half of the factory MAC survives resets and reflashing.
    const uint32_t id = (uint32_t(mac[3]) << 16) | (uint32_t(mac[4]) << 8) | mac[5];
    remote.setId(id == 0 ? 1 : id);
    remote_ready = remote.begin(hru_sda, hru_scl);
    return remote_ready;
}

bool join_itho_remote() {
    std::lock_guard<std::mutex> guard(remote_mutex);
    if (!ensure_remote_ready() || !remote.join()) {
        return false;
    }
    // A speed frame before pairing may have been ACKed and ignored by the HRU.
    last_handled_demand = requested_ventilation_state_undefined;
    last_send_time = millis();
    return true;
}

bool set_itho_manual_speed(IthoHru350::Speed speed) {
    std::lock_guard<std::mutex> guard(remote_mutex);
    if (!ensure_remote_ready() || !remote.setSpeed(speed)) {
        return false;
    }
    // Let the manual command stand until automatic demand changes.
    last_handled_demand = get_highest_ventilation_state();
    return true;
}

IthoHru350::FanStatus read_itho_fan_status() {
    std::lock_guard<std::mutex> guard(remote_mutex);
    if (!ensure_remote_ready()) {
        return {};
    }
    return remote.readFanStatus();
}

static IthoHru350::Speed speed_for_state(requested_ventilation_state state) {
    switch (state) {
    case requested_ventilation_state_low:  return IthoHru350::Speed::Low;
    case requested_ventilation_state_high: return IthoHru350::Speed::High;
    default:                               return IthoHru350::Speed::Medium;
    }
}

void check_measurements() {
    std::lock_guard<std::mutex> guard(remote_mutex);
    const unsigned long now = millis();
    const unsigned long interval = std::max(1, global_config_data.interval);
    if ((now - last_send_time) / 1000 < interval) {
        return;
    }
    last_send_time = now;
    const auto state = get_highest_ventilation_state();
    if (last_handled_demand == state) {
        return;
    }
    if (ensure_remote_ready() && remote.setSpeed(speed_for_state(state))) {
        last_handled_demand = state;
        Serial.printf("HRU speed frame ACKed (level %u)\n", unsigned(state));
    } else {
        last_handled_demand = requested_ventilation_state_undefined;
        Serial.println(F("HRU I2C speed write failed; retry at next interval"));
    }
}
