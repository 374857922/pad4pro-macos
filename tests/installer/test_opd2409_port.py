#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""OPPO Pad 4 Pro（OPD2409）针对上游 v0.14.0 架构与独立兼容入口的离线回归测试。"""
import base64
import gzip
import hashlib
import importlib.machinery
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
import types
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'tools/installer'))

import layout  # noqa: E402
import main as installer_main  # noqa: E402
import transport as installer_transport  # noqa: E402


def load_install_opd2409():
    """以独立模块方式加载无扩展名脚本 `tools/install-opd2409`。"""
    path = REPO / 'tools/install-opd2409'
    loader = importlib.machinery.SourceFileLoader('install_opd2409', str(path))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


def make_stock_table(model_name, disk_sectors=None):
    """按上游 `boards/erhai/board.toml` 的 `[[variants]]` 构造原厂 15 分区 GPT 表。"""
    variant = layout.VARIANTS[model_name]
    sectors = disk_sectors or layout.CFG['disk_sectors']
    last_usable = sectors - 6
    parts = [
        layout.Partition(
            p['number'],
            p['first'],
            p['last'],
            p['name'],
            p['type'].upper(),
            f'00000000-0000-4000-8000-{p["number"]:012X}',
        )
        for p in layout.protected(model_name)
    ]
    parts.append(
        layout.Partition(
            15,
            variant['super_last_lba'] + 1,
            last_usable,
            'userdata',
            layout.ANDROID,
            '00000000-0000-4000-8000-00000000000F',
        )
    )
    return layout.Table(sectors, last_usable, '11111111-2222-4333-8444-555555555555', parts)


class Opd2409UpstreamVariantTests(unittest.TestCase):
    """校验上游 v0.14.0 `boards/erhai/board.toml` 中 OPD2409 变体的几何与隔离约束。"""

    def test_opd2409_variant_definition(self):
        board = tomllib.loads((REPO / 'boards/erhai/board.toml').read_text(encoding='utf-8'))
        variants = {v['name']: v for v in board['variants']}
        self.assertIn('opd2409', variants)
        opd = variants['opd2409']
        self.assertEqual(opd['product'], 'OPPO Pad 4 Pro')
        # Some OPD2413 units share this GPT layout. Keep the accepted IDs exact.
        self.assertCountEqual(opd['project_ids'], ['24924', '24926', '24976'])
        self.assertEqual(opd['super_last_lba'], 3643623)

    def test_gpt_identification_and_512gb_layout_sizes(self):
        table = make_stock_table('opd2409')
        self.assertEqual(layout.validate(table), 'stock')
        self.assertEqual(layout.identify(table)['name'], 'opd2409')

        # 校验 512 GB android-macos 精确系统盘容量（与实机审计一致：453474 MiB）
        planned = layout.plan(table, 'android-macos', 0)
        self.assertEqual(layout.disk_capacity_mib('android-macos', model='opd2409'), 453474)
        self.assertEqual(planned.part('userdata').first, 3643624)
        self.assertEqual(planned.part('super').last, 3643623)

        # 校验含 Ubuntu 布局系统盘容量（226225 MiB）
        planned_linux = layout.plan(table, 'android-linux-macos', 0)
        self.assertEqual(layout.disk_capacity_mib('android-linux-macos', model='opd2409'), 226225)
        self.assertEqual(planned_linux.part('userdata').first, 3643624)

    def test_cross_model_separation_between_opd2413_and_opd2409(self):
        t_2413 = make_stock_table('opd2413')
        t_2409 = make_stock_table('opd2409')
        self.assertEqual(layout.identify(t_2413)['name'], 'opd2413')
        self.assertEqual(layout.identify(t_2409)['name'], 'opd2409')
        # 两款机型的系统盘精确容量不同（差 104 MiB），混刷必被拦截
        self.assertNotEqual(
            layout.disk_capacity_mib('android-macos', model='opd2413'),
            layout.disk_capacity_mib('android-macos', model='opd2409'),
        )

    def test_gitattributes_enforces_lf_line_endings(self):
        attrs = (REPO / '.gitattributes').read_text(encoding='utf-8')
        self.assertIn('* text=auto eol=lf', attrs)


class InstallOpd2409WrapperTests(unittest.TestCase):
    """校验 `tools/install-opd2409` 的 ColorOS 17 v2 回退、分片下载与零预构建指纹影响。"""

    def setUp(self):
        self.wrapper = load_install_opd2409()

    def test_wrapper_not_in_installer_build_sources(self):
        """确保 `tools/install-opd2409` 不在 `installer-build` 哈希范围内，避免破坏 `--prebuilt auto`。"""
        text = (REPO / 'tools/installer-build').read_text(encoding='utf-8')
        self.assertNotIn('install-opd2409', text)
        self.assertTrue((REPO / 'tools/install-opd2409').is_file())

    def test_coloros17_v2_trial_fallback_on_invalid_parameter(self):
        """验证在 android-macos 布局下遇到 Invalid Parameter 时自动构建并启动 v2 试跑镜像。"""
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            boot_target = work / 'boot-target.img'
            boot_target.write_bytes(b'v4-boot-image')
            calls = []

            class FakeFastboot:
                def run(self, *args, **kwargs):
                    calls.append(args)
                    if args == ('boot', boot_target):
                        raise subprocess.CalledProcessError(
                            1,
                            ['fastboot', 'boot', str(boot_target)],
                            output='',
                            stderr='FAILED (remote: Invalid Parameter)',
                        )
                    return ''

            fake_installer = types.SimpleNamespace(
                fb=FakeFastboot(),
                work=work,
                args=types.SimpleNamespace(layout=None),  # 模拟 `update` 子命令无 args.layout
                manifest={'layout': 'android-macos'},
                board_toml=REPO / 'boards/erhai/board.toml',
                gop_toml=REPO / 'boards/erhai/gop.toml',
                file=lambda role: work / f'{role}.bin',
            )

            hook_calls = []

            def fake_hook_boot_image(**kwargs):
                hook_calls.append(kwargs)
                Path(kwargs['output_path']).write_bytes(b'v2-trial-image')

            with mock.patch.object(
                self.wrapper.runpy,
                'run_path',
                return_value={'hook_boot_image': fake_hook_boot_image},
            ):
                with self.wrapper._coloros17_v2_trial_fallback(fake_installer, boot_target):
                    fake_installer.fb.run('boot', boot_target)

            self.assertEqual(len(hook_calls), 1)
            self.assertTrue(hook_calls[0]['no_android'])
            self.assertEqual(hook_calls[0]['output_path'], work / 'boot-v2-trial.img')
            self.assertEqual(calls, [('boot', boot_target), ('boot', work / 'boot-v2-trial.img')])

    def test_coloros17_fallback_does_not_swallow_unrelated_errors(self):
        """非 Invalid Parameter 或非 android 布局的错误必须原样抛出。"""
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            boot_target = work / 'boot-target.img'

            class FakeFastboot:
                def run(self, *args, **kwargs):
                    raise subprocess.CalledProcessError(
                        1, ['fastboot', 'boot'], output='', stderr='FAILED (remote: Load Error)'
                    )

            fake_installer = types.SimpleNamespace(
                fb=FakeFastboot(),
                work=work,
                args=types.SimpleNamespace(layout='android-macos'),
                manifest={'layout': 'android-macos'},
            )
            with self.assertRaises(subprocess.CalledProcessError):
                with self.wrapper._coloros17_v2_trial_fallback(fake_installer, boot_target):
                    fake_installer.fb.run('boot', boot_target)

    def test_chunked_serial_download_with_retry_and_integrity_check(self):
        """验证 512 KiB 分片下载在单片校验失败时自动重试并精确还原原始数据。"""
        raw_payload = (b'OPD2409-BOOT-A-TEST-' * 60000)  # ~1.2 MiB 原始数据
        gz_payload = gzip.compress(raw_payload)
        gz_sha = hashlib.sha256(gz_payload).hexdigest()
        piece = self.wrapper.DOWNLOAD_CHUNK_BYTES

        corrupted_once = {'done': False}

        class FakeSerial:
            def run(self, cmd, timeout=None, label=None, quiet=False):
                if 'stat -c %s' in cmd:
                    return f'{len(gz_payload)}\n{gz_sha}  /run/.erhai-dl.gz'
                if 'dd if="$f"' in cmd:
                    # 解析 skip=<block>
                    idx = int(cmd.split('skip=')[1].split()[0])
                    chunk = gz_payload[idx * piece:(idx + 1) * piece]
                    chunk_sha = hashlib.sha256(chunk).hexdigest()
                    if idx == 0 and not corrupted_once['done']:
                        corrupted_once['done'] = True
                        # 首次故意返回损坏载荷以触发重试
                        return f'{chunk_sha}  /run/.erhai-dl.gz.p\n' + base64.b64encode(b'bad').decode()
                    return f'{chunk_sha}  /run/.erhai-dl.gz.p\n' + base64.b64encode(chunk).decode()
                return ''

        with tempfile.TemporaryDirectory() as tmp:
            dst = Path(tmp) / 'boot_a.img'
            self.wrapper.chunked_serial_download(FakeSerial(), '/dev/disk/by-partlabel/boot_a', dst)
            self.assertTrue(corrupted_once['done'])
            self.assertEqual(dst.read_bytes(), raw_payload)

    def test_install_patches_is_idempotent(self):
        self.wrapper.install_patches()
        self.wrapper.install_patches()
        self.assertTrue(getattr(installer_transport.Serial.download, '_opd2409_patched', False))
        self.assertTrue(getattr(installer_main.Installer.verify_boot_target, '_opd2409_patched', False))
        self.assertTrue(getattr(installer_main.Installer.update_boot, '_opd2409_patched', False))


if __name__ == '__main__':
    unittest.main()
