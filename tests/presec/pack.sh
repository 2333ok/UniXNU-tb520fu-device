#!/usr/bin/env bash
# Workspace-root only. No device access.
set -euo pipefail
umask 077
root=$PWD
build=$(realpath "$1")
out=$(realpath -m "$2")
[[ $build == "$root/build/tb520fu-dev/"* && $out == "$root/build/"* && ! -e $out ]] || exit 2
mkdir "$out"
base=$root/build/tb520fu-dev/dual
export PATH="$base/feeds/mu_basecore-8f10084c/BaseTools/Source/C/bin:$PATH"
fd=$build/fv-work/Build/tb520fuPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd
dtb=$root/inputs/tb520fu/device-dump/live.dtb
sha256sum -c build/B117/before
sha256sum -c - <<HASH
26a85ccdec83d30b71d680ce2f198d3faa82462c4bb45a04d0d45c7b9b63c0bc  build/B117/B116-diag.img
9fcb9dd11a5ec4e77e84c7fb5312e4be499606d15e2afffd84f44482fbd2255e  build/B117/diag.fat
6b9e035766cdf73decbad65bb80135d10e423eedbc4a6c243af353cf3cdeeba2  build/B117/unixnu.toml
b3bb59d1444a438e3e0f4c792091048e424ac8d28177d227cf4ded8bbd03030c  $dtb
HASH
cp build/B117/diag.fat "$out/menu.fat"
img=$out/${3:-B141-presec.img}
work/dev/unixnu bootimg --config "$root/inputs/tb520fu/unixnu.dev.toml" --out "$out/unixnu" \
    --uefi "$base/uefi-sheng" --fd "$fd" --dtb "$dtb" --ramdisk "$out/menu.fat" -o "$img"
python3 -B "$(dirname "$0")/verify.py" "$build" "$img" "$dtb"
mdir -i "$out/decoded.fat" -/ -b :: | diff -u - <(printf '%s\n' ::/EFI/ ::/EFI/UniXNU/ ::/EFI/UniXNU/unixnu.toml)
mtype -i "$out/decoded.fat" ::/EFI/UniXNU/unixnu.toml | cmp - build/B117/unixnu.toml
sha256sum -c build/B117/before
sha256sum "$img" "$fd" > "$out/SHA256SUMS"
cat "$out/SHA256SUMS"
