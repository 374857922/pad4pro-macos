#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-compile, bundle and ad-hoc sign ErhaiStatus.app (arm64) into WORK/install/Applications.

The app's name, identifier, author and repository are defined here only; the app reads them from its Info.plist.
"""
import argparse
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess

SOURCE = Path(__file__).resolve().parent
NAME = 'ErhaiStatus'
IDENTIFIER = 'org.erhai.status'
AUTHOR = 'yzddmr6'
REPOSITORY = 'yzddmr6/ErhaiStatus'
MIN_MACOS = '14.0'
SOURCES = ('Registry', 'Prefs', 'Profile', 'SystemMetrics', 'Controls', 'BootSwitch', 'UpdateChecker', 'MenuBarRenderer',
           'StatusPopoverView', 'main')
FRAMEWORKS = ('AppKit', 'Foundation', 'CoreFoundation', 'CoreGraphics', 'QuartzCore', 'CoreServices',
              'ApplicationServices', 'IOKit', 'ServiceManagement', 'SystemConfiguration')


def revision():
    """The last commit that changed this directory, and its version when a vX.Y.Z tag points at it."""
    def git(*args):
        result = subprocess.run(['git', '-C', str(SOURCE), *args], capture_output=True, text=True)
        return result.stdout.strip() if result.returncode == 0 else ''
    commit = git('log', '-1', '--format=%h', '--abbrev=7', '--', '.')
    tags = git('tag', '--points-at', commit, '--list', 'v*').split() if commit else []
    version = next((t[1:] for t in tags if re.fullmatch(r'v\d+\.\d+\.\d+', t)), '')
    return version, commit


def info_plist(version, commit):
    info = {
        'CFBundleIdentifier': IDENTIFIER,
        'CFBundleExecutable': NAME,
        'CFBundleName': NAME,
        'CFBundlePackageType': 'APPL',
        'CFBundleIconFile': 'AppIcon',
        'CFBundleDevelopmentRegion': 'en',
        'CFBundleLocalizations': ['en', 'zh-Hans'],
        'LSMinimumSystemVersion': MIN_MACOS,
        'LSUIElement': True,
        'NSHighResolutionCapable': True,
        'NSHumanReadableCopyright': f'Copyright © 2026 {AUTHOR} · github.com/{REPOSITORY}',
        'ErhaiStatusAuthor': AUTHOR,
        'ErhaiStatusRepository': REPOSITORY,
        'NSAppleEventsUsageDescription': 'Restart the computer through loginwindow into the operating system you chose.',
    }
    # A release has a version; a development build has only the commit.
    if version:
        info['CFBundleShortVersionString'] = info['CFBundleVersion'] = version
    if commit:
        info['ErhaiStatusCommit'] = commit
    return info


def build(work, entitlements=None):
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    # A builder without this checkout's git (a container) passes what revision() gives on the host.
    if 'ERHAI_STATUS_COMMIT' in os.environ:
        version, commit = os.environ.get('ERHAI_STATUS_VERSION', ''), os.environ['ERHAI_STATUS_COMMIT']
    else:
        version, commit = revision()
    flags = ['-target', f'arm64-apple-macos{MIN_MACOS}', '-isysroot', sdk,
             '-Wall', '-Wextra', '-Werror', '-O2', '-fobjc-arc', '-fblocks',
             '-I', str(SOURCE)]
    objects = []
    for name in SOURCES:
        obj = work / f'menubar-{name}.o'
        subprocess.run([cc, *flags, '-c', str(SOURCE / f'{name}.m'), '-o', str(obj)], check=True)
        objects.append(str(obj))

    contents = work / f'install/Applications/{NAME}.app/Contents'
    macos = contents / 'MacOS'
    resources = contents / 'Resources'
    macos.mkdir(parents=True, exist_ok=True)
    resources.mkdir(parents=True, exist_ok=True)
    binary = macos / NAME
    (contents / 'Info.plist').write_bytes(plistlib.dumps(info_plist(version, commit)))

    shutil.copyfile(SOURCE / 'AppIcon.icns', resources / 'AppIcon.icns')
    (resources / 'AppIcon.icns').chmod(0o644)
    for lang in ('en', 'zh-Hans'):
        lproj = resources / f'{lang}.lproj'
        lproj.mkdir(parents=True, exist_ok=True)
        dst = lproj / 'Localizable.strings'
        shutil.copyfile(SOURCE / f'{lang}.lproj/Localizable.strings', dst)
        dst.chmod(0o644)

    subprocess.run([
        ld, '-arch', 'arm64', '-platform_version', 'macos', MIN_MACOS, '26.1',
        '-syslibroot', sdk, '-o', str(binary), *objects,
        *(v for f in FRAMEWORKS for v in ('-framework', f)), '-lobjc', '-lSystem',
    ], check=True)
    sign = [signer, 'sign', '--config-file', '/dev/null', '--binary-identifier', IDENTIFIER]
    if entitlements:
        sign += ['--entitlements-xml-file', str(entitlements)]
    subprocess.run([*sign, str(binary)], check=True)
    binary.chmod(0o755)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('work', type=Path)
    parser.add_argument('--entitlements', type=Path, help='entitlements plist to sign the app with')
    args = parser.parse_args()
    build(args.work, args.entitlements)
