#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Linux arm64e tools from docs/linux-mach-o-toolchain.md. Use a fresh output directory.
set -euo pipefail
if [[ $# != 5 ]]; then
    echo "usage: $0 FRAMEWORK LINUX_MACH_O SDK OWNER_TRUST_CACHE OUT" >&2
    exit 2
fi
board=$(cd "$(dirname "$0")/.." && pwd)
bin=$2/apple-ld64/bin
out=$5
bundle=$out/Tb520fuAudio.driver
exe=$bundle/Contents/MacOS/Tb520fuAudio
[[ ! -e "$bundle" && ! -e "$out/owner.bin" ]] || { echo 'choose a fresh OUT' >&2; exit 1; }
mkdir -p "$bundle/Contents/MacOS"
export LD_LIBRARY_PATH="$bin/../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" TMPDIR="$out"
cp "$board/hal/Info.plist" "$bundle/Contents/"
"$2/llvm-arm64e/bin/clang" -target arm64e-apple-macos27.0 -isysroot "$3" -O2 -fvisibility=hidden \
    -I"$board/package/Tb520fuAudio" -c "$board/hal/Tb520fuAudioPlugIn.c" -o "$out/hal.o"
"$bin/aarch64-apple-darwin-ld" -arch arm64e -bundle -platform_version macos 27.0 27.0 \
    -syslibroot "$3" -framework CoreFoundation -framework IOKit -lSystem "$out/hal.o" -o "$exe"
"$bin/rcodesign" sign "$bundle"
hash=$("$bin/rcodesign" print-signature-info "$exe" | awk '
    /slot: CodeDirectory \(0\)/ {cd=1}
    cd && /sha256:/ {print substr($2,1,40); cd=0}')
[[ "$hash" =~ ^[a-f0-9]{40}$ ]]
python3 -B "$1/scripts/trust-append-module.py" "$4" "$out/owner.bin" "$hash"
