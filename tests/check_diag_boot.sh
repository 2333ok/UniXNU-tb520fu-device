#!/usr/bin/env bash
# Arguments: prepared dev output, diagnostic build output, B-112 simulation root.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd -P)
dev=$(realpath "$1")
out=$(realpath "$2")
lab=$(realpath "$3")
for mode in ok missing; do
    dir="$out/$mode"
    mkdir -p "$dir"
    cp "$out/LapisVmReport.efi" "$dir/"
    bash "$tests/build_ufs_checks.sh" "$dev/feeds/mu_basecore-8f10084c/MdePkg/Include" \
        "$dir" "--report-$mode"
    python3 -B "$tests/check_ufs_qemu.py" "$dir" "$lab/probe/menu.sim" \
        --qemu "$lab/tools/usr/bin/qemu-system-aarch64" \
        --bios "$lab/tools/usr/share/AAVMF/AAVMF_CODE.fd" --report "$mode"
done
