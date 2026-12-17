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
# winebuild --staticlib stores members with their build path
# (libs/winecrt0/arm64ec-windows/arm64ec.o), other archivers only the file name.
is_helper='(^|/)arm64ec\.o$'
count=$(grep -cE "$is_helper" <<< "$members" || true)
if [ "$count" != 1 ]; then
    echo "Unexpected Wine ARM64EC CRT archive layout ($count x arm64ec.o):" >&2
    printf '%s\n' "$members" >&2
    exit 1
fi
helper=$(grep -E "$is_helper" <<< "$members")
# Plain "d" matches by file name, "dP" by full path: use whichever removes it.
for flags in d dP; do
    "$ar" "$flags" "$view/$archive" "$helper" 2>/dev/null || true
    "$ar" t "$view/$archive" | grep -qE "$is_helper" || break
done
remaining=$("$ar" t "$view/$archive")
test -n "$remaining"
test "$remaining" = "$(grep -vE "$is_helper" <<< "$members")"
