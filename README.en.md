<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

**Independent port for OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`)**

[![base](https://img.shields.io/badge/base-v0.13.1-orange)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3%20(26C62)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[Important Notice](#important-notice-not-interchangeable-with-oneplus-pad-2-pro) · [Hardware Verification](#hardware-verification-status) · [Build & Install](#build-and-install) · [Documentation](#documentation) · [Credits & License](#credits-and-license) · [简体中文](README.md)

</div>

> **Preview & Data Warning**: Installing repartitions storage and **erases all user data** (Android, Linux, macOS). Back up personal files and stock partitions before proceeding (see [RECOVERY_PLAN.md](RECOVERY_PLAN.md)).

## Important Notice: Not Interchangeable with OnePlus Pad 2 Pro

This repository is an independent port derived from [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.13.1` (`9cf8c02`)**, targeting **OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`)**. **Bundles built for OnePlus Pad 2 Pro (`OPD2413`) and OPPO Pad 4 Pro (`OPD2409`) are NOT interchangeable:**

- **Different UFS GPT geometry**: OPD2409 partition `#14 super` ends at LBA **`3643623`** and `#15 userdata` starts at LBA **`3643624`** (~`101.7 MiB` larger than OPD2413's `3617585` / `3617586`). The exact 512 GB `android-macos` / `macos` system disk size is **`453474 MiB`** (vs `453578 MiB` on OPD2413).
- **Strict cross-SKU guards**: [`tools/boards.py`](tools/boards.py) enforces strict `Project ID (24924) ↔ board profile (boards/opd2409) ↔ 14 protected GPT partitions` validation and refuses cross-SKU flashing without writing to disk.
- **Boot-time dynamic memory map (`v0.13.0+`)**: Firmware computes the physical memory map from ABL's live FDT at every boot, so one `OPD2409` bundle supports both 12 GB and 16 GB RAM variants (the installer still runs read-only memory-rule validation before writing).

## Differences vs Upstream `v0.13.1` (`9cf8c02`)

| Area | Upstream `onepluspad-2pro-macos (v0.13.1)` | This Port `pad4pro-macos (OPD2409)` |
| --- | --- | --- |
| **Target Device** | OnePlus Pad 2 Pro (`OPD2413` / `erhai`) | **OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`)** (upstream `erhai` kept intact) |
| **Project ID Binding** | Hardcoded `24926` / `24976` | Disjoint registry in `tools/boards.py`: `opd2409` -> **`24924`**, `erhai` -> `24926`/`24976` |
| **Partition `#14 super` End / `#15 userdata` Start** | `3617585` / `3617586` | **`3643623`** / **`3643624`** (`super` is ~`101.7 MiB` larger) |
| **512 GB `macos` System Disk Size** | `453578 MiB` (`macos`/`android-macos`)<br>`226273 MiB` (`*linux-macos`) | **`453474 MiB`** (`macos`/`android-macos`)<br>**`226225 MiB`** (`*linux-macos`) |
| **Multi-board Build & Packaging** | 20+ hardcoded `boards/erhai/board.toml` paths; `install.json` has no `board` field | Decoupled via `--board` / `ERHAI_BOARD` across 23 scripts; `install.json` records `board` & `project_ids` |
| **ColorOS 17 ABL Trial Boot** | `fastboot boot` on Android v4 `boot-target.img` fails (`Invalid Parameter`) on ColorOS 17 ABL | Automatic fallback in `tools/installer/main.py` to matching v2 Stage 0 + UEFI trial image with full PMIC SDAM2 `(0,0,0,0)` verification |
| **Large Partition Serial Backup** | Single-stream `gzip \| base64` (can overflow Windows `usbser.sys` RX ring on 96 MiB `boot_a`) | 512 KiB chunked download with per-chunk SHA-256 verification and automatic retry (`tools/installer/transport.py`) |
| **Windows Checkout Safety** | CRLF checkout breaks Linux initramfs `#!/bin/sh` (`panic=10`) | `.gitattributes` LF rule + `tools/installer-build` LF normalization & CRLF shebang rejection |
| **XNU Kernel & Drivers** | XNU 27.3 (`26C62`) patches + SM8750 native drivers | **Unchanged from upstream `v0.13.1`** (13/15 board firmware blobs byte-identical; identical I2C peripherals) |

### Module-by-Module Changes
1. **Board profile**: Added `boards/opd2409/{board.toml,opd2409.dts,gop.toml,PanelReset.h}` with hardware-verified 6-LUN GPT geometry and `OPPO Pad 4 Pro` ADT/menu branding.
2. **Board registry & guards**: Added `tools/boards.py`; updated `tools/installer/{layout.py,main.py}` and `tools/installer-pack` for strict `Project ID ↔ board ↔ protected GPT` binding and legacy OPD2413 bundle rejection.
3. **Build/driver script decoupling**: Updated `tools/build`, `tools/boot-build-kc.py`, `tools/erhai-memory.py`, `tools/fw-prepare-diagnostic.py`, `boot/menu/config.py`, 10 `tools/build-support/*.py`, 3 `image/*.py`, and 5 `drivers/*/compile.py` scripts to resolve board paths via `tools/boards.py`.
4. **Installer hardening**: Added ColorOS 17 v2 trial-boot fallback (`tools/installer/main.py`), chunked SHA-256 serial downloads (`tools/installer/transport.py`), and LF initramfs enforcement (`.gitattributes`, `tools/installer-build`).
5. **Tests & docs**: Added 13 offline tests in `tests/installer/test_opd2409_port.py` plus `DEVICE_AUDIT.md`, `HARDWARE_DIFF.md`, `PORTING_PLAN.md`, and `RECOVERY_PLAN.md`; removed upstream sponsor files.

## Hardware Verification Status

- **Tested hardware**: OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`, 16 GB RAM + 512 GB UFS) on stock ColorOS 17 (`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`) with stock ABL (no downgrade or `abl_a` replacement required).
- **Verified layout**: `android-macos` dual-boot (`16 GiB` `userdata` + `1 GiB` `macos_esp` + `8 MiB` `macos_nvram` + `442.86 GiB` `macos`).
- **Key port additions**:
  - Independent `boards/opd2409/` profile and `--board opd2409` support across build, menu, and installer tooling (keeping upstream `boards/erhai/` untouched).
  - Automatic ColorOS 17 ABL `fastboot boot` v4 fallback in [`tools/installer/main.py`](tools/installer/main.py) using a matching Android v2 Stage 0 + UEFI trial image while retaining full PMIC SDAM2 `(0,0,0,0)` boot-health enforcement.
  - Pure `LF` initramfs script enforcement (`.gitattributes` + [`tools/installer-build`](tools/installer-build)) and 512 KiB chunked SHA-256 verified serial downloads in [`tools/installer/transport.py`](tools/installer/transport.py).

## Build and Install

**Use this section for the China-market OPPO Pad 4 Pro (`OPD2409`, Project ID `24924`).** The verified configuration is the `android-macos` dual-boot layout on a 16 GB / 512 GB tablet running ColorOS 17. Build for `opd2409` from this repository. Do not use OnePlus `OPD2413` bundles or follow its upgrade and recovery commands.

Use an x86_64 Linux host (or Windows with WSL2 on its native ext4 filesystem). For Apple SDK/KDK preparation only, see the [upstream SDK extraction instructions](docs/BUILD.en.md#apple-sdks-on-linux). Back up first using the [OPPO recovery plan](RECOVERY_PLAN.md), then run the read-only preview.

```sh
# 1. Build RAM installer and extract this tablet's memory grant (zero writes)
python3 tools/installer-build --board opd2409 --inputs /path/to/inputs --output /path/to/ram-installer
python3 tools/install inspect --board opd2409 --serial <DEVICE_SERIAL> \
  --installer-image /path/to/ram-installer/installer.img \
  --memory-output /path/to/inputs/erhai-memory.json

# 2. Build OPD2409 bundle
python3 tools/build bundle --board opd2409 --inputs /path/to/inputs --output /path/to/build --layout android-macos

# 3. Read-only preview first, then add --erase-android after reviewing the plan
python3 tools/install --board opd2409 --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/bundle-android-macos --layout android-macos --work /path/to/private-install
```

## Documentation

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md) · [HARDWARE_DIFF.md](HARDWARE_DIFF.md) · [PORTING_PLAN.md](PORTING_PLAN.md) · [RECOVERY_PLAN.md](RECOVERY_PLAN.md)
- Upstream OnePlus `OPD2413` reference only: [Build](docs/BUILD.en.md) · [Install and recover](docs/INSTALL.en.md) · [FAQ](docs/FAQ.en.md) · [Architecture](docs/ARCHITECTURE.en.md)

## Credits and License

Built on top of [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) (`v0.10.0`) and its upstream credits (UniXNU, UniXNU-xiaomipad8pro, Droid-VM, Mesa/Turnip, SunUEFI, etc.; see [NOTICE](NOTICE)). All original licenses and SPDX identifiers under [LICENSES/](LICENSES/) apply. This repository contains source code only and distributes no Apple binaries or build artifacts.
