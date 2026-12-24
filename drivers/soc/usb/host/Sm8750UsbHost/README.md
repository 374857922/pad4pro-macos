# Sm8750UsbHost

USB host mode on the Type-C port: the DWC3 at `usb@a600000` lent by Sm8750Dwc3, switched to host, and given to Apple's xHCI driver
through `Sm8750UsbHostNub`; at the end of the session the controller goes back to device mode. `sm8750-usbhost=1` turns it on; it
needs `sm8750-usb-handoff=1` and `sm8750-usb-smmu=2` on Sm8750Dwc3's side. Without a host session the driver runs only when the port
changes.

| File | What |
|---|---|
| `Sm8750UsbHost.cpp` | the IOService: the port manager's thread, the loan's steps, the nub and its interrupt, the published properties |
| `Ucsi.h` | the connector status and the DSP's port notification, decoded |
| `PortRole.h` | the port's witnesses together, the session's view of the port, the role switch |
| `ControllerLoan.h` | the controller lent to host mode, from the release to the reclaim |
| `XhciHost.h` | the host switch and back, the xHCI's halt and reset; every store through a Hal |
| `NubInterrupt.h` | the nub's interrupt source as IOService's contract wants it |
| `HostTrace.h` | the loan's last step in PMIC SDAM2, read back after a reset |
| `UsbHostHw.h` | register facts, each block with its source |

**The port.** ErhaiPower alone drives UCSI; this driver reads its connector snapshot (`sm8750_usbc_observation`) and the DSP's port
notifications. The data role follows the partner type: a UFP (or a powered cable with one) is host, whichever way the power flows;
anything else and an empty port is device, so the debug cable always finds the gadget. Host mode starts on a fresh snapshot after 1 s
of a standing host decision. The session then follows the last committed status: a pending notification, a lost link or an expired
snapshot leaves it standing, as Linux keeps the USB role until the next connector status (`ucsi.c`). A detach UCSI confirmed (the
count on IOResources, `ErhaiUsbcPresence`) or a committed status whose partner is no UFP ends it.

**The loan.** Sm8750Dwc3 releases the controller (the gadget halted, the repeater in host mode), the DWC3 is switched to host with
QSCRATCH stores only while the glue clocks read on, and Apple's driver starts on the nub. Stream 0x40 keeps Sm8750Dwc3's identity map
(`drivers/common/smmu/SmmuIdentity.h`) across both roles. The controller goes back at every end: when Apple's driver does not stop
within 30 s the xHCI is halted and reset under it, and no host session starts before that driver is gone. The gadget then enumerates
afresh.

**The interrupt.** Apple's driver registers the nub's source, unregisters it when its event source leaves the work loop and registers
it again within one session. Only the end of the session refuses enables. The source is SPI 133, lent with the controller; after an
interrupt storm a thread polls every millisecond while the source is enabled.

**What it publishes.** `sm8750-usbhost-port` (role, power direction, orientation and its witnesses), `sm8750-usbhost-last-loan` (the
last loan's steps and times), `sm8750-usbhost-last-reset` and `sm8750-usbhost-last-step` (a loan the previous boot did not end).

Host tests: `tests/` here and `../tests/`. Sources: `UPSTREAM`; licence: `LICENSE` (BSD-2-Clause-Patent).
