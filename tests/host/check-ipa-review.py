"""Small synthetic IPA fixtures for positive and negative packaging tests."""
import contextlib
import io
from pathlib import Path
import plistlib
import runpy
import unittest
import zipfile

check = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build/check-ipa.py'))
prefix = check['APP']
mach = bytes.fromhex('cffaedfe')


def fixture():
    files = {path: b'MZ' for path in check['REQUIRED']}
    files['Frameworks/StikJIT.framework/StikJIT'] = mach
    for name, suffix in [('Madeira', ''), ('MadeiraJITHelper', '.JITHelper'), ('MadeiraMemoryHost', '.MemoryHost')]:
        root = f'PlugIns/{name}.appex/' if suffix else ''
        files[root + name] = mach
        files[root + 'Info.plist'] = plistlib.dumps(dict(CFBundleIdentifier='com.willfaust.madeora'+suffix,
            CFBundleShortVersionString='0.2.209', CFBundleVersion='210', CFBundleExecutable=name))
    return files


def validate(files):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, 'w') as archive:
        for path, data in files.items():
            archive.writestr(prefix + path, data)
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        check['main'](stream)


class Packaging(unittest.TestCase):
    def test_valid(self):
        validate(fixture())

    def test_missing(self):
        for path in ['arm64ec-windows/dwrite.dll', 'arm64ec-windows/winedmo.dll',
                     'arm64ec-windows/mfplay-optin.dll', 'arm64ec-windows/dplay.dll',
                     'Frameworks/StikJIT.framework/StikJIT', 'Madeira',
                     'PlugIns/MadeiraJITHelper.appex/MadeiraJITHelper']:
            files = fixture()
            del files[path]
            with self.subTest(path=path), self.assertRaises((SystemExit, KeyError)):
                validate(files)

    def test_invalid_pe(self):
        files = fixture()
        files['arm64ec-windows/ntdll.dll'] = b'broken'
        with self.assertRaises(SystemExit):
            validate(files)

    def test_missing_extension(self):
        with self.assertRaises(SystemExit):
            validate({p: v for p, v in fixture().items() if 'MemoryHost' not in p})

    def test_metadata(self):
        for key, value in [('CFBundleVersion', '1'), ('CFBundleIdentifier', 'com.willfaust.madeora.Wrong')]:
            files = fixture()
            name = 'PlugIns/MadeiraMemoryHost.appex/Info.plist'
            files[name] = plistlib.dumps({**plistlib.loads(files[name]), key: value})
            with self.assertRaises(SystemExit):
                validate(files)


if __name__ == '__main__':
    unittest.main()
