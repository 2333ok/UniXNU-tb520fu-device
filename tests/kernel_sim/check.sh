#!/usr/bin/env bash
# Run from workspace root with a fresh output path and an ARM64 Linux user emulator.
set -euo pipefail
base=$PWD/build/tb520fu-dev
out=$(realpath -m "${1:?output directory}")
[[ $out == "$base"/* && ! -e $out ]] || exit 2
emu=${QEMU_AARCH64:-qemu-aarch64}
inc=$base/dual/feeds/mu_basecore-8f10084c/MdePkg/Include
qcom=$base/dual/uefi-sheng/Silicon/Qualcomm/QcomPkg/Include
mkdir "$out"
cd "$(dirname "$0")"
flags=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -isystem "$qcom" -isystem "$inc")
gcc "${flags[@]}" -isystem "$inc/X64" -O1 -g -no-pie -fsanitize=address,undefined \
    -fno-sanitize-recover=all sim.c exercise.c -o "$out/host"
aarch64-linux-gnu-gcc "${flags[@]}" -isystem "$inc/AArch64" -O2 -static \
    sim.c exercise.c -o "$out/arm64"
"$out/host" | tee "$out/host.log"
"$emu" "$out/arm64" > "$out/arm64.log"
diff -u "$out/host.log" "$out/arm64.log"
echo 'ARM64 Linux simulation matches host'
