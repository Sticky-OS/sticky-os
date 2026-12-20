#!/bin/bash
# Home Assistant (../app.c, ../ha.c) with a stand-in firmware and Home Assistant, under the sanitizers: apps/hass/test/run.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
CC=${CC:-cc} CXX=${CXX:-c++}
SAN=(-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined)
FLAGS=(-std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter -I../../sdk)
if ! echo '#include <new>' | "$CXX" -std=c++17 -x c++ -fsyntax-only - 2>/dev/null; then
  SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
  [ -n "$SDK" ] && FLAGS+=(-isysroot "$SDK" -I"$SDK/usr/include/c++/v1")
fi
"$CC" -std=gnu11 -Wall -Werror -I../../sdk "${SAN[@]}" -c ../app.c -o build/app.o
"$CC" -std=gnu11 -Wall -Wextra -Werror -I../../sdk "${SAN[@]}" -c ../ha.c -o build/ha.o
"$CXX" "${FLAGS[@]}" "${SAN[@]}" -o build/hass_test host.cpp build/app.o build/ha.o
./build/hass_test
"$CXX" -std=c++17 -Wall -Wextra -Werror "${SAN[@]}" -o build/ha_test ha_test.cpp build/ha.o
./build/ha_test

python3 cards.py

# The board runs the app on its 8 KB loop stack: what rendering takes of it, measured with the board's
# compiler when it's here (a dashboard of nested cards crashed the board once, at 4.5 KB in ha_render).
XCC=$(ls ~/Library/Arduino15/packages/esp32/tools/*/*/bin/xtensa-esp32s3-elf-gcc 2>/dev/null | head -1 || true)
if [ -n "$XCC" ]; then
  "$XCC" -Os -mlongcalls -fPIC -fstack-usage -I../../sdk -c ../ha.c -o build/ha.xtensa.o
  awk -F'\t' '{split($1, f, ":"); n[f[4]] = $2} END {
    worst = n["rebuild"] + n["ha_render"] + 6 * n["card_out"] + n["gauge"] + n["add2"]
    printf "stack: ha_render %d, card_out %d a level, worst render path about %d bytes\n", n["ha_render"], n["card_out"], worst
    if (n["ha_render"] > 1024 || n["card_out"] > 400 || worst > 4096) { print "stack: over budget"; exit 1 } }' build/ha.xtensa.su
fi
