#!/usr/bin/env bash
# Run from workspace root. Reuse the exact snapshot formatter with array-only inputs.
set -euo pipefail
umask 077
ulimit -c 0
out=$(realpath -m "${1:?fresh output directory}")
[[ $out == "$PWD/build/tb520fu-dev/"* && ! -e $out ]] || exit 2
mkdir "$out"
dir=$(realpath "$(dirname "$0")")
fw=$dir/../../firmware/dualboot
sed -n '/^static void field(/,/^static UINT32 sample(/{ /^static UINT32 sample(/!p; }
 /^static UINT32 clockValues/,/^static UINT32 smmu(/p
 /^static void snapshot(/,/^}/p' "$fw/ufs_diag.c" > "$out/snapshot.inc"
flags=(-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -I"$fw" -I"$out" "$dir/replay.c")
gcc -O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${flags[@]}" -o "$out/host"
aarch64-linux-gnu-gcc -O2 -static "${flags[@]}" -o "$out/arm64"
"$out/host" > "$out/host.bin"
"${QEMU_AARCH64:-qemu-aarch64}" "$out/arm64" > "$out/arm64.bin"
cmp "$out/host.bin" "$out/arm64.bin"
python3 -B "$dir/../test_dualboot_replay.py" "$out/host.bin"

# Pinned local B-121 evidence only. No boot or execution of PE images.
base=$PWD/build/tb520fu-dev
pkg=$base/dual/uefi-sheng/Silicon/Qualcomm
lib=$pkg/QcomPkg/Library/ArmSmmuDetachLib
build=$base/B121-stock/fv-work/Build/tb520fuPkg/DEBUG_CLANGPDB
sec=$build/AARCH64/SiliciumPkg/Sec/Sec/OUTPUT/Sec.efi
fd=$build/FV/SILICIUM_UEFI.fd
prior=$PWD/build/B116/final/fv-work/Build/tb520fuPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd
sha256sum -c - <<HASH
98b0a1a331dd18d211cadae22d40e22c75421be6d71839ff9b438bd31467951f  $prior
2ef8230ca5228966e3c5143a2f916cd4231bd5a773f3c9009b044d51d471d902  $pkg/LanaiPkg/Library/PlatformSecLib/PlatformSec.c
404b525d79413044777b5a8b4b82a826bc061d040d259022d25548f06926e167  $lib/SmmuV2.h
430e6b079f6702e0a66f1f080b371af9efc941ba939ce168bacac6b3c07a16cf  $lib/ArmSmmuDetachLib.c
80c00cb36f2cac43ae87390a398e3ec183963b60a936ba68e0f88885be6739c2  $sec
f386798f715f0f75ed1d7edd305f7b49ffce3d8211124046b75ef0ec42de8fca  $fd
HASH
cmp -n $((0x1328-0x10dc)) -i 0x10dc "$sec" "$prior"
cmp -n $((0x1328-0x10dc)) -i 0x10dc "$sec" "$fd"
cmp -n $((0x6da0-0x6ce8)) -i 0x6ce8 "$sec" "$fd"
{
    grep -E '^#define (ARM_SMMU_GR0_(ID0|S2CR|SMR)|SMR_|S2CR_)' "$lib/SmmuV2.h"
    grep 'CONST UINT16 MdpStreams' "$pkg/LanaiPkg/Library/PlatformSecLib/PlatformSec.c"
    sed -n '/^BOOLEAN$/,/^}/p; /^ArmSmmuDetachAll (/,/^}/p' "$lib/ArmSmmuDetachLib.c" |
        sed '/^ArmSmmuDetachAll (/i VOID'
} > "$out/selection.inc"
args=(-std=gnu11 -Wall -Wextra -Werror -I"$out" "$dir/sec_model.c")
gcc -O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${args[@]}" -o "$out/sec-host"
aarch64-linux-gnu-gcc -O2 -static "${args[@]}" -o "$out/sec-arm64"
"$out/sec-host" | tee "$out/sec-host.log"
"${QEMU_AARCH64:-qemu-aarch64}" "$out/sec-arm64" > "$out/sec-arm64.log"
diff -u "$out/sec-host.log" "$out/sec-arm64.log"
