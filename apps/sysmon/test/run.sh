#!/bin/bash
# System Monitor (../app.c) with a stand-in firmware, under the sanitizers: apps/sysmon/test/run.sh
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
"$CXX" "${FLAGS[@]}" "${SAN[@]}" -o build/sysmon_test host.cpp build/app.o
./build/sysmon_test
