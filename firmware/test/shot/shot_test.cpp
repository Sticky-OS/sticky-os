// shot_core.cpp on this computer: PNGs of known pictures (every turn, black and white and
// four greys, flat paper, text-like noise, the largest runs), written with the panel's
// buffer beside each, for check.py to decode with Python's own zlib and compare.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "shot_core.h"

static int failed;
#define CHECK(c, ...)                         \
  do {                                        \
    if (!(c)) {                               \
      printf("FAIL %s:%d ", __FILE__, __LINE__); \
      printf(__VA_ARGS__);                    \
      printf("\n");                           \
      failed++;                               \
    }                                         \
  } while (0)

static void save(const std::string &path, const std::vector<uint8_t> &b) {
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) {
    printf("FAIL can't write %s\n", path.c_str());
    exit(1);
  }
  fwrite(b.data(), 1, b.size(), f);
  fclose(f);
}

static uint32_t rnd = 12345;
static uint8_t next() { return (rnd = rnd * 1103515245u + 12345u) >> 16 & 255; }

int main(int argc, char **argv) {
  const std::string dir = argc > 1 ? argv[1] : "build/out";
  const int NW = 800, NH = 480;

  // The pictures, as the panel's buffers.
  struct Pic {
    const char *name;
    int depth;
    std::vector<uint8_t> px;
  };
  std::vector<Pic> pics;
  {
    std::vector<uint8_t> paper(NW / 8 * NH, 0xFF), noise(NW / 8 * NH), text(NW / 8 * NH, 0xFF), grey(NW / 4 * NH);
    for (auto &b : noise) b = next();
    for (int y = 40; y + 14 <= NH; y += 24)  // rows of "letters", 14 px tall: short ink runs on paper
      for (int x = 4; x < NW / 8 - 4; x++)
        for (int k = 0; k < 14; k++) text[(y + k) * (NW / 8) + x] = next() | 0x81;
    for (int y = 0; y < NH; y++)  // a photo: a gradient with noise
      for (int x = 0; x < NW / 4; x++) grey[y * (NW / 4) + x] = (uint8_t)((x * 255 / (NW / 4)) ^ (next() & 0x11));
    pics.push_back({"paper", 1, paper});
    pics.push_back({"noise", 1, noise});
    pics.push_back({"text", 1, text});
    pics.push_back({"grey", 2, grey});
  }

  for (const Pic &p : pics)
    for (int rot = 0; rot < 4; rot++) {
      std::vector<uint8_t> png;
      bool ok = p.depth == 1 ? shotPngMono(p.px.data(), NW, NH, rot, png) : shotPngGrey(p.px.data(), NW, NH, rot, png);
      CHECK(ok, "%s rot %d: not made", p.name, rot);
      std::string base = dir + "/" + p.name + "-" + std::to_string(rot);
      save(base + ".png", png);
      save(base + ".raw", p.px);
      printf("%s rot %d: %zu bytes\n", p.name, rot, png.size());
      if (!strcmp(p.name, "paper")) CHECK(png.size() < 1500, "paper rot %d: %zu bytes, a blank screen should be tiny", rot, png.size());
      if (!strcmp(p.name, "text")) CHECK(png.size() < 48000, "text rot %d: %zu bytes, more than the raw screen", rot, png.size());
    }

  // What can't be.
  std::vector<uint8_t> png, px(NW / 8 * NH, 0xFF);
  CHECK(!shotPngMono(nullptr, NW, NH, 0, png), "no buffer");
  CHECK(!shotPngMono(px.data(), NW, NH, 4, png), "rot 4");
  CHECK(!shotPngMono(px.data(), 13, NH, 0, png), "a width that isn't whole bytes");

  // Names.
  char buf[32];
  CHECK(shotName(2026, 12, 20, 14, 3, 5, 7, buf, sizeof buf) && !strcmp(buf, "2026-12-20_14-03-05.png"), "dated: %s", buf);
  CHECK(shotName(1970, 1, 1, 0, 0, 9, 7, buf, sizeof buf) && !strcmp(buf, "shot-0007.png"), "clock not set: %s", buf);
  CHECK(!shotName(2026, 12, 20, 14, 3, 5, 7, buf, 10), "too small a buffer");

  // Sums against zlib's known values.
  const uint8_t abc[] = {'a', 'b', 'c'};
  CHECK(shotCrc32(0, abc, 3) == 0x352441C2u, "crc32(abc) %08x", shotCrc32(0, abc, 3));
  CHECK(shotAdler32(1, abc, 3) == 0x024D0127u, "adler32(abc) %08x", shotAdler32(1, abc, 3));

  printf(failed ? "shot: %d failed\n" : "shot: all passed\n", failed);
  return failed ? 1 : 0;
}
