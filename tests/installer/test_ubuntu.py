#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""install_ubuntu on image files with a small pinned release served over HTTP."""
import functools
import hashlib
import http.server
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'tools/installer'))
import ubuntu  # noqa: E402

write_staging = runpy.run_path(str(REPO / 'tests/linux_uefi/test_linux_uefi.py'))['write_staging']
GIB = 1 << 30


def debugfs(image, request):
    return subprocess.run(['debugfs', '-R', request, str(image)], capture_output=True, text=True,
                          check=True).stdout


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


class InstallUbuntuTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        tree = self.tmp / 'tree'
        write_staging(tree / ubuntu.STORE / 'ubuntu')
        for path in ('etc', 'var/lib/dpkg', 'usr/share/applications'):
            (tree / path).mkdir(parents=True, exist_ok=True)
        (tree / ubuntu.ANDROID_LAUNCHER).write_text('[Desktop Entry]\n')
        serve = self.tmp / 'serve'
        serve.mkdir()
        squashfs = self.tmp / 'root.squashfs'
        subprocess.run(['mksquashfs', tree, squashfs, '-quiet', '-no-progress'], check=True)
        data = squashfs.read_bytes()
        half = len(data) // 2
        parts = []
        for index, chunk in enumerate((data[:half], data[half:])):
            name = f'rootfs.part{index}'
            (serve / name).write_bytes(chunk)
            parts.append({'filename': name, 'sha256': hashlib.sha256(chunk).hexdigest()})
        handler = functools.partial(QuietHandler, directory=serve)
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.lock = {'release': 'test', 'base_url': f'http://127.0.0.1:{server.server_port}/',
                     'sha256': hashlib.sha256(data).hexdigest(), 'bytes': len(data), 'parts': parts}
        self.serve = serve
        self.switch = self.tmp / 'switch'
        env = {'DESTDIR': str(self.switch), 'BOOT_SWITCH_BIN': '/bin/true', 'PATH': '/usr/bin:/bin'}
        subprocess.run([REPO / 'tools/boot-switch/linux/install'], env=env, check=True)
        self.rootfs, self.data = self.tmp / 'rootfs.img', self.tmp / 'data.img'
        for image, size in ((self.rootfs, ubuntu.ROOT_MIN), (self.data, ubuntu.DATA_MIN)):
            with image.open('wb') as stream:
                stream.truncate(size)
        self.progress = []

    def install(self):
        with mock.patch.object(ubuntu, 'pin', return_value=self.lock):
            ubuntu.install_ubuntu(self.rootfs, self.data, self.tmp / 'scratch',
                                  lambda *a: self.progress.append(a), boot_switch=self.switch)

    def test_installs_boot_files_and_config(self):
        self.install()
        self.assertEqual(debugfs(self.rootfs, 'cat /etc/fstab'),
                         'PARTLABEL=linux_rootfs / ext4 defaults,noatime 0 1\n'
                         'PARTLABEL=linux_data /home ext4 defaults,noatime 0 2\n')
        self.assertIn('Fast link dest: "erhai.a"', debugfs(self.rootfs, 'stat /boot/erhai'))
        listing = debugfs(self.rootfs, 'ls -l /boot/erhai.a')
        for name in ('vmlinuz', 'initrd.img', 'dtb', 'cmdline'):
            self.assertIn(name, listing)
        self.assertIn('erhai.root=PARTLABEL=linux_rootfs', debugfs(self.rootfs, 'cat /boot/erhai.a/cmdline'))
        self.assertIn('boot-switch', debugfs(self.rootfs, 'ls /usr/bin'))
        self.assertIn('erhai-switch-to-android.desktop.distrib',
                      debugfs(self.rootfs, 'ls /usr/share/applications'))
        self.assertIn('ERHAI_HOME', subprocess.run(['dumpe2fs', '-h', str(self.data)], capture_output=True,
                                                   text=True).stdout)
        self.assertEqual(self.progress[-1], ('data', 1, 1))
        self.assertIn(('download', self.lock['bytes'], self.lock['bytes']), self.progress)

    def assert_no_filesystem(self):
        for image in (self.rootfs, self.data):
            with image.open('rb') as stream:
                self.assertEqual(stream.read(ubuntu.WIPE), bytes(ubuntu.WIPE))

    def test_checksum_mismatch_leaves_nothing(self):
        self.install()
        self.lock['parts'][1]['sha256'] = '0' * 64
        with self.assertRaisesRegex(ubuntu.UbuntuInstallError, 'rootfs.part1: SHA-256 mismatch'):
            self.install()
        self.assert_no_filesystem()

    def test_missing_part_reports_http_status(self):
        (self.serve / 'rootfs.part1').unlink()
        with self.assertRaisesRegex(ubuntu.UbuntuInstallError, 'HTTP 404 for .*rootfs.part1'):
            self.install()
        self.assert_no_filesystem()

    def test_small_partitions_rejected_before_writing(self):
        self.install()
        with self.data.open('r+b') as stream:
            stream.truncate(ubuntu.DATA_MIN - 4096)
        with self.assertRaisesRegex(ubuntu.UbuntuInstallError, 'linux_data has .* bytes; Ubuntu needs'):
            self.install()
        self.assertIn('ERHAI_ROOT', subprocess.run(['dumpe2fs', '-h', str(self.rootfs)], capture_output=True,
                                                   text=True).stdout)


if __name__ == '__main__':
    unittest.main()
