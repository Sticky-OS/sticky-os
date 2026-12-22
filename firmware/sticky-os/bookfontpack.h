// A reading font from a file: the Books app's other typefaces, on the microSD
// card in /fonts (made by firmware/tools/bookfont, or by the setup app in the
// browser). A file holds the same 30 fonts as the built-in FreeSerif
// (bookfonts.h), sized to it; loaded, it takes FreeSerif's place in the reader
// (bookFontsUse()) and lives in PSRAM until it's let go.
//
// The file, little-endian:
//
//   "SBF1"  u16 version (1)  u16 faces (30)  u16 ascii (95)  u16 ext (EXT_COUNT)  u32 0
//   name    32 bytes, UTF-8, NUL-padded
//   faces   30 x 20 bytes: u8 pt, yAdvance, ascent, descent, xHeight, capHeight,
//           inkTop, inkBottom, space, 0; u16 0; u32 offset, u32 length (of its block)
//   a face's block:
//           u32 ascii bitmap bytes, u32 ext bitmap bytes
//           95 x 8:  u16 offset, u8 width, height, xAdvance, i8 xOffset, yOffset, u8 missing
//           ext x 12: u32 offset, u8 width, height, xAdvance, i8 xOffset, yOffset, u8 missing, u16 0
//           the ASCII bitmap, then the ext one (bits MSB first, a glyph's rows run on)
//
// Faces 0..27 are [style][text size] (style: regular, italic, bold, bold italic),
// 28 and 29 the two bolds above 21 pt that only chapter titles use. A letter the
// font lacks ("missing") is drawn with FreeSerif's at the same text size and style.
//
// Every offset and length is checked before use: a damaged or cut-off file
// is refused (bookPackLoad() says why), never read past.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "bookfonts.h"

static const int BOOK_PACK_FACES = 30;
static const int BOOK_PACK_NAME = 32;

struct BookFontPack;

// The pack in a file's bytes (`len` of them), copied into memory of its own
// (PSRAM on the board): `data` can go once this returns. nullptr: not a font
// file, or a damaged one (`why`, if given, says what was wrong).
BookFontPack *bookPackLoad(const uint8_t *data, size_t len, const char **why = nullptr);
void bookPackFree(BookFontPack *p);
// Its name, as the file gives it ("Literata").
const char *bookPackName(const BookFontPack *p);
// How many letters beyond ASCII come from FreeSerif (the font lacks them).
int bookPackBorrowed(const BookFontPack *p);
// A face: 0..27 [style * 7 + text size], 28 and 29 the heading bolds.
const BookFont *bookPackFace(const BookFontPack *p, int i);
// Reads only the header: the name, if `data` starts like a font file (for a list).
bool bookPackPeekName(const uint8_t *data, size_t len, char name[BOOK_PACK_NAME]);
