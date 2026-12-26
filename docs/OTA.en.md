<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPPO Pad 4 Pro On-Tablet OTA Updates (Experimental)

[中文](OTA.md)

This branch builds on [upstream design #624](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/624) and [matyle's PR #639](https://github.com/yzddmr6/onepluspad-2pro-macos/pull/639), adding release signing and dual installer slots for this fork. End-to-end `0.15.0 -> 0.16.1` installer OTA and system upgrade have been verified on physical OPD2409 (`24924`) hardware. Older installer builds do not gain this feature automatically: the first migration still requires booting a newer installer with a pinned release public key from a computer and installing it onto the ESP via a normal update. Back up your data first and keep a computer and a known-good image available.

## On the tablet

Applies to project ID `24924`, OPD2409 partition layout, with macOS installed in a single-OS or dual-OS layout. Finish any interrupted installation first. The boot menu shows at most four OS entries, so triple-boot layouts do not offer this feature.

1. Connect power and open **Install and update** from the boot menu. Tap **Check for update** for stable releases only, or **Include beta** to also consider GitHub pre-releases. Join Wi‑Fi when prompted.
2. Review the target version and hold to confirm. This step updates only the installer environment. Downloads can be paused, resumed or cancelled; do not power off while writing to the ESP.
3. Tap **Restart**, then select **Install and update** again in the boot menu (on a single-OS layout, hold a volume key while powering on to open the menu). Verify the version and choose **Update to N** to perform the [system upgrade](INSTALL.en.md#upgrade). Do not choose fresh install or reinstall macOS. Cross-macOS upgrades still require the additional contiguous free space.
4. If the new installer fails to start, manually select `Previous installer` in the boot menu to return to the earlier installer environment, where you can check and download again. This entry does not roll back macOS. If the boot menu itself is damaged, recover from a computer.

## Publisher setup

Use Python with `cryptography`. Keep one Ed25519 release key per release series, stored outside the repository, build output and distribution directory, with restricted permissions and an offline backup. The signing tool reads an unencrypted PEM private key. Export its 32-byte raw public key as lowercase hex without generating or uploading keys:

```sh
export ERHAI_OTA_PUBLIC_KEY="$(python3 - "$KEY" <<'PY'
from pathlib import Path
import sys
from cryptography.hazmat.primitives.serialization import load_pem_private_key, Encoding, PublicFormat
print(load_pem_private_key(Path(sys.argv[1]).read_bytes(), None).public_key().public_bytes(Encoding.Raw, PublicFormat.Raw).hex())
PY
)"
```

Prepare the Linux build environment and inputs per [Building](BUILD.en.md). Set `VERSION` to a strictly increasing three-part decimal version such as `0.16.1` before building. Point `INPUTS`, `OUT` and `DIST` to the inputs, build output and a separate distribution directory. Releases default to `374857922/pad4pro-macos`. For LAN testing, set the same `ERHAI_OTA_MIRROR=http://192.168.33.10:8080` before building both the initial and subsequent versions (replace with your server address).

```sh
tools/build prebuilt --inputs "$INPUTS" --output "$OUT" --dist "$DIST"
python3 tools/sign-installer-ota --build "$OUT/ram-installer/build.json" --dist "$DIST" --key "$KEY"
```

Review the build artifacts and inputs before signing. The signing tool requires the repository `VERSION`, build public key, image digest and `PREBUILT-SHA256SUMS` to agree, and refuses to overwrite an existing signature. Publish only verified distribution files: the four prebuilt archives, manifest, `PREBUILT-SHA256SUMS`, `installer.img` and `installer.img.sig`. GitHub tags use `v` plus the version; beta releases use the same tag format with the pre-release flag set. The client inspects at most the latest 100 releases and never falls back to upstream when no signed release matches.

For LAN testing, run `python3 tools/serve-release "$DIST" --bind 192.168.33.10` (add `--preview` to mark a pre-release). OTA serves the signed directory directly without `--installer`. Custom mirrors must expose `/ota.json` and `/v<version>/` assets in the same format. Plain HTTP is for trusted LANs only; the release index itself is unsigned. Apple restore assets still require internet access.

## Write and recovery boundary

The publisher signs a canonical message binding repository, model (`OPD2409`), version, filename (`installer.img`) and SHA-256 with Ed25519. The tablet verifies the signature using the public key embedded in the running installer and requires the target version to be strictly greater than both the running installer and the installed project version on the ESP. This does not provide hardware anti-rollback or automatic key rotation. Builds without a pinned public key hide the OTA buttons.

Installer self-updates write only to the ESP. The two environments use `EFI/erhai-installer` and its `ota` subdirectory while sharing the existing backup and log. The updater verifies that the running environment matches the menu, removes any older `Previous installer` entry before reusing its directory, writes and reads back each file, and replaces `unixnu.toml` last while keeping the default OS unchanged. FAT power loss can still corrupt a directory or menu; simulated tests do not guarantee power-cut safety. Subsequent system upgrades follow the existing upgrade path and may update `boot_a` when required.

## Troubleshooting and pitfalls

- **"Already on the latest version" even though a newer GitHub Release exists**: Check whether the running installer was built with `ERHAI_OTA_MIRROR`. A LAN-mirror build only queries `<mirror>/ota.json` and will report up-to-date if the LAN server is still serving the same version. To migrate smoothly from a LAN build back to GitHub Releases without a computer, serve a newer release built *without* `ERHAI_OTA_MIRROR` (signed with the same Ed25519 key) on the LAN server once; after the installer OTA completes and reboots, the new installer switches to GitHub Releases automatically.
- **`uname -v` still shows the old version after OTA**: OTA is a two-step flow. Step 1 (**Check for update**) only updates the ESP installer environment (~96 MB). After rebooting, enter **Install and update** again and run **Update to N** (~13 MB of prebuilt archives when the macOS version is unchanged, preserving all user data) to update the macOS kernel and drivers.
- **Linux build VM requirements**: `tools/build prebuilt` requires an x86_64 Linux host with `/dev/kvm` (set the VM CPU type to `host` on Proxmox/KVM), at least 16 GB RAM, and 150 GB+ free disk space.
- **Offline signing on macOS**: Keep the Ed25519 private key only on the signing host, never on the build VM. macOS's built-in Python 3.9 lacks `tomllib` and `cryptography`; run `uv run --with cryptography python3 tools/sign-installer-ota ...` instead.
- **Power button cannot turn off screen / Sleep greyed out after upgrade**: Run `pmset -g` in macOS Terminal and check whether `SleepDisabled` is `1`. Remote-desktop daemons such as NetEase `UURemoteDaemon` invoke `pmset -a disablesleep 1` at boot, which greys out Sleep in the Apple menu and causes `IOPMrootDomain` to ignore power-button `kIOPMSleepNow`. Disable its prevent-sleep option and run `sudo pmset -a disablesleep 0` to restore normal sleep.
