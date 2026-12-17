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
# The ARM64EC archive also carries the hybrid aarch64 objects, so arm64ec.o
# (which holds only __icall_helper_arm64ec, empty for aarch64) can appear twice.
count=$(grep -cx 'arm64ec\.o' <<< "$members" || true)
case "$count" in
    1|2) ;;
    *) echo "Unexpected Wine ARM64EC CRT archive layout ($count x arm64ec.o):" >&2
       printf '%s\n' "$members" >&2
       exit 1 ;;
esac
# Some ar versions delete one match per call, others all: repeat until none is left.
for _ in 1 2; do
    "$ar" t "$view/$archive" | grep -qx 'arm64ec\.o' || break
    "$ar" d "$view/$archive" arm64ec.o
done
remaining=$("$ar" t "$view/$archive")
test -n "$remaining"
test "$remaining" = "$(grep -vx 'arm64ec\.o' <<< "$members")"
