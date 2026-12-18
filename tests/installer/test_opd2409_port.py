#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline verification suite for the independent OPPO Pad 4 Pro (OPD2409) port.

Covers:
1. Board registry isolation and shared-hardware drift guard against boards/erhai.
2. OPD2409 GPT geometry validation, all four layouts, custom sizing, and cross-SKU
   OPD2413/OPD2409 geometry rejection.
3. Strict Project ID <-> board profile binding, live DT model matching, and refusal
   of unknown/mismatched models, bundles, memory maps, and serial numbers.
4. End-to-end mocked read-only inspect, read-only install plan, and cross-board refusal.
"""
from dataclasses import replace
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
from types import SimpleNamespace
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'tools'))
sys.path.insert(0, str(REPO / 'tools/installer'))
sys.path.insert(0, str(REPO / 'boot/menu'))

import boards as board_registry  # noqa: E402
import config as menu_config  # noqa: E402
import layout as layout_mod  # noqa: E402
import main as installer_main  # noqa: E402
from sparse import zero_image  # noqa: E402

GUID = '00000000-0000-0000-0000-000000002409'
OPD2409_MODEL = 'Qualcomm Technologies, Inc. Sun MTP,erhai DVT'
OPD2413_MODEL = 'OnePlus Pad 2 Pro'


def build_stock_table(cfg, *, guid=GUID):
    parts = [
        layout_mod.Partition(p['number'], p['first'], p['last'], p['name'], p['type'], guid)
        for p in cfg['protected']
    ]
    parts.append(
        layout_mod.Partition(15, cfg['userdata_first_lba'], cfg['last_usable_lba'], 'userdata', layout_mod.ANDROID, guid)
    )
    return layout_mod.Table(cfg['disk_sectors'], cfg['last_usable_lba'], guid, parts)


def render_sgdisk(table):
    lines = [
        f'Disk /dev/sda: {table.sectors} sectors, 473.8 GiB',
        'Sector size (logical/physical): 4096/4096 bytes',
        'Disk identifier (GUID): ' + table.guid,
        f'First usable sector is 6, last usable sector is {table.last}',
    ]
    for p in table.parts:
        lines.append(f'{p.number:3} {p.first} {p.last} 1.0 GiB  FFFF {p.name}')
    for p in table.parts:
        lines += [
            f'Partition GUID code: {p.kind}',
            f'Partition unique GUID: {p.guid}',
            f'First sector: {p.first}',
            f'Last sector: {p.last}',
            f'Attribute flags: {p.flags}',
            f"Partition name: '{p.name}'",
        ]
    return '\n'.join(lines)


class FakeFastboot:
    def __init__(self, *, slot='a', userspace='no', unlocked='yes'):
        self.base = ['fastboot', '-s', 'OPD2409TEST']
        self.vars = {'current-slot': slot, 'is-userspace': userspace, 'unlocked': unlocked}
        self.calls = []

    def variable(self, name):
        return self.vars[name]

    def run(self, *args):
        self.calls.append(args)
        return ''

    def flash(self, part, image):
        self.calls.append(('flash', part, str(image)))


class FakeReadOnlySerial:
    def __init__(self, table, *, model=OPD2409_MODEL, project_id='24924', serial='OPD2409TEST', fdt_bytes=b''):
        self.table = table
        self.model = model
        self.project_id = project_id
        self.serial = serial
        self.fdt_bytes = fdt_bytes
        self.commands = []
        self.writes = []

    def close(self):
        pass

    def run(self, command, **kwargs):
        self.commands.append(command)
        if command == 'installer-device inspect':
            pid_token = f'oplusboot.prjname={self.project_id} ' if self.project_id is not None else ''
            return (
                f'MODEL={self.model}\n'
                f'CMDLINE={pid_token}oplusboot.serialno={self.serial} rdinit=/init erhai.installer=1\n'
                f'SECTOR=4096\nTABLE\n{render_sgdisk(self.table)}\n'
                'MOUNTS\nproc /proc proc rw 0 0\ntmpfs /run tmpfs rw 0 0\n'
            )
        if any(tok in command for tok in ('sgdisk --delete', 'sgdisk --new', 'blockdev --setrw')):
            self.writes.append(command)
        raise AssertionError(f'Unexpected serial command in test: {command}')

    def download(self, remote, local):
        if remote == '/sys/firmware/fdt' and self.fdt_bytes:
            Path(local).write_bytes(self.fdt_bytes)
            return
        raise AssertionError(f'Unexpected download: {remote}')


class TestOpd2409BoardRegistry(unittest.TestCase):
    def test_boards_discovered_with_disjoint_project_ids(self):
        boards = board_registry.list_boards()
        self.assertIn('erhai', boards)
        self.assertIn('opd2409', boards)
        self.assertEqual(boards['erhai'].project_ids, ('24926', '24976'))
        self.assertEqual(boards['opd2409'].project_ids, ('24924',))
        self.assertTrue(set(boards['erhai'].project_ids).isdisjoint(boards['opd2409'].project_ids))

    def test_project_id_lookup_and_board_files(self):
        self.assertEqual(board_registry.board_for_project_id('24924').board_id, 'opd2409')
        self.assertEqual(board_registry.board_for_project_id('24926').board_id, 'erhai')
        self.assertEqual(board_registry.board_for_project_id('24976').board_id, 'erhai')
        self.assertIsNone(board_registry.board_for_project_id('24999'))

        opd = board_registry.resolve_board('opd2409')
        self.assertEqual(opd.product_name, 'OPPO Pad 4 Pro')
        self.assertTrue(opd.board_toml.is_file())
        self.assertTrue(opd.gop_toml.is_file())
        self.assertTrue(opd.dts.is_file())
        self.assertEqual(opd.dts.name, 'opd2409.dts')

    def test_shared_hardware_sections_match_erhai_without_drift(self):
        erhai_raw = tomllib.loads((REPO / 'boards/erhai/board.toml').read_text(encoding='utf-8'))
        opd_raw = tomllib.loads((REPO / 'boards/opd2409/board.toml').read_text(encoding='utf-8'))
        shared_sections = (
            'payload', 'usb', 'display', 'tlmm', 'wifi', 'adsp', 'audio', 'power',
            'stylus', 'thermal', 'desktop', 'keyboard', 'input', 'rtc', 'reset', 'sleep',
            'video', 'sensors', 'camera', 'gpu', 'boot',
        )
        for sec in shared_sections:
            self.assertEqual(opd_raw[sec], erhai_raw[sec], f'Section [{sec}] drifted from erhai baseline')
        # Only product-name differs under [adt]
        erhai_adt = dict(erhai_raw['adt'])
        opd_adt = dict(opd_raw['adt'])
        self.assertEqual(opd_adt['product']['string']['product-name'], 'OPPO Pad 4 Pro')
        self.assertEqual(erhai_adt['product']['string']['product-name'], 'OnePlus Pad 2 Pro')

    def test_menu_title_reflects_bound_board(self):
        opd = board_registry.resolve_board('opd2409')
        erhai = board_registry.resolve_board('erhai')
        opd_toml = tomllib.loads(menu_config.generate_unixnu_toml(('macos', 'android'), board_config=opd.board_toml))
        erhai_toml = tomllib.loads(menu_config.generate_unixnu_toml(('macos', 'android'), board_config=erhai.board_toml))
        self.assertEqual(opd_toml['ui']['title'], 'OPPO Pad 4 Pro')
        self.assertEqual(erhai_toml['ui']['title'], 'OnePlus Pad 2 Pro')

    def test_ram_installer_scripts_have_lf_line_endings(self):
        for name in ('init', 'server', 'device'):
            data = (REPO / 'boot/installer' / name).read_bytes()
            self.assertNotIn(b'\r\n', data, f'boot/installer/{name} must use LF line endings for Linux initramfs')


class TestOpd2409PartitionGeometry(unittest.TestCase):
    def setUp(self):
        self.opd_cfg = layout_mod.installer_cfg('opd2409')
        self.erhai_cfg = layout_mod.installer_cfg('erhai')
        self.opd_stock = build_stock_table(self.opd_cfg)
        self.erhai_stock = build_stock_table(self.erhai_cfg)

    def test_opd2409_geometry_constants(self):
        self.assertEqual(self.opd_cfg['userdata_first_lba'], 3643624)
        super_part = self.opd_cfg['protected'][13]
        self.assertEqual(super_part['name'], 'super')
        self.assertEqual(super_part['number'], 14)
        self.assertEqual(super_part['first'], 369388)
        self.assertEqual(super_part['last'], 3643623)
        self.assertEqual(super_part['last'] + 1, self.opd_cfg['userdata_first_lba'])

    def test_all_four_layouts_and_custom_sizes_preserve_protected_prefix(self):
        self.assertEqual(layout_mod.validate(self.opd_stock, cfg=self.opd_cfg), 'stock')
        for name in layout_mod.LAYOUTS:
            planned = layout_mod.plan(self.opd_stock, name, 0, cfg=self.opd_cfg)
            # Protected partitions 1..14 must stay byte-for-byte identical.
            self.assertEqual(planned.parts[:14], self.opd_stock.parts[:14])
            self.assertEqual(planned.part('userdata').first, 3643624)
            # Result must pass validate() under opd2409 and produce valid sgdisk commands.
            expected_kind = 'linux-macos' if 'linux' in name else 'macos'
            self.assertEqual(layout_mod.validate(planned, cfg=self.opd_cfg), expected_kind)
            cmd = layout_mod.commands(self.opd_stock, planned, cfg=self.opd_cfg)
            self.assertIsNotNone(cmd)
            self.assertNotIn('--delete=14', cmd)
            self.assertIn('--delete=15', cmd)
            self.assertEqual(cmd[-1], '/dev/sda')
            # Disk capacity matches macos_bytes under opd2409 geometry.
            cap_mib = layout_mod.disk_capacity_mib(name, board='opd2409')
            self.assertGreater(cap_mib, 200 * 1024)

        # Custom Android size on android-macos (e.g., 128 GiB Android)
        custom = layout_mod.plan(self.opd_stock, 'android-macos', 0, android_gib=128, cfg=self.opd_cfg)
        self.assertEqual(custom.part('userdata').size, 128 * layout_mod.GIB)
        self.assertEqual(layout_mod.validate(custom, cfg=self.opd_cfg), 'macos')

    def test_cross_sku_geometry_is_strictly_refused(self):
        # OPD2413 stock table MUST be refused under OPD2409 config (super end 3617585 != 3643623)
        with self.assertRaisesRegex(ValueError, 'Protected partition 14 differs'):
            layout_mod.validate(self.erhai_stock, cfg=self.opd_cfg)

        # OPD2409 stock table MUST be refused under OPD2413 (erhai) config
        with self.assertRaisesRegex(ValueError, 'Protected partition 14 differs'):
            layout_mod.validate(self.opd_stock, cfg=self.erhai_cfg)

        # Shifting userdata start by even 1 LBA MUST be refused
        bad_userdata = replace(
            self.opd_stock,
            parts=self.opd_stock.parts[:14] + [replace(self.opd_stock.parts[14], first=3643625)],
        )
        with self.assertRaisesRegex(ValueError, 'userdata identity or start differs'):
            layout_mod.validate(bad_userdata, cfg=self.opd_cfg)

        # Changing any protected partition GUID type MUST be refused
        bad_type = replace(
            self.opd_stock,
            parts=[replace(self.opd_stock.parts[0], kind='00000000-0000-0000-0000-000000000000')]
            + self.opd_stock.parts[1:],
        )
        with self.assertRaisesRegex(ValueError, 'Protected partition 1 differs'):
            layout_mod.validate(bad_type, cfg=self.opd_cfg)

    def test_opd2409_macos_capacity_accounts_for_larger_super(self):
        # OPD2409 super is 26,038 4K sectors (~101.7 MiB) larger than OPD2413; macos capacity reflects alignment.
        opd_bytes = layout_mod.macos_bytes('android-macos', board='opd2409')
        erhai_bytes = layout_mod.macos_bytes('android-macos', board='erhai')
        self.assertLessEqual(opd_bytes, erhai_bytes)
        self.assertGreater(opd_bytes, 400 * layout_mod.GIB)


class TestOpd2409DeviceIdentityAndGuards(unittest.TestCase):
    def test_match_device_accepts_opd2409_and_erhai_variants(self):
        spec, pid = board_registry.match_device(
            OPD2409_MODEL,
            ['oplusboot.prjname=24924', 'oplusboot.serialno=OPD2409TEST'],
            expected_board_id='opd2409',
        )
        self.assertEqual((spec.board_id, pid), ('opd2409', '24924'))

        spec_auto, pid_auto = board_registry.match_device(
            'OPPO Pad 4 Pro',
            ['oplusboot.prjname=24924'],
            expected_board_id=None,
        )
        self.assertEqual((spec_auto.board_id, pid_auto), ('opd2409', '24924'))

        # Shared mainline Linux RAM installer DTB reports "OnePlus Pad 2 Pro" on erhai-family tablets;
        # Project ID 24924 still uniquely binds it to opd2409.
        spec_ram, pid_ram = board_registry.match_device(
            OPD2413_MODEL,
            ['oplusboot.prjname=24924'],
            expected_board_id='opd2409',
        )
        self.assertEqual((spec_ram.board_id, pid_ram), ('opd2409', '24924'))

        spec_erhai, pid_erhai = board_registry.match_device(
            OPD2413_MODEL,
            ['oplusboot.prjname=24926'],
            expected_board_id='erhai',
        )
        self.assertEqual((spec_erhai.board_id, pid_erhai), ('erhai', '24926'))

    def test_match_device_rejects_wrong_board_or_unknown_device(self):
        # Cross-board: OPD2413 tablet with opd2409 config
        with self.assertRaisesRegex(ValueError, 'Wrong board project ID'):
            board_registry.match_device(OPD2413_MODEL, ['oplusboot.prjname=24926'], expected_board_id='opd2409')

        # Cross-board: OPD2409 tablet with erhai config
        with self.assertRaisesRegex(ValueError, 'Wrong board project ID'):
            board_registry.match_device(OPD2409_MODEL, ['oplusboot.prjname=24924'], expected_board_id='erhai')

        # Unknown Project ID
        with self.assertRaisesRegex(ValueError, 'Wrong board project ID'):
            board_registry.match_device(OPD2409_MODEL, ['oplusboot.prjname=24999'], expected_board_id=None)

        # Missing Project ID
        with self.assertRaisesRegex(ValueError, 'Wrong board project ID'):
            board_registry.match_device(OPD2409_MODEL, ['oplusboot.serialno=OPD2409TEST'], expected_board_id='opd2409')

        # Wrong DT model even if Project ID matches 24924
        with self.assertRaisesRegex(ValueError, 'Wrong tablet model'):
            board_registry.match_device('Xiaomi Pad 8 Pro', ['oplusboot.prjname=24924'], expected_board_id='opd2409')

    def test_installer_readonly_inspect_autobinds_opd2409_and_rejects_mismatch(self):
        opd_cfg = layout_mod.installer_cfg('opd2409')
        opd_table = build_stock_table(opd_cfg)

        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp) / 'work'
            args = SimpleNamespace(
                action='inspect',
                serial='OPD2409TEST',
                board=None,
                bundle=None,
                layout='android-macos',
                work=work,
                erase_android=False,
                execute=False,
                installer_image=Path(tmp) / 'installer.img',
                fastboot='fastboot',
                port=None,
                memory_output=None,
            )
            serial = FakeReadOnlySerial(opd_table, model=OPD2409_MODEL, project_id='24924', serial='OPD2409TEST')
            fb = FakeFastboot()
            app = installer_main.Installer(args, fastboot=fb, serial=serial)
            app.wait_ram_session()
            self.assertEqual(app.board_spec.board_id, 'opd2409')
            self.assertEqual(app.detected_project_id, '24924')
            self.assertEqual(app.existing, 'stock')
            self.assertEqual(serial.writes, [])

            # Serial number mismatch MUST be rejected
            wrong_serial = FakeReadOnlySerial(opd_table, model=OPD2409_MODEL, project_id='24924', serial='OTHER999')
            app2 = installer_main.Installer(args, fastboot=fb, serial=wrong_serial)
            with self.assertRaisesRegex(ValueError, 'Serial port belongs to a different tablet'):
                app2.wait_ram_session()

            # Legacy bundle without 'board' field defaults to erhai and MUST refuse OPD2409
            bundle_dir = Path(tmp) / 'legacy-bundle'
            bundle_dir.mkdir()
            (bundle_dir / 'install.json').write_text(json.dumps({
                'format': 2, 'layout': 'android-macos', 'disk_bytes': 1, 'store_bytes': 1, 'files': {},
            }))
            legacy_args = replace_ns(args, action='install', bundle=bundle_dir, board=None)
            app_legacy = installer_main.Installer(legacy_args, fastboot=fb, serial=serial)
            with self.assertRaisesRegex(ValueError, 'Wrong board project ID'):
                app_legacy.wait_ram_session()

            # Conflicting --board and bundle board MUST be rejected before touching device
            opd_bundle = Path(tmp) / 'opd-bundle'
            opd_bundle.mkdir()
            (opd_bundle / 'install.json').write_text(json.dumps({
                'format': 2, 'board': 'opd2409', 'project_ids': ['24924'],
                'layout': 'android-macos', 'disk_bytes': 1, 'store_bytes': 1, 'files': {},
            }))
            conflict_args = replace_ns(args, action='install', bundle=opd_bundle, board='erhai')
            with self.assertRaisesRegex(ValueError, 'Board mismatch'):
                installer_main.Installer(conflict_args, fastboot=fb, serial=serial)

    def test_verify_boot_target_falls_back_to_v2_trial_on_coloros17_invalid_parameter(self):
        opd_cfg = layout_mod.installer_cfg('opd2409')
        opd_table = layout_mod.plan(build_stock_table(opd_cfg), 'android-macos', 0, cfg=opd_cfg)

        class ColorOS17Fastboot(FakeFastboot):
            def run(self, *args):
                self.calls.append(args)
                if args and args[0] == 'boot' and Path(args[1]).name == 'boot-target.img':
                    raise subprocess.CalledProcessError(
                        1, ['fastboot', 'boot', str(args[1])],
                        output="Booting FAILED (remote: 'Failed to load/authenticate boot image: Invalid Parameter')",
                    )
                return ''

        class TrialSerial(FakeReadOnlySerial):
            def run(self, command, **kwargs):
                self.commands.append(command)
                if command == 'installer-device check-default-boot':
                    return 'SDAM_B64=AAAAAAAAAAA=\n'
                if command in ('installer-device clear-boot-state', 'installer-device clear-sdam-guard'):
                    return ''
                return super().run(command, **kwargs)

            def reboot_bootloader(self):
                self.commands.append('reboot-bootloader')

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bundle = root / 'bundle'
            work = root / 'work'
            bundle.mkdir()
            work.mkdir()
            files = {}
            for role, name, content in (
                ('stage0', 'stage0.bin', b'STAGE0'),
                ('uefi_esp', 'uefi-esp.img', b'UEFI'),
                ('unixnu_toml', 'unixnu.toml', b'version = 1\n'),
            ):
                p = bundle / name
                p.write_bytes(content)
                files[role] = {'name': name, 'bytes': len(content), 'sha256': installer_main.digest(p)}
            (bundle / 'install.json').write_text(json.dumps({
                'format': 2, 'board': 'opd2409', 'project_ids': ['24924'],
                'layout': 'android-macos', 'disk_bytes': 1, 'store_bytes': 1, 'files': files,
            }))
            boot_target = work / 'boot-target.img'
            boot_target.write_bytes(b'HOOKED-V4-BOOT')
            args = SimpleNamespace(
                action='install', serial='OPD2409TEST', board='opd2409', bundle=bundle,
                layout='android-macos', work=work, erase_android=True, execute=False,
                installer_image=None, fastboot='fastboot', port=None, memory_output=None,
                keep_android_linux=False, next_boot=None, android_gib=None, linux_gib=None,
                backup=None, android_backup=None,
            )
            fb = ColorOS17Fastboot()
            ser = TrialSerial(opd_table)
            app = installer_main.Installer(args, fastboot=fb, serial=ser)
            app.state = {'keep_android_linux': False}
            app.reconnect = lambda: None
            app.install_files = lambda pairs, esp: None
            app.wait_after_trial_boot = lambda: None

            def fake_hook(**kwargs):
                self.assertTrue(kwargs.get('no_android'))
                Path(kwargs['output_path']).write_bytes(b'V2-TRIAL')
                return kwargs['output_path']

            with mock.patch.object(installer_main.runpy, 'run_path', return_value={'hook_boot_image': fake_hook}):
                sha = app.verify_boot_target(opd_table, boot_target)

            self.assertEqual(sha, installer_main.digest(boot_target))
            boot_calls = [c for c in fb.calls if c and c[0] == 'boot']
            self.assertEqual(len(boot_calls), 2)
            self.assertEqual(Path(boot_calls[0][1]).name, 'boot-target.img')
            self.assertEqual(Path(boot_calls[1][1]).name, 'boot-v2-trial.img')
            self.assertIn('installer-device check-default-boot', ser.commands)


def replace_ns(ns, **updates):
    data = vars(ns).copy()
    data.update(updates)
    return SimpleNamespace(**data)


if __name__ == '__main__':
    unittest.main()
