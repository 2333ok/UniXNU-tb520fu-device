#!/usr/bin/env bash
set -euo pipefail
board=$(cd "$(dirname "$0")/.." && pwd -P)
inc=$(realpath "$1")
out=$(realpath -m "$2")
feed=$(realpath "$3")
silicium=$(realpath "$4")
mkdir -p "$out"
cd "$board"
flags=(-target aarch64-pc-windows-msvc -Wall -Wextra -Werror -Oz -ffreestanding
    -fno-stack-protector -mstrict-align -mgeneral-regs-only -fshort-wchar
    -I"$inc" -I"$inc/AArch64" -I"$feed" -DLAPIS_EXCLUSIVE_WARM)
map=firmware/overlay/Platforms/Lenovo/tb520fuPkg/Library/MemoryMapLib/MemoryMapLib.c
clang-18 "${flags[@]}" -I"$silicium" -c "$map" -o "$out/map-warm.obj"
clang-18 "${flags[@]}" -ULAPIS_EXCLUSIVE_WARM -I"$silicium" -c "$map" -o "$out/map-normal.obj"
for name in lapis_ufs sm8650_warm sm8650_stream; do
    ext=c
    if [[ $name == sm8650_stream ]]; then
        ext=cpp
        flags+=(-std=c++17 -fno-exceptions -fno-rtti)
    fi
    clang-18 "${flags[@]}" -c "firmware/dualboot/$name.$ext" -o "$out/$name.obj"
done
lld-link-18 /nodefaultlib /subsystem:efi_boot_service_driver /entry:entry /machine:arm64 /timestamp:0 \
    "/out:$out/LapisWarm.efi" "$out"/{lapis_ufs,sm8650_warm,sm8650_stream}.obj
host=(-Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all)
gcc -std=c11 "${host[@]}" tests/sm8650_queue.c -o "$out/queue-test"
g++ -std=c++17 "${host[@]}" -I"$feed" tests/sm8650_stream.cpp -o "$out/stream-test"
"$out/queue-test"
"$out/stream-test"

bash tests/build_ufs_checks.sh "$inc" "$out" --warm-test
