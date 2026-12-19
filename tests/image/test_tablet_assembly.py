# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The parts of the tablet's in-place assembly that run without root: the store's commit, the partition table's end, the
volume job's script and the local backend's device names."""
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'image'))
import apfs_vm  # noqa: E402
import system_disk  # noqa: E402

TABLET = runpy.run_path(str(REPO / 'tools/build-support/tablet.py'))
PAGE = 4096


class StoreCommit(unittest.TestCase):
    def test_bitmap_then_header(self):
        pages = 3 * 8 * PAGE + 5   # a bitmap of four blocks
        blocks = 1 + system_disk.bitmap_blocks(pages) + pages
        with tempfile.TemporaryDirectory() as folder:
            partition = Path(folder) / 'macos'
            with partition.open('wb') as handle:
                handle.write(b'\xa5' * PAGE * (1 + system_disk.bitmap_blocks(pages)))   # an old store's header and bitmap
                handle.truncate(blocks * PAGE)
            extra = {pages - 1, 40000, 70001}
            present = TABLET['store_commit'](partition, pages, (70000, extra))
            self.assertEqual(present, 70000 + 2)

            def read(numbers):
                with partition.open('rb') as handle:
                    return {n: (handle.seek(n * PAGE), handle.read(PAGE))[1] for n in numbers}
            store = system_disk.Store(read, pages)
            have = {p for p in range(pages) if store.has(p)}
            self.assertEqual(have, set(range(70000)) | {pages - 1, 70001})
            self.assertEqual(read([0])[0], system_disk.store_header(pages, present))


class PartitionTableEnd(unittest.TestCase):
    def test_whole_pages_of_the_backup(self):
        logical = 64 << 30
        _, main = system_disk.geometry(logical)
        pages = system_disk.gpt_pages(logical, main[0] + main[1])
        disk = bytearray(len(pages) * PAGE)
        first = min(pages)
        self.assertEqual(sorted(pages), list(range(first, first + len(pages))))
        for page, data in pages.items():
            disk[(page - first) * PAGE:(page - first + 1) * PAGE] = data
        for offset, data in system_disk.gpt(logical):
            if offset >= main[0] + main[1]:
                at = offset - first * PAGE
                self.assertEqual(bytes(disk[at:at + len(data)]), data)
                disk[at:at + len(data)] = bytes(len(data))
        self.assertEqual(bytes(disk), bytes(len(disk)))   # nothing else in those pages
        self.assertEqual(max(pages), logical // PAGE - 1)


class VolumeJob(unittest.TestCase):
    def test_own_volume_mounts_after_the_written_one(self):
        with mock.patch.object(apfs_vm, 'job', return_value='') as job:
            apfs_vm.volume_job(None, 'Data', ('disk', 4096, 8192), 1, 'true', 'log',
                               inputs={'os': (0, 'volume'), 'overlay': ('overlay.tar', 'file')})
        _, _, script, disks, _ = job.call_args.args
        lines = script.splitlines()
        written = lines.index('mount -t apfs -o readwrite,vol=1 /dev/vda /m')
        own = lines.index('mount -t apfs -o ro,vol=0 /dev/vda /in/os')
        self.assertLess(written, own)
        self.assertIn('export overlay=/dev/vdb', lines)
        self.assertEqual(disks, [('disk', True), ('overlay.tar', False)])
        self.assertLess(lines.index('umount /in/os'), lines.index('umount /m'))
        self.assertEqual(job.call_args.kwargs['ranges'], {0: (4096, 8192)})


class LocalJob(unittest.TestCase):
    def test_guest_devices_become_loop_devices(self):
        with tempfile.TemporaryDirectory() as folder:
            tools = apfs_vm.Local(folder, '/lib/modules/apfs.ko', '/opt/erhai/bin')
            attached = iter(['/dev/loop7\n', '/dev/loop8\n'])
            calls = []

            def check_output(command, text):
                calls.append(command)
                return next(attached)

            def run(command, **options):
                calls.append(command)
                return mock.Mock(returncode=0)
            log = Path(folder) / 'job.log'
            with mock.patch.object(Path, 'is_dir', return_value=True), \
                    mock.patch.object(apfs_vm.subprocess, 'check_output', check_output), \
                    mock.patch.object(apfs_vm.subprocess, 'run', run):
                text = apfs_vm.job(tools, 'scan', 'mount /dev/vda /m\ncat /dev/vdb > /dev/vdab\n',
                                   [('disk', False), ('out', True)], log, ranges={0: (1 << 20, 1 << 30)})
            self.assertIn(apfs_vm.OK, text.splitlines())
            self.assertEqual(calls[0], ['losetup', '--find', '--show', '--read-only', '--offset', str(1 << 20),
                                        '--sizelimit', str(1 << 30), 'disk'])
            self.assertEqual(calls[1], ['losetup', '--find', '--show', 'out'])
            self.assertEqual((tools.work / 'scan.sh').read_text(),
                             'mkdir -p /m\nmount /dev/loop7 /m\ncat /dev/loop8 > /dev/vdab\n')
            self.assertEqual(calls[-2:], [['losetup', '--detach', '/dev/loop8'], ['losetup', '--detach', '/dev/loop7']])


if __name__ == '__main__':
    unittest.main()
