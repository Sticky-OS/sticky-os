#!/bin/bash
# QR encoder, WiFi QR payload builder, and QR cards config tests: ./run.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
CXX=${CXX:-c++}
FLAGS=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -I../../sticky-os)
if ! echo '#include <new>' | "$CXX" -std=c++17 -x c++ -fsyntax-only - 2>/dev/null; then
  SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
  [ -n "$SDK" ] && FLAGS+=(-isysroot "$SDK" -I"$SDK/usr/include/c++/v1")
fi
"$CXX" "${FLAGS[@]}" -o build/qr_test qr_test.cpp ../../sticky-os/qr.cpp
./build/qr_test
