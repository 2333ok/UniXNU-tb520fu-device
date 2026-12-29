#!/usr/bin/env bash
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
inc=$(realpath "$1")
out=$(realpath -m "$2")
if [[ ${3:-} == --diag-test ]]; then
    silicium=$(realpath "${4:?SiliciumPkg Include directory}")
fi
mkdir -p "$out"
cd "$board"
extra=()
build() {
    clang-18 -target aarch64-pc-windows-msvc -Wall -Wextra -Werror -Oz -ffreestanding \
        -fno-stack-protector -mstrict-align -mgeneral-regs-only -fshort-wchar \
        "${extra[@]}" -I"$out" -I"$inc" -I"$inc/AArch64" -c "$1" -o "$out/$2.obj"
    lld-link-18 /nodefaultlib "/subsystem:$3" "/entry:$4" /machine:arm64 /timestamp:0 \
        "/out:$out/$2.efi" "$out/$2.obj"
}
build firmware/dualboot/lapis_ufs.c LapisUfs efi_boot_service_driver entry
(cd "$out" && xxd -i LapisUfs.efi >driver_bytes.h)
if [[ ${3:-} == --warm-test ]]; then
    (cd "$out" && xxd -i LapisWarm.efi >warm_bytes.h)
    extra=(-DTEST_WARM_GATE)
fi
if [[ ${3:-} == --diag-test ]]; then
    build firmware/dualboot/ufs_diag.c LapisDiag efi_application entry
    (cd "$out" && xxd -i LapisDiag.efi >diag_bytes.h)
    extra=(-DTEST_DIAG)
    gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
        -no-pie tests/ufs_diag.c -o "$out/diag-test"
    "$out/diag-test"
    clang-18 -target aarch64-pc-windows-msvc -Wall -Wextra -Werror -Oz -ffreestanding \
        -mstrict-align -mgeneral-regs-only -fshort-wchar -DLAPIS_UFS_DIAGNOSTIC \
        -I"$inc" -I"$inc/AArch64" -I"$silicium" \
        -c firmware/overlay/Platforms/Lenovo/tb520fuPkg/Library/MemoryMapLib/MemoryMapLib.c \
        -o "$out/map-diag.obj"
fi
if [[ ${3:-} == --report* ]]; then
    (cd "$out" && xxd -i LapisVmReport.efi >report_bytes.h)
    extra=(-DTEST_REPORT)
    if [[ $3 == --report-missing ]]; then extra+=(-DREPORT_MISSING); fi
fi
build tests/qemu_ufs.c Probe efi_application probe
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -no-pie tests/ufs_esp.c -o "$out/ufs-test"
python3 -B - <<'PY' | "$out/ufs-test"
import sys
sys.path.insert(0, 'scripts')
import dualboot as d
for disk in (d.fixture(), d.plan()[0], d.plan(128,24,48,2)[0]):
    sys.stdout.buffer.write(disk.primary + disk.backup)
PY
