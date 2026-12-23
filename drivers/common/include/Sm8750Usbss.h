// SPDX-License-Identifier: BSD-2-Clause-Patent
// The analog switch of the USB-C port (WCD939x-USBSS): D+/D- to the SoC or to the board's charge pump, and the SBU pair to
// DisplayPort's AUX. Sm8750Dp is its only writer. Thread context: a call may wait for another one's I2C sequence.
#ifndef SM8750_USBSS_H
#define SM8750_USBSS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct Sm8750UsbssState {
    uint8_t enable, select;   // UsbssSwitch.h kSwitchEnable and kSwitchSelect0
};
// All return 0 or a negative errno: -ENODEV when the switch does not answer, -EBUSY while the other side holds it.
int sm8750_usbss_state(struct Sm8750UsbssState *state);
int sm8750_usbss_route_dpdm(bool pump);
// dp: the SBU pair carries AUX; usb: D+/D- stay on the SoC beside it. orientation: 0 normal, 1 flipped.
int sm8750_usbss_set_dp(bool dp, bool usb, uint8_t orientation);
#ifdef __cplusplus
}
#endif
#endif
