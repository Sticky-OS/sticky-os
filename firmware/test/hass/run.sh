#!/bin/bash
# hass_core: the websocket to Home Assistant, without the network: ./run.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
CXX=${CXX:-c++}
FLAGS=(-std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror -Wno-unused-parameter -I../../sticky-os)
if ! echo '#include <new>' | "$CXX" -std=c++17 -x c++ -fsyntax-only - 2>/dev/null; then
  SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
  [ -n "$SDK" ] && FLAGS+=(-isysroot "$SDK" -I"$SDK/usr/include/c++/v1")
fi
"$CXX" "${FLAGS[@]}" -o build/hass_test hass_test.cpp ../../sticky-os/hass_core.cpp
./build/hass_test
