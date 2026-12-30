// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline bool erhai_osk_streq(const char *a, const char *b) {
    return a && b && strcmp(a, b) == 0;
}

// USB HID Usage Tables 1.4: Generic Desktop Page (0x01), Keyboard (0x06); Keyboard Page (0x07), "a" (0x04).
#define ERHAI_OSK_HID_PAGE_GENERIC_DESKTOP 0x01u
#define ERHAI_OSK_HID_USAGE_GD_MOUSE 0x02u
#define ERHAI_OSK_HID_USAGE_GD_KEYBOARD 0x06u
#define ERHAI_OSK_HID_PAGE_KEYBOARD 0x07u
#define ERHAI_OSK_HID_PAGE_LED 0x08u
#define ERHAI_OSK_HID_USAGE_A 0x04u

// Whether a report descriptor (HID 1.11, 6.2.2) is that of a keyboard one types on: it has an input for the letter "a". A pen's
// button is sent as a key of a keyboard that has no other. A mouse whose buttons can send any key (Logitech's M585) has a whole
// keyboard beside its pointer, but not the lock lights of a real one.
static inline bool erhai_osk_types_letters(const uint8_t *d, size_t length) {
    uint32_t page = 0, first = 0, usage = 0;
    bool letter = false, letters = false, lights = false, mouse = false;
    for (size_t i = 0; i < length;) {
        const uint8_t item = d[i++];
        const size_t size = (item & 3u) == 3u ? 4u : item & 3u;
        if (size > length - i) return false;
        uint32_t value = 0;
        for (size_t k = 0; k < size; ++k) value |= (uint32_t)d[i + k] << 8 * k;
        i += size;
        switch (item & 0xfcu) {
            case 0x04: page = value; continue;
            case 0x08: usage = value; letter |= value == ERHAI_OSK_HID_USAGE_A; continue;
            case 0x18: first = value; continue;
            case 0x28: letter |= first <= ERHAI_OSK_HID_USAGE_A && value >= ERHAI_OSK_HID_USAGE_A; continue;
            case 0x80: letters |= letter && page == ERHAI_OSK_HID_PAGE_KEYBOARD; break;
            case 0x90: lights |= page == ERHAI_OSK_HID_PAGE_LED; break;
            case 0xa0: mouse |= page == ERHAI_OSK_HID_PAGE_GENERIC_DESKTOP && usage == ERHAI_OSK_HID_USAGE_GD_MOUSE; break;
            case 0xb0: case 0xc0: break;
            default: continue;
        }
        letter = false;   // a main item ends the local ones
        first = usage = 0;
    }
    return letters && (lights || !mouse);
}

// Classify an IOHIDDevice as an external physical keyboard. The tablet's own HID services publish Built-In, software
// keyboards must not hide the on-screen keyboard, and composite non-keyboard HID devices (such as BLE
// styluses, mice, gamepads, or consumer remotes whose PrimaryUsage is not Generic Desktop / Keyboard) must
// not suppress OSK merely because they expose a secondary keyboard shortcut collection in DeviceUsagePairs.
static inline bool erhai_osk_is_external_keyboard(bool builtIn,
                                                  uint32_t vendorId,
                                                  uint32_t productId,
                                                  const char *transport,
                                                  uint32_t primaryUsagePage,
                                                  uint32_t primaryUsage,
                                                  bool typesLetters) {
    if (builtIn || !typesLetters) return false;
    if (primaryUsagePage != ERHAI_OSK_HID_PAGE_GENERIC_DESKTOP ||
        primaryUsage != ERHAI_OSK_HID_USAGE_GD_KEYBOARD) {
        return false;
    }
    // ErhaiKeyboard says whether the cover is in use, attached or over Bluetooth.
    if (vendorId == 0x22d9u && productId == 0x3869u) return false;
    // A real keyboard has the transport of its bus, its own or its parent's. A program's is "Virtual" (IOHIDUserDevice) or has
    // none (a DriverKit one below IOUserResources, as Karabiner's).
    return transport && *transport && !erhai_osk_streq(transport, "Virtual");
}

enum ErhaiOskState { ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF };

// What raises ErhaiTouchKeyboard. On a desktop its menu bar icon alone, while nothing is known yet (AWAY) and beside a real keyboard
// (MANUAL), or a finger in a text too (AUTO). At the login window and on the lock screen, which have neither the icon nor a focus to
// follow, any finger (FINGER), or nothing has to (ALWAYS).
enum ErhaiOskMode { ERHAI_OSK_AWAY, ERHAI_OSK_MANUAL, ERHAI_OSK_AUTO, ERHAI_OSK_FINGER, ERHAI_OSK_ALWAYS };
enum { ERHAI_OSK_MODE_BITS = 7 };

static inline bool erhai_osk_locked_mode(enum ErhaiOskMode mode) {
    return mode >= ERHAI_OSK_FINGER;
}

// The two notifications between erhai-osk and ErhaiTouchKeyboard, of one login session. The state of the first is the mode in the
// low bits of the time it was set at, that of the second ErhaiTouchKeyboard's answer to it.
#define ERHAI_OSK_MODE_FORMAT "user.uid.%u.org.erhai.osk.mode"
#define ERHAI_OSK_SEEN_FORMAT "user.uid.%u.org.erhai.osk.seen"

// What was asked for on a locked screen.
enum ErhaiOskAsked {
    ERHAI_OSK_NOTHING,
    ERHAI_OSK_DOWN,    // by the hide key
    ERHAI_OSK_UP,      // by a finger
    ERHAI_OSK_SYSTEM,  // the system's keyboard, by the screenshot keys: there is nothing to take a picture of
};

// loginwindow's word that the screen locks is enough, the SESSION may say so later. Its word that it unlocks only ends that: it also
// comes at the end of a fast user switch, the screen still locked.
static inline bool erhai_osk_is_locked(bool word, bool session) {
    return word || session;
}

typedef struct {
    bool switchControl;  // it draws a keyboard of its own
    bool keyboard;       // the cover's or an external one, which may be out of reach: only its connection is known
    bool coverUnknown;   // ErhaiKeyboard has not said yet whether the cover is there
    bool loginOrLocked;
    bool touchDevice;    // ErhaiTouchKeyboard's HID device is there
    bool touchSeen;      // it answered that it is in the present mode
    bool waiting;        // it still has time to
    enum ErhaiOskAsked asked;
} ErhaiOskFacts;

typedef struct {
    enum ErhaiOskMode touch;    // ErhaiTouchKeyboard
    enum ErhaiOskState system;  // the Accessibility Keyboard
} ErhaiOskTarget;

// How ErhaiTouchKeyboard is on a locked screen before anybody asks.
static inline enum ErhaiOskAsked erhai_osk_unasked(ErhaiOskFacts now) {
    return now.keyboard || now.coverUnknown ? ERHAI_OSK_DOWN : ERHAI_OSK_UP;
}

// What was asked for counts until the screen is unlocked or things are that way anyway: a keyboard that comes later lowers ours.
static inline enum ErhaiOskAsked erhai_osk_still_asked(ErhaiOskFacts now) {
    return now.loginOrLocked && now.asked != erhai_osk_unasked(now) ? now.asked : ERHAI_OSK_NOTHING;
}

// Who cannot type on a locked screen stays locked out. So a keyboard that is believed to be there only lowers ours until a finger
// comes, and only an answer keeps the system's away: that ours waits for that finger, or that its window shows.
static inline ErhaiOskTarget erhai_osk_target(ErhaiOskFacts now) {
    ErhaiOskTarget target = {ERHAI_OSK_AWAY, ERHAI_OSK_LEAVE};
    if (now.switchControl) return target;
    bool works = now.touchDevice;
    if (now.loginOrLocked) {
        const enum ErhaiOskAsked asked = now.asked ? now.asked : erhai_osk_unasked(now);
        if (asked == ERHAI_OSK_SYSTEM) {
            target.system = ERHAI_OSK_ON;
            return target;
        }
        target.touch = asked == ERHAI_OSK_UP ? ERHAI_OSK_ALWAYS : ERHAI_OSK_FINGER;
        works = works && now.touchSeen;
    } else {
        if (now.coverUnknown && !now.keyboard) return target;
        target.touch = now.keyboard ? ERHAI_OSK_MANUAL : ERHAI_OSK_AUTO;
        works = works || now.keyboard;
    }
    target.system = works || now.waiting ? ERHAI_OSK_OFF : ERHAI_OSK_ON;
    return target;
}

// When ErhaiTouchKeyboard is up: a finger raises it, the focus only says where the text goes.
typedef struct {
    enum ErhaiOskMode mode;
    bool up;
    bool text;     // the focus is where text can go
    bool pointer;  // the last press was a mouse's, not a finger's or the pen's
} ErhaiOskRise;

static inline void erhai_osk_set_mode(ErhaiOskRise *k, enum ErhaiOskMode mode) {
    if (mode == k->mode) return;
    // Who takes the real keyboard away while typing goes on with this one. Unlocking the screen raises nothing.
    k->up = mode == ERHAI_OSK_ALWAYS || (mode == ERHAI_OSK_AUTO && k->mode == ERHAI_OSK_MANUAL && k->text);
    k->mode = mode;
}

static inline void erhai_osk_pressed(ErhaiOskRise *k, bool pointer) {
    k->pointer = pointer;
    if (!pointer && erhai_osk_locked_mode(k->mode)) k->up = true;
}

static inline void erhai_osk_focused(ErhaiOskRise *k, bool text) {
    k->text = text;
    if (k->mode == ERHAI_OSK_AUTO) k->up = text && (k->up || !k->pointer);
}

// The focus is where it was before a finger came down: a tap in the text puts the caret somewhere or finds an empty field, a
// scroll does neither, and a selection is made to be copied.
static inline void erhai_osk_looked(ErhaiOskRise *k, bool selection, bool moved, bool blank) {
    if (k->mode == ERHAI_OSK_AUTO && k->text && !selection && (moved || blank)) k->up = true;
}

// ErhaiTouchKeyboard's answer to the mode ASKED for on a locked screen, 0 for none: how it is there, up only if its window SHOWS.
// When a finger or its hide key has changed that, the answer asks for the other mode, which is then answered like any.
static inline uint64_t erhai_osk_answer(const ErhaiOskRise *k, uint64_t asked, bool shows) {
    const enum ErhaiOskMode mode = (enum ErhaiOskMode)(asked & ERHAI_OSK_MODE_BITS);
    if (mode != k->mode || !erhai_osk_locked_mode(mode)) return 0;
    const enum ErhaiOskMode is = !k->up ? ERHAI_OSK_FINGER : shows || mode == ERHAI_OSK_FINGER ? ERHAI_OSK_ALWAYS : ERHAI_OSK_AWAY;
    return (asked & ~(uint64_t)ERHAI_OSK_MODE_BITS) | is;
}

// What is asked for after that ANSWER to MODE. One to an earlier mode does not count.
static inline enum ErhaiOskAsked erhai_osk_heard(enum ErhaiOskAsked before, uint64_t mode, uint64_t answer) {
    if (((mode ^ answer) & ~(uint64_t)ERHAI_OSK_MODE_BITS) || mode == answer) return before;
    const enum ErhaiOskMode is = (enum ErhaiOskMode)(answer & ERHAI_OSK_MODE_BITS);
    return is == ERHAI_OSK_ALWAYS ? ERHAI_OSK_UP : is == ERHAI_OSK_FINGER ? ERHAI_OSK_DOWN : before;
}

// Whether the system's keyboard has to be switched. ENABLED is the setting, RUNNING its process: one can be there without the
// other. Where it is the only way to type it comes back whenever it is closed; otherwise it is closed once and is then the
// user's to open. LAST is what was wanted before.
static inline bool erhai_osk_switches(enum ErhaiOskState *last, enum ErhaiOskState wanted, bool enabled, bool running) {
    const bool changed = wanted != *last;
    *last = wanted;
    return wanted == ERHAI_OSK_ON ? !(enabled && running) : wanted == ERHAI_OSK_OFF && (enabled || running) && changed;
}

#ifdef __cplusplus
}
#endif
