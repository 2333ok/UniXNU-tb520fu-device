#!/usr/bin/env bash
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
inc=${1:?MdePkg Include directory}
out=${2:?output directory}
mkdir -p "$out"
flags=(-Wall -Wextra -Werror -Oz -ffreestanding -fno-stack-protector -mstrict-align -mgeneral-regs-only)
clang-18 -target aarch64-none-elf "${flags[@]}" -fpie -c "$board/firmware/dualboot/selector.c" -o "$out/selector.o"
test -z "$(llvm-nm-18 -u "$out/selector.o")"
clang-18 -target aarch64-pc-windows-msvc "${flags[@]}" -fshort-wchar \
    -I"$inc" -I"$inc/AArch64" -I"$board/../dev/package/UniXNUPkg/Include" \
    -c "$board/tests/dualboot_receiver.c" -o "$out/receiver.obj"
lld-link-18 /nodefaultlib /subsystem:efi_boot_service_driver /entry:entry /machine:arm64 \
    "/out:$out/Receiver.efi" "$out/receiver.obj"
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie \
    "$board/tests/dualboot_selector.c" -lfdt -o "$out/check-selector"
"$out/check-selector" "${3:?saved live.dtb}"
