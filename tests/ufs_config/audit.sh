#!/usr/bin/env bash
# Host-only B-128 audit. Run from workspace root, no firmware build.
set -euo pipefail
ulimit -c 0
base=$PWD/build/tb520fu-dev
tests=$(realpath "$(dirname "$0")/..")
live=$PWD/inputs/tb520fu/device-dump/live.dtb
out=$(realpath -m "${1:?fresh output directory}")
emu=${QEMU_AARCH64:-qemu-aarch64}
[[ $out == "$base"/* && ! -e $out ]] || exit 2
umask 077
echo "b3bb59d1444a438e3e0f4c792091048e424ac8d28177d227cf4ded8bbd03030c  $live" | sha256sum -c -
bash "$tests/ufs_config/check.sh" "$out"
fdt=$base/dual/feeds/mu_basecore-8f10084c/MdePkg/Library/BaseFdtLib/libfdt/libfdt
flags=(-std=gnu11 -Wall -Wextra -Werror)
host=(-O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all)
for name in iort ufs_diag; do
    src=("$tests/ufs_diag.c")
    args=()
    if [[ $name == iort ]]; then
        src=(-I"$fdt" "$tests/ufs_config/iort.c" "$fdt"/{fdt,fdt_ro,fdt_check,fdt_wip}.c)
        args=("$out/cb18.dtb" "$out/13b30.dtb" "$live")
    fi
    gcc "${flags[@]}" "${host[@]}" "${src[@]}" -o "$out/$name-host"
    aarch64-linux-gnu-gcc "${flags[@]}" -O2 -static "${src[@]}" -o "$out/$name-arm64"
    "$out/$name-host" "${args[@]}" | tee "$out/$name-host.log"
    "$emu" "$out/$name-arm64" "${args[@]}" > "$out/$name-arm64.log"
    diff -u "$out/$name-host.log" "$out/$name-arm64.log"
done
root=$PWD
mu=$base/dual/uefi-sheng
cd "$base/B121-stock/fv-work"
export PACKAGES_PATH="$PWD/Platforms/Lenovo:$mu:$base/dual/feeds/mu_basecore-8f10084c:$mu/Common/Mu:$mu/Silicon/Qualcomm:$mu/Silicon/Silicium"
python3 -B "$tests/lapis_ufs_audit.py" "$root" "$out/13b30.dtb" > "$out/static.log"
tail -n 9 "$out/static.log"
