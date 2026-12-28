#!/usr/bin/env bash
set -euo pipefail
[[ $# == 3 && -f "$1/RootLayout.h" && -f "$2" && -f "$3" ]] || {
    echo "Usage: $0 ShengUfs-source-dir lun0.sim data.dbr" >&2; exit 2;
}
board=$(cd "$(dirname "$0")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -f "$tmp/RootLayout.h" "$tmp/check"; rmdir "$tmp"' EXIT
patch -s --fuzz=0 -o "$tmp/RootLayout.h" "$1/RootLayout.h" < <(
    sed -n '/^diff --git a\/RootLayout.h /,/^diff --git a\/tests\//p' "$board"/patches/ufs/0001-*.patch
)
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie \
    -I"$tmp" -I"$1" -I"$board/../dev/drivers/RamBlock" "$board/tests/check_dualboot_layout.cc" -lcrypto -o "$tmp/check"
"$tmp/check" "$2" "$3"
