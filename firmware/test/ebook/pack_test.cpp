// Reading fonts from a file (bookfontpack.h): a file written here from the
// built-in FreeSerif loads back as the same fonts; a letter marked missing
// comes from FreeSerif; the reader's fonts switch to the file's and back; and a
// damaged or cut-off file is refused, never read past (fonts.sh builds this
// with the address sanitizer).
#include <stdio.h>
#if !__has_include(<Arduino.h>)
int main() {
  printf("pack: skipped (no shim on the include path: run ./fonts.sh)\n");
  return 0;
}
#else
#include <string.h>

#include <string>
#include <vector>

#include "bookfontpack.h"
#include "bookfonts.h"

static int failures = 0;
#define CHECK(cond, ...) \
  do { \
    if (!(cond)) { \
      failures++; \
      printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
      printf(__VA_ARGS__); \
      printf("\n"); \
    } \
  } while (0)

static const int ASCII_N = 95;

static const BookFont *builtin(int i) { return i < 28 ? bookFont(i % 7, i / 7) : bookHeadingFont(i == 28 ? 4 : 5, 1); }

struct Out {
  std::vector<uint8_t> b;
  void u8(int v) { b.push_back((uint8_t)v); }
  void u16(int v) { u8(v), u8(v >> 8); }
  void u32(uint32_t v) { u16(v & 0xFFFF), u16(v >> 16); }
  void at32(size_t pos, uint32_t v) { for (int k = 0; k < 4; k++) b[pos + k] = (uint8_t)(v >> (8 * k)); }
};

static size_t bytesOf(int w, int h) { return ((size_t)w * h + 7) / 8; }

// The built-in fonts as a font file; `missing(face, k)`: mark extra letter k missing.
template <class Miss>
static std::vector<uint8_t> writePack(const char *name, Miss missing) {
  Out o;
  for (char c : std::string("SBF1")) o.u8(c);
  o.u16(1), o.u16(30), o.u16(ASCII_N), o.u16(extCount()), o.u32(0);
  char nm[32] = {0};
  strncpy(nm, name, 31);
  for (char c : nm) o.u8(c);
  size_t dir = o.b.size();
  o.b.resize(dir + 30 * 20);
  for (int i = 0; i < 30; i++) {
    const BookFont *f = builtin(i);
    size_t at = o.b.size();
    uint32_t aBits = 0, eBits = 0;
    for (int c = 0; c < ASCII_N; c++) aBits += bytesOf(f->base->glyph[c].width, f->base->glyph[c].height);
    for (int k = 0; k < extCount(); k++) if (!missing(i, k)) eBits += bytesOf(f->ext->glyph[k].width, f->ext->glyph[k].height);
    o.u32(aBits), o.u32(eBits);
    uint32_t off = 0;
    for (int c = 0; c < ASCII_N; c++) {
      const GFXglyph &g = f->base->glyph[c];
      o.u16(off), o.u8(g.width), o.u8(g.height), o.u8(g.xAdvance), o.u8(g.xOffset), o.u8(g.yOffset), o.u8(0);
      off += bytesOf(g.width, g.height);
    }
    off = 0;
    for (int k = 0; k < extCount(); k++) {
      const ExtGlyph &g = f->ext->glyph[k];
      if (missing(i, k)) {
        o.u32(0), o.u8(0), o.u8(0), o.u8(0), o.u8(0), o.u8(0), o.u8(1), o.u16(0);
        continue;
      }
      o.u32(off), o.u8(g.width), o.u8(g.height), o.u8(g.xAdvance), o.u8(g.xOffset), o.u8(g.yOffset), o.u8(0), o.u16(0);
      off += bytesOf(g.width, g.height);
    }
    for (int c = 0; c < ASCII_N; c++) {
      const GFXglyph &g = f->base->glyph[c];
      for (size_t n = 0; n < bytesOf(g.width, g.height); n++) o.u8(f->base->bitmap[g.bitmapOffset + n]);
    }
    for (int k = 0; k < extCount(); k++) {
      if (missing(i, k)) continue;
      const ExtGlyph &g = f->ext->glyph[k];
      for (size_t n = 0; n < bytesOf(g.width, g.height); n++) o.u8(f->ext->bitmap[g.bitmapOffset + n]);
    }
    size_t len = o.b.size() - at, d = dir + 20 * i;
    uint8_t m[] = {f->pt, f->yAdvance, f->ascent, f->descent, f->xHeight, f->capHeight, f->inkTop, f->inkBottom, f->space, 0, 0, 0};
    memcpy(&o.b[d], m, 12);
    o.at32(d + 12, (uint32_t)at), o.at32(d + 16, (uint32_t)len);
  }
  return o.b;
}

// Two glyphs draw the same: size, place, advance and every bit.
static bool sameAscii(const BookFont *a, const BookFont *b, int c) {
  const GFXglyph &x = a->base->glyph[c], &y = b->base->glyph[c];
  if (x.width != y.width || x.height != y.height || x.xAdvance != y.xAdvance || x.xOffset != y.xOffset || x.yOffset != y.yOffset) return false;
  return !memcmp(a->base->bitmap + x.bitmapOffset, b->base->bitmap + y.bitmapOffset, bytesOf(x.width, x.height));
}
static bool sameExt(const BookFont *a, const BookFont *b, int k) {
  const ExtGlyph &x = a->ext->glyph[k], &y = b->ext->glyph[k];
  if (x.width != y.width || x.height != y.height || x.xAdvance != y.xAdvance || x.xOffset != y.xOffset || x.yOffset != y.yOffset) return false;
  return !memcmp(a->ext->bitmap + x.bitmapOffset, b->ext->bitmap + y.bitmapOffset, bytesOf(x.width, x.height));
}

int main() {
  // A whole file: the same fonts back.
  std::vector<uint8_t> file = writePack("Test Serif", [](int, int) { return false; });
  const char *why = "?";
  BookFontPack *p = bookPackLoad(file.data(), file.size(), &why);
  CHECK(p, "the whole file: %s", why);
  if (p) {
    CHECK(!strcmp(bookPackName(p), "Test Serif"), "%s", bookPackName(p));
    CHECK(bookPackBorrowed(p) == 0, "%d", bookPackBorrowed(p));
    int bad = 0;
    for (int i = 0; i < 30; i++) {
      const BookFont *a = bookPackFace(p, i), *b = builtin(i);
      if (a->pt != b->pt || a->yAdvance != b->yAdvance || a->ascent != b->ascent || a->inkTop != b->inkTop || a->space != b->space) bad++;
      for (int c = 0; c < ASCII_N; c++) bad += !sameAscii(a, b, c);
      for (int k = 0; k < extCount(); k++) bad += !sameExt(a, b, k);
    }
    CHECK(bad == 0, "%d differences", bad);
    char name[BOOK_PACK_NAME];
    CHECK(bookPackPeekName(file.data(), 64, name) && !strcmp(name, "Test Serif"), "peek");

    // The reader's fonts follow it, and go back to FreeSerif; the library's don't.
    bookFontsUse(p);
    CHECK(bookReadFont(4, BOOK_ITALIC) == bookPackFace(p, 7 + 4), "italic 16");
    CHECK(bookReadFont(99, 7) == bookPackFace(p, 21 + 6), "clamped to bold italic, the largest");
    CHECK(bookReadHeadingFont(4, 1) == bookPackFace(p, 28), "heading 1 at 16: the 24 pt bold");
    CHECK(bookReadHeadingFont(6, 1) == bookPackFace(p, 29), "heading 1 at 21: the 28 pt bold");
    CHECK(bookReadHeadingFont(0, 3) == bookPackFace(p, 14), "heading 3 at 10: its own bold");
    CHECK(bookReadHeadingFont(4, 1)->pt == bookHeadingFont(4, 1)->pt, "the same ladder as FreeSerif's");
    CHECK(bookFont(4, BOOK_REGULAR) != bookPackFace(p, 4), "the library keeps FreeSerif");
    CHECK(bookExtFor(bookPackFace(p, 3)->base) == bookPackFace(p, 3)->ext, "the canvas finds the file's extra letters");
    CHECK(bookAdvance(bookReadFont(4, 0)->base, bookReadFont(4, 0)->ext, 0x0436) == bookAdvance(bookFont(4, 0)->base, bookFont(4, 0)->ext, 0x0436), "ж");
    bookFontsUse(nullptr);
    CHECK(bookReadFont(4, BOOK_REGULAR) == bookFont(4, BOOK_REGULAR), "FreeSerif again");
    CHECK(bookExtFor(bookPackFace(p, 3)->base) == nullptr, "a font no longer in use isn't the canvas's");
    bookPackFree(p);
  }

  // Letters the font lacks: FreeSerif's, at the same size and style.
  std::vector<uint8_t> holes = writePack("Holes", [](int, int k) { return k % 3 == 0; });
  p = bookPackLoad(holes.data(), holes.size(), &why);
  CHECK(p, "with missing letters: %s", why);
  if (p) {
    int want = 0;
    for (int k = 0; k < extCount(); k++) want += k % 3 == 0;
    CHECK(bookPackBorrowed(p) == want, "%d borrowed, not %d", bookPackBorrowed(p), want);
    int bad = 0;
    for (int i = 0; i < 30; i++)
      for (int k = 0; k < extCount(); k++) bad += !sameExt(bookPackFace(p, i), builtin(i), k);
    CHECK(bad == 0, "%d borrowed letters differ from FreeSerif's", bad);
    bookPackFree(p);
  }

  // Cut off anywhere: refused. (The sanitizer catches a read past the end.)
  int took = 0;
  for (size_t n = 0; n < file.size(); n += n < 2000 ? 1 : 997) {
    std::vector<uint8_t> cut(file.begin(), file.begin() + n);  // its own block, so a read past it is caught
    BookFontPack *q = bookPackLoad(cut.data(), cut.size(), &why);
    took += q != nullptr;
    bookPackFree(q);
  }
  CHECK(took == 0, "%d cut-off files taken", took);

  // Damaged: every header and directory byte, and bytes across the tables,
  // changed. Taken or refused, never a read outside the file.
  int refused = 0, tried = 0;
  auto damage = [&](size_t at, uint8_t v) {
    std::vector<uint8_t> d = file;
    d[at] = v;
    tried++;
    BookFontPack *q = bookPackLoad(d.data(), d.size(), &why);
    refused += q == nullptr;
    if (q) {  // what it took must still be drawable: every glyph inside its bitmap (the sanitizer reads them)
      volatile uint32_t sum = 0;
      for (int i = 0; i < 30; i++) {
        const BookFont *f = bookPackFace(q, i);
        for (int c = 0; c < ASCII_N; c++) {
          const GFXglyph &g = f->base->glyph[c];
          for (size_t n = 0; n < bytesOf(g.width, g.height); n++) sum += f->base->bitmap[g.bitmapOffset + n];
        }
        for (int k = 0; k < extCount(); k++) {
          const ExtGlyph &g = f->ext->glyph[k];
          for (size_t n = 0; n < bytesOf(g.width, g.height); n++) sum += f->ext->bitmap[g.bitmapOffset + n];
        }
      }
      bookPackFree(q);
    }
  };
  for (size_t at = 0; at < 48 + 30 * 20; at++) damage(at, file[at] ^ 0xFF), damage(at, 0);
  for (size_t at = 48 + 30 * 20; at < file.size(); at += 211) damage(at, 0xFF);
  CHECK(refused > 0, "none refused of %d", tried);
  CHECK(!bookPackLoad(nullptr, 0, &why) && why[0], "nothing");
  std::vector<uint8_t> notOne(file);
  notOne[0] = 'X';
  CHECK(!bookPackLoad(notOne.data(), notOne.size(), &why) && !strcmp(why, "not a Sticky OS font file"), "%s", why);

  printf("pack: %s (%d damaged files tried, %d refused; a file %zu bytes)\n", failures ? "FAILED" : "ok", tried, refused, file.size());
  return failures ? 1 : 0;
}
#endif
