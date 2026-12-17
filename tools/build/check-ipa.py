#!/usr/bin/env python3
"""Check a built Madeira.ipa before it is uploaded: bundle IDs, versions and the
runtime files this fork depends on. Reads the archive only; changes nothing.

    python3 tools/build/check-ipa.py dist/Madeira.ipa
"""
from pathlib import Path, PurePosixPath
import json
import runpy
import re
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


HERE = Path(__file__).resolve().parent
WINDOWS = json.loads((HERE / 'runtime-components.json').read_text())['windows']
OPTIN = runpy.run_path(str(HERE.parents[1] / 'build/windows-runtime/targets.py'))['OPTIN']
REQUIRED = sorted(set(REQUIRED) | {f'arm64ec-windows/{name}' for name in OPTIN}
                  | {p for p in WINDOWS['required'] + WINDOWS['prebuilt']
                     if p.startswith('arm64ec-windows/') and p.endswith('.dll')}
                  | {'arm64ec-windows/dwrite.dll', 'arm64ec-windows/ucrtbase.dll',
                     'arm64ec-windows/kernel32.dll', 'arm64ec-windows/d3d9.dll'})
HELPERS = {'MadeiraJITHelper.appex': '.JITHelper', 'MadeiraMemoryHost.appex': '.MemoryHost'}


def native(ipa, name):
    with ipa.open(APP + name) as f:
        if f.read(4) not in (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'):
            fail(f'invalid Mach-O header in {name}')


def fail(message):
    print(f'check-ipa: FAIL {message}', file=sys.stderr)
    sys.exit(1)


def main(path):
    with zipfile.ZipFile(path) as ipa:
        files = ipa.namelist()
        names = set(files)
        if len(files) != len(names):
            fail('duplicate ZIP entries')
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

        project = (HERE.parents[1] / 'app/Madeira.xcodeproj/project.pbxproj').read_text()
        for setting, actual in [('MARKETING_VERSION', version), ('CURRENT_PROJECT_VERSION', build)]:
            expected = set(re.findall(rf'^\s*{setting} = ([0-9.]+);', project, re.M))
            if expected != {actual}:
                fail(f'{setting} mismatch, expected {sorted(expected)}')
        if info.get('CFBundleExecutable') != 'Madeira':
            fail('unexpected app executable')
        native(ipa, 'Madeira')
        native(ipa, 'Frameworks/StikJIT.framework/StikJIT')
        plugins = sorted({PurePosixPath(n).parts[3] for n in names
                          if n.startswith(APP + 'PlugIns/') and len(PurePosixPath(n).parts) >= 4
                          and PurePosixPath(n).parts[3].endswith('.appex')})
        if set(HELPERS) - set(plugins):
            fail(f'missing extensions: {sorted(set(HELPERS) - set(plugins))}')
        for plugin in plugins:
            p = plistlib.loads(ipa.read(f'{APP}PlugIns/{plugin}/Info.plist'))
            pid = p.get('CFBundleIdentifier', '')
            if plugin in HELPERS and pid != BUNDLE_ID + HELPERS[plugin]:
                fail(f'wrong identifier for {plugin}')
            executable = p.get('CFBundleExecutable', '')
            if not executable or '/' in executable or executable in ('.', '..'):
                fail(f'invalid executable for {plugin}')
            native(ipa, f'PlugIns/{plugin}/{executable}')
            if not pid.startswith(BUNDLE_ID + '.'):
                fail(f'{plugin} has bundle ID {pid!r}, not under {BUNDLE_ID}')
            if p.get('CFBundleShortVersionString') != version or p.get('CFBundleVersion') != build:
                fail(f'{plugin} version {p.get("CFBundleShortVersionString")!r}/{p.get("CFBundleVersion")!r} '
                     f'differs from the app ({version!r}/{build!r})')
            print(f'check-ipa: extension {pid}')
        for name in REQUIRED:
            key = (APP + name).lower()
            if key not in lower:
                fail(f'missing runtime file {name}')
            with ipa.open(lower[key]) as f:
                if f.read(2) != b'MZ':
                    fail(f'invalid PE header for {name}')
        print(f'check-ipa: {len(REQUIRED)} runtime files present')
    print('check-ipa: OK')


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'dist/Madeira.ipa')
