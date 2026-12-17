#!/usr/bin/env bash
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
lib=libs/winecrt0/arm64ec-windows/libwinecrt0.a
mkdir -p "$work/$(dirname "$lib")" "$work/dlls" "$work/tools"
for obj in arm64ec startup; do
    echo "int $obj(void) {return 1;}" | cc -x c -c -o "$work/$obj.o" -
done
mkdir -p "$work/hybrid"
echo "" | cc -x c -c -o "$work/hybrid/arm64ec.o" -
# Like Wine: the ARM64EC archive also holds the hybrid aarch64 copy of arm64ec.o.
ar qc "$work/$lib" "$work/arm64ec.o" "$work/startup.o" "$work/hybrid/arm64ec.o"
ar s "$work/$lib"
cp "$work/$lib" "$work/original"
for i in 1 2; do
    bash build/windows-runtime/dxmt-crt.sh "$work" ar
    cmp "$work/$lib" "$work/original"
    test "$(ar t "$work/dxmt-crt/$lib")" = startup.o
    test -d "$work/dxmt-crt/tools"
done
ar d "$work/$lib" arm64ec.o
ar d "$work/$lib" arm64ec.o
if bash build/windows-runtime/dxmt-crt.sh "$work" ar 2>/dev/null; then exit 1; fi
