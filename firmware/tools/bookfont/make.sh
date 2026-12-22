#!/bin/bash
# The ready-made reading fonts the setup app offers for Books
# (site/src/fonts/books/*.sbf), made from their makers' files:
#   firmware/tools/bookfont/make.sh <folder>
# where <folder> holds the four styles of each (regular, italic, bold, bold italic):
#   literata/      Literata-{Regular,Italic,Bold,BoldItalic}.ttf
#                  https://github.com/googlefonts/literata (fonts/ttf)
#   charis/        CharisSIL-{Regular,Italic,Bold,BoldItalic}.ttf
#                  https://github.com/google/fonts (ofl/charissil)
#   atkinson/      AtkinsonHyperlegible-{Regular,Italic,Bold,BoldItalic}.ttf
#                  https://github.com/googlefonts/atkinson-hyperlegible (fonts/ttf)
#   opendyslexic/  OpenDyslexic-{Regular,Italic,Bold,BoldItalic}.otf
#                  https://github.com/antijingoist/opendyslexic (compiled)
# All four are under the SIL Open Font License (site/src/fonts/books/LICENSES).
# Charis SIL and OpenDyslexic reserve their names, and the OFL counts a change of
# format as a modified version, so theirs go by other names here: Sturdy Serif
# and Weighted Sans. Needs FreeType (macOS: brew install freetype).
set -euo pipefail
SRC=${1:?usage: make.sh <folder with literata/ charis/ atkinson/ opendyslexic/>}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-"$HERE/../../../site/src/fonts/books"}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
${CC:-cc} ${CFLAGS:-} -O2 -o "$TMP/bookfont" "$HERE/bookfont.c" $(pkg-config --cflags --libs freetype2 2>/dev/null || freetype-config --cflags --libs)
# The letters beyond ASCII, in the firmware's order.
sed -n 's/^ *\(0x[0-9A-Fa-f, x]*\)$/\1/p' "$HERE/../../sticky-os/src/fonts/ExtCodes.h" | tr ',' '\n' | sed 's/ //g; s/^0x//' | grep . > "$TMP/codes.txt"
mkdir -p "$OUT"
make() {  # <file> <name> <regular> <italic> <bold> <bold italic>
  "$TMP/bookfont" "$OUT/$1" "$2" "$TMP/codes.txt" "$3" "$4" "$5" "$6"
}
make literata.sbf "Literata" "$SRC"/literata/Literata-{Regular,Italic,Bold,BoldItalic}.ttf
make sturdy-serif.sbf "Sturdy Serif" "$SRC"/charis/CharisSIL-{Regular,Italic,Bold,BoldItalic}.ttf
make atkinson-hyperlegible.sbf "Atkinson Hyperlegible" "$SRC"/atkinson/AtkinsonHyperlegible-{Regular,Italic,Bold,BoldItalic}.ttf
make weighted-sans.sbf "Weighted Sans" "$SRC"/opendyslexic/OpenDyslexic-{Regular,Italic,Bold,BoldItalic}.otf
