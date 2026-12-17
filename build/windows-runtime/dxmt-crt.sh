#!/usr/bin/env bash
# DXMT links Wine startup code and MinGW. Only for these links, use
# libmingwex/chpe.o's helper and keep strict duplicate diagnostics enabled.
set -euo pipefail
wine=$1
ar=$2
view=$wine/dxmt-crt
archive=libs/winecrt0/arm64ec-windows/libwinecrt0.a
mkdir -p "$view/$(dirname "$archive")"
for dir in dlls tools; do
    if [ ! -L "$view/$dir" ]; then ln -s "../$dir" "$view/$dir"; fi
    test "$(readlink "$view/$dir")" = "../$dir"
done
test ! -L "$view/$archive"
cp "$wine/$archive" "$view/$archive"
members=$("$ar" t "$view/$archive")
test "$(grep -cx 'arm64ec\.o' <<< "$members")" = 1 || {
    echo 'Unexpected Wine ARM64EC CRT archive layout' >&2
    exit 1
}
"$ar" d "$view/$archive" arm64ec.o
remaining=$("$ar" t "$view/$archive")
test -n "$remaining"
test "$remaining" = "$(grep -vx 'arm64ec\.o' <<< "$members")"
