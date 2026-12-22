#pragma once

#include <stddef.h>
#include <stdint.h>
#include <cassert>
#include <deque>
#include <functional>
#include <utility>
#include <vector>

class TwoWire {
public:
    using Bytes = std::vector<uint8_t>;
    using Chunks = std::deque<Bytes>;

    bool begin(int sda, int scl, uint32_t hz) {
        assert(!controller && !target);
        controller = sda == 17 && scl == 18 && hz == 100000;
        return controller;
    }
    bool begin(uint8_t address, int sda, int scl, uint32_t hz) {
        assert(!controller && !target);
        target = address == 0x40 && sda == 17 && scl == 18 && hz == 100000;
        if (target && !replies.empty()) {
            chunks = std::move(replies.front());
            replies.pop_front();
        }
        return target;
    }
    bool end() {
        controller = target = false;
        chunks.clear();
        return true;
    }
    void onReceive(const std::function<void(int)>& callback) { receive = callback; }
    int available() { return static_cast<int>(rx.size() - rxIndex); }
    int read() { return available() ? rx[rxIndex++] : -1; }
    void receiveNextChunk() {
        if (!target || chunks.empty()) return;
        rx = std::move(chunks.front());
        chunks.pop_front();
        rxIndex = 0;
        receive(available());
    }
    void setTimeOut(uint16_t ms) { timeout = ms; }
    void beginTransmission(uint8_t address) {
        assert(controller);
        ++transmissions;
        bytes = {static_cast<uint8_t>(address << 1)};
    }
    size_t write(const uint8_t* payload, size_t count) {
        if (count > capacity) count = capacity;
        bytes.insert(bytes.end(), payload, payload + count);
        return count;
    }
    uint8_t endTransmission() {
        writes.push_back(bytes);
        return result;
    }

    uint16_t timeout = 0;
    unsigned transmissions = 0;
    Bytes bytes;
    std::vector<Bytes> writes;
    std::deque<Chunks> replies;
    uint8_t result = 0;
    size_t capacity = 32;

private:
    bool controller = false;
    bool target = false;
    Chunks chunks;
    Bytes rx;
    size_t rxIndex = 0;
    std::function<void(int)> receive;
};
