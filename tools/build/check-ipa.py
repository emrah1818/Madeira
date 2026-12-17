#!/usr/bin/env python3
"""Check a built Madeira.ipa before it is uploaded: bundle IDs, versions and the
runtime files this fork depends on. Reads the archive only; changes nothing.

    python3 tools/build/check-ipa.py dist/Madeira.ipa
"""
from pathlib import PurePosixPath
import plistlib
import sys
import zipfile

BUNDLE_ID = 'com.willfaust.madeora'   # never change it: games and saves would be lost
APP = 'Payload/Madeira.app/'
# Wine DLLs the Wine 12 fixes touch, the i386-only modules kept from the committed
# farm (build/windows-runtime/targets.py), and the other files this fork relies on.
REQUIRED = [
    'arm64ec-windows/ntdll.dll', 'arm64ec-windows/kernelbase.dll',
    'arm64ec-windows/xtajit64.dll', 'arm64ec-windows/wineios.drv',
    'arm64ec-windows/d3d11.dll', 'arm64ec-windows/dxgi.dll', 'arm64ec-windows/winemetal.dll',
    'arm64ec-windows/mf.dll', 'arm64ec-windows/mfreadwrite.dll', 'arm64ec-windows/rtworkq.dll',
    'arm64ec-windows/winegstreamer.dll', 'arm64ec-windows/winhttp.dll',
    'arm64ec-windows/crtdll.dll', 'arm64ec-windows/d3d8.dll', 'arm64ec-windows/dplayx.dll',
    'arm64ec-windows/msvcr71.dll', 'arm64ec-windows/olepro32.dll',
    'aarch64-windows/wineios.drv',
]


def fail(message):
    print(f'check-ipa: FAIL {message}', file=sys.stderr)
    sys.exit(1)


def main(path):
    with zipfile.ZipFile(path) as ipa:
        names = set(ipa.namelist())
        lower = {n.lower(): n for n in names}
        info = plistlib.loads(ipa.read(APP + 'Info.plist'))
        app_id = info.get('CFBundleIdentifier')
        version = info.get('CFBundleShortVersionString')
        build = info.get('CFBundleVersion')
        if app_id != BUNDLE_ID:
            fail(f'app bundle ID is {app_id!r}, expected {BUNDLE_ID!r}')
        if not version or not build:
            fail(f'missing version ({version!r}) or build number ({build!r})')
        print(f'check-ipa: {app_id} version {version} build {build}')

        plugins = sorted({PurePosixPath(n).parts[3] for n in names
                          if n.startswith(APP + 'PlugIns/') and n.count('/') >= 4})
        for plugin in plugins:
            p = plistlib.loads(ipa.read(f'{APP}PlugIns/{plugin}/Info.plist'))
            pid = p.get('CFBundleIdentifier', '')
            if not pid.startswith(BUNDLE_ID + '.'):
                fail(f'{plugin} has bundle ID {pid!r}, not under {BUNDLE_ID}')
            if p.get('CFBundleShortVersionString') != version or p.get('CFBundleVersion') != build:
                fail(f'{plugin} version {p.get("CFBundleShortVersionString")!r}/{p.get("CFBundleVersion")!r} '
                     f'differs from the app ({version!r}/{build!r})')
            print(f'check-ipa: extension {pid}')
        if not any(p.startswith('MadeiraJITHelper') for p in plugins):
            fail('the JIT helper extension (WireGuard loopback hand-off) is missing')

        missing = [f for f in REQUIRED if (APP + f).lower() not in lower]
        empty = [f for f in REQUIRED if f not in missing and ipa.getinfo(lower[(APP + f).lower()]).file_size == 0]
        if missing or empty:
            fail(f'missing runtime files {missing}, empty {empty}')
        print(f'check-ipa: {len(REQUIRED)} runtime files present')
    print('check-ipa: OK')


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'dist/Madeira.ipa')
