<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

USB-C display testing · OP615CL1 · Project 24924 · [Upstream dev](https://github.com/yzddmr6/onepluspad-2pro-macos/tree/dev)

[Highlights](#highlights) · [Screenshots](#screenshots) · [Status](#status) · [Install](#install) · [FAQ](#faq) · [How it works](#how-it-works) · [Changelog](CHANGELOG.en.md) · [中文](README.md)

<a href="docs/images/front-page/desktop.en.jpg"><img src="docs/images/front-page/tablet.en.jpg" alt="The macOS desktop on the OnePlus Pad 2 Pro" width="100%"></a>

<sub>The screen is a capture from the device, the body is an illustration · <a href="docs/images/front-page/desktop.en.jpg">full size</a> (3392 × 2400)</sub>

</div>

> **Preview release**: some features are still in development. Installing erases all data on the tablet; back it up first and read the [disclaimer](#disclaimer) at the end.

Currently supports 256 GB and 512 GB OnePlus Pad 2 Pro (OPD2413) models with 12 GB or 16 GB of RAM. The OPPO Pad 4 Pro (OPD2409) and OnePlus Pad 3 (OPD2415) are also supported as community ports, not verified by the maintainer on a device; the installer recognises the model by itself. See the [installation guide](docs/INSTALL.en.md#tablet).

## Highlights

- **Native execution**: the XNU kernel drives the hardware directly, with no virtualization layer; all eight CPU cores are enabled, with performance on par with Linux on the same device.
- **Flagship performance**: Snapdragon 8 Elite, with CPU performance between Apple M2 and M3; the Adreno 830 GPU provides hardware graphics acceleration.
- **Touch-enabled macOS**: a 13.2-inch 3.4K touchscreen at 120 Hz. Touchscreen Macs are currently found only in Apple's high-end MacBook Pro.
- **Exceptional value**: a macOS device with touch and stylus support for the price of a tablet.
- **Mobile productivity**: the active stylus supports pressure and tilt; the magnetic keyboard cover has an integrated trackpad that works as a native trackpad, with three- and four-finger gestures, suited to development, writing and everyday office work.
- **Complete macOS**: sign in to an Apple Account and use the App Store, iCloud Drive, Calendar, Find My and push notifications; runs arm64 apps, including ad-hoc signed ones.
- **Three operating systems**: Android, Ubuntu and macOS can be installed on the same device and switched from the unified boot menu or via `boot-switch`.
- **Fully open source**: kernel patches, drivers and toolchain are all open source; every external dependency is pinned by version and checksum, and the whole system builds locally from source.

Current limitations are listed under [Status](#status).

Technical details are in the article [“安卓平板移植 macOS：你的下一台 Mac，何必是 Mac？”](https://mp.weixin.qq.com/s/4pZE2k48yLtNTpnrZCMwJA), and recent progress in [“开源 20 天连更 35 版：安卓平板移植原生 macOS 最新进展！”](https://mp.weixin.qq.com/s/rrhk9ibBdNiO0-_27TwEnw), both in Chinese on the WeChat official account 熵减矩阵.

Demos and development updates are published on Xiaohongshu (RED) as [yzddmr6](https://xhslink.cn/o/7ioJZ8wAado).

## Screenshots

All captured on the tablet; click one to enlarge it.

| System Settings · About | System Information · Hardware |
| :---: | :---: |
| <a href="docs/images/front-page/settings.en.jpg"><img src="docs/images/front-page/settings.en.jpg" alt="System Settings · About" width="400"></a><br>Model, chip and memory as the tablet has them; signing in to an Apple Account works | <a href="docs/images/front-page/system-information.en.jpg"><img src="docs/images/front-page/system-information.en.jpg" alt="System Information · Hardware" width="400"></a><br>Eight cores (2 performance + 6 efficiency); the firmware version is this project's |
| **Menu bar · status panel** | **Installing and updating on the tablet** |
| <a href="docs/images/front-page/menu-bar.en.jpg"><img src="docs/images/front-page/menu-bar.en.jpg" alt="Menu bar · status panel" width="340"></a><br>CPU, memory, network and charging at a glance, every hardware reading one tap away, quick controls, and switching systems in one click | <a href="docs/images/front-page/installer.en.jpg"><img src="docs/images/front-page/installer.en.jpg" alt="Installing and updating on the tablet" width="400"></a><br>The computer runs one command, the rest happens on the tablet's touch screen; updates keep your data |

## Status

✅ supported　🟡 partially supported　❌ not yet supported

### System and performance

| Status | Feature | Notes |
| :---: | --- | --- |
| ✅ | System | macOS 27.3.1 (26C91), boots straight to the desktop; runs arm64 apps, including ad-hoc signed ones |
| ✅ | Performance | All eight CPU cores enabled; about 15.2 GiB usable on the 16 GB model |
| ✅ | Storage | Installed on the internal storage; data persists across restarts |
| ✅ | Multi-boot | Coexists with Ubuntu and Android; switches via the bilingual EN/ZH touch UniXNU boot picker, the menu bar or `boot-switch` |
| ✅ | Menu bar | [ErhaiStatus](https://github.com/yzddmr6/ErhaiStatus): clean icon bar; Bento popover shows CPU, memory, charging protocol/power and expandable full telemetry; quick controls for auto-rotation, keeping awake and reversing mouse and trackpad scrolling separately; restarts into Ubuntu or Android in one click; checks for updates |
| ✅ | Apple Account and iCloud | Signing in to an Apple Account, the App Store and core iCloud services (push notifications, Calendar, Find My, iCloud Drive) works; Advanced Data Protection requiring Apple's security chip is not supported |
| ❌ | Online system updates, FileVault | Not yet supported |
| ❌ | x86 apps | Only arm64 apps are supported |

### Display and input

| Status | Feature | Notes |
| :---: | --- | --- |
| ✅ | Display and graphics | Adreno 830 hardware acceleration with [TurnipMetal](docs/METAL.en.md), this project's own Metal driver, 120 Hz by default with 90 Hz and 144 Hz to choose in the Displays pane of System Settings, hardware cursor and five HiDPI scales; Metal 4 is supported, applications that use OpenGL, OpenCL or WebGPU are accelerated by the GPU too, and PyTorch, MLX and llama.cpp [can compute on it](docs/FAQ.en.md#can-i-run-pytorch-and-language-models-on-the-gpu) |
| ✅ | Brightness and rotation | Brightness control, native auto-brightness, True Tone and auto-rotation in all four orientations, with touch following; Auto-Rotate is a one-click switch at the top of the menu bar panel |
| ✅ | Touchscreen | Native multi-touch: direct finger operation, scrolling with momentum, pinch zoom and multi-finger gestures; supports double-tap-to-wake in display sleep and deep sleep (`erhai-wake` or `sysctl machdep.erhai_touch_double_tap_wake` modes `0`/`1`/`2`, suppressed when cover is closed); with no keyboard connected, a tap on a text field raises the on-screen keyboard, in landscape and portrait, and connecting one puts it away; the lock screen and the login window use the system's on-screen keyboard |
| 🟡 | Stylus | Writing with pressure and tilt; attach it once on [first use](docs/FAQ.en.md#what-if-the-stylus-does-not-write) and it connects by itself from then on; a stylus whose model is not recognised needs its type set in the terminal; charges the stylus while it is attached to the tablet |
| ✅ | Keyboard cover | Command on both sides of the space bar, Option outside it ([Left Alt+C to copy, Left Alt+V to paste](docs/FAQ.en.md#how-do-i-copy-and-paste-on-the-official-keyboard-cover)), the magnifier key as 🌐 when pressed and fn when held, media keys, Caps Lock indicator and trackpad. Once you accept the connection request shown after attaching it, it goes on working over Bluetooth when taken off |
| ✅ | Trackpad | The keyboard cover's trackpad works as a native trackpad: tap, drag, secondary click, scrolling with momentum, zoom; three or four fingers switch desktops and open Mission Control; adjustable in the Trackpad pane of System Settings |
| ✅ | External displays | Picture over a USB-C cable or a dock, extended or mirrored, up to 5K at 60 Hz and 1440p at 144 Hz; with the keyboard cover closed and power connected, only the external display is used; sound through the display |

### Network and peripherals

| Status | Feature | Notes |
| :---: | --- | --- |
| ✅ | Wi‑Fi | Connects to 5 GHz open, WPA2, WPA3 and enterprise (802.1X) networks from the system Wi‑Fi menu |
| ✅ | Bluetooth | Classic and LE Bluetooth; pairs with keyboards, mice and headphones, and keeps pairings across restarts |
| 🟡 | AirDrop | Sends and receives files with nearby Macs and iPhones, with both set to Everyone; no need to sign out of the Apple Account |
| ✅ | USB-C peripherals | External USB devices and docks (keyboards, mice, the Magic Trackpad, flash drives, class-compliant digital headsets and sound cards, serial devices) and wired iPhones, at USB 3 speed, with 5 V OTG power; on a powered dock the picture, the peripherals and charging work at once |

### Power

| Status | Feature | Notes |
| :---: | --- | --- |
| ✅ | Battery and charging | Battery level, with low-battery warnings and automatic sleep before the battery runs out; SUPERVOOC chargers (up to 80 W) and USB PD chargers with PPS charge directly through the two charge pumps, other USB PD and QC chargers at 9 V; charging stops when full, with the charge voltage and current following the cell temperature. A computer's USB port supplies too little power, so the battery still drains |
| ✅ | Low Power Mode | When turned on in System Settings, both CPU clusters run at up to about 2.4 GHz (the prime cluster about 2.25 GHz) and the GPU at up to 342 MHz |
| 🟡 | Sleep and wake | Deep sleep, with the chip's core power domain off; the display and its link are powered off in sleep; Wi‑Fi reconnects after wake; closing the keyboard cover puts the tablet to sleep. The power key, opening the cover, plugging in a charger, a time scheduled by an app or `pmset`, and double-tapping the screen (when enabled and the cover is open; keeps panel rails up for gesture sensing while non-double-tap touches stay in dark wake) wake it; the system does not update data in the background during sleep |
| ✅ | Thermal protection | Reads hardware temperatures and throttles automatically when overheating |

### Audio and video

| Status | Feature | Notes |
| :---: | --- | --- |
| ✅ | Audio | Playback on six speakers; recording on the two built-in microphones, 48 kHz stereo |
| 🟡 | Camera | Both cameras are system cameras that FaceTime, Photo Booth, browsers and other apps can select, the front one by default; one of them can be used at a time; the rear one focuses by itself |
| ✅ | Flashlight | Run `erhai-torch on` or `erhai-torch off` in Terminal; no administrator rights are needed |
| ✅ | Video playback | Hardware decoding for H.264, HEVC (8-bit and 10-bit), VP9 and AV1, including 4K, through VideoToolbox; used by default in Safari, and for H.264 video in Chrome 159 or later; Chrome 158 or earlier decodes in software |
| ✅ | Video encoding | Hardware encoding for H.264 (`avc1`), HEVC 8-bit (`hvc1`) and HEVC 10-bit Main 10 (`P010`), from 640×480 up to 4K, through VideoToolbox |

## Install

[OPD2409 in-place upgrade report for v0.15.0 to v0.16.0](https://github.com/cescqh-cloud/pad4pro-macos/tree/c9d5bedbd1b427d7421f1097d5f5c623c4268de4)

This branch integrates upstream `03aee4990260` (including 0.16.0 changes) for macOS 27.3.1 (26C91). Follow the [source build guide](docs/BUILD.en.md#source-build) without `--prebuilt`.

Back up your data and retain the previous bundle before [upgrading with update](docs/BUILD.en.md#upgrading-with-update). Match the installed layout and model. The upgrade replaces macOS. A clean install erases user data.

The fork retains [the OPD2409 installer wrapper](tools/install-opd2409), [hardware audit](DEVICE_AUDIT.md), [hardware differences](HARDWARE_DIFF.md) and [recovery notes](RECOVERY_PLAN.md). See the [0.15.0 notes](https://github.com/374857922/pad4pro-macos/blob/6c454a9c/README.en.md) for earlier device tests.

For [USB-C testing](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/617), try both plug orientations at 4K60, then test hotplug, sleep, audio and powered docks. Record the commit and accessory models. The status table describes upstream capabilities. This merge has not been tested on a tablet.

## FAQ

- [Which devices are supported](docs/FAQ.en.md#which-devices-are-supported) (OPD2413 256 GB / 512 GB with 12 GB or 16 GB RAM, OPD2409 and OPD2415 as community ports; supports custom Android / Linux partition sizes)
- [Will it erase my data, and can I go back to Android](docs/FAQ.en.md#will-it-erase-my-data-and-can-i-go-back-to-android) (erases all user data; "Restore Android" in "Install and update" goes back to stock Android)
- [Why is there no system image to download](docs/FAQ.en.md#why-is-there-no-system-image-to-download) (the tablet downloads Apple's files itself during installation and assembles them on the device; the result contains Apple files and GPL/APSL-linked code and cannot be distributed; the Release provides the installation environment and prebuilt archives without Apple files)
- [Can I use the App Store and iCloud](docs/FAQ.en.md#can-i-use-the-app-store-and-icloud) (App Store and core iCloud services work; Advanced Data Protection requiring Apple's security chip is unsupported)
- [How to upgrade](docs/INSTALL.en.md#upgrade) (choose "Check for update" in "Install and update"; user files and settings stay, also when the new version changes macOS; from 0.16.0 or earlier a computer is needed once more)
- [How do I rescue a broken installation](docs/FAQ.en.md#how-do-i-rescue-a-broken-installation) (stock bootloader stays intact, so fastboot can always start the installer again, with automatic fallback and resume support)

More answers are in the [FAQ](docs/FAQ.en.md). To report a problem, open an [issue](../../issues); to contribute, read [CONTRIBUTING](CONTRIBUTING.en.md); for security issues, see [SECURITY](SECURITY.en.md).

## How it works

```text
Computer (any system, Google platform-tools)
└─▶ fastboot boot installer.img (run once)
                       │
                       ▼
Installation environment (installer.img, running in the tablet's memory)
│  Inputs: members of Apple's macOS 27.3.1 (26C91) restore image from Apple's servers; the Release's prebuilt archives
└─▶ assembles the system disk in place on the macos partition, writes the ESP, then boot_a last; layouts with Linux only get the Linux partitions
                       │
                       ▼
OnePlus Pad 2 Pro
│  Stock bootloaders XBL → ABL (unlocked, unmodified); the stock Gunyah hypervisor stays at EL2
│
└─▶ boot_a: Stage 0
     ├─▶ stock Android kernel (layouts with Android: charging, recovery, or Android chosen)
     └─▶ board UEFI → UniXNU boot menu on macos_esp
          ├─▶ Ubuntu: Ext4Dxe reads /boot/erhai from linux_rootfs
          └─▶ macOS: DarwinLoader reads EFI/DARWIN/BOOT.BIN, computes the memory map, hands over the Apple device tree
               └─▶ XNU (EL1, 4 KiB pages) + the kept Apple kernel extensions + this project's drivers
                    └─▶ macOS desktop (system disk on the macos partition)
```

The drivers follow this device's mainline Linux port, [linux-sm8750](https://github.com/yzddmr6/linux-sm8750); the full boot flow, repository layout and subsystem references are in [Architecture](docs/ARCHITECTURE.en.md).



## Acknowledgements

This project uses code or designs from UniXNU, Leo Zhang's UniXNU-xiaomipad8pro, Droid-VM, Mesa (Turnip), Shad0w23333's Adreno830, Snapintosh, SunUEFI and community ports to several SM8750 devices. Sources and licences in full are in [NOTICE](NOTICE).

## License

Original code is BSD-2-Clause-Patent, XNU patches APSL-2.0, code taken from Linux GPL-2.0-only, Mesa/Turnip patches MIT, project images CC-BY-4.0. The SPDX identifier in each file is authoritative; full texts are in [LICENSES/](LICENSES/), and third-party sources and the bundled stock firmware are described in [NOTICE](NOTICE). This repository publishes source and prebuilt archives without Apple files; install bundles containing Apple files must not be distributed, see the [FAQ](docs/FAQ.en.md) for why.

## Disclaimer

<details>
<summary>By downloading, building, installing or using this project you confirm that you have read and agree to these terms (click to expand)</summary>

- This project is an experimental preview provided "as is", without warranty of any kind, express or implied, including but not limited to the warranties of merchantability, fitness for a particular purpose and non-infringement.
- Unlocking the bootloader, repartitioning and installing a third-party system carry risks, including total data loss, an unbootable tablet, a void warranty or other damage. Decide for yourself whether you accept these risks, and back up before installing.
- In no event shall the authors or contributors be liable for any direct or indirect damage arising from installing or using this project, and no after-sales support is provided.
- If you do not agree with these terms, do not install.
- This project is not affiliated with or endorsed by Apple, Qualcomm or OnePlus. macOS is a trademark of Apple Inc. This repository neither contains nor distributes Apple binaries or macOS system files; you obtain the system files from Apple locally, must comply with Apple's software license agreements when using them, and are responsible for confirming that you do.

</details>
