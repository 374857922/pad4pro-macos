<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

**OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`) hardware-verified companion repo synced to upstream `v0.14.0`**

[![base](https://img.shields.io/badge/base-v0.14.0-brightgreen)](CHANGELOG.en.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3%20(26C62)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[Upstream Merge](#upstream-v0140-native-opd2409-support) · [In-Place Upgrade from 0.13.x](#in-place-upgrade-from-013x-to-v0140-no-data-loss) · [Fresh Install](#fresh-install-on-tablet-touch-installer) · [Hardware Verification](#hardware-verification-status) · [Repo Additions](#opd2409-additions-kept-here) · [Docs](#documentation) · [简体中文](README.md)

</div>

> **Preview & Data Warning**: A clean install repartitions storage and **erases all user data** (Android, Linux, macOS). To upgrade from `v0.13.x` without wiping macOS data, follow the [In-Place Upgrade](#in-place-upgrade-from-013x-to-v0140-no-data-loss) section below. Back up your files and stock partitions first (see [RECOVERY_PLAN.md](RECOVERY_PLAN.md)).

## Upstream `v0.14.0` Native OPD2409 Support

Upstream [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.14.0` (`190aa67f`)** has merged native support for **OPPO Pad 4 Pro (`OPD2409`, Project ID `24924`, `super_last_lba = 3643623`)** as a board variant under `boards/erhai/board.toml` (`[[variants]]`), based on this repository's hardware audit ([DEVICE_AUDIT.md](DEVICE_AUDIT.md) and [HARDWARE_DIFF.md](HARDWARE_DIFF.md)):

- **100% upstream prebuilt compatibility**: Starting with `v0.14.0`, this repository drops the old divergent `boards/opd2409/` and `tools/boards.py` fork so that all upstream core sources stay byte-identical to `v0.14.0`. `tools/build bundle --model opd2409 --prebuilt auto` reuses upstream's signed prebuilt archives directly with zero compilation.
- **Automatic model detection on tablet**: Upstream's `v0.14.0` `installer.img` identifies `OPD2409` automatically from the GPT (`#14 super` ending at LBA `3643623`) and `project_ids = ["24924"]`.
- **ColorOS 17 & Windows serial hardening preserved**: [`tools/install-opd2409`](tools/install-opd2409) stays outside `tools/installer-build`'s `SOURCES` (preserving prebuilt fingerprints) while injecting ColorOS 17 ABL Android v2 trial-boot fallback and 512 KiB chunked SHA-256 serial downloads.

## In-Place Upgrade from `0.13.x` to `v0.14.0` (No Data Loss)

You can upgrade from `v0.13.x` to `v0.14.0` **without reinstalling macOS or losing personal files/settings** via the computer route (`update`).

### 1. Match Existing Layout & Build the Full `v0.14.0` Bundle

Check your previous `--work/install-state.json` (or `install.log`) to confirm the exact `--layout`, `--disk-gib`, and any custom `--android-gib` / `--linux-gib` flags used when installing (for example, add `--android-gib 50` if your Android `userdata` is 50 GiB). Build a **full bundle** (do **not** pass `--update-only`) into a fresh output directory while keeping your old bundle for rollback:

```sh
# Optional preflight dry-run (add --android-gib 50 / --disk-gib 256 if used originally)
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.14.0-android-macos \
  --dry-run

# Build full OPD2409 bundle reusing upstream v0.14.0 prebuilt archives
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.14.0-android-macos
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
  --bundle /path/to/build/v0.14.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.14.0

# 2. Execute in-place upgrade (~5-8 min, includes automatic trial boot & boot_a readback; Data & Android untouched)
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v0.14.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.14.0 \
  --execute
```

After rebooting into macOS, verify the firmware version with `ioreg -p IODeviceTree -n chosen -r -l | grep system-firmware-version`.

> **Notes**: Do **not** use the on-tablet `installer.img` "Reinstall macOS" option if you want to keep your macOS data (`0.13.x` lacks `EFI/DARWIN/scan/`). If Ubuntu is installed, re-run `sudo tools/boot-switch/linux/install` inside Ubuntu after upgrading because boot-guard counters moved to `macos_nvram` in `v0.14.0`. Keep your original `--work/backup/` (stock Android/GPT backup) permanently; old Xcode/KDK/Docker build caches and `erhai-memory.json` are no longer required in `--prebuilt auto` mode.

## Fresh Install (On-Tablet Touch Installer)

> **Version note**: This repository has verified a computer-assisted, data-preserving upgrade from `v0.13.1` to `v0.14.0` on an F.33 OPD2409 (16 GB / 512 GB), not a clean install via the tablet UI. Upstream [`v0.14.1` preview](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v0.14.1) fixes the partitioning error in `v0.14.0` clean installs. OPD2409 hardware validation of `v0.14.1` remains pending. The following `v0.14.0` upstream workflow is retained for reference only, not as a verified installation path.

Upstream introduced a touch-based clean-install workflow in `v0.14.0` using `installer.img` from the upstream [`v0.14.0` Release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v0.14.0) and a computer running Windows, macOS, or Linux:

```sh
fastboot -s <DEVICE_SERIAL> boot installer.img
```

Connect a charger, confirm the touch UI detects **OPPO Pad 4 Pro (OPD2409)**, choose layout and region, join Wi-Fi, and hold to start. The boot menu's **"Install and update"** entry uses the installer from the installed version and does not guarantee cross-version upgrades. Upstream explicitly states that it cannot upgrade `v0.14.0` directly to `v0.14.1`. Consult the target release notes; upstream instructions are not proof of OPD2409 hardware validation. See [docs/INSTALL.en.md](docs/INSTALL.en.md).

## Hardware Verification Status

- **Tested hardware**: OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`, 16 GB RAM + 512 GB UFS) on stock ColorOS 17 (`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`) with stock ABL.
- **Verified geometry**: `#14 super` ends at LBA `3643623`, `#15 userdata` starts at LBA `3643624`; 512 GB `android-macos`/`macos` system disk size is `453474 MiB` (`418659 MiB` with `--android-gib 50`).
- **Verified `v0.14.0` in-place upgrade**: Confirmed end-to-end `v0.13.1` → `v0.14.0` data-preserving upgrade on `android-macos` (`--android-gib 50`) via Windows + WSL2 (`usbipd-win`) with `--prebuilt auto` and `tools/install-opd2409 update --execute` (~7m49s, Data volume & Android untouched, full ESP and `boot_a` readback verification).
- **v0.14.0 highlights**: On-tablet installer & boot-menu updater, in-place System/Preboot replacement preserving Data, `macos_nvram` boot guard, USB peripheral interrupt fix, 80 W SUPERVOOC charging, UFS Auto-Hibern8 & coherent DMA (1.6–2.2× faster), Display P3 & seam-free scaling, Spotlight & Apps restored, Blender EEVEE & Telegram Metal fixes, and Restart to Fastboot menu item.

## OPD2409 Additions Kept Here

1. **[`tools/install-opd2409`](tools/install-opd2409)**: Drop-in wrapper over `tools/install` adding ColorOS 17 ABL Android v4 → v2 trial-boot fallback (covering both `verify_boot_target` and `update_boot`) and 512 KiB chunked SHA-256 serial downloads without modifying any file hashed by `tools/installer-build`.
2. **[`.gitattributes`](.gitattributes)**: Enforces `eol=lf` on Windows/WSL checkouts so prebuilt component hashes and Linux scripts stay intact.
3. **[`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py)**: Offline regression tests verifying upstream `opd2409` variant geometry, cross-model guards, `tools/install-opd2409` hardening, and prebuilt compatibility.
4. **Hardware audit docs**: [DEVICE_AUDIT.md](DEVICE_AUDIT.md), [HARDWARE_DIFF.md](HARDWARE_DIFF.md), [PORTING_PLAN.md](PORTING_PLAN.md), and [RECOVERY_PLAN.md](RECOVERY_PLAN.md).

## Documentation

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md) · [HARDWARE_DIFF.md](HARDWARE_DIFF.md) · [PORTING_PLAN.md](PORTING_PLAN.md) · [RECOVERY_PLAN.md](RECOVERY_PLAN.md)
- Upstream docs (covering OPD2409 since `v0.14.0`): [Install & recover](docs/INSTALL.en.md) · [Build & upgrade](docs/BUILD.en.md) · [FAQ](docs/FAQ.en.md) · [Architecture](docs/ARCHITECTURE.en.md)

## Credits and License

Synced with [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) (`v0.14.0`) and its upstream credits (UniXNU, UniXNU-xiaomipad8pro, Droid-VM, Mesa/Turnip, SunUEFI, etc.; see [NOTICE](NOTICE)). All original licenses and SPDX identifiers under [LICENSES/](LICENSES/) apply. This repository contains source code only and distributes no Apple binaries or build artifacts.
