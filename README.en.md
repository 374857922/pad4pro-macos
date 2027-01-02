<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

> Desktop OTA requires matching 1.3+ builds of this fork’s menu, installer and desktop. For older systems use the signed installer first.

<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

**OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`) adaptation branch based on upstream `v1.3.0`**

[![base](https://img.shields.io/badge/base-v1.3.0-brightgreen)](CHANGELOG.en.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3.1%20(26C91)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[Upstream `v1.0.0`](#upstream-v100-official-release) · [On-Tablet Upgrade](#recommended-on-tablet-upgrade-to-v110-no-build-required) · [Computer Upgrade](#fallback-computer-assisted-upgrade) · [Hardware Verification](#hardware-verification-status) · [Repo Additions](#opd2409-additions-kept-here) · [Docs](#documentation) · [简体中文](README.md)

</div>

> **DP branch** (`integration/oppo-dp`) includes OPPO revision `53c69bed` and upstream `v1.3.0`. The upgrade reports and prebuilt packages below are upstream's. Use matching [builds from this fork](docs/BUILD.en.md) for its USB-C display changes, double-tap wake, and signed GitHub or LAN installer updates. Back up your data and keep the previous installer.
>
> Use `erhai-wake` or `sysctl machdep.erhai_touch_double_tap_wake` for screen-off and deep sleep gestures. Closing the lid disables gesture wake. Test both cable orientations, hotplug, sleep, audio and powered docks.
>
> This branch now includes upstream `dev` (`9a7f8d0d`). TurnipMetal `59a4371f` already fixes shader stage tracking. The [old test patch](tests/turnipmetal/retain-stages.patch) is only for reproducing 1.0.0 tests.
>
> DP users should use [this fork’s releases](https://github.com/374857922/pad4pro-macos/releases) or select “Include beta” in the installer. The v1.1.0 instructions below describe the upstream release. The new resize feature is in source only on this branch. Taking space from Android erases Android user data.

> **Release & Data Warning**: A clean install repartitions storage and **erases all user data** (Android, Linux, macOS). To upgrade while keeping your data, follow [On-Tablet Upgrade](#recommended-on-tablet-upgrade-to-v110-no-build-required) below for an existing macOS installation. Back up important files and stock partitions first (see [RECOVERY_PLAN.md](RECOVERY_PLAN.md)).

## Upstream `v1.0.0` Official Release

Upstream [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) released its first stable version **`v1.0.0` (`4c19514f`)** on `2026-12-27`, officially listing **OPPO Pad 4 Pro (`OPD2409`, `super_last_lba = 3643623`, `project_ids = ["24924", "24926", "24976"]`)** as a supported model:

- **Metal 4, ray tracing & mesh/tile shaders**: Graphics driver extracted as [TurnipMetal](https://github.com/yzddmr6/TurnipMetal), 99.87% system shader compilation rate, sparse textures, function tables, and GPU-generated commands.
- **5K 60 Hz / 4K 120 Hz external displays & ~2% overnight sleep**: Fixed wakeups from an empty USB-C port (~2 W screen-on idle, ~2% overnight standby), plus up to 8K H.264/HEVC/AV1 (4K VP9) hardware video decode and low-latency encode.
- **Self-contained on-tablet updates**: Starting from `v1.0.0`, future updates run right from **"Install and update" → "Check for updates"** in the boot menu with no computer needed.
- **100% upstream prebuilt compatibility**: Core sources are synced to upstream `v1.1.0`, while [`tools/install-opd2409`](tools/install-opd2409) stays outside `tools/installer-build`'s `SOURCES`.

## Recommended: On-Tablet Upgrade to `v1.1.0` (No Build Required)

This repo follows the corrected [upstream v1.1.0 release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v1.1.0) (`7e6ee04`). On December 31, 2026, the maintainer confirmed completing the upgrade on the OPD2409 tablet. This is not a clean-install or full feature acceptance test.

- For an existing `v0.17.0` or newer installation with a working boot menu, choose **Install and update → Check for update** to update the installer, reboot, then choose **Install and update → Update to 1.1.0**. Upstream documents a ~140 MiB download with data, accounts, applications and settings retained.
- If the withdrawn December 29 v1.1.0 installer was already loaded or failed, or the update menu is unavailable, follow the upstream instructions for the corrected computer-started installer. GitHub's published installer SHA-256 is `b50185bc977ec77c1ac256064fd006507e7a89118f4608d37904f1f247d34580`.
- If Bootloader Fastboot flashes and returns to Android, or only fastbootd is available, stop. Do not flash the installer to a partition from fastbootd. See [installation guide](docs/INSTALL.en.md), [Issue #1](https://github.com/cescqh-cloud/pad4pro-macos/issues/1) and [Issue #3](https://github.com/cescqh-cloud/pad4pro-macos/issues/3). The new release is not a verified fix for those cases.

Upstream highlights: shared on-screen keyboard at desktop, login and lock screen, landscape split keyboard, physical-button screenshots, display/USB reliability, restored XProtect and text recognition, and TurnipMetal 1.1.0. Upstream correction: Hey Siri is not functional in this release due to a packaging error. See [CHANGELOG.en.md](CHANGELOG.en.md).

## Fallback: Computer-Assisted Upgrade

### 1. Match Existing Layout & Build the Full `v1.1.0` Bundle

Check your previous `--work/install-state.json` (or `install.log`) to confirm the exact `--layout`, `--disk-gib` / `--disk-sectors`, and any custom `--android-gib` / `--linux-gib` flags (e.g., `--android-gib 50`). Build into a fresh output directory while keeping your old bundle for rollback:

```sh
# Optional preflight dry-run (add --android-gib 50 / --disk-gib 256 if used originally)
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v1.1.0-android-macos \
  --dry-run

# Build full OPD2409 bundle reusing upstream v1.1.0 prebuilt archives
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v1.1.0-android-macos
```

### 2. Windows + WSL2 USB Passthrough (Skip on Native Linux)

During `update`, the tablet switches between **Fastboot (`18d1:d00d`)** and the **RAM Installer serial gadget (`1d6b:0104`)**. Keep an auto-attach PowerShell loop running while upgrading from WSL2 (bind once in an elevated PowerShell with `usbipd bind --force -b <BUSID>` if needed):

```powershell
while ($true) {
    $out = usbipd list 2>&1 | Out-String
    foreach ($line in ($out -split "`r?`n")) {
        if ($line -match '^(\d+-\d+)\s+(18d1:d00d|1d6b:0104)\s+.*?\s+(Shared(?:\s+\(forced\))?|Not shared)\s*$') {
            $bus = $matches[1]
            if ($matches[3] -eq 'Not shared') { usbipd bind --force -b $bus 2>&1 | Out-Null }
            usbipd attach --wsl -b $bus 2>&1 | Out-Null
        }
    }
    Start-Sleep -Seconds 2
}
```

### 3. Read-Only Preview & Execute In-Place Upgrade

```sh
# 1. Read-only preview (use tools/install-opd2409 on ColorOS 17 or Windows hosts)
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v1.1.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v1.1.0

# 2. Execute in-place upgrade (Data & Android untouched)
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v1.1.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v1.1.0 \
  --execute
```

After rebooting into macOS, verify the firmware version with `ioreg -p IODeviceTree -n chosen -r -l | grep system-firmware-version`.

## Fresh Install (On-Tablet Touch Installer)

> **Validation note**: This repository has verified computer-assisted data-preserving upgrades on an F.33 OPD2409 (16 GB / 512 GB), not a clean install via the tablet UI. Upstream `v0.14.1+` fixes the partitioning error in `v0.14.0` clean installs. The workflow below is retained for reference only and is not proof of OPD2409 clean-install validation.

For a clean install, download `installer.img` from the upstream [`v1.1.0` Release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v1.1.0) and run one command from Windows, macOS, or Linux:

```sh
fastboot -s <DEVICE_SERIAL> boot installer.img
```

Connect a charger, confirm the touch UI detects **OPPO Pad 4 Pro (OPD2409)**, choose layout, region, and your own administrator account, join Wi‑Fi, and hold to start. For an existing v0.17.0 or newer installation with a functioning boot menu, follow the tablet update procedure above. See [docs/INSTALL.en.md](docs/INSTALL.en.md).

## Hardware Verification Status

- **Tested hardware**: OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`, 16 GB RAM + 512 GB UFS) on stock ColorOS 17 (`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`) with stock ABL.
- **Verified geometry**: `#14 super` ends at LBA `3643623`, `#15 userdata` starts at LBA `3643624`; 512 GB `android-macos`/`macos` system disk size is `453474 MiB` (`418659 MiB` with `--android-gib 50`).
- **Verified `v0.14.0` in-place upgrade**: Confirmed end-to-end `v0.13.1` → `v0.14.0` data-preserving upgrade on `android-macos` (`--android-gib 50`) via Windows + WSL2 (`usbipd-win`) with `--prebuilt auto` and `tools/install-opd2409 update --execute` (~7m49s, Data volume & Android untouched, full ESP and `boot_a` readback verification).
- **Verified `v0.15.0` in-place upgrade**: Confirmed end-to-end `v0.14.0` → `v0.15.0` data-preserving upgrade (`boot_a: unchanged`, ~1m24s; updated TurnipMetal `BOOT.BIN` to 137 MB with `BOOT.PREV.BIN` backup and marked slot A as started successfully in both GPT copies; Data volume and `boot_a` untouched).
- **Verified `v0.16.0` in-place upgrade**: Confirmed end-to-end `v0.15.0` → `v0.16.0` (macOS `27.3` `26C62` → `27.3.1` `26C91`) computer-assisted data-preserving upgrade (`boot_a: unchanged`, 4-step atomic System/Preboot replacement of `20.1 GiB` with SHA-256 readback, installed touch-enabled `UniXNU.efi` and `EFI/DARWIN/scan/`, ~34 min; Data volume and `boot_a` untouched).
- **Verified `v1.0.0` on-tablet upgrade**: Confirmed end-to-end `v0.16.0` → `v1.0.0` no-build on-tablet data-preserving upgrade via `fastboot boot installer.img` (using a LAN HTTP proxy on the Wi‑Fi screen to speed up downloads; completed in minutes with all data, accounts, and apps kept).
- **`v1.1.0` upgrade**: On December 31, 2026, the maintainer confirmed completing the upgrade on the OPD2409 tablet; clean installation and individual new features were not separately verified.
- **`v1.0.0` highlights**: Official stable release listing OPD2409 as supported; Metal 4, hardware ray tracing, mesh/tile shaders (99.87% system shaders compile, extracted [TurnipMetal](https://github.com/yzddmr6/TurnipMetal)), 5K 60 Hz / 4K 120 Hz external displays, ~2% overnight standby, rear camera autofocus, Bluetooth recovery after long sleep, exFAT/FAT USB write fix, and self-contained **"Check for updates"** from the boot menu.

## OPD2409 Additions Kept Here

1. **[`tools/install-opd2409`](tools/install-opd2409)**: Drop-in wrapper over `tools/install` adding ColorOS 17 ABL Android v4 → v2 trial-boot fallback (covering both `verify_boot_target` and `update_boot`) and 512 KiB chunked SHA-256 serial downloads without modifying any file hashed by `tools/installer-build`.
2. **[`.gitattributes`](.gitattributes)**: Enforces `eol=lf` on Windows/WSL checkouts so prebuilt component hashes and Linux scripts stay intact.
3. **[`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py)**: Offline regression tests verifying upstream `opd2409` variant geometry, cross-model guards, `tools/install-opd2409` hardening, and prebuilt compatibility.
4. **Hardware audit docs**: [DEVICE_AUDIT.md](DEVICE_AUDIT.md), [HARDWARE_DIFF.md](HARDWARE_DIFF.md), [PORTING_PLAN.md](PORTING_PLAN.md), and [RECOVERY_PLAN.md](RECOVERY_PLAN.md).

## Documentation

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md) · [HARDWARE_DIFF.md](HARDWARE_DIFF.md) · [PORTING_PLAN.md](PORTING_PLAN.md) · [RECOVERY_PLAN.md](RECOVERY_PLAN.md)
- Upstream docs: [TurnipMetal](docs/METAL.en.md) · [Install & recover](docs/INSTALL.en.md) · [Build & upgrade](docs/BUILD.en.md) · [FAQ](docs/FAQ.en.md) · [Architecture](docs/ARCHITECTURE.en.md)

## Credits and License

Synced with [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) (`v1.1.0`) and its upstream credits (UniXNU, UniXNU-xiaomipad8pro, Droid-VM, Mesa/Turnip, SunUEFI, etc.; see [NOTICE](NOTICE)). All original licenses and SPDX identifiers under [LICENSES/](LICENSES/) apply. This repository contains source code only and distributes no Apple binaries or build artifacts.
