#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Run in WSL. TMPDIR points into build/tb520fu-dev/wifi6.
set -eu
: "${TMPDIR:?set a build directory}"
cd "$(dirname "$0")"
src=../package/Tb520fuWifi
sed -n '/^namespace air {/,$p' "$src/Apple80211.cpp" >"$TMPDIR/handlers.inc"
c++ -I"$TMPDIR" -I"$src" -std=c++17 -fsanitize=address,undefined -no-pie -Wall -Wextra -Werror \
    test_wifi_menu.cpp -lcrypto -o "$TMPDIR/test_wifi_menu"
"$TMPDIR/test_wifi_menu"
sed -n '/^enum { Slots=/,/^int tb520fu_wifi_input(/{ /^int tb520fu_wifi_input(/!p; }' "$src/WifiNet.c" >"$TMPDIR/tx.inc"
cc -I"$TMPDIR" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie \
    test_wifi_tx.c -o "$TMPDIR/test_wifi_tx"
"$TMPDIR/test_wifi_tx"
