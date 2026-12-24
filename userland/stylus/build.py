#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build, sign and stage the application that turns the pen on over Bluetooth."""
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from project_identity import bundle as stamp_bundle

IDENTIFIER = 'org.erhai.pen'
# Shown by the system's Bluetooth prompt.
PURPOSE = {'en': 'Your pen starts writing on the screen once this app has connected to it over Bluetooth.',
           'zh-Hans': '通过蓝牙连接手写笔后，它才能在屏幕上书写。'}


def requirement():
    """The compiled requirement `identifier "org.erhai.pen"`. An ad-hoc signature is otherwise identified by its hash, which changes
    with every release, and the system would ask for Bluetooth again (magic, kind and opcode: libsecurity_codesigning requirement.h)."""
    name = IDENTIFIER.encode()
    body = struct.pack('>III', 1, 2, len(name)) + name + bytes(-len(name) % 4)
    return struct.pack('>II', 0xfade0c00, 8 + len(body)) + body


def build(work):
    source = Path(__file__).resolve().parent
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    root = work / 'install'
    app = root / 'Applications/ErhaiPen.app'
    shutil.rmtree(app, ignore_errors=True)
    binary = app / 'Contents/MacOS/ErhaiPen'
    binary.parent.mkdir(parents=True)
    obj = work / 'ErhaiPen.o'
    subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk, '-Wall', '-Wextra', '-Werror', '-O2',
                    '-fobjc-arc', '-fblocks', '-c', source / 'ErhaiPen.m', '-o', obj], check=True)
    subprocess.run([ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1', '-syslibroot', sdk, '-o', binary, obj,
                    *(v for f in ('AppKit', 'CoreBluetooth', 'CoreFoundation', 'CoreGraphics', 'Foundation', 'IOKit')
                      for v in ('-framework', f)), '-lobjc', '-lSystem'], check=True)
    binary.chmod(0o755)
    info = dict(CFBundleDevelopmentRegion='en', CFBundleDisplayName='Erhai Pen', CFBundleExecutable='ErhaiPen',
                CFBundleIdentifier=IDENTIFIER, CFBundleName='Erhai Pen', CFBundlePackageType='APPL', LSMinimumSystemVersion='14.0',
                LSUIElement=True, NSBluetoothAlwaysUsageDescription=PURPOSE['en'])
    stamp_bundle(info, {'copyright': ''})
    (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(info))
    for language, text in PURPOSE.items():
        strings = app / f'Contents/Resources/{language}.lproj/InfoPlist.strings'
        strings.parent.mkdir(parents=True)
        strings.write_bytes(plistlib.dumps({'NSBluetoothAlwaysUsageDescription': text}))
    rule = work / 'ErhaiPen.requirement'
    rule.write_bytes(requirement())
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', '--code-requirements-file', rule, app], check=True)
    launch = root / 'Library/LaunchAgents/org.erhai.pen.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / launch.name, launch)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
