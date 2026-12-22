/*
bookfont: a reading font for the Books app, as a file the board loads from the
microSD card (/fonts/<name>.sbf; firmware/sticky-os/bookfontpack.h has the
format). It holds the same 30 fonts as the built-in FreeSerif (bookfonts.h):
the seven text sizes in four styles, and two larger bolds for chapter titles.

  bookfont <out.sbf> <name> <codes.txt> <regular> [<italic> <bold> <bold italic>]

The fonts are rendered as firmware/tools/fontext renders FreeSerif (FreeType,
monochrome, 141 dpi, the v35 TrueType interpreter), so they are as sharp.
A style without a file of its own is made from the regular one.

Each font is sized to FreeSerif's: at every text size its x-height (the height
of the small letters) is the built-in one's, so a size looks as big in any
font. A space is at least half the x-height wide: some fonts' are so narrow at
these sizes that words run together. A letter the font lacks is marked, and
the board draws FreeSerif's in its place.

codes.txt: the code points beyond ASCII, in the order of the firmware's
ExtCodes.h (make.sh writes it). Needs FreeType.
*/
#include <ctype.h>
#include <ft2build.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_TRUETYPE_DRIVER_H

#define DPI 141
#define FACES 30
#define ASCII_N 95
#define MAX_CODES 512

// FreeSerif's x-heights (src/fonts/BookSerif*.h): the 7 text sizes in regular,
// italic, bold and bold italic, then the two heading bolds (24 and 28 pt).
static const int TARGET_X[FACES] = {
    8, 9, 10, 11, 13, 15, 18,  // regular 10 11 12 14 16 18 21
    8, 9, 10, 11, 13, 15, 18,  // italic (as FreeSerif's: measured the same)
    8, 9, 10, 12, 14, 15, 18,  // bold
    8, 9, 10, 12, 13, 15, 18,  // bold italic
    21, 24,                    // bold 24, 28
};

typedef struct { int w, h, adv, xo, yo, missing; uint8_t *bits; int nbits; } Glyph;

static unsigned codes[MAX_CODES];
static int nCodes;

static void put8(FILE *f, int v) { fputc(v & 0xFF, f); }
static void put16(FILE *f, int v) { put8(f, v), put8(f, v >> 8); }
static void put32(FILE *f, uint32_t v) { put16(f, v & 0xFFFF), put16(f, v >> 16); }

// One character at the face's current size; packed bits, rows run on, as fontconvert's.
static int raster(FT_Face face, unsigned code, Glyph *g) {
  memset(g, 0, sizeof *g);
  if (FT_Get_Char_Index(face, code) == 0) return g->missing = 1;
  if (FT_Load_Char(face, code, FT_LOAD_TARGET_MONO) || FT_Render_Glyph(face->glyph, FT_RENDER_MODE_MONO)) return g->missing = 1;
  FT_Bitmap *b = &face->glyph->bitmap;
  g->adv = (int)(face->glyph->advance.x >> 6);
  int ink = 0;
  for (unsigned y = 0; y < b->rows; y++)
    for (unsigned x = 0; x < b->width; x++) ink |= b->buffer[y * b->pitch + x / 8] & (0x80 >> (x & 7));
  if (!ink) {  // a space: no bitmap
    g->yo = 1;
    return 1;
  }
  g->w = b->width, g->h = b->rows, g->xo = face->glyph->bitmap_left, g->yo = 1 - face->glyph->bitmap_top;
  g->nbits = (g->w * g->h + 7) / 8;
  g->bits = calloc(g->nbits, 1);
  int bit = 0;
  for (int y = 0; y < g->h; y++)
    for (int x = 0; x < g->w; x++, bit++)
      if (b->buffer[y * b->pitch + x / 8] & (0x80 >> (x & 7))) g->bits[bit >> 3] |= 0x80 >> (bit & 7);
  if (g->w > 255 || g->h > 255 || g->adv > 255 || g->xo < -128 || g->xo > 127 || g->yo < -128 || g->yo > 127) {
    fprintf(stderr, "U+%04X too big for a glyph table\n", code);
    return 0;
  }
  return 1;
}

static int reach(Glyph *ascii, const char *chars, int below) {
  int most = 0;
  for (; *chars; chars++) {
    Glyph *g = &ascii[*chars - 0x20];
    int r = below ? g->yo + g->h : -g->yo;
    if (g->h && r > most) most = r;
  }
  return most;
}

static int xHeightAt(FT_Face face, int pt) {
  FT_Set_Char_Size(face, pt << 6, 0, DPI, 0);
  Glyph x;
  if (!raster(face, 'x', &x) || x.missing) return 0;
  free(x.bits);
  return -x.yo;
}

// The size (in fontconvert's points) whose x-height is nearest `target`; the smaller on a tie.
static int sizeFor(FT_Face face, int target, int atLeast) {
  int best = atLeast, bestD = 1 << 30;
  for (int pt = atLeast; pt <= 60; pt++) {
    int d = abs(xHeightAt(face, pt) - target);
    if (d < bestD) best = pt, bestD = d;
  }
  return best;
}

typedef struct {
  int pt, yAdvance, ascent, descent, xHeight, capHeight, inkTop, inkBottom, space;
  Glyph ascii[ASCII_N], *ext;
} Face;

static int makeFace(FT_Face face, int pt, Face *out, const char *what) {
  FT_Set_Char_Size(face, pt << 6, 0, DPI, 0);
  out->pt = pt;
  out->yAdvance = (int)(face->size->metrics.height >> 6);
  for (int c = 0; c < ASCII_N; c++)
    if (!raster(face, 0x20 + c, &out->ascii[c])) return fprintf(stderr, "%s\n", what), 0;
  out->ext = calloc(nCodes, sizeof(Glyph));
  for (int i = 0; i < nCodes; i++)
    if (!raster(face, codes[i], &out->ext[i])) return fprintf(stderr, "%s\n", what), 0;
  out->ascent = reach(out->ascii, "bdfhkl", 0), out->descent = reach(out->ascii, "gjpqy", 1);
  out->xHeight = reach(out->ascii, "xvwz", 0), out->capHeight = reach(out->ascii, "HIEX", 0);
  int top = 0, bottom = 0;
  for (int i = 0; i < ASCII_N + nCodes; i++) {
    Glyph *q = i < ASCII_N ? &out->ascii[i] : &out->ext[i - ASCII_N];
    if (!q->h) continue;
    if (-q->yo > top) top = -q->yo;
    if (q->yo + q->h > bottom) bottom = q->yo + q->h;
  }
  out->inkTop = top, out->inkBottom = bottom;
  int minSpace = (out->xHeight + 1) / 2;
  if (out->ascii[0].adv < minSpace) out->ascii[0].adv = minSpace;
  out->space = out->ascii[0].adv;
  if (out->ascii['x' - 0x20].missing) return fprintf(stderr, "%s: no letter x\n", what), 0;
  return 1;
}

// A face's block: the two bitmaps' lengths, the glyph tables, the bitmaps.
static long writeFace(FILE *f, Face *F) {
  long at = ftell(f);
  uint32_t aBits = 0, eBits = 0;
  for (int c = 0; c < ASCII_N; c++) aBits += F->ascii[c].nbits;
  for (int i = 0; i < nCodes; i++) eBits += F->ext[i].nbits;
  if (aBits > 0xFFFF) return fprintf(stderr, "ASCII bitmap over 64 KB at %d pt\n", F->pt), -1;
  put32(f, aBits), put32(f, eBits);
  uint32_t off = 0;
  for (int c = 0; c < ASCII_N; c++) {
    Glyph *g = &F->ascii[c];
    put16(f, off), put8(f, g->w), put8(f, g->h), put8(f, g->adv), put8(f, g->xo), put8(f, g->yo), put8(f, g->missing);
    off += g->nbits;
  }
  off = 0;
  for (int i = 0; i < nCodes; i++) {
    Glyph *g = &F->ext[i];
    put32(f, off), put8(f, g->w), put8(f, g->h), put8(f, g->adv), put8(f, g->xo), put8(f, g->yo), put8(f, g->missing), put16(f, 0);
    off += g->nbits;
  }
  for (int c = 0; c < ASCII_N; c++) fwrite(F->ascii[c].bits, 1, F->ascii[c].nbits, f);
  for (int i = 0; i < nCodes; i++) fwrite(F->ext[i].bits, 1, F->ext[i].nbits, f);
  return ftell(f) - at;
}

int main(int argc, char *argv[]) {
  if (argc != 5 && argc != 8) {
    fprintf(stderr, "usage: %s out.sbf name codes.txt regular.ttf [italic.ttf bold.ttf bolditalic.ttf]\n", argv[0]);
    return 1;
  }
  const char *name = argv[2];
  if (strlen(name) > 31) return fprintf(stderr, "name: at most 31 bytes\n"), 1;
  FILE *cf = fopen(argv[3], "r");
  if (!cf) return perror(argv[3]), 1;
  char line[64];
  while (nCodes < MAX_CODES && fgets(line, sizeof line, cf))
    if (isxdigit((unsigned char)line[0])) codes[nCodes++] = (unsigned)strtoul(line, NULL, 16);
  fclose(cf);

  FT_Library lib;
  if (FT_Init_FreeType(&lib)) return fprintf(stderr, "FreeType init failed\n"), 1;
  FT_UInt interpreter = TT_INTERPRETER_VERSION_35;
  FT_Property_Set(lib, "truetype", "interpreter-version", &interpreter);
  FT_Face styles[4];
  for (int s = 0; s < 4; s++) {
    const char *path = argc == 8 ? argv[4 + s] : argv[4];
    if (FT_New_Face(lib, path, 0, &styles[s])) return fprintf(stderr, "can't load %s\n", path), 1;
  }

  static Face faces[FACES];
  int missing = 0;
  for (int i = 0; i < FACES; i++) {
    int style = i < 28 ? i / 7 : 2;  // regular, italic, bold, bold italic; the heading bolds
    int prev = i % 7 && i < 28 ? faces[i - 1].pt + 1 : i == 29 ? faces[28].pt + 1 : 6;
    int pt = sizeFor(styles[style], TARGET_X[i], prev);
    char what[64];
    snprintf(what, sizeof what, "face %d (%d pt)", i, pt);
    if (!makeFace(styles[style], pt, &faces[i], what)) return 1;
    if (i == 0)
      for (int k = 0; k < nCodes; k++) missing += faces[0].ext[k].missing;
  }

  FILE *f = fopen(argv[1], "wb");
  if (!f) return perror(argv[1]), 1;
  fwrite("SBF1", 1, 4, f);
  put16(f, 1), put16(f, FACES), put16(f, ASCII_N), put16(f, nCodes), put32(f, 0);
  char nm[32] = {0};
  memcpy(nm, name, strlen(name));
  fwrite(nm, 1, 32, f);
  long dir = ftell(f);
  for (int i = 0; i < FACES * 20; i++) put8(f, 0);
  for (int i = 0; i < FACES; i++) {
    long at = ftell(f), len = writeFace(f, &faces[i]);
    if (len < 0) return 1;
    long end = ftell(f);
    fseek(f, dir + 20L * i, SEEK_SET);
    Face *F = &faces[i];
    put8(f, F->pt), put8(f, F->yAdvance), put8(f, F->ascent), put8(f, F->descent), put8(f, F->xHeight), put8(f, F->capHeight),
        put8(f, F->inkTop), put8(f, F->inkBottom), put8(f, F->space), put8(f, 0), put16(f, 0), put32(f, (uint32_t)at), put32(f, (uint32_t)len);
    fseek(f, end, SEEK_SET);
  }
  long total = ftell(f);
  fclose(f);
  printf("%s: %ld bytes; sizes", argv[1], total);
  for (int i = 0; i < 7; i++) printf(" %d", faces[i].pt);
  printf(" (FreeSerif: 10 11 12 14 16 18 21); %d of %d letters beyond ASCII from FreeSerif\n", missing, nCodes);
  FT_Done_FreeType(lib);
  return 0;
}
