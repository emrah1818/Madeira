#!/usr/bin/env python3
"""Select the versioned Wine PE farm from the pinned source, preserving owners."""
from pathlib import Path
import re
import os
import importlib.util
import json
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
DXMT = {'d3d9.dll', 'd3d9shim.dll', 'd3d9-emulated.dll', 'd3d10core.dll',
        'd3d11.dll', 'dxgi.dll', 'winemetal.dll', 'nvapi64.dll'}
# Built separately under their opt-in names by build-optin-dlls.sh.
OPTIN = {name + '-optin.dll' for name in (
    'avicap32', 'combase', 'dxdiagn', 'gamingtcui', 'mfplay', 'ntdsapi', 'xpsprint')}
CUSTOM = {'faultrep.dll', 'madeira_d3d12.dll', 'xtajit64.dll', 'xtajit.dll',
          'sdl3.dll', 'sdl3-notices.txt',
          'dockhost.exe', 'dock-notices.txt', 'wineios.drv', 'tftrace-x64.dll'}


def targets(arch, names=None, *, optional_skips=None):
    spec = json.loads((ROOT / 'tools/build/runtime-components.json').read_text())['windows']
    legacy = {Path(p).name for p in spec['prebuilt']
              if p.startswith(f'{arch}-windows/') and p.endswith('.dll')}
    full = names is None
    modules = {}
    for category in ('dlls', 'programs'):
        for makefile in (ROOT / 'wine' / category).glob('*/Makefile.in'):
            text = makefile.read_text()
            match = re.search(r'^MODULE\s*=\s*(\S+)', text, re.M)
            if match:
                archs = re.search(r'^ENABLE_ARCHS\s*=\s*(.*)$', text, re.M)
                modules[match[1].lower()] = (makefile.parent.name, category, match[1],
                                             archs[1].split() if archs else None)
    result = []
    farm = ROOT / f'app/Madeira/{arch}-windows'
    if names is None:
        names = {p.name for p in farm.iterdir() if p.is_file()} | legacy | {
            Path(p).name for p in spec['required'] if p.startswith(f'{arch}-windows/')}
    for dest in sorted(farm / name for name in names):
        name = dest.name.lower()
        dxmt = DXMT if arch == 'arm64ec' else {'d3d11.dll', 'dxgi.dll', 'winemetal.dll'}
        if arch == 'arm64ec' and full and name in OPTIN:
            continue
        if name in dxmt | CUSTOM or (arch == 'arm64ec' and name in {'d3d12.dll', 'd3d12core.dll'}):
            continue
        # farm files installed under another name than their Wine module's (build-modules.sh)
        source = {'d3d9-wined3d.dll': 'd3d9.dll', 'dbgcore-optin.dll': 'dbgcore.dll'}.get(name, name)
        if source not in modules:
            if dest.suffix.lower() in {'.exe', '.tlb'} or name.startswith('.'):
                continue  # versioned test programs and type libraries
            raise ValueError(f'No source owner for {dest.relative_to(ROOT)}')
        directory, category, module, archs = modules[source]
        # Only the explicitly hashed i386-only exceptions may stay in the base farm.
        if full and name in legacy:
            if archs != ['i386'] or not dest.is_file():
                raise ValueError(f'Review missing or obsolete legacy input: {name}')
            continue
        if archs and not any(a.startswith('$(') for a in archs) and arch not in archs:
            if optional_skips is None:
                raise ValueError(f'No {arch} target or approved prebuilt for {name}')
            print(f'Optional {name} not produced for {arch}', file=sys.stderr)
            optional_skips.add(dest.name)
            continue
        result.append((f'{category}/{directory}/{arch}-windows/{module}', dest.name, directory))
    if not result:
        raise ValueError(f'No Wine targets selected for {arch}')
    return result


def install(arch, selected, dest_dir=None):
    if not selected:
        return
    build = ROOT / ('wine/build-arm64ec' if arch == 'arm64ec' else 'wine/build-macos')
    dest_dir = dest_dir or ROOT / f'app/Madeira/{arch}-windows'
    dest_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run(['make', '-C', str(build), '-j' + os.environ.get('JOBS', '8'),
                    *(target for target, _, _ in selected)], check=True)
    strip = ROOT / f'toolchains/llvm-mingw-20260421-ucrt-macos-universal/bin/{arch}-w64-mingw32-strip'
    for target, name, _ in selected:
        dest = dest_dir / name
        shutil.copyfile(build / target, str(dest) + '.tmp')
        if dest.suffix != '.tlb':
            subprocess.run([str(strip), '--strip-debug', str(dest) + '.tmp'], check=True)
        Path(str(dest) + '.tmp').replace(dest)


def extra_targets():
    # Keep optional modules out of the default set. Never replace a base file.
    def names(filename):
        lines = (ROOT / 'build/wine-pe' / filename).read_text().splitlines()
        return {s for s in lines if s and not s.startswith('#')}
    extra = names('extra-modules.txt')
    if extra & names('arm64ec-base-184.txt'):
        raise ValueError('extra modules overlap the base inventory')
    skipped = set()
    selected = targets('arm64ec', extra, optional_skips=skipped)
    if {name for _, name, _ in selected} | skipped != extra:
        raise ValueError('incomplete Wine extra module source inventory')
    return selected


def close_imports():
    spec = importlib.util.spec_from_file_location('runtime', ROOT / 'tools/build/runtime-components.py')
    runtime = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(runtime)
    for arch in ['arm64ec', 'aarch64']:
        farm = ROOT / f'app/Madeira/{arch}-windows'
        for _ in range(16):
            files = {p.name.lower(): p.read_bytes() for p in farm.iterdir() if p.is_file()}
            missing = runtime.missing_imports(files)
            if not missing:
                break
            selected = targets(arch, missing)
            if len(selected) != len(missing):
                raise ValueError(f'{arch}: missing a DLL owned by DXMT/FEX/custom runtime: {missing}')
            print(f'{arch}: building imported modules: {sorted(missing)}', flush=True)
            if arch == 'arm64ec':
                subprocess.run([str(ROOT / 'build/wine-pe/build-modules.sh'),
                                *(directory for _, _, directory in selected)], check=True)
            else:
                install(arch, selected)
        else:
            raise ValueError(f'{arch}: import closure did not converge')


def main():
    if sys.argv[1:] == ['check-optin']:
        missing = [f for f in sorted(OPTIN)
                   if not (ROOT / 'app/Madeira/arm64ec-windows' / f).is_file()]
        if missing:
            raise ValueError(f'Missing 209 opt-in binaries: {missing}')
        return
    if sys.argv[1:] == ['closure']:
        close_imports()
        return
    arch, action = sys.argv[1:]
    if arch == 'arm64ec' and action in ('extras', 'check-extras'):
        selected = extra_targets()
        if action == 'extras':
            # An optional module configure turned off on this host (kerberos without
            # GSSAPI/krb5) has no rules in the build tree: it is simply not produced,
            # as extra-modules.txt allows.
            makefile = ROOT / 'wine/build-arm64ec/Makefile'
            rules = makefile.read_text() if makefile.exists() else ''
            built = []
            for item in selected:
                directory = item[0].rsplit('/', 2)[0]
                if rules and not re.search(rf'^{re.escape(directory)}/', rules, re.M):
                    print(f'targets: {item[1]} is turned off by configure here; not produced', file=sys.stderr)
                    continue
                built.append(item)
            selected = built
            install(arch, selected, ROOT / 'app/Madeira/arm64ec-windows/extra-modules/arm64ec-windows')
        print(f'{len(selected)} extra Wine targets')
        return
    selected = targets(arch)
    if arch == 'arm64ec':
        programs = [item for item in selected if item[0].startswith('programs/')]
        if action == 'programs':
            install(arch, programs)
            return
        selected = [item for item in selected if item not in programs]
    if action == 'list':
        print('\n'.join(directory if name != 'd3d9-wined3d.dll' else 'd3d9-wined3d'
                        for _, name, directory in selected))
    else:
        install(arch, selected)


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode)
