// Screenshots as PNG files (shot_core.h). The deflate is deflate's fixed Huffman codes with
// matches against the byte before and the row above: a screen of text and flat paper comes
// out at a few KB, a photo's greys larger, and it needs no tables or window beyond the image.
#include "shot_core.h"

#include <stdio.h>
#include <string.h>

uint32_t shotCrc32(uint32_t crc, const uint8_t *p, size_t n) {
  static uint32_t table[256];
  static bool made;
  if (!made) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    made = true;
  }
  crc = ~crc;
  while (n--) crc = table[(crc ^ *p++) & 255] ^ (crc >> 8);
  return ~crc;
}

uint32_t shotAdler32(uint32_t a, const uint8_t *p, size_t n) {
  uint32_t s1 = a & 0xFFFF, s2 = a >> 16;
  while (n) {
    size_t k = n < 5552 ? n : 5552;  // the most before the sums must be reduced
    n -= k;
    while (k--) s1 += *p++, s2 += s1;
    s1 %= 65521, s2 %= 65521;
  }
  return s2 << 16 | s1;
}

namespace {

// Bits out, least significant first, as deflate packs them.
struct Bits {
  std::vector<uint8_t> &out;
  uint32_t acc = 0;
  int n = 0;
  explicit Bits(std::vector<uint8_t> &o) : out(o) {}
  void put(uint32_t v, int count) {
    acc |= v << n;
    n += count;
    while (n >= 8) out.push_back(acc & 255), acc >>= 8, n -= 8;
  }
  // A Huffman code goes most significant bit first.
  void code(uint32_t c, int len) {
    uint32_t r = 0;
    for (int i = 0; i < len; i++) r |= (c >> i & 1) << (len - 1 - i);
    put(r, len);
  }
  void flush() {
    if (n) out.push_back(acc & 255);
    acc = 0, n = 0;
  }
};

// Fixed Huffman literal/length codes (RFC 1951, 3.2.6).
void literal(Bits &b, int v) {
  if (v < 144) b.code(0x30 + v, 8);
  else if (v < 256) b.code(0x190 + v - 144, 9);
  else if (v < 280) b.code(v - 256, 7);
  else b.code(0xC0 + v - 280, 8);
}

const int LEN_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                          35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const int LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const int DIST_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                           1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const int DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void match(Bits &b, int len, int dist) {
  int i = 28;
  while (LEN_BASE[i] > len) i--;
  literal(b, 257 + i);
  if (LEN_EXTRA[i]) b.put(len - LEN_BASE[i], LEN_EXTRA[i]);
  int d = 29;
  while (DIST_BASE[d] > dist) d--;
  b.code(d, 5);
  if (DIST_EXTRA[d]) b.put(dist - DIST_BASE[d], DIST_EXTRA[d]);
}

// One fixed-Huffman block holding all of `data`, as a zlib stream.
void zlibFixed(const std::vector<uint8_t> &data, size_t stride, std::vector<uint8_t> &out) {
  out.push_back(0x78), out.push_back(0x01);  // deflate, 32 KB window, fastest
  Bits b(out);
  b.put(1, 1), b.put(1, 2);  // the last block, fixed codes
  const size_t n = data.size();
  size_t i = 0;
  while (i < n) {
    int bestLen = 0, bestDist = 0;
    for (size_t dist : {(size_t)1, stride}) {  // the byte before, the row above
      if (dist == 0 || dist > i || dist > 32768) continue;
      size_t l = 0;
      while (l < 258 && i + l < n && data[i + l] == data[i + l - dist]) l++;
      if ((int)l > bestLen) bestLen = (int)l, bestDist = (int)dist;
    }
    if (bestLen >= 3) {
      match(b, bestLen, bestDist);
      i += bestLen;
    } else literal(b, data[i++]);
  }
  literal(b, 256);  // the end of the block
  b.flush();
  uint32_t a = shotAdler32(1, data.data(), n);
  for (int s = 24; s >= 0; s -= 8) out.push_back(a >> s & 255);
}

// The same as stored blocks (no compression), for data the fixed codes would make larger.
void zlibStored(const std::vector<uint8_t> &data, std::vector<uint8_t> &out) {
  out.clear();
  out.push_back(0x78), out.push_back(0x01);
  const size_t n = data.size();
  size_t i = 0;
  do {
    size_t k = n - i < 65535 ? n - i : 65535;
    out.push_back(i + k == n ? 1 : 0);  // the last block?
    out.push_back(k & 255), out.push_back(k >> 8);
    out.push_back(~k & 255), out.push_back((~k >> 8) & 255);
    out.insert(out.end(), data.begin() + i, data.begin() + i + k);
    i += k;
  } while (i < n);
  uint32_t a = shotAdler32(1, data.data(), n);
  for (int s = 24; s >= 0; s -= 8) out.push_back(a >> s & 255);
}

void be32(std::vector<uint8_t> &out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(v >> s & 255);
}

void chunk(std::vector<uint8_t> &out, const char *type, const std::vector<uint8_t> &data) {
  be32(out, (uint32_t)data.size());
  size_t at = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  be32(out, shotCrc32(0, out.data() + at, out.size() - at));
}

// The image turned back to the picture as seen, `depth` bits a pixel, as PNG scanlines
// (a filter byte, 0, before each row). Sizes: *ow x *oh.
bool scanlines(const uint8_t *px, int w, int h, int rot, int depth, std::vector<uint8_t> &raw, int *ow, int *oh) {
  if (!px || w <= 0 || h <= 0 || (w * depth) % 8 || rot < 0 || rot > 3) return false;
  const int per = 8 / depth, inRow = w * depth / 8, mask = (1 << depth) - 1;
  const bool side = rot == 1 || rot == 3;
  const int W = side ? h : w, H = side ? w : h, outRow = (W * depth + 7) / 8;
  raw.assign((size_t)H * (outRow + 1), 0);
  auto at = [&](int x, int y) { return px[y * inRow + x / per] >> ((per - 1 - x % per) * depth) & mask; };
  for (int y = 0; y < H; y++) {
    uint8_t *row = &raw[(size_t)y * (outRow + 1) + 1];
    for (int x = 0; x < W; x++) {
      int sx, sy;  // where (x, y) of the picture is in the panel's buffer (board.py's turns)
      switch (rot) {
        case 1: sx = w - 1 - y, sy = x; break;
        case 2: sx = w - 1 - x, sy = h - 1 - y; break;
        case 3: sx = y, sy = h - 1 - x; break;
        default: sx = x, sy = y;
      }
      row[x / per] |= at(sx, sy) << ((per - 1 - x % per) * depth);
    }
  }
  *ow = W, *oh = H;
  return true;
}

bool png(const uint8_t *px, int w, int h, int rot, int depth, std::vector<uint8_t> &out) {
  std::vector<uint8_t> raw, ihdr, z;
  int W, H;
  if (!scanlines(px, w, h, rot, depth, raw, &W, &H)) return false;
  out.clear();
  static const uint8_t SIG[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  out.insert(out.end(), SIG, SIG + 8);
  be32(ihdr, W), be32(ihdr, H);
  ihdr.push_back(depth), ihdr.push_back(0);                           // greyscale
  ihdr.push_back(0), ihdr.push_back(0), ihdr.push_back(0);            // deflate, filters, no interlace
  chunk(out, "IHDR", ihdr);
  zlibFixed(raw, (W * depth + 7) / 8 + 1, z);
  if (z.size() > raw.size() + raw.size() / 65535 * 5 + 11) zlibStored(raw, z);  // noise: never larger than as it is
  chunk(out, "IDAT", z);
  chunk(out, "IEND", {});
  return true;
}

}  // namespace

bool shotPngMono(const uint8_t *px, int w, int h, int rot, std::vector<uint8_t> &out) { return png(px, w, h, rot, 1, out); }
bool shotPngGrey(const uint8_t *px, int w, int h, int rot, std::vector<uint8_t> &out) { return png(px, w, h, rot, 2, out); }

bool shotName(int year, int month, int day, int hour, int min, int sec, int n, char *buf, size_t size) {
  int k = year >= 2024 ? snprintf(buf, size, "%04d-%02d-%02d_%02d-%02d-%02d.png", year, month, day, hour, min, sec)
                       : snprintf(buf, size, "shot-%04d.png", n);
  return k > 0 && (size_t)k < size;
}
