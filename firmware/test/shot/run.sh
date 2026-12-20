#!/bin/bash
# Screenshots (shot_core.cpp: the screen as a PNG, its file name), on this computer: ./run.sh
# The PNGs are decoded by Python's own zlib (check.py), not by the code that made them.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build/out
CXX=${CXX:-c++}
FLAGS=(-std=c++17 -O2 -Wall -Wextra -Werror -I../../sticky-os)
# SANITIZE=1 ./run.sh: with AddressSanitizer and UBSan (a write past a buffer fails here, not only on Linux)
[ -n "${SANITIZE:-}" ] && FLAGS+=(-g -fsanitize=address,undefined -fno-sanitize-recover=all)
# Some macOS command line tools don't find libc++'s headers by themselves.
if ! echo '#include <new>' | "$CXX" -std=c++17 -x c++ -fsyntax-only - 2>/dev/null; then
  SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
  [ -n "$SDK" ] && FLAGS+=(-isysroot "$SDK" -I"$SDK/usr/include/c++/v1")
fi
"$CXX" "${FLAGS[@]}" -o build/shot_test shot_test.cpp ../../sticky-os/shot_core.cpp
rm -f build/out/*
./build/shot_test build/out
python3 check.py build/out
