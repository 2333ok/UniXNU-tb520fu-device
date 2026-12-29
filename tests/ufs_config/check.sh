#!/usr/bin/env bash
# Linux host only. Use a fresh output directory under build/tb520fu-dev.
set -euo pipefail
base=$PWD/build/tb520fu-dev
out=$(realpath -m "${1:?output directory}")
[[ $out == "$base"/* && ! -e $out ]] || exit 2
emu=${QEMU_AARCH64:-qemu-aarch64}
inc=$base/dual/feeds/mu_basecore-8f10084c/MdePkg/Include
fdt=$inc/../Library/BaseFdtLib/libfdt/libfdt
qcom=$base/dual/uefi-sheng/Silicon/Qualcomm/QcomPkg/Include
mkdir "$out"
python3 - "$out" <<'PY'
import hashlib, pathlib, struct, sys
data = pathlib.Path('inputs/tb520fu/partitions/xbl_config_b.img').read_bytes()
if hashlib.sha256(data).hexdigest() != '1f7a97e17ce3d62648f1fd7a3ee2e76b91597ad79ecbe68e30d067da7e2926c8':
    sys.exit('unexpected B-126 XBL input')
for off, size in [(0xcb18, 0x7017), (0x13b30, 0x11e2a)]:
    if struct.unpack_from('>II', data, off) != (0xd00dfeed, size):
        sys.exit('invalid fixture header')
    (pathlib.Path(sys.argv[1]) / f'{off:x}.dtb').write_bytes(data[off:off+size])
PY
cd "$(dirname "$0")"
flags=(-std=gnu11 -Wall -Wextra -Werror -fshort-wchar -isystem "$qcom" -isystem "$inc"
       -I../kernel_sim -I"$fdt")
src=(config.c power.c exercise.c ../kernel_sim/sim.c "$fdt"/{fdt,fdt_ro,fdt_check,fdt_rw,fdt_wip}.c)
gcc "${flags[@]}" -isystem "$inc/X64" -O1 -g -no-pie -fsanitize=address,undefined \
    -fno-sanitize-recover=all "${src[@]}" -o "$out/host"
aarch64-linux-gnu-gcc "${flags[@]}" -isystem "$inc/AArch64" -O2 -static \
    "${src[@]}" -o "$out/arm64"
cd "$out"
./host cb18.dtb 13b30.dtb | tee host.log
"$emu" ./arm64 cb18.dtb 13b30.dtb > arm64.log
diff -u host.log arm64.log
echo 'ARM64 Linux simulation matches host'
