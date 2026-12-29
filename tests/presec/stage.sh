#!/usr/bin/env bash
# Boot an independent RAM-only probe on QEMU virt, never a board firmware.
set -euo pipefail
umask 077
ulimit -c 0
base=$PWD/build/tb520fu-dev
dir=$(realpath "$(dirname "$0")")
fw=$dir/../../firmware/dualboot
out=$(realpath -m "${1:?fresh directory}")
[[ $out == "$base/"* && ! -e $out ]] || exit 2
mkdir "$out"
bash "$dir/check.sh" "$out/check" > "$out/check.log"
flags=(-std=c11 -Wall -Wextra -Werror -I"$fw")
src=("$fw/presec.c" "$dir/stage.c")
gcc "${flags[@]}" -O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${src[@]}" -o "$out/host"
"$out/host" > "$out/host.log"
clang-18 -target aarch64-none-elf "${flags[@]}" -Oz -mgeneral-regs-only -mstrict-align \
    -ffreestanding -fno-stack-protector -DVIRT -nostdlib -fuse-ld=lld-18 \
    -Wl,-T,"$dir/virt.ld" "$dir/start.S" "${src[@]}" -o "$out/stage.elf"
llvm-nm-18 "$out/stage.elf" > "$out/symbols"
if grep -Ei 'ArmSmmu|PlatformInitialize|SecMain|[[:space:]]U[[:space:]]' "$out/symbols"; then exit 1; fi
for el in 1 2; do
    virt=off
    if [[ $el == 2 ]]; then virt=on; fi
    rc=0
    timeout 2 "$PWD/build/B112/tools/usr/bin/qemu-system-aarch64" \
        -M "virt,virtualization=$virt" -cpu cortex-a72 -m 64 -nodefaults \
        -display none -monitor none -serial stdio -kernel "$out/stage.elf" \
        > "$out/el$el.log" 2>"$out/el$el.err" || rc=$?
    [[ $rc == 124 && $(wc -c < "$out/el$el.log") == 12490 ]]
    grep -Fx 'LPS1 STOP' "$out/el$el.log"
    python3 -B "$dir/../../scripts/read-presec.py" "$out/el$el.log" "$out/check/host.txt" \
        --epoch 79 > "$out/el$el.txt"
    grep -F "EL$el SID60=SHARED" "$out/el$el.txt"
    grep -F 'NAMEDNODE_Display' "$out/el$el.txt"
done
cmp "$out/host.log" "$out/el1.log"
