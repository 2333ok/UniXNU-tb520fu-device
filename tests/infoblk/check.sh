#!/usr/bin/env bash
# From workspace root: bash work/tb520fu/tests/infoblk/check.sh build/tb520fu-dev/B123
set -euo pipefail
root=$PWD
out=$(realpath -m "$1")
[[ $out == "$root"/build/tb520fu-dev/* && ! -e $out ]] || exit 2
mkdir "$out"
inc="$root/build/tb520fu-dev/dual/feeds/mu_basecore-8f10084c/MdePkg/Include"
cd "$(dirname "$0")"
flags=(-std=c11 -Wall -Wextra -Werror)
gcc "${flags[@]}" -O1 -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
    init.c consumer.c exercise.c -o "$out/host"
"$out/host"
for unit in init consumer exercise; do
    clang-18 "${flags[@]}" -target aarch64-pc-windows-msvc -Oz -ffreestanding \
        -fno-stack-protector -mstrict-align -mgeneral-regs-only -fshort-wchar \
        -DLAPIS_VM -I"$inc" -I"$inc/AArch64" -c "$unit.c" -o "$out/$unit.obj"
done
lld-link-18 /nodefaultlib /subsystem:efi_application /entry:entry /machine:arm64 \
    /timestamp:0 "/out:$out/InfoBlk.efi" "$out"/{init,consumer,exercise}.obj
python3 -B simulate.py "$out" "$root/build/B112/tools/usr"
