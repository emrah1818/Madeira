#!/usr/bin/env python3
"""Check direct PE imports (normal and delayed) against the rebuilt farm.

A forwarder counts as an export. API-set redirection, dynamic lookups and
calling conventions still need the loader and a device test.
"""
import json
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[2]
PE = runpy.run_path(str(ROOT / 'tools/check-wine-media-dlls.py'))['PE']


def imports(image, delayed):
    rva, size = image.directories[13 if delayed else 1]
    if not rva:
        return
    width = 32 if delayed else 20
    for i in range(size // width):
        entry = image.offset(rva + i * width, width)
        if delayed:
            attrs, name, _, iat, table = image.unpack('<5I', entry)
            if name and not attrs & 1:
                raise ValueError('unsupported non-RVA delay descriptor')
        else:
            table, _, _, name, iat = image.unpack('<5I', entry)
        if not name:
            return
        provider = image.name(name).lower()
        thunk = table or iat
        while True:
            value, = image.unpack('<Q', image.offset(thunk, 8))
            if not value:
                break
            yield provider, value & 0xffff if value >> 63 else image.name(value + 2)
            thunk += 8
    raise ValueError('unterminated import table')


def exports(image):
    rva, size = image.directories[0]
    if not rva or size < 40:
        raise ValueError('provider lacks exports')
    base, count, named, funcs, names, ords = image.unpack('<6I', image.offset(rva + 16, 24))
    symbols = {base + i for i in range(count)
               if image.unpack('<I', image.offset(funcs + 4*i, 4))[0]}
    for i in range(named):
        index, = image.unpack('<H', image.offset(ords + 2*i, 2))
        if base + index in symbols:
            symbols.add(image.name(image.unpack('<I', image.offset(names + 4*i, 4))[0]))
    return symbols


def check():
    spec = json.loads((ROOT / 'tools/build/runtime-components.json').read_text())
    folder = ROOT / 'app/Madeira/arm64ec-windows'
    providers, unresolved, checked, redirected = {}, [], 0, 0
    for path in spec['windows']['prebuilt']:
        if not path.endswith('.dll'):
            continue
        dll = PE(ROOT / 'app/Madeira' / path)
        for delayed in (False, True):
            for provider, symbol in imports(dll, delayed):
                if provider.startswith(('api-ms-', 'ext-ms-')) and not (folder / provider).exists():
                    redirected += 1
                    continue
                if provider not in providers:
                    providers[provider] = exports(PE(folder / provider))
                if symbol not in providers[provider]:
                    unresolved.append(f'{path}: {provider}!{symbol}')
                checked += 1
    print(f'Legacy imports: {checked} checked, {redirected} API-set lookups deferred; '
          f'providers: {sorted(providers)}')
    if unresolved or not checked:
        raise SystemExit('Legacy import check failed: ' + ', '.join(unresolved))


if __name__ == '__main__':
    check()
