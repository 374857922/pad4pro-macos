// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../PenSession.h"
#include <cassert>
#include <initializer_list>
#include <string>

static std::string hex(const PenFrames &out) {
    std::string s;
    char byte[3];
    for (unsigned i = 0; i < out.count; ++i) {
        if (i) s += ' ';
        for (unsigned j = 0; j < out.frame[i].size; ++j) {
            snprintf(byte, sizeof(byte), "%02x", out.frame[i].bytes[j]);
            s += byte;
        }
    }
    return s;
}

static std::string receive(PenSession &s, std::initializer_list<uint8_t> bytes) { return hex(penReceived(&s, bytes.begin(), bytes.size())); }

int main() {
    // Undocked pens advertise these names; the tablet's own keyboard must not be taken for one.
    assert(penIsCandidate("OnePlus Pencil Pro") && penIsCandidate("oppo pencil 2 pro") && penIsCandidate("OnePlus Stylo 2"));
    assert(!penIsCandidate("OnePlus Pad 2 Pro Keyboard") && !penIsCandidate("Apple Pencil") && !penIsCandidate("") && !penIsCandidate(nullptr));

    // The stock table; its longer 4D45 prefixes win, any other version takes its default, and what is no version takes nothing.
    assert(penTypeForFirmware("4857.01.02.03") == 1 && penTypeForFirmware("4D45.03.00.12") == 3 && penTypeForFirmware("5357.01.00.01") == 4);
    assert(penTypeForFirmware("4D45.04.00.01") == 5 && penTypeForFirmware("4d45.05.00.01") == 6 && penTypeForFirmware("4D45.02.00.01") == 2);
    assert(penTypeForFirmware("5357.02.00.01") == 1);
    assert(!penTypeForFirmware(nullptr) && !penTypeForFirmware("") && !penTypeForFirmware("1.0.3") && !penTypeForFirmware("unknown"));

    // A pen seen for the first time: its firmware picks the type, then both commands go out.
    PenSession s = {};
    assert(hex(penDock(&s, true)).empty() && hex(penDock(&s, false)).empty());  // nobody to tell yet
    penLinked(&s, 0);
    assert(penScanType(s.docked, -1, s.type) == 0);
    assert(hex(penFirmwareRead(&s, "4D45.03.00.12")) == "2c90010101 2c390101");
    assert(penScanType(s.docked, -1, s.type) == 3);

    // Its echo of our start gets no answer; idle and writing are said back once each.
    assert(receive(s, {0x2c, 0x90, 1, 1, 1}).empty());
    assert(receive(s, {0x2c, 0x90, 1, 1, 0}) == "2c90010100" && receive(s, {0x2c, 0x90, 1, 1, 0}).empty());
    assert(receive(s, {0x2c, 0x90, 1, 1, 1}) == "2c90010101" && receive(s, {0x2c, 0x90, 1, 1, 1}).empty());
    assert(receive(s, {0x2c, 0x90, 1, 1}).empty() && receive(s, {0x2c, 0x90, 1, 1, 7}).empty() && receive(s, {}).empty());

    // Attached: the pen is told and the screen stops scanning, whatever the user chose. Lifted: both again.
    assert(hex(penDock(&s, true)) == "2c380101");
    assert(penScanType(s.docked, -1, s.type) == 0 && penScanType(s.docked, 5, s.type) == 0);
    assert(hex(penActivate(&s)) == "2c380101");  // the tablet woke with the pen attached
    assert(hex(penDock(&s, false)) == "2c90010101 2c390101");
    assert(penScanType(s.docked, -1, s.type) == 3 && penScanType(s.docked, 5, s.type) == 5 && penScanType(s.docked, 0, s.type) == 0);

    // The link drops: nothing is sent, and the pen keeps its type for when it comes back.
    s.linked = false;
    assert(hex(penActivate(&s)).empty() && hex(penDock(&s, true)).empty() && hex(penDock(&s, false)).empty());
    assert(penScanType(s.docked, -1, s.type) == 3);

    // The same pen with no readable version keeps the remembered type and is asked over its own service.
    penLinked(&s, 3);
    assert(hex(penFirmwareRead(&s, nullptr)) == "2c90010101 2c390101 2c060105" && s.type == 3 && !s.firmware[0]);

    // Another pen must not inherit that type; its own reply sets it.
    penLinked(&s, 0);
    assert(hex(penFirmwareRead(&s, nullptr)) == "2c90010101 2c390101 2c060105" && s.type == 0);
    assert(receive(s, {0x2c, 0x06, 1, 5}).empty() && s.type == 0);
    assert(receive(s, {0x2c, 0x06, 1, 5, 0x4d, 0x45, 0x04, 0x00, 0x12}).empty() && s.type == 5);
    assert(std::string(s.firmware) == "4D45.04.00.12");
}
