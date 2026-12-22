#pragma once

#include <cstdint>
#include <IthoHru350.h>

enum requested_ventilation_state: uint8_t {
    requested_ventilation_state_undefined,
    requested_ventilation_state_low,
    requested_ventilation_state_medium,
    requested_ventilation_state_high
};

bool join_itho_remote();
bool set_itho_manual_speed(IthoHru350::Speed speed);
IthoHru350::FanStatus read_itho_fan_status();
void check_measurements();
