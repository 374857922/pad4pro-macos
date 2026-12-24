<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

**OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`) hardware-verified companion repo synced to upstream `v0.15.0`**

[![base](https://img.shields.io/badge/base-v0.15.0-brightgreen)](CHANGELOG.en.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3%20(26C62)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[Upstream Support](#upstream-v0150-native-opd2409-support) · [In-Place Upgrade](#in-place-upgrade-from-013x--014x-to-v0150-no-data-loss) · [Fresh Install](#fresh-install-on-tablet-touch-installer) · [Hardware Verification](#hardware-verification-status) · [Repo Additions](#opd2409-additions-kept-here) · [Docs](#documentation) · [简体中文](README.md)

</div>

> **Preview & Data Warning**: A clean install repartitions storage and **erases all user data** (Android, Linux, macOS). To upgrade from `v0.13.x` / `v0.14.x` without wiping macOS data, follow the [In-Place Upgrade](#in-place-upgrade-from-013x--014x-to-v0150-no-data-loss) section below. Back up your files and stock partitions first (see [RECOVERY_PLAN.md](RECOVERY_PLAN.md)).

## Upstream `v0.15.0` Native OPD2409 Support

Upstream [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) supports **OPPO Pad 4 Pro (`OPD2409`, Project ID `24924`, `super_last_lba = 3643623`)** natively under `boards/erhai/board.toml` (`[[variants]]`). This repository is synced to **`v0.15.0` (`c5dee36f`)**:

- **TurnipMetal driver**: Replaces the translation layer (53,864 lines) with a native Metal-on-Turnip driver (12,451 lines): web scrolling 84 → **115 fps**, MotionMark 1.3.1 **3.4×** (1,015 → 3,471), GPU submit latency 204 → **24 µs**, ~0.8 W lower idle power, and no more logout crashes.
- **100% upstream prebuilt compatibility**: Core sources are byte-identical to upstream `v0.15.0`, so `tools/build bundle --model opd2409 --prebuilt auto` reuses upstream prebuilt archives directly with zero compilation.
- **ColorOS 17 & Windows serial hardening preserved**: [`tools/install-opd2409`](tools/install-opd2409) stays outside `tools/installer-build`'s `SOURCES` (preserving prebuilt fingerprints) while injecting ColorOS 17 ABL Android v2 trial-boot fallback and 512 KiB chunked SHA-256 serial downloads.

## In-Place Upgrade from `0.13.x` / `0.14.x` to `v0.15.0` (No Data Loss)

- **Computer-installed `v0.13.x` / `v0.14.x`**: Use the computer `update` route below (Data volume, Android, and partitions stay untouched).
- **Tablet-installed `v0.14.x`**: Run `fastboot boot installer.img` using upstream's `v0.15.0` `installer.img`, choose "Update" on the welcome screen, join Wi‑Fi, and hold to start.

### 1. Match Existing Layout & Build the Full `v0.15.0` Bundle

Check your previous `--work/install-state.json` (or `install.log`) to confirm the exact `--layout`, `--disk-gib` / `--disk-sectors`, and any custom `--android-gib` / `--linux-gib` flags (e.g., `--android-gib 50`). Build into a fresh output directory while keeping your old bundle for rollback:

```sh
# Optional preflight dry-run (add --android-gib 50 / --disk-gib 256 if used originally)
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.15.0-android-macos \
  --dry-run

# Build full OPD2409 bundle reusing upstream v0.15.0 prebuilt archives
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.15.0-android-macos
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

`v0.15.0` marks slot A as started successfully at the end of `install`/`update` so the tablet no longer stops in fastboot every 7 boots.

```sh
# 1. Read-only preview (use tools/install-opd2409 on ColorOS 17 or Windows hosts)
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v0.15.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.15.0

# 2. Execute in-place upgrade (Data & Android untouched)
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v0.15.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.15.0 \
  --execute
```

After rebooting into macOS, verify the firmware version with `ioreg -p IODeviceTree -n chosen -r -l | grep system-firmware-version`.

## Fresh Install (On-Tablet Touch Installer)

> **Validation note**: This repository has verified computer-assisted data-preserving upgrades on an F.33 OPD2409 (16 GB / 512 GB), not a clean install via the tablet UI. Upstream `v0.14.1+` fixes the partitioning error in `v0.14.0` clean installs. The workflow below is retained for reference only and is not proof of OPD2409 clean-install validation.

For a clean install, download `installer.img` from the upstream [`v0.15.0` Release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v0.15.0) and run one command from Windows, macOS, or Linux:

```sh
fastboot -s <DEVICE_SERIAL> boot installer.img
```

Connect a charger, confirm the touch UI detects **OPPO Pad 4 Pro (OPD2409)**, choose layout, region, and your own administrator account, join Wi‑Fi, and hold to start. The boot menu's **"Install and update"** entry uses the installed version's environment and cannot upgrade across versions; run `fastboot boot` with the new release's `installer.img` (or use `tools/install update` on a computer). See [docs/INSTALL.en.md](docs/INSTALL.en.md).

## Hardware Verification Status

- **Tested hardware**: OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`, 16 GB RAM + 512 GB UFS) on stock ColorOS 17 (`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`) with stock ABL.
- **Verified geometry**: `#14 super` ends at LBA `3643623`, `#15 userdata` starts at LBA `3643624`; 512 GB `android-macos`/`macos` system disk size is `453474 MiB` (`418659 MiB` with `--android-gib 50`).
- **Verified `v0.14.0` in-place upgrade**: Confirmed end-to-end `v0.13.1` → `v0.14.0` data-preserving upgrade on `android-macos` (`--android-gib 50`) via Windows + WSL2 (`usbipd-win`) with `--prebuilt auto` and `tools/install-opd2409 update --execute` (~7m49s, Data volume & Android untouched, full ESP and `boot_a` readback verification).
- **Verified `v0.15.0` in-place upgrade**: Confirmed end-to-end `v0.14.0` → `v0.15.0` data-preserving upgrade (`boot_a: unchanged`, ~1m24s; updated TurnipMetal `BOOT.BIN` to 137 MB with `BOOT.PREV.BIN` backup and marked slot A as started successfully in both GPT copies; Data volume and `boot_a` untouched).
- **`v0.15.0` highlights**: TurnipMetal driver, 0.8 W lower idle power, custom account setup, slot A boot-success marking, rear system camera, USB audio/iPhone/Magic Keyboard/Trackpad drivers, Night Shift & continuous scaled display grid, speaker rotation, faster touch firmware reload (2.2 → 0.6 s), Secure Enclave software keys, and ErhaiStatus menu bar app.

## OPD2409 Additions Kept Here

1. **[`tools/install-opd2409`](tools/install-opd2409)**: Drop-in wrapper over `tools/install` adding ColorOS 17 ABL Android v4 → v2 trial-boot fallback (covering both `verify_boot_target` and `update_boot`) and 512 KiB chunked SHA-256 serial downloads without modifying any file hashed by `tools/installer-build`.
2. **[`.gitattributes`](.gitattributes)**: Enforces `eol=lf` on Windows/WSL checkouts so prebuilt component hashes and Linux scripts stay intact.
3. **[`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py)**: Offline regression tests verifying upstream `opd2409` variant geometry, cross-model guards, `tools/install-opd2409` hardening, and prebuilt compatibility.
4. **Hardware audit docs**: [DEVICE_AUDIT.md](DEVICE_AUDIT.md), [HARDWARE_DIFF.md](HARDWARE_DIFF.md), [PORTING_PLAN.md](PORTING_PLAN.md), and [RECOVERY_PLAN.md](RECOVERY_PLAN.md).

## Documentation

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md) · [HARDWARE_DIFF.md](HARDWARE_DIFF.md) · [PORTING_PLAN.md](PORTING_PLAN.md) · [RECOVERY_PLAN.md](RECOVERY_PLAN.md)
- Upstream docs: [TurnipMetal](docs/METAL.en.md) · [Install & recover](docs/INSTALL.en.md) · [Build & upgrade](docs/BUILD.en.md) · [FAQ](docs/FAQ.en.md) · [Architecture](docs/ARCHITECTURE.en.md)

## Credits and License

Synced with [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) (`v0.15.0`) and its upstream credits (UniXNU, UniXNU-xiaomipad8pro, Droid-VM, Mesa/Turnip, SunUEFI, etc.; see [NOTICE](NOTICE)). All original licenses and SPDX identifiers under [LICENSES/](LICENSES/) apply. This repository contains source code only and distributes no Apple binaries or build artifacts.
