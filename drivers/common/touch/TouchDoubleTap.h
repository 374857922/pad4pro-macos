// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace sm8750touch {
// Only the SPI worker owns this state. No coordinates leave the recognizer.
struct DisplayDoubleTap {
    uint64_t start = 0, released = 0, armed = 0;
    int32_t x = 0, y = 0;
    uint8_t finger = 0;
    bool pending = false, blocked = false, second = false;
    uint32_t taps = 0, rejects = 0;

    void clear(bool block = false) {
        x = y = 0;
        start = released = 0;
        finger = 0;
        pending = second = false;
        blocked = block;
    }
    void begin(uint64_t now) { clear(); armed = now; }
    void reject() { ++rejects; clear(true); }
    bool near(int32_t px, int32_t py, int32_t radius) const {
        const int64_t dx = int64_t(px) - x, dy = int64_t(py) - y;
        return dx * dx + dy * dy <= int64_t(radius) * radius;
    }
    bool frame(uint64_t now, unsigned count, uint8_t id = 0, int32_t px = 0, int32_t py = 0) {
        if (blocked) {
            if (!count) clear();
            return false;
        }
        if (count > 1 || (count && (!id || now - armed < 300))) {
            reject();
            return false;
        }
        if (pending && now - released > 360) clear();
        if (count) {
            if (finger) {
                if (id != finger || now - start > 220 || !near(px, py, 72)) reject();
                return false;
            }
            if (pending && now - released < 35) {
                reject();
                return false;
            }
            second = pending && near(px, py, 160);
            pending = false;
            x = px;
            y = py;
            start = now;
            finger = id;
            return false;
        }
        if (!finger) return false;
        if (now - start < 12 || now - start > 220) {
            ++rejects;
            clear();
            return false;
        }
        ++taps;
        if (second) {
            clear();
            return true;
        }
        finger = 0;
        pending = true;
        released = now;
        return false;
    }
};
}
