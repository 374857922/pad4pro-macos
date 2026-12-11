// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for erhai-osk automatic Accessibility Keyboard policy and HID keyboard classification.
#include "../OskPolicy.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static void testDeviceClassification() {
    // Non-keyboard HID devices are always ignored.
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xc52b, "USB", false));

    // The tablet's own HID services (cover, buttons, USB debug HID, touch screen, stylus) publish Built-In.
    assert(!erhai_osk_is_external_keyboard(true, 0x22d9, 0x3869, "Serial", true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1af4, 0x5055, "USB", true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1234, 0x5678, "SPI", true));
    // Pogo cover over Serial is excluded even without Built-In.
    assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, "Serial", true));
    // Built-In wins over transport and vendor; a device without keyboard usage never counts.
    assert(!erhai_osk_is_external_keyboard(true, 0x05ac, 0x029c, "Bluetooth", true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", false));
    // Software/virtual keyboards never suppress OSK.
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "Virtual", true));

    // Real external USB and Bluetooth keyboards ARE counted, whatever their vendor.
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", true));
    assert(erhai_osk_is_external_keyboard(false, 0x3434, 0x0311, "USB", true));
    assert(erhai_osk_is_external_keyboard(false, 0x1af4, 0x0001, "USB", true));
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x029c, "Bluetooth", true));
    assert(erhai_osk_is_external_keyboard(false, 0x046d, 0xb35b, "BluetoothLowEnergy", true));
    // OnePlus cover paired over Bluetooth when detached from pogo pins counts as an external keyboard.
    assert(erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, "Bluetooth", true));
    assert(erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, "BluetoothLowEnergy", true));
}

static void testStartupAndCoverTransitions() {
    // Boot with cover attached and seeded OSK enabled -> hides OSK immediately.
    ErhaiOskPolicy p;
    erhai_osk_init(&p);
    ErhaiOskDecision d = erhai_osk_evaluate(&p, true, 0, true, false);
    assert(d.action == ERHAI_OSK_HIDE && d.hasKeyboard);
    assert(std::strcmp(d.reason, "startup-keyboard-present") == 0);

    // Duplicate attached notification does not override manual user toggle (user opened OSK manually).
    d = erhai_osk_evaluate(&p, true, 0, true, false);
    assert(d.action == ERHAI_OSK_NONE && std::strcmp(d.reason, "unchanged") == 0);

    // Cover detaches while OSK is currently off -> shows OSK.
    d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_SHOW && !d.hasKeyboard);
    assert(std::strcmp(d.reason, "keyboard-removed") == 0);

    // Duplicate detached notification while user manually closed OSK -> respects user choice.
    d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_NONE && std::strcmp(d.reason, "unchanged") == 0);

    // Cover re-attaches while OSK is on -> hides OSK.
    d = erhai_osk_evaluate(&p, true, 0, true, false);
    assert(d.action == ERHAI_OSK_HIDE && d.hasKeyboard);
    assert(std::strcmp(d.reason, "keyboard-present") == 0);

    // Boot with no cover and OSK off -> shows OSK on startup.
    erhai_osk_init(&p);
    d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_SHOW && !d.hasKeyboard);
    assert(std::strcmp(d.reason, "startup-no-keyboard") == 0);

    // Boot with no cover and OSK already on -> leaves it alone.
    erhai_osk_init(&p);
    d = erhai_osk_evaluate(&p, false, 0, true, false);
    assert(d.action == ERHAI_OSK_NONE && !d.hasKeyboard);
    assert(std::strcmp(d.reason, "startup-already-shown") == 0);
}

static void testExternalKeyboardInteraction() {
    ErhaiOskPolicy p;
    erhai_osk_init(&p);

    // Start detached with no external keyboard -> OSK shown.
    ErhaiOskDecision d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_SHOW);

    // Plug in USB keyboard -> hides OSK.
    d = erhai_osk_evaluate(&p, false, 1, true, false);
    assert(d.action == ERHAI_OSK_HIDE && d.hasKeyboard);

    // Attach cover while USB keyboard is still plugged -> still has keyboard, no-op.
    d = erhai_osk_evaluate(&p, true, 1, false, false);
    assert(d.action == ERHAI_OSK_NONE && d.hasKeyboard);

    // Detach cover while USB keyboard remains plugged -> stays hidden!
    d = erhai_osk_evaluate(&p, false, 1, false, false);
    assert(d.action == ERHAI_OSK_NONE && d.hasKeyboard);

    // Unplug USB keyboard with cover detached -> shows OSK.
    d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_SHOW && !d.hasKeyboard);
}

static void testSwitchControl() {
    // Switch Control must never be clobbered on startup, attach, or detach.
    ErhaiOskPolicy p;
    erhai_osk_init(&p);
    ErhaiOskDecision d = erhai_osk_evaluate(&p, false, 0, false, true);
    assert(d.action == ERHAI_OSK_NONE && std::strcmp(d.reason, "switch-control-active") == 0);
    d = erhai_osk_evaluate(&p, true, 0, true, true);
    assert(d.action == ERHAI_OSK_NONE && std::strcmp(d.reason, "switch-control-active") == 0);

    // Once Switch Control is turned off, subsequent keyboard transitions resume normal OSK handling.
    d = erhai_osk_evaluate(&p, false, 0, false, false);
    assert(d.action == ERHAI_OSK_SHOW && std::strcmp(d.reason, "keyboard-removed") == 0);
}

int main() {
    testDeviceClassification();
    testStartupAndCoverTransitions();
    testExternalKeyboardInteraction();
    testSwitchControl();
    std::puts("osk policy PASS");
    return 0;
}
