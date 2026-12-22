#pragma once

#include <Wire.h>
#include <atomic>
#include <limits>

// One RFT CVE (536-0124) virtual remote on the HRU ECO 350 service bus.
// Serialize calls when sharing a remote between tasks. A successful send means an I2C ACK.
class IthoHru350 {
public:
    enum class Speed : uint8_t { Low = 2, Medium = 3, High = 4 };
    enum class ReadResult : uint8_t {
        Ok, Unavailable, BusBusy, WriteFailed, NoReply, InvalidReply,
        UnsupportedDevice, UnsupportedFormat
    };

    struct FanStatus {
        static constexpr double unavailableValue = std::numeric_limits<double>::quiet_NaN();
        ReadResult result = ReadResult::Unavailable;
        double supplyRpm = unavailableValue;
        double exhaustRpm = unavailableValue;
        int mode = -1;
        double requestedFanPercent = unavailableValue;
        double unitStatus = unavailableValue;
        double faultCode = unavailableValue;
        double bypassPosition = unavailableValue;
        double valvePosition = unavailableValue;
        double supplyTempC = unavailableValue;
        double exhaustTempC = unavailableValue;
    };

    explicit IthoHru350(TwoWire& bus) : bus_(bus) {}
    bool begin(int sda, int scl);
    bool setId(uint32_t id);
    bool join();
    bool setSpeed(Speed speed);
    FanStatus readFanStatus();

private:
    bool ensureController();
    bool busFree() const;
    bool send(const uint8_t* command, size_t length);
    bool writeFrame(const uint8_t* frame, size_t length);
    ReadResult query(uint16_t opcode);
    void receiveReply();

    TwoWire& bus_;
    int sda_ = -1;
    int scl_ = -1;
    bool controllerReady_ = false;
    uint8_t id_[3] = {};
    uint8_t sequence_ = 0;
    uint8_t reply_[128] = {};
    std::atomic<size_t> replySize_{0};
};
