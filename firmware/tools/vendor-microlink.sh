#!/bin/sh
# Copy MicroLink (an unofficial Tailscale-compatible client in C, MIT +
# BSD-3-Clause, https://github.com/CamM2325/microlink) into
# firmware/libraries/MicroLink as a flat Arduino library.
#
#   firmware/tools/vendor-microlink.sh [tag]     default: the version below
#
# MicroLink is an ESP-IDF component: its settings come from Kconfig and its
# headers sit in several folders. The Arduino build has neither, so this
# script puts every .c/.h in one src/ folder, fixes the few includes that
# named a sub-folder, and makes each .c start with ml_arduino_config.h, which
# holds the CONFIG_ML_* values ESP-IDF's Kconfig would have made.
set -eu
TAG="${1:-v2.3.0}"
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DEST="$ROOT/firmware/libraries/MicroLink"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" https://github.com/CamM2325/microlink.git "$TMP/ml"
C="$TMP/ml/components/microlink"
REV=$(git -C "$TMP/ml" rev-parse --short HEAD)

rm -rf "$DEST/src"
mkdir -p "$DEST/src"
for d in "$C/src" "$C/include" "$C/components/wireguard_lwip/src" \
         "$C/components/wireguard_lwip/src/crypto/refc"; do
  find "$d" -maxdepth 1 -name '*.[ch]' -exec cp {} "$DEST/src/" \;
done
cp "$C/LICENSE" "$DEST/LICENSE"
cp "$C/components/wireguard_lwip/LICENSE" "$DEST/LICENSE.wireguard-lwip"
[ -f "$TMP/ml/x25519-license.txt" ] && cp "$TMP/ml/x25519-license.txt" "$DEST/LICENSE.x25519"

cd "$DEST/src"
# Upstream mixes CRLF and LF: all LF, so patches apply.
for f in *.c *.h; do tr -d '\r' < "$f" > "$f.lf" && mv "$f.lf" "$f"; done
# Includes that named a folder: everything is in src/ now.
sed -i.bak -E 's@#include "crypto/refc/([^"]+)"@#include "\1"@; s@#include "\.\./\.\./crypto\.h"@#include "crypto.h"@' *.c *.h
# Kconfig values first, in every source file.
for f in *.c; do
  printf '#include "ml_arduino_config.h"\n' | cat - "$f" > "$f.tmp" && mv "$f.tmp" "$f"
done
rm -f *.bak
# Sticky OS's changes, in order (firmware/tools/microlink-patches/*.patch,
# made against the files as they are at this point).
for p in "$ROOT"/firmware/tools/microlink-patches/*.patch; do
  [ -e "$p" ] || continue
  patch -s -p0 < "$p" || { echo "patch $(basename "$p") does not apply" >&2; exit 1; }
  echo "applied $(basename "$p")"
done

cp "$ROOT/firmware/tools/ml_arduino_config.h" "$DEST/src/ml_arduino_config.h"

cat > "$DEST/library.properties" <<EOF
name=MicroLink
version=${TAG#v}
author=CamM2325 and contributors
maintainer=Sticky OS
sentence=Unofficial Tailscale-compatible VPN client for ESP32 (vendored, flat).
paragraph=Vendored from github.com/CamM2325/microlink $TAG ($REV) by firmware/tools/vendor-microlink.sh. Do not edit: re-run the script.
category=Communication
url=https://github.com/CamM2325/microlink
architectures=esp32
EOF
echo "MicroLink $TAG ($REV) -> $DEST ($(ls | wc -l | tr -d ' ') files)"
