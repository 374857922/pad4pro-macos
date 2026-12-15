<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on OPPO Pad 4 Pro (OPD2409)

**Independent port for OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`)**

[![base](https://img.shields.io/badge/base-v0.10.0-orange)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[Important Notice](#important-notice-not-interchangeable-with-oneplus-pad-2-pro) · [Hardware Verification](#hardware-verification-status) · [Build & Install](#build-and-install) · [Documentation](#documentation) · [Credits & License](#credits-and-license) · [简体中文](README.md)

</div>

> **Preview & Data Warning**: Installing repartitions storage and **erases all user data** (Android, Linux, macOS). Back up personal files and stock partitions before proceeding (see [RECOVERY_PLAN.md](RECOVERY_PLAN.md)).

## Important Notice: Not Interchangeable with OnePlus Pad 2 Pro

This repository is an independent port derived from [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.10.0` (`bd4b5fc`)**, targeting **OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`)**. **Bundles built for OnePlus Pad 2 Pro (`OPD2413`) and OPPO Pad 4 Pro (`OPD2409`) are NOT interchangeable:**

- **Different UFS GPT geometry**: OPD2409 partition `#14 super` ends at LBA **`3643623`** and `#15 userdata` starts at LBA **`3643624`** (~`101.7 MiB` larger than OPD2413's `3617585` / `3617586`). The exact 512 GB `android-macos` / `macos` system disk size is **`453474 MiB`** (vs `453578 MiB` on OPD2413).
- **Strict cross-SKU guards**: [`tools/boards.py`](tools/boards.py) enforces strict `Project ID (24924) ↔ board profile (boards/opd2409) ↔ 14 protected GPT partitions` validation and refuses cross-SKU flashing without writing to disk.
- **Per-device memory map**: Always extract `erhai-memory.json` from the RAM installer (`tools/install inspect --board opd2409 --memory-output ...`) rather than converting Android's live FDT.

## Hardware Verification Status

- **Tested hardware**: OPPO Pad 4 Pro (`OPD2409` / `OP615CL1`, Project ID `24924`, 16 GB RAM + 512 GB UFS) on stock ColorOS 17 (`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`) with stock ABL (no downgrade or `abl_a` replacement required).
- **Verified layout**: `android-macos` dual-boot (`16 GiB` `userdata` + `1 GiB` `macos_esp` + `8 MiB` `macos_nvram` + `442.86 GiB` `macos`).
- **Key port additions**:
  - Independent `boards/opd2409/` profile and `--board opd2409` support across build, menu, and installer tooling (keeping upstream `boards/erhai/` untouched).
  - Automatic ColorOS 17 ABL `fastboot boot` v4 fallback in [`tools/installer/main.py`](tools/installer/main.py) using a matching Android v2 Stage 0 + UEFI trial image while retaining full PMIC SDAM2 `(0,0,0,0)` boot-health enforcement.
  - Pure `LF` initramfs script enforcement (`.gitattributes` + [`tools/installer-build`](tools/installer-build)) and 512 KiB chunked SHA-256 verified serial downloads in [`tools/installer/transport.py`](tools/installer/transport.py).

## Build and Install

See [docs/BUILD.en.md](docs/BUILD.en.md) and [docs/INSTALL.en.md](docs/INSTALL.en.md) for host prerequisites and local Apple SDK/KDK staging.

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
- [docs/BUILD.en.md](docs/BUILD.en.md) · [docs/INSTALL.en.md](docs/INSTALL.en.md) · [docs/FAQ.en.md](docs/FAQ.en.md) · [docs/ARCHITECTURE.en.md](docs/ARCHITECTURE.en.md)

## Credits and License

Built on top of [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) (`v0.10.0`) and its upstream credits (UniXNU, UniXNU-xiaomipad8pro, Droid-VM, Mesa/Turnip, SunUEFI, etc.; see [NOTICE](NOTICE)). All original licenses and SPDX identifiers under [LICENSES/](LICENSES/) apply. This repository contains source code only and distributes no Apple binaries or build artifacts.
