#!/usr/bin/env bash
# PE only. Fail if a hunk neither applies nor is already present.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
for patch in "$here"/*.patch; do
    if git -C "$here/../../../wine" apply -R --check "$patch" 2>/dev/null; then continue; fi
    git -C "$here/../../../wine" apply --check "$patch"
    if [ "${1:-}" != --check ]; then git -C "$here/../../../wine" apply "$patch"; fi
done
