# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 yzddmr6
# Origin: https://github.com/yzddmr6/onepluspad-2pro-mainline
# c0285888fde6e0a6e980d8f86f8dc9eef89f9d1a, tools/lib/install-images.sh (adapted).
"""Install the pinned Ubuntu release into linux_rootfs and linux_data.

The squashfs is downloaded straight into the still unformatted linux_data and
unpacked from there, so no RAM or temporary filesystem holds it. A partition
(block device) is formatted, mounted and unpacked into; an image file is
populated with mke2fs -d from an unpacked tree in SCRATCH, which is how the
Ubuntu project builds its images and needs no root.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import time
import tomllib
import urllib.error
import urllib.request

REPO = Path(__file__).resolve().parents[2]
BOOT_SWITCH_TREE = Path('/opt/erhai/boot-switch')
# Ubuntu project tools/install.py:135 minimums.
ROOT_MIN = 16 << 30
DATA_MIN = 8 << 30
CHUNK = 4 << 20
WIPE = 1 << 20
# Each retry resumes with a Range request, so a Wi-Fi drop costs one reconnect, not the 4 GiB again.
RETRIES = 5
STORE = 'var/lib/erhai/switch'
SENSORS = 'var/lib/erhai/sensors'
# Removed by tools/boot-switch/linux/install before it links the UEFI hook.
LEGACY = ('usr/lib/erhai/switch/ubuntu-set.d/50-erhai-macos',
          'usr/share/applications/org.erhai.macos.restart.desktop',
          'usr/share/polkit-1/actions/org.erhai.macos.restart.policy',
          'usr/libexec/erhai-macos', 'usr/lib/erhai/coexist')
# Ubuntu's own switcher rewrites boot_a; the installed boot-switch diverts its launcher.
ANDROID_LAUNCHER = 'usr/share/applications/erhai-switch-to-android.desktop'
MKFS = ('mke2fs', '-q', '-t', 'ext4', '-F', '-b', '4096', '-m', '0',
        '-E', 'lazy_itable_init=0,lazy_journal_init=0')


class UbuntuInstallError(RuntimeError):
    pass


def pin():
    lock = tomllib.loads((REPO / 'pins/kernel-build.lock.toml').read_text())['linux_rootfs']
    return lock


def _size(path):
    with open(path, 'rb') as stream:
        return stream.seek(0, os.SEEK_END)


def _run(command, what):
    result = subprocess.run(list(map(str, command)), capture_output=True, text=True)
    if result.returncode:
        tail = (result.stderr or result.stdout).strip().splitlines()[-3:]
        raise UbuntuInstallError(f'{what} failed: ' + ' | '.join(tail))
    return result.stdout


def _wipe(path):
    with open(path, 'r+b') as stream:
        stream.write(bytes(WIPE))
        stream.flush()
        os.fsync(stream.fileno())


def download(lock, target, progress, opener=urllib.request.urlopen):
    """Write the squashfs parts back to back at offset 0 of TARGET and verify them."""
    whole = hashlib.sha256()
    done = 0
    with open(target, 'r+b') as out:
        for part in lock['parts']:
            url = lock['base_url'] + part['filename']
            start = done
            digest = hashlib.sha256()
            for attempt in range(RETRIES):
                request = urllib.request.Request(url)
                if done > start:
                    request.add_header('Range', f'bytes={done - start}-')
                try:
                    # Per socket operation; GitHub's release CDN answers well inside it.
                    with opener(request, timeout=60) as stream:
                        if done > start and stream.status != 206:
                            done, digest = start, hashlib.sha256()
                        out.seek(done)
                        while chunk := stream.read(CHUNK):
                            out.write(chunk)
                            digest.update(chunk)
                            done += len(chunk)
                            if done > lock['bytes']:
                                raise UbuntuInstallError(f'{part["filename"]}: larger than the pinned release')
                            progress('download', done, lock['bytes'])
                    break
                except urllib.error.HTTPError as error:
                    raise UbuntuInstallError(f'HTTP {error.code} for {url}') from error
                except (OSError, urllib.error.URLError) as error:
                    if attempt == RETRIES - 1:
                        raise UbuntuInstallError(f'download of {url} failed: {error}') from error
                    # Linear backoff, at most 8 s, while the access point reassociates.
                    time.sleep(2 * (attempt + 1))
            if digest.hexdigest() != part['sha256']:
                raise UbuntuInstallError(f'{part["filename"]}: SHA-256 mismatch')
            out.seek(start)
            remaining = done - start
            while remaining:
                chunk = out.read(min(CHUNK, remaining))
                whole.update(chunk)
                remaining -= len(chunk)
        out.flush()
        os.fsync(out.fileno())
    if done != lock['bytes'] or whole.hexdigest() != lock['sha256']:
        raise UbuntuInstallError('assembled root filesystem: size or SHA-256 mismatch')


def _unsquash(squashfs, dest, total, progress, force):
    command = ['unsquashfs', '-percentage', *(['-f'] if force else []), '-d', dest, squashfs]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
        for line in proc.stdout:
            if line.strip().isdigit():
                progress('unpack', total * int(line) // 100, total)
        error = proc.stderr.read()
    if proc.returncode:
        reason = 'linux_rootfs is too small' if 'No space left' in error else 'unsquashfs failed'
        raise UbuntuInstallError(f'{reason}: ' + ' | '.join(error.strip().splitlines()[-3:]))


def _copy_tree(source, root):
    """Merge SOURCE into ROOT without touching the modes of directories ROOT already has."""
    for directory, dirs, files in os.walk(source):
        rel = Path(directory).relative_to(source)
        for name in dirs + files:
            src, dst = Path(directory) / name, root / rel / name
            if src.is_symlink():
                if dst.is_symlink() or dst.exists():
                    dst.unlink()
                os.symlink(os.readlink(src), dst)
            elif src.is_dir():
                if not dst.exists():
                    dst.mkdir(mode=stat.S_IMODE(src.stat().st_mode))
            else:
                shutil.copy2(src, dst)
        dirs[:] = [d for d in dirs if not (Path(directory) / d).is_symlink()]


def _divert(root, path):
    original = root / path
    if not original.exists():
        return
    original.rename(original.with_name(original.name + '.distrib'))
    with (root / 'var/lib/dpkg/diversions').open('a') as stream:
        stream.write(f'/{path}\n/{path}.distrib\nerhai-boot-switch\n')


def _group(root, name):
    for line in (root / 'etc/group').read_text().splitlines():
        fields = line.split(':')
        if fields[0] == name:
            return int(fields[2])
    raise UbuntuInstallError(f'group {name} missing in the Ubuntu root')


def import_sensors(root, stage):
    """Ubuntu's own importer, as its installer runs it, from sensors.build's STAGE."""
    result = subprocess.run([sys.executable, '-I', root / 'usr/sbin/erhai-sensors-import-registry',
                             '--root', root, stage / 'persist/sensors', '--socinfo', stage / 'soc0'],
                            capture_output=True, text=True)
    if result.returncode:
        raise UbuntuInstallError('sensor registry: ' + (result.stderr or result.stdout).strip())
    # The importer takes the fastrpc group from the running system's database, not the target's.
    gid = _group(root, 'fastrpc')
    for name in ('persist', 'socinfo'):
        for directory, dirs, files in os.walk(root / SENSORS / name):
            os.chown(directory, 0, gid)
            for file in files:
                os.chown(Path(directory) / file, 0, gid)


def configure(root, lock, boot_switch, sensors):
    """Steps the Ubuntu installer applies after unpacking, plus this project's boot-switch."""
    (root / 'etc/fstab').write_text('PARTLABEL=linux_rootfs / ext4 defaults,noatime 0 1\n'
                                    'PARTLABEL=linux_data /home ext4 defaults,noatime 0 2\n')
    (root / 'etc/hostname').write_text('erhai\n')
    (root / 'etc/hosts').write_text('127.0.0.1 localhost\n127.0.1.1 erhai\n'
                                    '::1 localhost ip6-localhost ip6-loopback\n')
    marker = root / 'var/lib/erhai/install'
    marker.mkdir(parents=True, exist_ok=True)
    (marker / 'installation.json').write_text(json.dumps({
        'project_version': lock['release'], 'rootfs_sha256': lock['sha256'],
        'partition_layout': 'linux_rootfs and linux_data created by the macOS installer'}, indent=2) + '\n')

    if not (boot_switch / 'usr/bin/boot-switch').is_file():
        raise UbuntuInstallError(f'boot-switch tree missing in {boot_switch}')
    if sensors:
        import_sensors(root, Path(sensors))
    _copy_tree(boot_switch, root)
    for path in LEGACY:
        target = root / path
        if target.is_dir() and not target.is_symlink():
            shutil.rmtree(target)
        elif target.is_symlink() or target.exists():
            target.unlink()
    _divert(root, ANDROID_LAUNCHER)
    store = root / STORE / 'ubuntu'
    env = dict(os.environ, ERHAI_SWITCH_ACTIVATE='0')
    result = subprocess.run([sys.executable, root / 'usr/lib/erhai/boot-switch/stage-uefi-linux',
                             '--root', root, store, store], capture_output=True, text=True, env=env)
    if result.returncode:
        raise UbuntuInstallError('boot files: ' + result.stderr.strip().splitlines()[-1])


def install_ubuntu(rootfs_dev, data_dev, scratch, progress, *, sensors=None,
                   boot_switch=BOOT_SWITCH_TREE, opener=urllib.request.urlopen):
    """Install Ubuntu; on failure neither partition holds a filesystem.

    progress(stage, done_bytes, total_bytes); stage is download, unpack, configure or data.
    SENSORS is the directory sensors.build filled (persist/sensors and soc0); without it
    Ubuntu's sensors stay off until the registry is imported there.
    """
    lock = pin()
    rootfs_dev, data_dev, scratch = Path(rootfs_dev), Path(data_dev), Path(scratch)
    root_bytes, data_bytes = _size(rootfs_dev), _size(data_dev)
    if root_bytes < ROOT_MIN:
        raise UbuntuInstallError(f'linux_rootfs has {root_bytes} bytes; Ubuntu needs at least {ROOT_MIN}')
    if data_bytes < max(DATA_MIN, lock['bytes']):
        raise UbuntuInstallError(f'linux_data has {data_bytes} bytes; Ubuntu needs at least '
                                 f'{max(DATA_MIN, lock["bytes"])}')
    partition = stat.S_ISBLK(os.stat(rootfs_dev).st_mode)
    root = scratch / 'ubuntu-root'
    mounted = False
    try:
        _wipe(rootfs_dev)
        download(lock, data_dev, progress, opener)
        progress('unpack', 0, lock['bytes'])
        if partition:
            _run([*MKFS, '-L', 'ERHAI_ROOT', rootfs_dev], 'mke2fs linux_rootfs')
            root.mkdir(parents=True, exist_ok=True)
            _run(['mount', '-t', 'ext4', '-o', 'noatime', rootfs_dev, root], 'mount linux_rootfs')
            mounted = True
            _unsquash(data_dev, root, lock['bytes'], progress, force=True)
        else:
            shutil.rmtree(root, ignore_errors=True)
            scratch.mkdir(parents=True, exist_ok=True)
            _unsquash(data_dev, root, lock['bytes'], progress, force=False)
        progress('configure', 0, 1)
        configure(root, lock, Path(boot_switch), sensors)
        if partition:
            _run(['umount', root], 'umount linux_rootfs')
            mounted = False
        else:
            _run([*MKFS, '-L', 'ERHAI_ROOT', '-d', root, rootfs_dev], 'mke2fs linux_rootfs')
        progress('configure', 1, 1)
        progress('data', 0, 1)
        _run([*MKFS, '-L', 'ERHAI_HOME', data_dev], 'mke2fs linux_data')
        progress('data', 1, 1)
    except BaseException:
        if mounted:
            subprocess.run(['umount', '-l', str(root)], capture_output=True)
        _wipe(rootfs_dev)
        _wipe(data_dev)
        raise
    finally:
        if not mounted and not partition:
            shutil.rmtree(root, ignore_errors=True)
