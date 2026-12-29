#!/usr/bin/env bash
# Host simulation only. No real UEFI entry point or physical MMIO.
set -euo pipefail
umask 077
ulimit -c 0
base=$PWD/build/tb520fu-dev
dir=$(realpath "$(dirname "$0")")
fw=$dir/../../firmware/dualboot
out=$(realpath -m "${1:?fresh directory}")
[[ $out == "$base/"* && ! -e $out ]] || exit 2
mkdir "$out"
tools=$base/B125/tools/usr
export LD_LIBRARY_PATH=$tools/lib/x86_64-linux-gnu
flags=(-std=c11 -Wall -Wextra -Werror -I"$fw")
src=("$fw/presec.c" "$dir/check.c")
gcc "${flags[@]}" -O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${src[@]}" -o "$out/test"
"$out/test" > "$out/host.bin"
aarch64-linux-gnu-gcc "${flags[@]}" -O2 -static "${src[@]}" -o "$out/test-arm64"
"$tools/bin/qemu-aarch64" "$out/test-arm64" > "$out/arm64.bin"
cmp "$out/host.bin" "$out/arm64.bin"
flags+=(-Oz -mgeneral-regs-only -mstrict-align -ffreestanding -fno-stack-protector)
clang-18 -target aarch64-pc-windows-msvc "${flags[@]}" -c "$fw/presec.c" -o "$out/presec.obj"
[[ -z $(llvm-nm-18 -u "$out/presec.obj") ]]
clang-18 -target aarch64-none-elf "${flags[@]}" -DVIRT -nostdlib -fuse-ld=lld-18 \
    -Wl,-T,"$dir/virt.ld" "$dir/start.S" "${src[@]}" -o "$out/virt.elf"
for el in 1 2; do
    virt=off
    if [[ $el == 2 ]]; then virt=on; fi
    rc=0
    timeout 2 "$PWD/build/B112/tools/usr/bin/qemu-system-aarch64" \
        -M "virt,virtualization=$virt" -cpu cortex-a72 -m 64 -nodefaults \
        -display none -monitor none -serial stdio -kernel "$out/virt.elf" \
        > "$out/el$el.log" 2>"$out/el$el.err" || rc=$?
    [[ $rc == 124 ]] && grep -Fx "LPS1 EL$el PASS" "$out/el$el.log" || { cat "$out/el$el."{log,err}; exit 1; }
done
audit="$out/audit"
export QEMU_AARCH64="$tools/bin/qemu-aarch64"
bash "$dir/../ufs_config/audit.sh" "$audit" > "$out/audit.log"
bash "$dir/../ufs_config/replay.sh" "$out/prior" > "$out/replay.log"
live=$PWD/inputs/tb520fu/device-dump/live.dtb
for arch in host arm64; do
    cmd=()
    if [[ $arch == arm64 ]]; then cmd=("$QEMU_AARCH64"); fi
    "${cmd[@]}" "$audit/iort-$arch" --catalog "$audit/13b30.dtb" "$live" > "$out/$arch.txt"
done
cmp "$out/host.txt" "$out/arm64.txt"
[[ $(wc -l < "$out/host.txt") == 203 ]]
python3 -B "$dir/../../scripts/read-presec.py" "$out/host.bin" "$out/host.txt" --epoch 77 | tee "$out/summary"
grep -F 'Android /soc/ufshc@1d84000' "$out/summary"
grep -F 'smmu_sde_sec_cb' "$out/summary"
grep -A1 'sid=1c03 mask=0 type=0 cb=3 LanaiMDP=False' "$out/summary" | grep -F 'NAMEDNODE_Display'
args=(-std=c11 -Wall -Wextra -Werror -DVERIFY_PRESEC -I"$fw" -I"$out/prior"
      "$fw/presec.c" "$dir/../ufs_config/sec_model.c")
gcc -O1 -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${args[@]}" -o "$out/pair"
aarch64-linux-gnu-gcc -O2 -static "${args[@]}" -o "$out/pair-arm64"
"$out/pair" | tee "$out/pair.log"
"$QEMU_AARCH64" "$out/pair-arm64" > "$out/pair-arm64.log"
cmp "$out/pair.log" "$out/pair-arm64.log"
log=(-std=c11 -O1 -Wall -Wextra -Werror -I"$fw" "$fw/presec.c" "$dir/log.c")
gcc -g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all "${log[@]}" -o "$out/log"
aarch64-linux-gnu-gcc -static "${log[@]}" -o "$out/log-arm64"
"$out/log" < "$out/host.bin" > "$out/console"
"$QEMU_AARCH64" "$out/log-arm64" < "$out/arm64.bin" > "$out/console-arm64"
cmp "$out/console" "$out/console-arm64"
python3 -B "$dir/../../scripts/read-presec.py" "$out/console" "$out/host.txt" --epoch 77 > "$out/decoded"
cmp "$out/summary" "$out/decoded"
python3 -B "$dir/../test_dualboot_presec.py" "$out"
