// A reading font from a file (bookfontpack.h). Without <Arduino.h> (the
// host tests built without the shim) there are no fonts and this is empty.
#if defined(ARDUINO) || __has_include(<Arduino.h>)
#include "bookfontpack.h"

#include <string.h>

#include "psalloc.h"

static const int ASCII_N = 0x7F - 0x20;
static const size_t HEAD = 16 + BOOK_PACK_NAME, DIR = 20, AGLYPH = 8, EGLYPH = 12;

struct BookFontPack {
  char name[BOOK_PACK_NAME];
  int borrowed;
  BookFont face[BOOK_PACK_FACES];
  GFXfont base[BOOK_PACK_FACES];
  ExtFont ext[BOOK_PACK_FACES];
  void *mem;  // every glyph table and bitmap, in one block
};

static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | (uint32_t)rd16(p + 2) << 16; }

// FreeSerif's font that a face's missing letters come from: the same text size and style.
static const BookFont *builtinFor(int i) {
  if (i < 28) return bookFont(i % 7, i / 7);
  return bookHeadingFont(i == 28 ? 4 : 5, 1);  // the bolds at 24 and 28 pt
}

static size_t glyphBytes(int w, int h) { return ((size_t)w * h + 7) / 8; }
static size_t builtinAsciiBytes(const BookFont *f, int c) { const GFXglyph &g = f->base->glyph[c]; return glyphBytes(g.width, g.height); }
static size_t builtinExtBytes(const BookFont *f, int k) { const ExtGlyph &g = f->ext->glyph[k]; return glyphBytes(g.width, g.height); }

static bool fail(const char **why, const char *what) {
  if (why) *why = what;
  return false;
}

// One face's block, checked: every glyph's bitmap inside its bitmap. `need`
// gets the memory it takes loaded (with FreeSerif's letters for the missing ones).
static bool checkFace(const uint8_t *b, size_t len, int i, size_t &need, const char **why) {
  int ext = extCount();
  if (len < 8 + ASCII_N * AGLYPH + ext * EGLYPH) return fail(why, "a font's tables are cut off");
  uint32_t aBits = rd32(b), eBits = rd32(b + 4);
  if (len != 8 + ASCII_N * AGLYPH + ext * EGLYPH + (size_t)aBits + eBits) return fail(why, "a font's length is wrong");
  if (aBits > 0xFFFF) return fail(why, "a font's letters are too big");
  const BookFont *ref = builtinFor(i);
  size_t extra = 0;
  for (int c = 0; c < ASCII_N; c++) {
    const uint8_t *g = b + 8 + c * AGLYPH;
    if (g[7]) { extra += builtinAsciiBytes(ref, c); continue; }
    if (rd16(g) + glyphBytes(g[2], g[3]) > aBits) return fail(why, "a letter is outside its font");
  }
  if (b[8 + ('x' - 0x20) * AGLYPH + 7]) return fail(why, "the font has no letter x");
  const uint8_t *eg = b + 8 + ASCII_N * AGLYPH;
  for (int k = 0; k < ext; k++) {
    const uint8_t *g = eg + k * EGLYPH;
    if (g[9]) { extra += builtinExtBytes(ref, k); continue; }
    if (rd32(g) > eBits || glyphBytes(g[4], g[5]) > eBits - rd32(g)) return fail(why, "a letter is outside its font");
  }
  need += ASCII_N * sizeof(GFXglyph) + ext * sizeof(ExtGlyph) + aBits + eBits + extra + 16;  // + each piece's alignment
  return true;
}

bool bookPackPeekName(const uint8_t *data, size_t len, char name[BOOK_PACK_NAME]) {
  if (len < HEAD || memcmp(data, "SBF1", 4)) return false;
  memcpy(name, data + 16, BOOK_PACK_NAME);
  name[BOOK_PACK_NAME - 1] = 0;
  return true;
}

BookFontPack *bookPackLoad(const uint8_t *data, size_t len, const char **why) {
  if (!data || len < HEAD + BOOK_PACK_FACES * DIR || memcmp(data, "SBF1", 4)) return fail(why, "not a Sticky OS font file"), nullptr;
  if (rd16(data + 4) != 1) return fail(why, "a newer kind of font file"), nullptr;
  if (rd16(data + 6) != BOOK_PACK_FACES || rd16(data + 8) != ASCII_N || rd16(data + 10) != extCount())
    return fail(why, "made for other letters than this firmware's"), nullptr;
  const uint8_t *dir = data + HEAD;
  size_t need = 0;
  for (int i = 0; i < BOOK_PACK_FACES; i++) {
    const uint8_t *d = dir + i * DIR;
    uint32_t off = rd32(d + 12), n = rd32(d + 16);
    if (off < HEAD + BOOK_PACK_FACES * DIR || off > len || n > len - off) return fail(why, "the file is cut off"), nullptr;
    if (!d[0] || !d[1] || d[4] < 2) return fail(why, "a font's measures are wrong"), nullptr;
    if (!checkFace(data + off, n, i, need, why)) return nullptr;
  }

  BookFontPack *p = (BookFontPack *)psMalloc(sizeof(BookFontPack));
  if (!p) return fail(why, "no memory for the font"), nullptr;
  memset(p, 0, sizeof *p);
  p->mem = psMalloc(need);
  if (!p->mem) {
    free(p);
    return fail(why, "no memory for the font"), nullptr;
  }
  memcpy(p->name, data + 16, BOOK_PACK_NAME);
  p->name[BOOK_PACK_NAME - 1] = 0;
  uint8_t *m = (uint8_t *)p->mem;
  auto take = [&](size_t n) {  // 4-byte aligned pieces of the block
    uint8_t *at = m;
    m += (n + 3) & ~(size_t)3;
    return at;
  };
  int ext = extCount();
  for (int i = 0; i < BOOK_PACK_FACES; i++) {
    const uint8_t *d = dir + i * DIR, *b = data + rd32(d + 12);
    const BookFont *ref = builtinFor(i);
    uint32_t aBits = rd32(b), eBits = rd32(b + 4);
    const uint8_t *ag = b + 8, *eg = ag + ASCII_N * AGLYPH, *abits = eg + ext * EGLYPH, *ebits = abits + aBits;
    // ASCII: its own bitmap, FreeSerif's letters for the missing after it (rare: a font with no '~').
    size_t aExtra = 0, eExtra = 0;
    for (int c = 0; c < ASCII_N; c++)
      if (ag[c * AGLYPH + 7]) aExtra += builtinAsciiBytes(ref, c);
    for (int k = 0; k < ext; k++)
      if (eg[k * EGLYPH + 9]) eExtra += builtinExtBytes(ref, k);
    GFXglyph *G = (GFXglyph *)take(ASCII_N * sizeof(GFXglyph));
    ExtGlyph *E = (ExtGlyph *)take(ext * sizeof(ExtGlyph));
    uint8_t *A = take(aBits + aExtra), *X = take(eBits + eExtra);
    memcpy(A, abits, aBits);
    memcpy(X, ebits, eBits);
    size_t aAt = aBits, eAt = eBits;
    for (int c = 0; c < ASCII_N; c++) {
      const uint8_t *g = ag + c * AGLYPH;
      if (g[7] && aAt + builtinAsciiBytes(ref, c) <= 0xFFFF) {
        const GFXglyph &r = ref->base->glyph[c];
        G[c] = r;
        G[c].bitmapOffset = (uint16_t)aAt;
        memcpy(A + aAt, ref->base->bitmap + r.bitmapOffset, builtinAsciiBytes(ref, c));
        aAt += builtinAsciiBytes(ref, c);
      } else if (g[7]) {
        G[c] = GFXglyph{0, 0, 0, 0, 0, 0};
      } else {
        G[c] = GFXglyph{rd16(g), g[2], g[3], g[4], (int8_t)g[5], (int8_t)g[6]};
      }
    }
    for (int k = 0; k < ext; k++) {
      const uint8_t *g = eg + k * EGLYPH;
      if (g[9]) {
        const ExtGlyph &r = ref->ext->glyph[k];
        E[k] = r;
        E[k].bitmapOffset = (uint32_t)eAt;
        memcpy(X + eAt, ref->ext->bitmap + r.bitmapOffset, builtinExtBytes(ref, k));
        eAt += builtinExtBytes(ref, k);
        if (i == 0) p->borrowed++;
      } else {
        E[k] = ExtGlyph{rd32(g), g[4], g[5], g[6], (int8_t)g[7], (int8_t)g[8]};
      }
    }
    p->base[i] = GFXfont{A, G, 0x20, 0x7E, d[1]};
    p->ext[i] = ExtFont{X, E};
    p->face[i] = BookFont{&p->base[i], &p->ext[i], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8]};
  }
  if (why) *why = "";
  return p;
}

void bookPackFree(BookFontPack *p) {
  if (!p) return;
  free(p->mem);
  free(p);
}

const char *bookPackName(const BookFontPack *p) { return p ? p->name : ""; }
int bookPackBorrowed(const BookFontPack *p) { return p ? p->borrowed : 0; }
const BookFont *bookPackFace(const BookFontPack *p, int i) { return p && i >= 0 && i < BOOK_PACK_FACES ? &p->face[i] : nullptr; }
#endif
