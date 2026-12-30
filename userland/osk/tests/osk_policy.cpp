// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for the choice of the on-screen keyboard and HID keyboard classification.
#include "../OskPolicy.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <vector>

static void testDeviceClassification() {
    // Non-keyboard HID devices and boundary usages are ignored.
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xc52b, "USB", 1u, 2u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 7u, true));   // Keypad (not Keyboard)
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 2u, 6u, true));   // Non-Generic-Desktop page
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 6u, 1u, true));   // Swapped page/usage

    // The tablet's own HID services (cover, buttons, USB debug HID, touch screen, stylus) publish Built-In.
    assert(!erhai_osk_is_external_keyboard(true, 0x22d9, 0x3869, "Serial", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1af4, 0x5055, "USB", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1234, 0x5678, "SPI", 1u, 6u, true));
    // Built-In wins over transport and vendor.
    assert(!erhai_osk_is_external_keyboard(true, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // A program's keyboard is not one to type on: an IOHIDUserDevice, and Karabiner's DriverKit one, which has no transport (#1133).
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "Virtual", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x16c0, 0x27db, "", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x16c0, 0x27db, nullptr, 1u, 6u, true));

    // Non-keyboard PrimaryUsage values (e.g. BLE styluses, mice, pointers, gamepads,
    // consumer remotes, and digitizers) are rejected by the primary-usage gate.
    assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x386a, "Bluetooth Low Energy", 1u, 2u, true));  // OnePlus Pencil Pro
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 2u, true));  // BLE Mouse
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 1u, true));  // Pointer
    assert(!erhai_osk_is_external_keyboard(false, 0x054c, 0x0ce6, "Bluetooth", 1u, 5u, true));             // Gamepad
    assert(!erhai_osk_is_external_keyboard(false, 0x0000, 0x0000, "Bluetooth Low Energy", 12u, 1u, true)); // Consumer Control
    assert(!erhai_osk_is_external_keyboard(false, 0x056a, 0x037a, "USB", 13u, 2u, true));                  // Digitizer / Pen

    // Real external USB and Bluetooth keyboards with primary usage (1, 6) count, whatever their vendor.
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x3434, 0x0404, "Bluetooth Low Energy", 1u, 6u, true));   // BLE keyboard
    assert(erhai_osk_is_external_keyboard(false, 0x046d, 0xb35b, "BluetoothLowEnergy", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x1af4, 0x0001, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // The cover, attached or over Bluetooth, is ErhaiKeyboard's to report.
    for (const char *transport : {"Serial", "Bluetooth", "Bluetooth Low Energy"})
        assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, transport, 1u, 6u, true));
    // The first OnePlus Pencil calls itself a keyboard.
    assert(!erhai_osk_is_external_keyboard(false, 0x330a, 0x0001, "Bluetooth Low Energy", 1u, 6u, false));
}

static void testLetters() {
    const auto types = [](std::initializer_list<uint8_t> d) { return erhai_osk_types_letters(d.begin(), d.size()); };
    // The first OnePlus Pencil: five slots for F21 alone (#669).
    assert(!types({0x05, 1, 0x09, 6, 0xa1, 1, 0x85, 2, 0x95, 5, 0x75, 8, 0x15, 0, 0x25, 0x70, 0x05, 7, 0x19, 0x70, 0x29, 0x70, 0x81, 0, 0xc0}));
    // The boot keyboard of HID 1.11, appendix E.6: modifiers, LEDs, then six slots for the keys 0 to 101.
    assert(types({0x05, 1, 0x09, 6, 0xa1, 1, 0x05, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2,
                  0x95, 5, 0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2, 0x95, 6, 0x75, 8, 0x25, 0x65, 0x05, 7, 0x19, 0, 0x29, 0x65, 0x81, 0, 0xc0}));
    assert(types({0x05, 7, 0x19, 4, 0x2a, 0xff, 0, 0x81, 2}));     // a bit for each key, two-byte maximum
    assert(types({0x05, 7, 0x09, 4, 0x81, 2}));
    assert(!types({0x05, 7, 0x19, 0, 0x29, 0x65, 0x91, 0}));       // an output is not a key
    assert(!types({0x05, 9, 0x19, 1, 0x29, 5, 0x81, 2}));          // mouse buttons 1 to 5
    assert(!types({0x05, 7, 0x19, 0, 0x2a, 0xff}));                // cut short
    assert(!types({}));
    // Logitech's M585 mouse (#831): keys 0 to 164 and no light. With lights it is a keyboard that has a touchpad.
    std::vector<uint8_t> m585 = {
        5, 1, 9, 6, 0xa1, 1, 0x85, 1, 5, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1,
        0x95, 8, 0x81, 2, 0x95, 6, 0x75, 8, 0x15, 0, 0x26, 0xa4, 0, 5, 7, 0x19, 0, 0x2a, 0xa4, 0,
        0x81, 0, 0xc0, 5, 1, 9, 2, 0xa1, 1, 0x85, 2, 9, 1, 0xa1, 0, 0x95, 0x10, 0x75, 1, 0x15,
        0, 0x25, 1, 5, 9, 0x19, 1, 0x29, 0x10, 0x81, 2, 5, 1, 0x16, 1, 0xf8, 0x26, 0xff, 7, 0x75,
        0x0c, 0x95, 2, 9, 0x30, 9, 0x31, 0x81, 6, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 1, 9, 0x38, 0x81,
        6, 0x95, 1, 5, 0x0c, 0x0a, 0x38, 2, 0x81, 6, 0xc0, 0xc0, 6, 0x43, 0xff, 0x0a, 2, 2, 0xa1, 1,
        0x85, 0x11, 0x75, 8, 0x95, 0x13, 0x15, 0, 0x26, 0xff, 0, 9, 2, 0x81, 0, 9, 2, 0x91, 0, 0xc0};
    assert(!erhai_osk_types_letters(m585.data(), m585.size()));
    for (const uint8_t b : {0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2}) m585.push_back(b);
    assert(erhai_osk_types_letters(m585.data(), m585.size()));
}

// On a desktop: ours by its icon beside a real keyboard, by a finger too without one, and the system's when ours is not there.
static void testDesktop() {
    for (unsigned bits = 0; bits < 128; ++bits) {
        const bool switchControl = bits & 1, keyboard = bits & 2, unknown = bits & 4, device = bits & 8, seen = bits & 16, waiting = bits & 32;
        const ErhaiOskFacts now = {switchControl, keyboard, unknown, false, device, seen, waiting, bits & 64 ? ERHAI_OSK_SYSTEM : ERHAI_OSK_NOTHING};
        const ErhaiOskTarget target = erhai_osk_target(now);
        if (switchControl || (unknown && !keyboard)) assert(target.touch == ERHAI_OSK_AWAY && target.system == ERHAI_OSK_LEAVE);
        else if (keyboard) assert(target.touch == ERHAI_OSK_MANUAL && target.system == ERHAI_OSK_OFF);
        else assert(target.touch == ERHAI_OSK_AUTO && target.system == (device || waiting ? ERHAI_OSK_OFF : ERHAI_OSK_ON));
        assert(erhai_osk_still_asked(now) == ERHAI_OSK_NOTHING);
    }
}

// erhai-osk, ErhaiTouchKeyboard and the two numbers between them, from the locking of the screen on.
struct Tablet {
    bool shows;    // ErhaiTouchKeyboard's window comes before the lock screen
    bool answers;  // its process is not stuck
    bool hidden = false;  // by its hide key, and no finger came since
    bool locked = true, word = true, session = false;  // the session says so later than loginwindow
    ErhaiOskFacts facts = {};
    uint64_t mode = 0, answer = 0, time = 0;
    ErhaiOskRise ours = {};
    ErhaiOskState system = ERHAI_OSK_LEAVE;

    void decide() {
        facts.loginOrLocked = erhai_osk_is_locked(word, session);
        facts.touchSeen = mode && answer == mode;
        facts.asked = erhai_osk_still_asked(facts);
        const ErhaiOskMode touch = erhai_osk_target(facts).touch;
        if (!mode || (mode & ERHAI_OSK_MODE_BITS) != touch) {
            mode = ++time * (ERHAI_OSK_MODE_BITS + 1) | touch;
            facts.touchSeen = false;
            facts.waiting = facts.touchDevice;
        }
        system = erhai_osk_target(facts).system;
    }

    void tell() {
        if (!facts.touchDevice || !answers) return;
        const uint64_t said = erhai_osk_answer(&ours, mode, ours.up && shows);
        if (!said) return;
        answer = said;
        facts.asked = erhai_osk_heard(facts.asked, mode, answer);
    }

    // Until nobody has anything left to say and nothing is waited for: the cover, and then a mode that comes of it.
    void settle() {
        for (;;) {
            for (unsigned i = 0; i < 3; ++i) {
                decide();
                if (facts.touchDevice && answers) erhai_osk_set_mode(&ours, ErhaiOskMode(mode & ERHAI_OSK_MODE_BITS));
                tell();
            }
            decide();
            if (!facts.waiting && !facts.coverUnknown) return;
            facts.waiting = facts.coverUnknown = false;
        }
    }

    void finger() {
        if (facts.touchDevice && answers) {
            hidden = false;
            erhai_osk_pressed(&ours, false);
        }
        tell();
        settle();
    }

    // There is a keyboard on the screen: the system's is on, or the window of ours is seen.
    bool typing() const {
        return system == ERHAI_OSK_ON || (facts.touchDevice && answers && ours.up && shows);
    }

    void check() const {
        // Without a real keyboard there is one, unless it was hidden just now. Beside one it stays out of the way.
        if (locked && !facts.keyboard && !hidden) assert(typing());
        // With one, or hidden: a finger brings it.
        Tablet touched = *this;
        touched.finger();
        if (locked) assert(touched.typing());
    }

    void step(unsigned what) {
        switch (what) {
            case 0: finger(); break;
            case 1:  // the hide key
                if (!(ours.up && shows && facts.touchDevice && answers && locked)) return;
                hidden = true;
                ours.up = false;
                tell();
                break;
            case 2:  // the screenshot keys
                hidden = false;
                facts.asked = facts.asked == ERHAI_OSK_SYSTEM ? ERHAI_OSK_UP : ERHAI_OSK_SYSTEM;
                break;
            case 3:  // a keyboard comes or goes
                hidden = false;
                facts.keyboard = !facts.keyboard;
                break;
            case 4:  // ErhaiTouchKeyboard ends, or starts
                facts.touchDevice = !facts.touchDevice;
                facts.waiting = false;
                if (facts.touchDevice) mode = 0, ours = {};
                break;
            case 5:  // the display wakes, and the window comes before the lock screen no more, or again
                shows = !shows;
                tell();
                break;
            case 6:  // unlocked, with the focus in a text, and locked again
                hidden = false;
                locked = word = !locked;
                session = false;
                ours.text = true;
                break;
            case 7:  // another user's session was in front, which ends with loginwindow's word that this one is unlocked
                word = false;
                session = locked;
                break;
        }
        settle();
        // Unlocking raises nothing.
        if (what == 6 && !locked && facts.touchDevice && answers) assert(!ours.up);
    }

    void explore(unsigned depth) const {
        check();
        for (unsigned what = 0; depth && what < 8; ++what) {
            Tablet next = *this;
            next.step(what);
            next.explore(depth - 1);
        }
    }
};

// Nobody is locked out (#1138): through every order of what can happen at a locked screen, whatever is believed of a real keyboard.
static void testLocked() {
    for (unsigned bits = 0; bits < 64; ++bits) {
        Tablet tablet = {bool(bits & 1), bool(bits & 2)};
        // As the desktop left it.
        tablet.ours.mode = ERHAI_OSK_AUTO;
        tablet.ours.up = tablet.ours.text = bits & 4;
        tablet.facts.keyboard = bits & 8;
        tablet.facts.coverUnknown = bits & 16;
        tablet.facts.touchDevice = bits & 32;
        tablet.settle();
        // A keyboard that is there keeps ours down, and the system's too while ours waits for a finger.
        if (tablet.facts.keyboard && tablet.facts.touchDevice && tablet.answers) assert(!tablet.ours.up && tablet.system == ERHAI_OSK_OFF);
        tablet.explore(4);
    }
    // The window goes behind the lock screen without anything else happening: the next finger finds out.
    Tablet tablet = {true, true};
    tablet.facts.touchDevice = true;
    tablet.settle();
    assert(tablet.system == ERHAI_OSK_OFF && tablet.typing());
    tablet.shows = false;
    tablet.finger();
    assert(tablet.system == ERHAI_OSK_ON);
    // An answer to an earlier mode asks for nothing.
    assert(erhai_osk_heard(ERHAI_OSK_NOTHING, 16 | ERHAI_OSK_FINGER, 8 | ERHAI_OSK_ALWAYS) == ERHAI_OSK_NOTHING);
}

static void testRise() {
    ErhaiOskRise k = {};
    // By the icon alone beside a real keyboard: neither the focus nor a finger does anything.
    erhai_osk_focused(&k, true);
    erhai_osk_pressed(&k, false);
    erhai_osk_looked(&k, false, true, true);
    assert(!k.up);
    k.up = true;
    erhai_osk_focused(&k, false);
    assert(k.up);
    // The cover comes off with the focus out of a text, and in one.
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(!k.up);
    erhai_osk_set_mode(&k, ERHAI_OSK_MANUAL);
    erhai_osk_focused(&k, true);
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(k.up);
    // From field to field, by a mouse as well once it is up (#945), but a mouse alone does not raise it.
    erhai_osk_pressed(&k, true);
    erhai_osk_focused(&k, true);
    assert(k.up);
    erhai_osk_focused(&k, false);
    assert(!k.up);
    erhai_osk_focused(&k, true);
    assert(!k.up);
    erhai_osk_pressed(&k, false);
    erhai_osk_focused(&k, true);
    assert(k.up);
    // Hidden, then in the same text (#958): a scroll, a selection, a tap elsewhere in it, a tap in an empty field.
    k.up = false;
    erhai_osk_looked(&k, false, false, false);
    erhai_osk_looked(&k, true, true, false);
    assert(!k.up);
    erhai_osk_looked(&k, false, true, false);
    assert(k.up);
    k.up = false;
    erhai_osk_looked(&k, false, false, true);
    assert(k.up);
    // A look that comes after the focus has gone.
    erhai_osk_focused(&k, false);
    erhai_osk_looked(&k, false, true, true);
    assert(!k.up);
    // Locked: up whatever the focus, until hidden; then a finger brings it back, a mouse does not.
    erhai_osk_set_mode(&k, ERHAI_OSK_ALWAYS);
    erhai_osk_focused(&k, false);
    assert(k.up);
    k.up = false;
    erhai_osk_set_mode(&k, ERHAI_OSK_ALWAYS);
    erhai_osk_pressed(&k, true);
    assert(!k.up);
    erhai_osk_pressed(&k, false);
    assert(k.up);
    // Unlocked in a text: down until a finger comes.
    k.text = true;
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(!k.up);
}

// The system's keyboard through SEQUENCE: what is wanted, whether the preference is on, whether Assistive Control is
// running, and whether UAVirtualKeyboardSetEnabled has to be called.
struct Step {
    ErhaiOskState wanted;
    bool enabled, running, switches;
};

static void testSystemKeyboard() {
    const Step sequence[] = {
        {ERHAI_OSK_OFF, true, true, true},     // at startup with a keyboard attached, still on from the last session
        {ERHAI_OSK_OFF, true, true, false},    // the user opened it
        {ERHAI_OSK_OFF, false, false, false},  // and closed it
        {ERHAI_OSK_ON, false, false, true},    // the only way to type: neither preference nor process is on
        {ERHAI_OSK_ON, true, true, false},     // both preference and Assistive Control are now on
        {ERHAI_OSK_ON, true, false, true},     // virtualKeyboardOnOff is true (seeded or process exited), Assistive Control not running
        {ERHAI_OSK_ON, false, true, true},     // preference cleared while process still lingers
        {ERHAI_OSK_ON, false, false, true},    // the user closed it: it comes back
        {ERHAI_OSK_OFF, true, false, true},    // touch or physical keyboard arrives while preference is true and process not running
        {ERHAI_OSK_ON, true, true, false},     // back to system keyboard already running
        {ERHAI_OSK_OFF, false, true, true},    // touch or physical keyboard arrives while process lingers with preference already false
        {ERHAI_OSK_LEAVE, false, false, false},// Switch Control is on
        {ERHAI_OSK_LEAVE, true, false, false},
        {ERHAI_OSK_LEAVE, false, true, false},
        {ERHAI_OSK_LEAVE, true, true, false},
        {ERHAI_OSK_ON, false, false, true},
    };
    ErhaiOskState last = ERHAI_OSK_LEAVE;
    for (const Step &step : sequence)
        assert(erhai_osk_switches(&last, step.wanted, step.enabled, step.running) == step.switches);

    // Exhaustive truth table across all 3 x 3 x 2 x 2 = 36 (prev, wanted, enabled, running) combinations.
    for (const auto prev : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
        for (const auto wanted : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
            for (const bool enabled : {false, true}) {
                for (const bool running : {false, true}) {
                    ErhaiOskState st = prev;
                    const bool wantSwitch = wanted == ERHAI_OSK_ON
                                                ? !(enabled && running)
                                                : (wanted == ERHAI_OSK_OFF && prev != ERHAI_OSK_OFF && (enabled || running));
                    assert(erhai_osk_switches(&st, wanted, enabled, running) == wantSwitch);
                    assert(st == wanted);
                }
            }
        }
    }
}

int main() {
    testDeviceClassification();
    testLetters();
    testDesktop();
    testLocked();
    testRise();
    testSystemKeyboard();
    std::puts("osk policy PASS");
    return 0;
}
