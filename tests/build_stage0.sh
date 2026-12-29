#!/usr/bin/env bash
# Build TB520FU Stage 0 into a flat, zero-relocation .text binary and run host ASan/UBSan tests.
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
out=$(realpath -m "$1")
mkdir -p "$out"

cflags=(--target=aarch64-none-elf -O2 -std=c11 -ffreestanding -fno-builtin -fno-stack-protector
    -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-pic -fno-pie -fno-jump-tables
    -fno-zero-initialized-in-bss -mgeneral-regs-only -mstrict-align -mcmodel=tiny
    -Wall -Wextra -Werror)

clang-18 "${cflags[@]}" -c "$board/firmware/dualboot/stage0.c" -o "$out/stage0.o"

if llvm-objdump-18 -r "$out/stage0.o" | grep -q R_AARCH64; then
    llvm-objdump-18 -r "$out/stage0.o" >&2
    echo "stage0.o contains relocations" >&2
    rm -f "$out/stage0.o"
    exit 1
fi

alloc=$(llvm-objdump-18 -h "$out/stage0.o" | awk '
    $3 ~ /^[0-9a-fA-F]+$/ && $3 !~ /^0+$/ && ($NF == "TEXT" || $NF == "DATA" || $NF == "BSS") { print $2 }
')
if [[ $alloc != ".text" ]]; then
    llvm-objdump-18 -h "$out/stage0.o" >&2
    echo "stage0.o non-empty allocated sections: '$alloc' (expected '.text')" >&2
    rm -f "$out/stage0.o"
    exit 1
fi

if llvm-objdump-18 -d "$out/stage0.o" | grep -qE '\s(ldr|str|ldp|stp)\s+q|\sv[0-9]+\.'; then
    echo "stage0.o uses FP/SIMD registers" >&2
    rm -f "$out/stage0.o"
    exit 1
fi

llvm-objcopy-18 -O binary -j .text "$out/stage0.o" "$out/stage0.bin"
ls -la "$out/stage0.bin"

gcc -std=c11 -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$board/tests/test_stage0_host.c" -o "$out/stage0-host-test"
"$out/stage0-host-test"
