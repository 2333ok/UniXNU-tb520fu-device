#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build clean RELEASE TB520FU dualboot boot.img (Android kernel + Stage 0 + BootShim +
# RELEASE TB520FU_ENABLE_UFS=1 UEFI with LapisUfsDxe). Host-only, zero device writes.
#
# Usage (from workspace root):
#   bash work/tb520fu/scripts/build-dualboot-boot.sh <android_v4_boot.img> <out_dir> [avbtool.py]
set -euo pipefail
umask 077

if (( $# < 2 || $# > 3 )); then
    echo "Usage: $0 <android_v4_boot.img> <out_dir> [avbtool.py]" >&2
    exit 2
fi

root=$PWD
board=$(realpath "$(dirname "$0")/..")
android=$(realpath "$1")
out=$(realpath -m "$2")
avbtool=${3:-$root/repos/onepluspad-2pro-macos/tools/build-support/avbtool.py}
[[ ! -e $out ]] || { echo "Refusing to overwrite existing output dir: $out" >&2; exit 2; }
mkdir -p "$out"

dev=$root/build/tb520fu-main
if [[ ! -d $dev/uefi-sheng ]]; then
    dev=$root/build/tb520fu-dev/dual
fi
mu=$dev/uefi-sheng
base=$dev/feeds/mu_basecore-8f10084c
work=$dev/tb520fu/macos-27.3-26C5035r/tb520fu_macos
tree=$work/tree
dtb=$root/inputs/tb520fu/device-dump/live.dtb

echo "=== 1. Build clean RELEASE TB520FU_ENABLE_UFS=1 UEFI FD (no LapisReport) ==="
export WORKSPACE=$out/fv-work
export EDK_TOOLS_PATH=$base/BaseTools
export CONF_PATH=$WORKSPACE/Conf
export PYTHON_COMMAND=python3
export PYTHONDONTWRITEBYTECODE=1
export CLANG_BIN=/usr/lib/llvm-18/bin/
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$PATH"
mkdir -p "$WORKSPACE/Platforms/Lenovo" "$WORKSPACE/Conf"
cp "$work"/edk2-conf/*.txt "$WORKSPACE/Conf/"
cp -r "$board/firmware/overlay/Platforms/Lenovo/tb520fuPkg" "$WORKSPACE/Platforms/Lenovo/"
cp -r "$base/ArmPkg" "$WORKSPACE/"
(cd "$WORKSPACE" && git apply "$mu/Resources/MuPatches/Gic-Spurious.patch")
export PACKAGES_PATH="$WORKSPACE/Platforms/Lenovo:$mu:$tree/package:$tree/drivers/DarwinBoot:$base:$mu/Common/Mu:$mu/Common/Mu_OEM_Sample:$mu/Silicon/Qualcomm:$mu/Silicon/Silicium:$mu/Silicium-ACPI:$mu/Silicium-ACPI/Platforms/Lenovo:$mu/Silicium-ACPI/Silicon/Qualcomm"
(cd "$WORKSPACE" && build -p Platforms/Lenovo/tb520fuPkg/tb520fu.dsc -a AARCH64 -b RELEASE -t CLANGPDB -n 8 \
    -D FD_BASE=0xa7100000 -D FD_SIZE=0x300000 -D FD_BLOCKS=768 -D DEVICE_MODEL=0 \
    -D ENABLE_SECUREBOOT=0 -D MEMORY_PROTECTION=TRUE -D SHIP_MODE=FALSE \
    -D BUILDID_STRING=tb520fu-dualboot-rel -D TB520FU_ENABLE_UFS=1)

fd=$WORKSPACE/Build/tb520fuPkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd
fv=$WORKSPACE/Build/tb520fuPkg/RELEASE_CLANGPDB/FV/FVMAIN.Fv
secmap=$WORKSPACE/Build/tb520fuPkg/RELEASE_CLANGPDB/AARCH64/SiliciumPkg/Sec/Sec/OUTPUT/Sec.dll.map
reboot_efi=$WORKSPACE/Build/tb520fuPkg/RELEASE_CLANGPDB/AARCH64/LapisReboot.efi
cp "$reboot_efi" "$out/LapisReboot.efi"

echo "=== 2. Verify RELEASE FV contents (LapisUfsDxe present, no LapisReport, no stock UFS) ==="
python3 -B - "$fd" "$fv" "$secmap" <<'PY'
import sys
from pathlib import Path
from uuid import UUID

fd = Path(sys.argv[1]).read_bytes()
fv = Path(sys.argv[2]).read_bytes()
syms = Path(sys.argv[3]).read_text()

assert len(fd) == 0x300000 and len(fv) <= 0x400000, 'unexpected FD/FV size'
assert all(s in syms for s in ('PlatformSecLib', 'ArmSmmuGr0Write', 'ArmSmmuCbWrite')), 'expected stock LanaiPkg SEC'
lapis_ufs = UUID('6b4c7d2e-520f-4a91-9c3b-8e2d71f05200').bytes_le
fat_guid = UUID('961578fe-b6b7-44c3-af35-6bc705cd2b1f').bytes_le
report_guid = UUID('468680b5-5d02-4944-80eb-3ccf13b593a1').bytes_le
stock_ufs = UUID('0d35cd8e-97ea-4f9a-96af-0f0d89f76567').bytes_le
assert fv.count(lapis_ufs) >= 2, 'LapisUfsDxe missing from APRIORI or FFS'
assert fv.index(fat_guid) < fv.index(lapis_ufs), 'LapisUfsDxe not after Fat in APRIORI'
assert report_guid not in fv, 'LapisReport must not be in production RELEASE FV'
assert stock_ufs not in fv, 'stock vendor UFSDxe must not be in FV'
print('RELEASE TB520FU_ENABLE_UFS=1 FV verification PASS')
PY

echo "=== 3. Pack UEFI-only BootShim + FD (no embedded ramdisk) ==="
unixnu_cli=$root/work/main/unixnu
unixnu_cfg=$root/inputs/tb520fu/unixnu.main.toml
if [[ ! -x $unixnu_cli || ! -f $unixnu_cfg ]]; then
    unixnu_cli=$root/work/dev/unixnu
    unixnu_cfg=$root/inputs/tb520fu/unixnu.dev.toml
fi
"$unixnu_cli" bootimg --config "$unixnu_cfg" \
    --out "$out/unixnu" --uefi "$mu" --fd "$fd" --dtb "$dtb" -o "$out/uefi-only.img"

echo "=== 4. Build Stage 0 flat binary + ASan/UBSan checks ==="
bash "$board/tests/build_stage0.sh" "$out/stage0"

echo "=== 5. Hook Android v4 boot.img + Stage 0 + RELEASE UEFI ==="
python3 -B "$board/scripts/lapis-stage0-hook.py" \
    --android "$android" \
    --stage0 "$out/stage0/stage0.bin" \
    --uefi "$out/uefi-only.img" \
    -o "$out/boot-dualboot-unsealed.img"

if [[ -f $avbtool ]]; then
    python3 -B "$board/scripts/lapis-stage0-hook.py" \
        --android "$android" \
        --stage0 "$out/stage0/stage0.bin" \
        --uefi "$out/uefi-only.img" \
        --seal "$avbtool" \
        -o "$out/boot-dualboot-sealed.img"
    # Verify idempotent re-hooking and exact original Android kernel restoration.
    python3 -B "$board/scripts/lapis-stage0-hook.py" \
        --android "$out/boot-dualboot-sealed.img" \
        --stage0 "$out/stage0/stage0.bin" \
        --uefi "$out/uefi-only.img" \
        --seal "$avbtool" \
        -o "$out/boot-dualboot-sealed.recheck"
    cmp "$out/boot-dualboot-sealed.img" "$out/boot-dualboot-sealed.recheck"
    rm -f "$out/boot-dualboot-sealed.recheck"
    python3 -B "$board/scripts/lapis-stage0-hook.py" --android "$android" --unhook-kernel -o "$out/orig.k"
    python3 -B "$board/scripts/lapis-stage0-hook.py" --android "$out/boot-dualboot-sealed.img" --unhook-kernel -o "$out/restored.k"
    cmp "$out/orig.k" "$out/restored.k"
    rm -f "$out/orig.k" "$out/restored.k"
    echo "96 MiB AVB seal + idempotent re-hook + byte-for-byte unhook PASS"
fi

sha256sum "$fd" "$out/LapisReboot.efi" "$out/stage0/stage0.bin" "$out/uefi-only.img" "$out/boot-dualboot-"*.img > "$out/SHA256SUMS"
cat "$out/SHA256SUMS"
