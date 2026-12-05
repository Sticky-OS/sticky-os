// Compact MIT-licensed QR code encoder (ISO/IEC 18004, Versions 1..10,
// UTF-8 byte mode) plus WiFi QR payload builder and QR card config parser.
//
// Copyright (c) 2026 Sticky OS contributors
// Released under the MIT Licence (see LICENSE).
#include "qr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

// ISO/IEC 18004 Table 9 for Versions 1..10.
// Indexed by [version - 1].
static const uint16_t TOTAL_CW[QR_MAX_VERSION] = {
    26, 44, 70, 100, 134, 172, 196, 242, 292, 346,
};

// EC codewords per block: [ecc][version - 1], ecc = L(0), M(1), Q(2), H(3).
static const uint8_t EC_PER_BLOCK[4][QR_MAX_VERSION] = {
    {7, 10, 15, 20, 26, 18, 20, 24, 30, 18},   // L
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26},  // M
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24},  // Q
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28},  // H
};

// Number of RS blocks: [ecc][version - 1].
static const uint8_t NUM_BLOCKS[4][QR_MAX_VERSION] = {
    {1, 1, 1, 1, 1, 2, 2, 2, 2, 4},  // L
    {1, 1, 1, 2, 2, 4, 4, 4, 5, 5},  // M
    {1, 1, 2, 2, 4, 4, 6, 6, 8, 8},  // Q
    {1, 1, 2, 4, 4, 4, 5, 6, 8, 8},  // H
};

// Format info 2-bit ECC indicator: L=1, M=0, Q=3, H=2.
static const uint8_t ECC_FMT_BITS[4] = {1, 0, 3, 2};

static const int MAX_TOTAL_CW = 346;  // Version 10
static const int MAX_DATA_CW = 274;   // Version 10 ECC-L
static const int MAX_EC_DEG = 30;     // Max EC codewords per block across V1..V10

static inline bool getBit(const uint8_t *buf, int size, int x, int y) {
  int idx = y * size + x;
  return (buf[idx >> 3] >> (idx & 7)) & 1;
}

static inline void setBit(uint8_t *buf, int size, int x, int y, bool dark) {
  int idx = y * size + x;
  if (dark) buf[idx >> 3] |= (uint8_t)(1u << (idx & 7));
  else buf[idx >> 3] &= (uint8_t)~(1u << (idx & 7));
}

static inline void setFunc(uint8_t *modules, uint8_t *isFunc, int size, int x, int y, bool dark) {
  if (x < 0 || y < 0 || x >= size || y >= size) return;
  setBit(modules, size, x, y, dark);
  setBit(isFunc, size, x, y, true);
}

// GF(256) multiplication modulo x^8 + x^4 + x^3 + x^2 + 1 (0x11D).
static uint8_t gfMul(uint8_t x, uint8_t y) {
  int z = 0;
  for (int i = 7; i >= 0; i--) {
    z = (z << 1) ^ ((z >> 7) * 0x11D);
    z ^= ((y >> i) & 1) * x;
  }
  return (uint8_t)z;
}

// Computes the Reed-Solomon generator polynomial of degree `deg` (leading 1 implicit).
static void rsGenerator(int deg, uint8_t *gen) {
  memset(gen, 0, (size_t)deg);
  gen[deg - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < deg; i++) {
    for (int j = 0; j < deg; j++) {
      gen[j] = gfMul(gen[j], root);
      if (j + 1 < deg) gen[j] ^= gen[j + 1];
    }
    root = gfMul(root, 0x02);
  }
}

// Computes `deg` Reed-Solomon remainder bytes for `data[0..dataLen-1]`.
static void rsRemainder(const uint8_t *data, int dataLen, const uint8_t *gen, int deg, uint8_t *rem) {
  memset(rem, 0, (size_t)deg);
  for (int i = 0; i < dataLen; i++) {
    uint8_t factor = data[i] ^ rem[0];
    memmove(rem, rem + 1, (size_t)(deg - 1));
    rem[deg - 1] = 0;
    for (int j = 0; j < deg; j++) rem[j] ^= gfMul(gen[j], factor);
  }
}

static void drawFinder(uint8_t *modules, uint8_t *isFunc, int size, int cx, int cy) {
  for (int dy = -4; dy <= 4; dy++) {
    for (int dx = -4; dx <= 4; dx++) {
      int x = cx + dx, y = cy + dy;
      if (x < 0 || y < 0 || x >= size || y >= size) continue;
      int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
      bool dark = (dist != 2 && dist != 4);
      setFunc(modules, isFunc, size, x, y, dark);
    }
  }
}

static void drawAlignment(uint8_t *modules, uint8_t *isFunc, int size, int cx, int cy) {
  for (int dy = -2; dy <= 2; dy++) {
    for (int dx = -2; dx <= 2; dx++) {
      int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
      setFunc(modules, isFunc, size, cx + dx, cy + dy, dist != 1);
    }
  }
}

static void drawFormatBits(uint8_t *modules, uint8_t *isFunc, int size, QrEcc ecc, int mask) {
  int data = (ECC_FMT_BITS[ecc] << 3) | (mask & 7);
  int rem = data;
  for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  int bits = ((data << 10) | rem) ^ 0x5412;

  // Copy 1: around top-left finder
  for (int i = 0; i <= 5; i++) setFunc(modules, isFunc, size, 8, i, ((bits >> i) & 1) != 0);
  setFunc(modules, isFunc, size, 8, 7, ((bits >> 6) & 1) != 0);
  setFunc(modules, isFunc, size, 8, 8, ((bits >> 7) & 1) != 0);
  setFunc(modules, isFunc, size, 7, 8, ((bits >> 8) & 1) != 0);
  for (int i = 9; i < 15; i++) setFunc(modules, isFunc, size, 14 - i, 8, ((bits >> i) & 1) != 0);

  // Copy 2: top-right and bottom-left
  for (int i = 0; i < 8; i++) setFunc(modules, isFunc, size, size - 1 - i, 8, ((bits >> i) & 1) != 0);
  for (int i = 8; i < 15; i++) setFunc(modules, isFunc, size, 8, size - 15 + i, ((bits >> i) & 1) != 0);

  // Always dark module
  setFunc(modules, isFunc, size, 8, size - 8, true);
}

static void drawVersionBits(uint8_t *modules, uint8_t *isFunc, int size, int version) {
  if (version < 7) return;
  int rem = version;
  for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
  int bits = (version << 12) | rem;
  for (int i = 0; i < 18; i++) {
    bool dark = ((bits >> i) & 1) != 0;
    int a = size - 11 + (i % 3);
    int b = i / 3;
    setFunc(modules, isFunc, size, a, b, dark);
    setFunc(modules, isFunc, size, b, a, dark);
  }
}

static void drawFunctionPatterns(uint8_t *modules, uint8_t *isFunc, int size, int version, QrEcc ecc) {
  // Timing patterns
  for (int i = 0; i < size; i++) {
    setFunc(modules, isFunc, size, 6, i, (i & 1) == 0);
    setFunc(modules, isFunc, size, i, 6, (i & 1) == 0);
  }

  // Three 7x7 finder patterns with 1-module separators
  drawFinder(modules, isFunc, size, 3, 3);
  drawFinder(modules, isFunc, size, size - 4, 3);
  drawFinder(modules, isFunc, size, 3, size - 4);

  // Alignment patterns (V2..V6: 2 positions -> 1 pattern; V7..V10: 3 positions -> 6 patterns)
  if (version >= 2) {
    int pos[3];
    int nPos = (version >= 7) ? 3 : 2;
    pos[0] = 6;
    pos[nPos - 1] = size - 7;
    if (nPos == 3) pos[1] = (pos[0] + pos[2]) / 2;
    for (int i = 0; i < nPos; i++) {
      for (int j = 0; j < nPos; j++) {
        if ((i == 0 && j == 0) || (i == 0 && j == nPos - 1) || (i == nPos - 1 && j == 0)) continue;
        drawAlignment(modules, isFunc, size, pos[i], pos[j]);
      }
    }
  }

  // Reserve format and version info areas
  drawFormatBits(modules, isFunc, size, ecc, 0);
  drawVersionBits(modules, isFunc, size, version);
}

static void drawCodewords(uint8_t *modules, const uint8_t *isFunc, int size, const uint8_t *cw, int cwLen) {
  int bitIdx = 0;
  int totalBits = cwLen * 8;
  for (int right = size - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;  // skip vertical timing column
    for (int vert = 0; vert < size; vert++) {
      for (int j = 0; j < 2; j++) {
        int x = right - j;
        bool upward = (((right + 1) & 2) == 0);
        int y = upward ? (size - 1 - vert) : vert;
        if (!getBit(isFunc, size, x, y) && bitIdx < totalBits) {
          bool dark = ((cw[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1) != 0;
          setBit(modules, size, x, y, dark);
          bitIdx++;
        }
      }
    }
  }
}

static inline bool maskBit(int mask, int r, int c) {
  switch (mask) {
    case 0: return ((r + c) % 2) == 0;
    case 1: return (r % 2) == 0;
    case 2: return (c % 3) == 0;
    case 3: return ((r + c) % 3) == 0;
    case 4: return ((r / 2 + c / 3) % 2) == 0;
    case 5: return ((r * c) % 2 + (r * c) % 3) == 0;
    case 6: return (((r * c) % 2 + (r * c) % 3) % 2) == 0;
    case 7: return (((r + c) % 2 + (r * c) % 3) % 2) == 0;
    default: return false;
  }
}

static void applyMask(uint8_t *modules, const uint8_t *isFunc, int size, int mask) {
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      if (!getBit(isFunc, size, x, y) && maskBit(mask, y, x)) {
        setBit(modules, size, x, y, !getBit(modules, size, x, y));
      }
    }
  }
}

static int finderPenaltyCountPatterns(const int runHistory[7]) {
  int n = runHistory[1];
  bool core = n > 0 && runHistory[2] == n && runHistory[3] == n * 3 && runHistory[4] == n && runHistory[5] == n;
  return (core && runHistory[0] >= n * 4 && runHistory[6] >= n ? 1 : 0) +
         (core && runHistory[6] >= n * 4 && runHistory[0] >= n ? 1 : 0);
}

static void finderPenaltyAddHistory(int currentRunLen, int runHistory[7]) {
  memmove(runHistory + 1, runHistory, 6 * sizeof(int));
  runHistory[0] = currentRunLen;
}

static int finderPenaltyTerminate(bool currentColor, int currentRunLen, int runHistory[7], int size) {
  if (currentColor) {
    finderPenaltyAddHistory(currentRunLen, runHistory);
    currentRunLen = 0;
  }
  currentRunLen += size;
  finderPenaltyAddHistory(currentRunLen, runHistory);
  return finderPenaltyCountPatterns(runHistory);
}

// ISO/IEC 18004 Section 7.8.3.1 penalty score for evaluating masks.
static int penaltyScore(const uint8_t *modules, int size) {
  int result = 0;

  // Adjacent modules in row having same color + finder-like patterns in rows
  for (int y = 0; y < size; y++) {
    bool runColor = false;
    int runX = 0;
    int runHistory[7] = {};
    for (int x = 0; x < size; x++) {
      bool c = getBit(modules, size, x, y);
      if (c == runColor) {
        runX++;
        if (runX == 5) result += 3;
        else if (runX > 5) result += 1;
      } else {
        if (runX > 0) {
          if (runHistory[0] == 0) runX += size;
          finderPenaltyAddHistory(runX, runHistory);
          if (!runColor) result += finderPenaltyCountPatterns(runHistory) * 40;
        }
        runColor = c;
        runX = 1;
      }
    }
    if (runHistory[0] == 0) runX += size;
    result += finderPenaltyTerminate(runColor, runX, runHistory, size) * 40;
  }

  // Adjacent modules in column having same color + finder-like patterns in columns
  for (int x = 0; x < size; x++) {
    bool runColor = false;
    int runY = 0;
    int runHistory[7] = {};
    for (int y = 0; y < size; y++) {
      bool c = getBit(modules, size, x, y);
      if (c == runColor) {
        runY++;
        if (runY == 5) result += 3;
        else if (runY > 5) result += 1;
      } else {
        if (runY > 0) {
          if (runHistory[0] == 0) runY += size;
          finderPenaltyAddHistory(runY, runHistory);
          if (!runColor) result += finderPenaltyCountPatterns(runHistory) * 40;
        }
        runColor = c;
        runY = 1;
      }
    }
    if (runHistory[0] == 0) runY += size;
    result += finderPenaltyTerminate(runColor, runY, runHistory, size) * 40;
  }

  // 2x2 blocks of same color
  for (int y = 0; y < size - 1; y++) {
    for (int x = 0; x < size - 1; x++) {
      bool c = getBit(modules, size, x, y);
      if (c == getBit(modules, size, x + 1, y) && c == getBit(modules, size, x, y + 1) &&
          c == getBit(modules, size, x + 1, y + 1)) {
        result += 3;
      }
    }
  }

  // Balance of dark and light modules
  int dark = 0;
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++)
      if (getBit(modules, size, x, y)) dark++;
  int total = size * size;
  int k = (abs(dark * 20 - total * 10) + total - 1) / total - 1;
  if (k > 0) result += k * 10;

  return result;
}

static bool validUtf8Line(const char *s, size_t len) {
  const uint8_t *p = (const uint8_t *)s;
  for (size_t i = 0; i < len;) {
    uint8_t c = p[i];
    if (c < 0x20 || c == 0x7F) return false;
    int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (extra < 0 || i + (size_t)extra >= len) return false;
    for (int j = 1; j <= extra; j++)
      if ((p[i + j] & 0xC0) != 0x80) return false;
    i += (size_t)extra + 1;
  }
  return true;
}

static void trimRange(const char *s, size_t &start, size_t &end) {
  while (start < end && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')) start++;
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) end--;
}

static void setErr(char *err, size_t cap, const char *msg) {
  if (!err || !cap) return;
  size_t n = strlen(msg);
  if (n >= cap) n = cap - 1;
  memcpy(err, msg, n);
  err[n] = '\0';
}

}  // namespace

int qrMaxBytes(int version, QrEcc ecc) {
  if (version < QR_MIN_VERSION || version > QR_MAX_VERSION || (unsigned)ecc > 3u) return 0;
  int totalCW = TOTAL_CW[version - 1];
  int dataCW = totalCW - (int)EC_PER_BLOCK[ecc][version - 1] * (int)NUM_BLOCKS[ecc][version - 1];
  int headerBits = (version >= 10) ? 20 : 12;  // 4-bit mode + 8/16-bit byte count
  int availBits = dataCW * 8 - headerBits;
  return availBits > 0 ? availBits / 8 : 0;
}

bool qrEncodeBytes(const uint8_t *data, size_t len, QrCode &out, QrEcc ecc) {
  out = QrCode{};
  if (!data || len == 0 || (unsigned)ecc > 3u) return false;

  // Choose smallest version 1..10 that fits `len` bytes in Byte mode.
  int version = 0;
  for (int v = QR_MIN_VERSION; v <= QR_MAX_VERSION; v++) {
    if ((int)len <= qrMaxBytes(v, ecc)) {
      version = v;
      break;
    }
  }
  if (!version) return false;

  int size = version * 4 + 17;
  int totalCW = TOTAL_CW[version - 1];
  int ecPerBlock = EC_PER_BLOCK[ecc][version - 1];
  int numBlocks = NUM_BLOCKS[ecc][version - 1];
  int dataCW = totalCW - ecPerBlock * numBlocks;

  // 1. Pack Byte-mode bitstream into dataBuf[0..dataCW-1].
  uint8_t dataBuf[MAX_DATA_CW] = {};
  int bitPos = 0;
  auto appendBits = [&](uint32_t val, int nBits) {
    for (int i = nBits - 1; i >= 0; i--) {
      if ((val >> i) & 1u) dataBuf[bitPos >> 3] |= (uint8_t)(1u << (7 - (bitPos & 7)));
      bitPos++;
    }
  };
  appendBits(0x4, 4);                                // Byte mode indicator
  appendBits((uint32_t)len, version >= 10 ? 16 : 8);  // Character count indicator
  for (size_t i = 0; i < len; i++) appendBits(data[i], 8);

  // Terminator (up to 4 zero bits) and pad to byte boundary (bits already 0).
  int capBits = dataCW * 8;
  int term = capBits - bitPos;
  if (term > 4) term = 4;
  bitPos += term;
  bitPos = (bitPos + 7) & ~7;

  // Pad codewords alternating 0xEC, 0x11.
  uint8_t pad = 0xEC;
  for (int i = bitPos >> 3; i < dataCW; i++) {
    dataBuf[i] = pad;
    pad ^= (0xEC ^ 0x11);
  }

  // 2. Reed-Solomon ECC per block and interleaving into codewords[0..totalCW-1].
  uint8_t codewords[MAX_TOTAL_CW] = {};
  uint8_t rsGen[MAX_EC_DEG];
  uint8_t rsRem[MAX_EC_DEG];
  rsGenerator(ecPerBlock, rsGen);

  int numShortBlocks = numBlocks - (totalCW % numBlocks);
  int shortBlockLen = totalCW / numBlocks;
  int shortDataLen = shortBlockLen - ecPerBlock;
  int longDataLen = shortDataLen + 1;

  int dataOff = 0;
  for (int b = 0; b < numBlocks; b++) {
    int bDataLen = (b < numShortBlocks) ? shortDataLen : longDataLen;
    rsRemainder(dataBuf + dataOff, bDataLen, rsGen, ecPerBlock, rsRem);

    // Interleave data bytes
    for (int i = 0; i < bDataLen; i++) {
      int dst;
      if (i < shortDataLen) dst = i * numBlocks + b;
      else dst = shortDataLen * numBlocks + (b - numShortBlocks);
      codewords[dst] = dataBuf[dataOff + i];
    }
    // Interleave ECC bytes
    for (int i = 0; i < ecPerBlock; i++) {
      codewords[dataCW + i * numBlocks + b] = rsRem[i];
    }
    dataOff += bDataLen;
  }

  // 3. Draw function patterns and place codewords.
  uint8_t isFunc[QR_MAX_BITS_BYTES] = {};
  memset(out.bits, 0, sizeof(out.bits));
  drawFunctionPatterns(out.bits, isFunc, size, version, ecc);
  drawCodewords(out.bits, isFunc, size, codewords, totalCW);

  // 4. Evaluate all 8 masks in place (XOR apply/unapply saves 407 bytes of stack).
  int bestMask = 0;
  int bestPenalty = 0x7FFFFFFF;
  for (int mask = 0; mask < 8; mask++) {
    applyMask(out.bits, isFunc, size, mask);
    drawFormatBits(out.bits, isFunc, size, ecc, mask);
    int p = penaltyScore(out.bits, size);
    if (p < bestPenalty) {
      bestPenalty = p;
      bestMask = mask;
    }
    applyMask(out.bits, isFunc, size, mask);  // undo
  }

  // Apply winning mask and final format bits.
  applyMask(out.bits, isFunc, size, bestMask);
  drawFormatBits(out.bits, isFunc, size, ecc, bestMask);

  out.version = version;
  out.size = size;
  out.ecc = ecc;
  return true;
}

bool qrEncode(const char *text, QrCode &out, QrEcc ecc) {
  if (!text) return out = QrCode{}, false;
  return qrEncodeBytes((const uint8_t *)text, strlen(text), out, ecc);
}

bool qrEncodeAuto(const char *text, QrCode &out) {
  if (!text) return out = QrCode{}, false;
  size_t len = strlen(text);
  if (qrEncodeBytes((const uint8_t *)text, len, out, QR_ECC_MED)) return true;
  return qrEncodeBytes((const uint8_t *)text, len, out, QR_ECC_LOW);
}

// ------------------------------------------------------------ WiFi QR payload

bool qrValidWifiAuth(const char *auth) {
  if (!auth) return false;
  return !strcmp(auth, "WPA") || !strcmp(auth, "WEP") || !strcmp(auth, "nopass");
}

bool qrWifiEscape(const char *in, char *out, size_t outCap) {
  if (!out || outCap == 0) return false;
  if (!in) {
    out[0] = '\0';
    return true;
  }
  size_t w = 0;
  for (size_t i = 0; in[i]; i++) {
    char c = in[i];
    bool esc = (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"');
    if (w + (esc ? 2u : 1u) >= outCap) return false;
    if (esc) out[w++] = '\\';
    out[w++] = c;
  }
  out[w] = '\0';
  return true;
}

bool qrWifiPayload(const char *ssid, const char *pass, const char *auth, bool hidden, char *out, size_t outCap) {
  if (!out || outCap == 0) return false;
  out[0] = '\0';
  if (!ssid || !ssid[0]) return false;
  size_t ssidLen = strlen(ssid);
  if (ssidLen > (size_t)QR_WIFI_SSID_MAX || !validUtf8Line(ssid, ssidLen)) return false;

  const char *a = (auth && auth[0]) ? auth : "WPA";
  if (!qrValidWifiAuth(a)) return false;

  const char *p = (!strcmp(a, "nopass") || !pass) ? "" : pass;
  size_t passLen = strlen(p);
  if (passLen > (size_t)QR_WIFI_PASS_MAX || !validUtf8Line(p, passLen)) return false;

  char escSsid[QR_WIFI_SSID_MAX * 2 + 1];
  char escPass[QR_WIFI_PASS_MAX * 2 + 1];
  if (!qrWifiEscape(ssid, escSsid, sizeof(escSsid))) return false;
  if (!qrWifiEscape(p, escPass, sizeof(escPass))) return false;

  int n = snprintf(out, outCap, "WIFI:T:%s;S:%s;P:%s;H:%s;;", a, escSsid, escPass, hidden ? "true" : "false");
  return n > 0 && (size_t)n < outCap;
}

// ------------------------------------------------------------ QR cards config

int qrParseCards(const char *value, QrCard *out, int maxCards) {
  if (!value || !out || maxCards <= 0) return 0;
  int count = 0;
  const char *p = value;
  while (*p && count < maxCards) {
    const char *nl = strchr(p, '\n');
    size_t lineLen = nl ? (size_t)(nl - p) : strlen(p);
    size_t s = 0, e = lineLen;
    trimRange(p, s, e);
    if (s < e) {
      const char *bar = (const char *)memchr(p + s, '|', e - s);
      size_t ls = 0, le = 0, ps = s, pe = e;
      if (bar) {
        ls = s;
        le = (size_t)(bar - p);
        trimRange(p, ls, le);
        ps = (size_t)(bar - p) + 1;
        pe = e;
        trimRange(p, ps, pe);
      }
      if (ps < pe) {
        size_t lCopy = le - ls;
        if (lCopy > (size_t)QR_CARD_LABEL_MAX) lCopy = (size_t)QR_CARD_LABEL_MAX;
        size_t pCopy = pe - ps;
        if (pCopy > (size_t)QR_CARD_PAYLOAD_MAX) pCopy = (size_t)QR_CARD_PAYLOAD_MAX;
        memcpy(out[count].label, p + ls, lCopy);
        out[count].label[lCopy] = '\0';
        memcpy(out[count].payload, p + ps, pCopy);
        out[count].payload[pCopy] = '\0';
        count++;
      }
    }
    p = nl ? nl + 1 : p + lineLen;
  }
  return count;
}

bool qrValidateCards(const char *value, char *err, size_t errCap) {
  if (err && errCap) err[0] = '\0';
  if (!value || !value[0]) return true;
  int count = 0;
  const char *p = value;
  while (*p) {
    const char *nl = strchr(p, '\n');
    size_t lineLen = nl ? (size_t)(nl - p) : strlen(p);
    size_t s = 0, e = lineLen;
    trimRange(p, s, e);
    if (s < e) {
      count++;
      if (count > QR_MAX_CARDS) {
        char buf[64];
        snprintf(buf, sizeof(buf), "qr.cards: at most %d cards", QR_MAX_CARDS);
        setErr(err, errCap, buf);
        return false;
      }
      const char *bar = (const char *)memchr(p + s, '|', e - s);
      size_t ls = 0, le = 0, ps = s, pe = e;
      if (bar) {
        ls = s;
        le = (size_t)(bar - p);
        trimRange(p, ls, le);
        ps = (size_t)(bar - p) + 1;
        pe = e;
        trimRange(p, ps, pe);
      }
      if (le - ls > (size_t)QR_CARD_LABEL_MAX || !validUtf8Line(p + ls, le - ls)) {
        char buf[80];
        snprintf(buf, sizeof(buf), "qr.cards: a label is at most %d bytes, on one line", QR_CARD_LABEL_MAX);
        setErr(err, errCap, buf);
        return false;
      }
      if (ps >= pe) {
        setErr(err, errCap, "qr.cards: each card needs a URL or text after |");
        return false;
      }
      if (pe - ps > (size_t)QR_CARD_PAYLOAD_MAX || !validUtf8Line(p + ps, pe - ps)) {
        char buf[80];
        snprintf(buf, sizeof(buf), "qr.cards: text or URL is 1..%d bytes, on one line", QR_CARD_PAYLOAD_MAX);
        setErr(err, errCap, buf);
        return false;
      }
    }
    p = nl ? nl + 1 : p + lineLen;
  }
  return true;
}

bool qrNormalizeCards(const char *value, char *out, size_t outCap) {
  if (!out || outCap == 0) return false;
  out[0] = '\0';
  if (!value || !value[0]) return true;
  int count = 0;
  size_t w = 0;
  const char *p = value;
  while (*p && count < QR_MAX_CARDS) {
    const char *nl = strchr(p, '\n');
    size_t lineLen = nl ? (size_t)(nl - p) : strlen(p);
    size_t s = 0, e = lineLen;
    trimRange(p, s, e);
    if (s < e) {
      const char *bar = (const char *)memchr(p + s, '|', e - s);
      size_t ls = 0, le = 0, ps = s, pe = e;
      if (bar) {
        ls = s;
        le = (size_t)(bar - p);
        trimRange(p, ls, le);
        ps = (size_t)(bar - p) + 1;
        pe = e;
        trimRange(p, ps, pe);
      }
      if (ps < pe) {
        size_t ll = le - ls;
        if (ll > (size_t)QR_CARD_LABEL_MAX) ll = (size_t)QR_CARD_LABEL_MAX;
        size_t pl = pe - ps;
        if (pl > (size_t)QR_CARD_PAYLOAD_MAX) pl = (size_t)QR_CARD_PAYLOAD_MAX;
        bool hasBar = memchr(p + ps, '|', pl) != nullptr;
        if (count > 0) {
          if (w + 1 >= outCap) return false;
          out[w++] = '\n';
        }
        if (ll > 0 || hasBar) {
          if (w + ll + 1 >= outCap) return false;
          memcpy(out + w, p + ls, ll);
          w += ll;
          out[w++] = '|';
        }
        if (w + pl >= outCap) return false;
        memcpy(out + w, p + ps, pl);
        w += pl;
        count++;
      }
    }
    p = nl ? nl + 1 : p + lineLen;
  }
  out[w] = '\0';
  return true;
}
