// Wire protocol reference: Arjen Hiemstra's IthoWiFi (GPL-3.0),
// https://github.com/arjenhiemstra/ithowifi/tree/13b28fd910f6a2ca940bb358e58c8834ba14040d/software/NRG_itho_wifi/main
// See ithodevice/IthoVirtualRemoteCmd.cpp and the RFTCVE map in cc1101/IthoCC1101.cpp.
// For readback see ithodevice/IthoStatus.cpp, IthoInfoHelpers.cpp and devices/hru350.h.
#include "IthoHru350.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <string.h>

namespace {
constexpr uint8_t hruAddress = 0x41;
constexpr uint8_t replyAddress = 0x40;
constexpr uint32_t busFrequency = 100000U;
constexpr size_t replyHeaderSize = 6;
constexpr size_t replyOverhead = replyHeaderSize + 1; // Header and checksum
constexpr uint32_t replyTimeout = 125;
// Positions in the IthoWifi HRU 350 status map for firmware 1, 3, 4 and 5.
constexpr size_t fanPercentField = 0;
constexpr size_t supplyField = 3;
constexpr size_t exhaustField = 5;
constexpr size_t supplyTempField = 6;
constexpr size_t exhaustTempField = 7;
constexpr size_t statusField = 8;
constexpr size_t valveField = 11;
constexpr size_t bypassField = 12;
constexpr size_t faultCodeField = 22;
constexpr size_t modeField = 23;

uint8_t checksum(const uint8_t* bytes, size_t length) {
    uint8_t sum = 0;
    for (size_t i = 0; i < length; ++i) {
        sum += bytes[i];
    }
    return static_cast<uint8_t>(-sum);
}

size_t fieldWidth(uint8_t format) {
    if (format == 0x5B) {  // Itho's legacy unsigned 16-bit format
        return 2;
    }
    switch (format & 0x70) {
    case 0x10: return 2;
    case 0x20:
    case 0x70: return 4;
    default:   return 1;
    }
}

uint16_t readU16(const uint8_t* data) {
    return (uint16_t(data[0]) << 8) | data[1];
}

double decodeStatusValue(uint8_t format, const uint8_t* data) {
    // The low nibble selects the scale. Bit 7 makes the big-endian value signed.
    constexpr uint32_t divisors[] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000,
                                    100000000, 1, 1, 1, 1, 1, 256, 2};
    const size_t width = fieldWidth(format);
    int64_t value = 0;
    for (size_t byte = 0; byte < width; ++byte) {
        value = (value << 8) | data[byte];
    }
    const int64_t range = int64_t{1} << (8 * width);
    if ((format & 0x80) && value >= range / 2) {
        value -= range;
    }
    return static_cast<double>(value) / divisors[format & 0x0F];
}

bool decodeRpm(uint8_t format, const uint8_t* data, uint16_t& rpm) {
    if (format != 0x10 && format != 0x5B && format != 0x90) {
        return false;
    }
    const uint16_t value = readU16(data);
    if (format == 0x90 && value >= 0x8000) {
        return false;
    }
    rpm = value;
    return true;
}
}

bool IthoHru350::begin(int sda, int scl) {
    if (sda < 0 || scl < 0 || sda == scl) {
        return false;
    }
    if (sda != sda_ || scl != scl_) {
        controllerReady_ = false;
    }
    sda_ = sda;
    scl_ = scl;
    bus_.onReceive([this](int) { receiveReply(); });
    return ensureController();
}

bool IthoHru350::ensureController() {
    if (!controllerReady_ && sda_ >= 0 && bus_.end()) {
        controllerReady_ = bus_.begin(sda_, scl_, busFrequency);
        if (controllerReady_) {
            bus_.setTimeOut(200);
        }
    }
    return controllerReady_;
}

bool IthoHru350::setId(uint32_t id) {
    if (id > 0xFFFFFF) {
        id = 0;
    }
    id_[0] = static_cast<uint8_t>(id >> 16);
    id_[1] = static_cast<uint8_t>(id >> 8);
    id_[2] = static_cast<uint8_t>(id);
    return id != 0;
}

bool IthoHru350::join() {
    // Binding advertises the 22F1 and 10E0 capabilities under the same ID.
    const uint8_t command[] = {
        0x1F, 0xC9, 0x0C,
        0x00, 0x22, 0xF1, id_[0], id_[1], id_[2],
        0x01, 0x10, 0xE0, id_[0], id_[1], id_[2]
    };
    return send(command, sizeof(command));
}

bool IthoHru350::setSpeed(Speed speed) {
    if (speed < Speed::Low || speed > Speed::High) {
        return false;
    }
    const uint8_t command[] = {0x22, 0xF1, 0x03, 0x00, static_cast<uint8_t>(speed), 0x04};
    return send(command, sizeof(command));
}

bool IthoHru350::busFree() const {
    // Other controllers can use the service bus. Defer after 5 ms of activity
    // and leave recovery to the next attempt without clocking another master.
    const uint32_t started = micros();
    uint32_t idleSince = started;
    uint32_t now = started;
    while (now - started < 5000) {
        if (!gpio_get_level(static_cast<gpio_num_t>(sda_)) ||
            !gpio_get_level(static_cast<gpio_num_t>(scl_))) {
            idleSince = now;
        } else if (now - idleSince >= 100) {
            return true;
        }
        now = micros();
    }
    return false;
}

bool IthoHru350::send(const uint8_t* command, size_t length) {
    if (!(id_[0] || id_[1] || id_[2]) || !ensureController() || !busFree()) {
        return false;
    }

    // Full on-wire frame, including the write address for the outer checksum.
    const uint32_t now = millis();
    uint8_t frame[33] = {
        hruAddress << 1, 0x60, 0xC1, 0x01, 0x01, static_cast<uint8_t>(length + 11),
        static_cast<uint8_t>(now >> 24), static_cast<uint8_t>(now >> 16),
        static_cast<uint8_t>(now >> 8), static_cast<uint8_t>(now),
        0x16, id_[0], id_[1], id_[2], sequence_++
    };
    constexpr size_t headerLength = 15;
    memcpy(frame + headerLength, command, length);
    const size_t innerEnd = headerLength + length;
    // IthoWiFi sendRemoteCmd excludes the final command byte from its inner sum.
    // This also applies to the low byte of the final ID in a join frame.
    frame[innerEnd] = checksum(frame + 10, innerEnd - 11);
    frame[innerEnd + 1] = 0;
    frame[innerEnd + 2] = checksum(frame, innerEnd + 2);

    return writeFrame(frame, innerEnd + 3);
}

bool IthoHru350::writeFrame(const uint8_t* frame, size_t length) {
    bus_.beginTransmission(hruAddress);
    const size_t written = bus_.write(frame + 1, length - 1);
    const uint8_t result = bus_.endTransmission();
    return written == length - 1 && result == 0;
}

void IthoHru350::receiveReply() {
    size_t size = replySize_.load(std::memory_order_relaxed);
    while (bus_.available()) {
        const uint8_t byte = static_cast<uint8_t>(bus_.read());
        if (size < sizeof(reply_)) {
            reply_[size++] = byte;
        } else {
            size = sizeof(reply_) + 1; // Remember overflow while draining Wire.
        }
    }
    replySize_.store(size, std::memory_order_release);
}

IthoHru350::ReadResult IthoHru350::query(uint16_t opcode) {
    if (!ensureController()) {
        return ReadResult::Unavailable;
    }
    if (!busFree()) {
        return ReadResult::BusBusy;
    }

    uint8_t frame[] = {hruAddress << 1, replyAddress << 1,
                       uint8_t(opcode >> 8), uint8_t(opcode), 0x04, 0x00, 0x00};
    frame[6] = checksum(frame, 6);
    reply_[0] = replyAddress << 1;  // Wire receives everything after the address phase.
    replySize_.store(1, std::memory_order_relaxed);
    if (!writeFrame(frame, sizeof(frame))) {
        return ReadResult::WriteFailed;
    }

    // The HRU starts its own I2C write to 0x40 after our STOP.
    controllerReady_ = false;
    if (!bus_.end() || !bus_.begin(replyAddress, sda_, scl_, busFrequency)) {
        return ReadResult::Unavailable;
    }
    const uint32_t started = millis();
    do {
        delay(1);
        const size_t size = replySize_.load(std::memory_order_acquire);
        if (size >= replyHeaderSize && size >= replyOverhead + reply_[5]) {
            // Let Wire's receive task finish before tearing down target mode.
            delay(1);
            break;
        }
    } while (millis() - started < replyTimeout);
    if (!bus_.end()) {
        return ReadResult::Unavailable;
    }

    const size_t size = replySize_.load(std::memory_order_acquire);
    if (size == 1) {
        return ReadResult::NoReply;
    }
    if (size < replyOverhead || size > sizeof(reply_) || size != replyOverhead + reply_[5] ||
        reply_[1] != hruAddress << 1 || (readU16(reply_ + 2) & 0x3FFF) != (opcode & 0x3FFF) ||
        checksum(reply_, size) != 0) {
        return ReadResult::InvalidReply;
    }
    return ReadResult::Ok;
}

IthoHru350::FanStatus IthoHru350::readFanStatus() {
    FanStatus status;
    status.result = query(0x90E0);
    if (status.result != ReadResult::Ok) {
        return status;
    }
    if (reply_[5] < 6) {
        status.result = ReadResult::InvalidReply;
        return status;
    }
    const uint8_t firmware = reply_[11];
    if (reply_[8] != 0 || reply_[9] != 0x2B ||
        (firmware != 1 && firmware != 3 && firmware != 4 && firmware != 5)) {
        status.result = ReadResult::UnsupportedDevice;
        return status;
    }

    status.result = query(0x2400);
    if (status.result != ReadResult::Ok) {
        return status;
    }
    const size_t fieldCount = reply_[5];
    constexpr size_t maxFields = 30; // Upstream HRU 350 map for firmware 1, 3, 4 and 5.
    if (fieldCount <= exhaustField || fieldCount > maxFields) {
        status.result = ReadResult::UnsupportedFormat;
        return status;
    }
    uint8_t format[maxFields];
    size_t offsets[maxFields];
    size_t dataSize = 0;
    for (size_t field = 0; field < fieldCount; ++field) {
        format[field] = reply_[replyHeaderSize + field];
        offsets[field] = dataSize;
        dataSize += fieldWidth(format[field]);
    }

    status.result = query(0x2401);
    if (status.result != ReadResult::Ok) {
        return status;
    }
    const uint8_t* data = reply_ + replyHeaderSize;
    if (reply_[5] != dataSize) {
        status.result = ReadResult::InvalidReply;
        return status;
    }
    if (!decodeRpm(format[supplyField], data + offsets[supplyField], status.supplyRpm) ||
        !decodeRpm(format[exhaustField], data + offsets[exhaustField], status.exhaustRpm)) {
        status.result = ReadResult::UnsupportedFormat;
        return status;
    }
    const auto readField = [&](size_t field) {
        return field < fieldCount ? decodeStatusValue(format[field], data + offsets[field])
                                  : FanStatus::unavailableValue;
    };
    status.requestedFanPercent = readField(fanPercentField);
    status.unitStatus = readField(statusField);
    status.faultCode = readField(faultCodeField);
    status.bypassPosition = readField(bypassField);
    status.valvePosition = readField(valveField);
    status.supplyTempC = readField(supplyTempField);
    status.exhaustTempC = readField(exhaustTempField);
    if (fieldCount > modeField) {
        const uint8_t* mode = data + offsets[modeField];
        switch (format[modeField]) {
        case 0x00: case 0x80: status.mode = mode[0]; break;
        case 0x10: case 0x90: status.mode = readU16(mode); break;
        }
    }
    return status;
}
