#!/bin/bash
# Host tests for firmware code that has no Arduino in it: where installed apps live (appstore.cpp).
# Two folders stand in for the board's flash and the microSD card. Run from anywhere.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
CXX=${CXX:-clang++}
SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
FLAGS=(-std=c++17 -Wall -Wextra -fsanitize=undefined -I"$here/src/sdapp")
[ -n "$SDK" ] && FLAGS+=(-isysroot "$SDK" -isystem "$SDK/usr/include/c++/v1")
"$CXX" "${FLAGS[@]}" "$here/test/appstore_test.cpp" "$here/src/sdapp/appstore.cpp" -o "$out/appstore_test"
"$out/appstore_test"
"$CXX" "${FLAGS[@]}" "$here/test/appupdate_test.cpp" "$here/src/sdapp/appupdate.cpp" "$here/src/sdapp/appstore.cpp" -o "$out/appupdate_test"
"$out/appupdate_test"
