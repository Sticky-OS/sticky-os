#!/bin/bash
# ha.c against what a real Home Assistant sent, under the sanitizers: apps/hass/test/run_ha.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
SAN=(-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined)
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -I../../sdk "${SAN[@]}" -c ../ha.c -o build/ha.o
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror "${SAN[@]}" -o build/ha_test ha_test.cpp build/ha.o
./build/ha_test
