#ifdef NDEBUG
#undef NDEBUG
#endif

#include "IthoHru350.h"
#include "driver/gpio.h"

#include <cassert>
#include <cmath>

uint32_t micros() {
    static uint32_t ticks = UINT32_MAX - 50;
    return ticks++;
}

static uint32_t tick = 0x01020304;
static TwoWire* receivingBus;
uint32_t millis() { return tick; }
void delay(uint32_t ms) {
    tick += ms;
    if (receivingBus) receivingBus->receiveNextChunk();
}
int heldLowPin = -1;
int gpio_get_level(gpio_num_t pin) { return pin != heldLowPin; }

static void check_remote_commands() {
    TwoWire bus;
    IthoHru350 remote(bus);
    using Speed = IthoHru350::Speed;
    assert(!remote.join());
    assert(!remote.begin(17, 17));
    assert(remote.begin(17, 18));
    assert(bus.timeout == 200);
    assert(!remote.join());
    assert(remote.setId(0x12ABCD));

    // Recorded by running IthoWiFi sendRemoteCmd at 13b28fd910f6a2ca940bb358e58c8834ba14040d
    // with millis() = 0x01020304 and remote ID 12:AB:CD for the RFTCVE remote map.
    // Every expected byte includes the I2C address phase synthesized by the Wire double.
    assert(remote.join());
    assert((bus.bytes == std::vector<uint8_t>{
        0x82, 0x60, 0xC1, 0x01, 0x01, 0x1A, 0x01, 0x02, 0x03, 0x04, 0x16, 0x12,
        0xAB, 0xCD, 0x00, 0x1F, 0xC9, 0x0C, 0x00, 0x22, 0xF1, 0x12, 0xAB, 0xCD,
        0x01, 0x10, 0xE0, 0x12, 0xAB, 0xCD, 0x21, 0x00, 0x6A
    }));
    assert(remote.setSpeed(Speed::Low));
    assert((bus.bytes == std::vector<uint8_t>{
        0x82, 0x60, 0xC1, 0x01, 0x01, 0x11, 0x01, 0x02, 0x03, 0x04, 0x16, 0x12,
        0xAB, 0xCD, 0x01, 0x22, 0xF1, 0x03, 0x00, 0x02, 0x04, 0x47, 0x00, 0x3C
    }));
    assert(remote.setSpeed(Speed::Medium));
    assert((bus.bytes == std::vector<uint8_t>{
        0x82, 0x60, 0xC1, 0x01, 0x01, 0x11, 0x01, 0x02, 0x03, 0x04, 0x16, 0x12,
        0xAB, 0xCD, 0x02, 0x22, 0xF1, 0x03, 0x00, 0x03, 0x04, 0x45, 0x00, 0x3C
    }));
    assert(remote.setSpeed(Speed::High));
    assert((bus.bytes == std::vector<uint8_t>{
        0x82, 0x60, 0xC1, 0x01, 0x01, 0x11, 0x01, 0x02, 0x03, 0x04, 0x16, 0x12,
        0xAB, 0xCD, 0x03, 0x22, 0xF1, 0x03, 0x00, 0x04, 0x04, 0x43, 0x00, 0x3C
    }));

    heldLowPin = 17;
    assert(!remote.join());
    heldLowPin = 18;
    assert(!remote.join());
    heldLowPin = -1;
    assert(!remote.setSpeed(static_cast<Speed>(0)));
    assert(bus.transmissions == 4);
    bus.result = 2;
    assert(!remote.setSpeed(Speed::Medium));
    bus.result = 0;
    bus.capacity = 31;
    assert(!remote.join());
    bus.capacity = 32;
    assert(remote.join());
    assert(!remote.setId(0x1000000));
    assert(!remote.join());
    assert(!remote.setId(0));
    assert(!remote.setSpeed(Speed::Medium));
}

// Test replies include the two Itho address bytes in the checksum. The fake
// target receives the I2C payload only, just as on the ESP32-S3.
static TwoWire::Bytes reply(uint16_t opcode, const TwoWire::Bytes& payload) {
    TwoWire::Bytes frame{0x82, uint8_t(opcode >> 8), uint8_t(opcode),
                         0x01, static_cast<uint8_t>(payload.size())};
    uint8_t checksum = 0x80;
    frame.insert(frame.end(), payload.begin(), payload.end());
    for (uint8_t byte : frame) checksum += byte;
    frame.push_back(static_cast<uint8_t>(-checksum));
    return frame;
}

static void check_live_readback() {
    using Bytes = TwoWire::Bytes;
    using Result = IthoHru350::ReadResult;
    const Bytes device = reply(0x90E0, {0, 1, 0, 0x2B, 0x39, 5, 0});
    Bytes format{0x91, 0x10, 0x10, 0x90, 0x10, 0x90, 0x92, 0x92, 0x00, 0x92, 0x92, 0x10, 0x00};
    format.resize(24, 0x00);
    Bytes values{
        0x01, 0x40,                         // Requested fan speed, 32%
        0x00, 0x00,                         // Balance
        0x04, 0x76, 0x04, 0x7B,             // Requested and measured supply RPM
        0x02, 0xFA, 0x02, 0xF8,             // Requested and measured exhaust RPM
        0x07, 0x32, 0xF9, 0xF7,             // Supply 18.42 C, exhaust -15.45 C
        0x00,                               // Status
        0x07, 0x32, 0xF9, 0xF7,             // Room and outdoor temperatures
        0x00, 0x01, 0x02,                   // Valve and bypass positions
    };
    values.insert(values.end(), 9, 0x00);     // Fields 13 to 21
    values.insert(values.end(), {8, 24});   // Fault code and mode
    const Bytes statusFormat = reply(0xA400, format);
    const Bytes status = reply(0xA401, values);

    TwoWire bus;
    receivingBus = &bus;
    IthoHru350 remote(bus);
    assert(remote.begin(17, 18));
    // The test status deliberately has different requested and measured RPMs.
    bus.replies = {{device}, {statusFormat}, {{status.begin(), status.begin() + 13},
                                             {status.begin() + 13, status.end()}}};
    const auto first = remote.readFanStatus();
    assert(first.result == Result::Ok);
    assert(first.supplyRpm == 1147 && first.exhaustRpm == 760 && first.mode == 24);
    assert(first.requestedFanPercent == 32 && first.unitStatus == 0 && first.faultCode == 8);
    assert(first.bypassPosition == 2 && first.valvePosition == 1);
    assert(std::abs(first.supplyTempC - 18.42) < 0.001 && std::abs(first.exhaustTempC + 15.45) < 0.001);
    assert((bus.writes == std::vector<Bytes>{{0x82, 0x80, 0x90, 0xE0, 0x04, 0x00, 0x8A},
                                             {0x82, 0x80, 0x24, 0x00, 0x04, 0x00, 0xD6},
                                             {0x82, 0x80, 0x24, 0x01, 0x04, 0x00, 0xD5}}));

    // Extra trailing fields and a scaled RPM can coexist with an unavailable fan reading.
    Bytes extendedFormat = format;
    Bytes extendedValues = values;
    extendedFormat[3] = 0x91;
    extendedValues[6] = 0x3D;
    extendedValues[7] = 0x3B;
    extendedValues[10] = 0xFF;
    extendedValues[11] = 0xFF;
    extendedFormat.resize(31, 0);
    extendedFormat.push_back(0x20);
    extendedValues.insert(extendedValues.end(), 11, 0);
    bus.replies = {{device}, {reply(0xA400, extendedFormat)}, {reply(0xA401, extendedValues)}};
    const auto extended = remote.readFanStatus();
    assert(extended.result == Result::Ok);
    assert(extended.supplyRpm == 1567.5 && std::isnan(extended.exhaustRpm));
    assert(extended.faultCode == 8 && extended.mode == 24);

    // A shorter layout reports two new values and no mode.
    format.resize(6);
    format[0] = 0x1F;
    values.resize(12);
    values[0] = 0;
    values[1] = 65;  // 32.5% using a divisor of 2
    values[6] = 0;
    values[7] = 0;
    values[11] = 0xEE;
    const Bytes shorterFormat = reply(0xA400, format);
    bus.replies = {{device}, {shorterFormat}, {reply(0xA401, values)}};
    const auto second = remote.readFanStatus();
    assert(second.result == Result::Ok);
    assert(second.supplyRpm == 0 && second.exhaustRpm == 750 && second.mode == -1);
    assert(second.requestedFanPercent == 32.5 && std::isnan(second.unitStatus) && std::isnan(second.faultCode));
    assert(std::isnan(second.bypassPosition) && std::isnan(second.valvePosition));
    assert(std::isnan(second.supplyTempC) && std::isnan(second.exhaustTempC));

    bus.replies = {{device}, {reply(0xA400, Bytes(format.begin(), format.begin() + 4))},
                            {reply(0xA401, Bytes(values.begin(), values.begin() + 8))}};
    const auto partial = remote.readFanStatus();
    assert(partial.result == Result::Ok);
    assert(partial.supplyRpm == 0 && std::isnan(partial.exhaustRpm));

    bus.replies = {{device}, {reply(0xA400, {})}};
    assert(remote.readFanStatus().result == Result::UnsupportedFormat);

    bus.replies = {{device}, {statusFormat}};
    const auto missing = remote.readFanStatus();
    assert(missing.result == Result::NoReply);
    assert(std::isnan(missing.supplyRpm) && std::isnan(missing.exhaustRpm) && missing.mode == -1);
    assert(std::isnan(missing.requestedFanPercent) && std::isnan(missing.supplyTempC));

    Bytes corrupt = status;
    corrupt.back() ^= 1;
    bus.replies = {{device}, {statusFormat}, {corrupt}};
    assert(remote.readFanStatus().result == Result::InvalidReply);
    values.pop_back();
    bus.replies = {{device}, {shorterFormat}, {reply(0xA401, values)}};
    assert(remote.readFanStatus().result == Result::InvalidReply);
    bus.replies = {{reply(0x90E0, {0, 1, 0, 0x2B, 0x39, 6, 0})}};
    assert(remote.readFanStatus().result == Result::UnsupportedDevice);

    heldLowPin = 18;
    assert(remote.readFanStatus().result == Result::BusBusy);
    heldLowPin = -1;
    bus.result = 2;
    assert(remote.readFanStatus().result == Result::WriteFailed);
    bus.result = 0;
    assert(remote.setId(0x12ABCD));
    assert(remote.setSpeed(IthoHru350::Speed::High));
    receivingBus = nullptr;
}

int main() {
    check_remote_commands();
    check_live_readback();
}
