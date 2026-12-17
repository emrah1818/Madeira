#!/usr/bin/env bash
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
lib=libs/winecrt0/arm64ec-windows/libwinecrt0.a
dir=$(dirname "$lib")
mkdir -p "$work/$dir" "$work/dlls" "$work/tools"
for obj in arm64ec startup; do
    echo "int $obj(void) {return 1;}" | cc -x c -c -o "$work/$dir/$obj.o" -
done
check() {  # $1: ar tool, $2: expected member list after the helper is removed
    cp "$work/$lib" "$work/original"
    for i in 1 2; do
        bash build/windows-runtime/dxmt-crt.sh "$work" "$1"
        cmp "$work/$lib" "$work/original"
        test "$("$1" t "$work/dxmt-crt/$lib")" = "$2"
        test -d "$work/dxmt-crt/tools"
    done
}
for tool in ar llvm-ar; do
    command -v "$tool" >/dev/null || continue
    # Short member names (plain ar).
    rm -f "$work/$lib"
    (cd "$work/$dir" && "$tool" qc libwinecrt0.a arm64ec.o startup.o && "$tool" s libwinecrt0.a)
    check "$tool" startup.o
    # Full build paths, as winebuild --staticlib writes them.
    rm -f "$work/$lib"
    python3 - "$work" "$dir" arm64ec.o startup.o <<'PY'
# Write the archive like winebuild --staticlib: GNU format, build paths in "//".
import sys, pathlib
root, d, *objs = sys.argv[1:]
names = [f"{d}/{o}" for o in objs]
table = "".join(n + "/\n" for n in names).encode()
def head(name, size): return f"{name:<16}{0:<12}{0:<6}{0:<6}{644:<8}{size:<10}`\n".encode()
out = b"!<arch>\n" + head("//", len(table)) + table + (b"\n" if len(table) % 2 else b"")
off = 0
for n in names:
    data = pathlib.Path(root, n).read_bytes()
    out += head(f"/{off}", len(data)) + data + (b"\n" if len(data) % 2 else b"")
    off += len(n) + 2
pathlib.Path(root, d, "libwinecrt0.a").write_bytes(out)
PY
    "$tool" t "$work/$lib" | grep -qx "$dir/arm64ec.o"
    check "$tool" "$dir/startup.o"
    # Without the helper the layout is rejected.
    "$tool" dP "$work/$lib" "$dir/arm64ec.o"
    if bash build/windows-runtime/dxmt-crt.sh "$work" "$tool" 2>/dev/null; then exit 1; fi
done
echo "TEST OK"
