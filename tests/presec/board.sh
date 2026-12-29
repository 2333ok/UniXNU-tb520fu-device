#!/usr/bin/env bash
# Host verification for the isolated SEC build. Use a new output directory.
set -euo pipefail
umask 077
dir=$(realpath "$(dirname "$0")")
fw=$dir/../../firmware/dualboot
build=$(realpath "$1")
out=$(realpath -m "$2")
[[ $out == "$PWD/build/tb520fu-dev/"* && ! -e $out ]] || exit 2
mkdir "$out"
tools=$PWD/build/B112/tools/usr
flags=(-Oz -ffreestanding -mgeneral-regs-only -mstrict-align -fno-stack-protector -Wall -Wextra -Werror -I"$build" -I"$fw")
clang-18 -target aarch64-none-elf "${flags[@]}" -DLAPIS_SIM_RAM -nostdlib -fuse-ld=lld-18 \
    -Wl,-T,"$dir/virt.ld" "$dir/vectors.S" "$dir/board.c" "$fw/presec_board.c" "$fw/presec.c" -o "$out/sec.elf"
for level in 1 2; do
    virt=off
    if [[ $level == 2 ]]; then virt=on; fi
    rc=0
    timeout 2 "$tools/bin/qemu-system-aarch64" -M "virt,virtualization=$virt" \
        -cpu cortex-a72 -m 64 -nodefaults -display none -monitor none -serial stdio \
        -kernel "$out/sec.elf" > "$out/el$level.log" 2>"$out/el$level.err" || rc=$?
    [[ $rc == 124 ]]
    grep -Fx 'SYNC ABORT RECOVERED' "$out/el$level.log"
    grep -Fx "EL$level ROUTE ONLY PASS" "$out/el$level.log"
done
inc=$PWD/build/tb520fu-dev/dual/feeds/mu_basecore-8f10084c/MdePkg/Include
clang-18 -target aarch64-pc-windows-msvc "${flags[@]}" -fshort-wchar -I"$inc" -I"$inc/AArch64" \
    -c "$dir/report.c" -o "$out/test.obj"
lld-link-18 /nodefaultlib /subsystem:efi_application /entry:test /machine:arm64 /timestamp:0 \
    "/out:$out/test.efi" "$out/test.obj" "$build/font.obj"
truncate -s 64M "$out/test.fat"
mformat -i "$out/test.fat" ::
mmd -i "$out/test.fat" ::/EFI ::/EFI/BOOT
mcopy -i "$out/test.fat" "$out/test.efi" ::/EFI/BOOT/BOOTAA64.EFI
rc=0
timeout 22 "$tools/bin/qemu-system-aarch64" -M virt -cpu cortex-a72 -m 768 \
    -bios "$tools/share/AAVMF/AAVMF_CODE.fd" -nodefaults -nic none -monitor none \
    -display none -serial stdio -device virtio-gpu-pci \
    -drive "file=$out/test.fat,if=none,id=h,format=raw,readonly=on" \
    -device virtio-blk-pci,drive=h,bootindex=1 > "$out/uefi.log" 2>"$out/uefi.err" || rc=$?
[[ $rc == 124 ]]
for marker in 'LAPIS PRESEC ROUTE_ONLY' 'Peers 00000001' 'Console record appended' 'LAPIS HOB CRC PASS'; do
    grep -F "$marker" "$out/uefi.log"
done
