#!/bin/bash
# Build one app into dist/<id>/: app.elf (position independent, stripped),
# its data/ folder, and manifest.json with the SHA-256 of every file. The
# manifest is what gets signed (tools/sign.py), so the signature covers it all.
# Usage: sdk/build.sh apps/<id>
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
app=$(cd "$1" && pwd)
id=$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["id"])' "$app/app.json")
[[ "$id" =~ ^[a-z0-9_-]{1,24}$ ]] || { echo "bad id: $id" >&2; exit 1; }
# The ESP32-S3 compiler the Arduino core brings (macOS, then Linux), unless CC says.
if [ -z "${CC:-}" ]; then
  for d in ~/Library/Arduino15/packages/esp32/tools/esp-x32/*/bin ~/.arduino15/packages/esp32/tools/esp-x32/*/bin; do
    [ -x "$d/xtensa-esp32s3-elf-gcc" ] && CC=$d/xtensa-esp32s3-elf-gcc
  done
fi
[ -n "${CC:-}" ] || { echo "no xtensa-esp32s3-elf-gcc: install the Arduino ESP32 core, or set CC" >&2; exit 1; }
out=$here/dist/$id
rm -rf "$out" && mkdir -p "$out"
# C and C++ (no exceptions, RTTI or C++ runtime), and sdk/minilibc.c for memcpy and friends.
# -fno-tree-loop-distribute-patterns: so minilibc's loops don't turn into calls to themselves.
COMMON=(-Os -mlongcalls -Wall -Werror -fPIC -ffunction-sections -fdata-sections -fvisibility=hidden
        -fno-tree-loop-distribute-patterns -fno-unwind-tables -fno-asynchronous-unwind-tables -I "$here/sdk" -I "$app")
objs=$(mktemp -d)
trap 'rm -rf "$objs"' EXIT
for src in "$here/sdk/minilibc.c" "$app"/*.c "$app"/*.cpp; do
  [ -e "$src" ] || continue
  case "$src" in
    *.cpp) "${CC%gcc}g++" "${COMMON[@]}" -std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
             -fno-use-cxa-atexit -fno-asynchronous-unwind-tables -c "$src" -o "$objs/$(basename "$src").o" ;;
    *)     "$CC" "${COMMON[@]}" -std=gnu11 -c "$src" -o "$objs/$(basename "$src").o" ;;
  esac
done
# libgcc for 64-bit division and the like, without its unwind tables: they leave R_XTENSA_NONE
# relocations the loader refuses, and an app never unwinds (no exceptions).
"${CC%gcc}objcopy" --remove-section=.eh_frame --remove-section=.rela.eh_frame "$("$CC" -print-libgcc-file-name)" "$objs/libgcc.a"
# The code ends on a whole word: a word of padding, aligned, linked last. Sticky OS up to 1.14
# takes .text as rounded up to 4 bytes, so with a size that isn't, the first bytes after it (the
# first string of .rodata) count as code, and reading them crashes the board.
printf '.section .text.zz_sticky_end,"ax",@progbits\n.balign 4\n.global __sticky_text_end\n__sticky_text_end:\n.word 0\n' > "$objs/textend.S"
"$CC" -c "$objs/textend.S" -o "$objs/zz_textend.obj"
"$CC" -nostartfiles -nostdlib -shared -e app_main -Wl,-z,defs -Wl,--gc-sections -Wl,--undefined=__sticky_text_end \
  -Wl,--strip-all -Wl,--strip-discarded "$objs"/*.o "$objs/libgcc.a" "$objs/zz_textend.obj" -o "$out/app.elf"
"${CC%gcc}strip" --strip-unneeded --remove-section=.comment --remove-section=.dynamic \
  --remove-section=.xt.lit --remove-section=.xt.prop --remove-section=.xtensa.info "$out/app.elf"
# Nothing may be left for the loader to find by name: the API table is the only way in.
# (-z defs already fails the link; this checks the result too, from its dynamic symbols:
# nm sees nothing in a stripped file.)
tsize=$("${CC%gcc}readelf" -S -W "$out/app.elf" 2>/dev/null | awk '{for (i = 1; i < NF; i++) if ($i == ".text") print $(i + 4)}')
[ -n "$tsize" ] || { echo "no .text in app.elf" >&2; exit 1; }
[ $((0x$tsize % 4)) = 0 ] || { echo ".text is 0x$tsize bytes, not a whole number of words" >&2; exit 1; }
undef=$("${CC%gcc}readelf" --dyn-syms "$out/app.elf" | awk '$7 == "UND" && $8 != "" {print $8}')
[ -z "$undef" ] || { echo "app imports firmware symbols, which apps can't:" >&2; echo "$undef" >&2; exit 1; }
[ -d "$app/data" ] && cp -R "$app/data" "$out/data"
# The home-screen icon: icon.png (any size, dark on light) -> icon.bin, 64x64 at a bit a pixel,
# rows top to bottom, the leftmost pixel in each byte's top bit, 1 = ink (Adafruit GFX's drawBitmap).
if [ -f "$app/icon.png" ]; then
  python3 - "$app/icon.png" "$out/icon.bin" <<'PY'
import sys
from PIL import Image, ImageOps
im = Image.open(sys.argv[1]).convert("L").resize((64, 64), Image.LANCZOS)
ink = ImageOps.invert(im).point(lambda v: 1 if v >= 128 else 0, mode="1")
data = ink.tobytes()
assert len(data) == 512
open(sys.argv[2], "wb").write(data)
PY
fi
python3 - "$app/app.json" "$out" <<'PY'
import hashlib, json, os, sys
meta = json.load(open(sys.argv[1])); out = sys.argv[2]
files = {}
for root, _, names in os.walk(out):
    for n in sorted(names):
        p = os.path.join(root, n); rel = os.path.relpath(p, out)
        if rel in ("manifest.json", "manifest.sig"): continue
        files[rel] = hashlib.sha256(open(p, "rb").read()).hexdigest()
meta["files"] = dict(sorted(files.items()))
open(os.path.join(out, "manifest.json"), "w").write(json.dumps(meta, indent=1) + "\n")
print(f"{meta['id']} {meta['version']}: app.elf {os.path.getsize(os.path.join(out, 'app.elf'))} bytes, {len(files)} files")
PY
