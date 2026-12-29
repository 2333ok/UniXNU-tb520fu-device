#!/usr/bin/env bash
# Isolated DEBUG FV using the prepared dev feeds. No image packing or device tools.
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
dev=$(realpath "$1")
out=$(realpath -m "$2")
profile=diag
if (( $# != 2 )); then
    [[ $# == 4 && ( $3 == --stock-ufs-offline || $3 == --presec || $3 == --warm-gpt || $3 == --warm-std || $3 == --dualboot-dxe ) ]] || exit 2
    profile=${3#--}
    root=$(realpath "$4")
    [[ $out == "$root"/build/tb520fu-dev/* && ! -e $out ]] || exit 2
    umask 077
    mkdir "$out"
fi
mu="$dev/uefi-sheng"
base="$dev/feeds/mu_basecore-8f10084c"
work="$dev/tb520fu/macos-27.3-26C5035r/tb520fu_macos"
tree="$work/tree"
bash "$board/tests/build_diag_boot.sh" "$base" "$out" "$profile"
export WORKSPACE="$out/fv-work" EDK_TOOLS_PATH="$base/BaseTools"
export CONF_PATH="$WORKSPACE/Conf" PYTHON_COMMAND=python3 PYTHONDONTWRITEBYTECODE=1
export CLANG_BIN=/usr/lib/llvm-18/bin/
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$PATH"
mkdir "$WORKSPACE"
cd "$WORKSPACE"
mkdir -p Platforms/Lenovo Conf
cp "$work"/edk2-conf/*.txt Conf/
cp -r "$board/firmware/overlay/Platforms/Lenovo/tb520fuPkg" Platforms/Lenovo/
cp "$out"/LapisReport.{efi,depex} .
cp -r "$base/ArmPkg" .
git apply "$mu/Resources/MuPatches/Gic-Spurious.patch"
export PACKAGES_PATH="$WORKSPACE/Platforms/Lenovo:$mu:$tree/package:$tree/drivers/DarwinBoot:$base:$mu/Common/Mu:$mu/Common/Mu_OEM_Sample:$mu/Silicon/Qualcomm:$mu/Silicon/Silicium:$mu/Silicium-ACPI:$mu/Silicium-ACPI/Platforms/Lenovo:$mu/Silicium-ACPI/Silicon/Qualcomm"
if [[ $profile == stock-ufs-offline ]]; then
    python3 -B "$board/tests/stock_fv.py" prepare "$root"
elif [[ $profile == presec || $profile == warm-gpt ]]; then
    python3 -B "$board/tests/presec/overlay.py" "$mu"
fi
extra_build=()
if [[ $profile == warm-gpt || $profile == warm-std ]]; then
    extra_build+=(-D LAPIS_UFS_DIAGNOSTIC=1)
elif [[ $profile == dualboot-dxe ]]; then
    extra_build+=(-D TB520FU_ENABLE_UFS=1)
fi
build -p Platforms/Lenovo/tb520fuPkg/tb520fu.dsc -a AARCH64 -b DEBUG -t CLANGPDB -n 8 \
    -D FD_BASE=0xa7100000 -D FD_SIZE=0x300000 -D FD_BLOCKS=768 -D DEVICE_MODEL=0 \
    -D ENABLE_SECUREBOOT=0 -D MEMORY_PROTECTION=TRUE -D SHIP_MODE=FALSE \
    -D BUILDID_STRING=tb520fu-$profile-dev -D LAPIS_BOOT_REPORT=1 "${extra_build[@]}"
python3 - "$out" <<'PY'
import hashlib
import lzma
from pathlib import Path
import sys
from uuid import UUID

out = Path(sys.argv[1])
fv = Path('Build/tb520fuPkg/DEBUG_CLANGPDB/FV')
fd = (fv/'SILICIUM_UEFI.fd').read_bytes()
payload = (fv/'FVMAIN.Fv').read_bytes()
driver = (out/'LapisReport.efi').read_bytes()
marker = UUID('ee4e5898-3914-4259-9d6e-dc7bd79403cf').bytes_le + bytes.fromhex('18000100')
if len(fd) != 0x300000 or fd.count(marker) != 1:
    raise SystemExit('unexpected FD size or LZMA section')
decoder = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
decoded = decoder.decompress(fd[fd.index(marker)+20:])
guid = UUID('468680b5-5d02-4944-80eb-3ccf13b593a1').bytes_le
if not decoder.eof or decoded.count(payload) != 1 or payload.count(guid) != 1:
    raise SystemExit('missing or duplicated diagnostic FV')
i = payload.index(guid)
ffs = payload[i:i+int.from_bytes(payload[i+20:i+23],'little')]
if ffs[18] != 7 or ffs[27:30] != bytes.fromhex('130608') or ffs.count(driver) != 1:
    raise SystemExit('unexpected driver type, dependency or executable')
print('LapisReport DEBUG FD verified',hashlib.sha256(fd).hexdigest())
PY
if [[ $profile == stock-ufs-offline ]]; then
    python3 -B "$board/tests/stock_fv.py" verify "$root"
fi
