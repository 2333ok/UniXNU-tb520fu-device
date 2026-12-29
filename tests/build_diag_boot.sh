#!/usr/bin/env bash
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
base=$(realpath "$1")
out=$(realpath -m "$2")
mkdir -p "$out"
cd "$board"
flags=(-target aarch64-pc-windows-msvc -Wall -Wextra -Werror -Oz -ffreestanding
       -fno-stack-protector -mstrict-align -mgeneral-regs-only -fshort-wchar
       -I"$base/MdePkg/Include" -I"$base/MdePkg/Include/AArch64")
sed '/^#include "GraphicsConsole.h"/c#include <Uefi.h>\n#include <Uefi/UefiInternalFormRepresentation.h>' \
    "$base/MdeModulePkg/Universal/Console/GraphicsConsoleDxe/LaffStd.c" > "$out/font.c"
clang-18 "${flags[@]}" -c "$out/font.c" -o "$out/font.obj"
if [[ ${3:-} == presec || ${3:-} == warm-gpt || ${3:-} == warm-std || ${3:-} == dualboot-dxe ]]; then
    python3 -c 'import secrets; print("#define PRE_EPOCH",hex(secrets.randbelow(0xfffffffe)+1)+"u")' > "$out/presec_epoch.h"
    flags+=(-DLAPIS_PRESEC -I"$out")
    if [[ ${3:-} == warm-gpt || ${3:-} == warm-std ]]; then
        flags+=(-DLAPIS_WARM_GPT)
    fi
    if [[ ${3:-} == warm-std ]]; then
        flags+=(-DLAPIS_WARM_STD)
    fi
    if [[ ${3:-} == dualboot-dxe ]]; then
        flags+=(-DLAPIS_DUALBOOT_DXE)
    fi
fi
for name in Report VmReport; do
    extra=()
    if [[ $name == Report ]]; then extra=(-DLAPIS_BOARD_RAMOOPS); fi
    clang-18 "${flags[@]}" "${extra[@]}" -c firmware/dualboot/diag_boot.c -o "$out/$name.obj"
    lld-link-18 /nodefaultlib /subsystem:efi_boot_service_driver /entry:registerReport \
        /machine:arm64 /timestamp:0 "/out:$out/Lapis$name.efi" "$out/$name.obj" "$out/font.obj"
done
printf '\006\010' > "$out/LapisReport.depex"
gcc -std=c11 -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined \
    -fno-sanitize-recover=all tests/diag_log.c -o "$out/check-log"
"$out/check-log"
