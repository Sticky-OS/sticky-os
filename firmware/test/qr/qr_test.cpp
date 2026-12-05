// Host-side tests for qr.cpp:
//  - WiFi QR payload escaping (\ ; , : "), open networks (nopass), hidden flag, validation
//  - QR code matrix generation (V1..V10, ECC L/M/Q/H, auto, UTF-8, oversized rejection)
//  - Independent ISO/IEC 18004 verification: finder/timing/alignment/dark-module patterns,
//    both format & version BCH copies, unmasking, de-interleaving, Reed-Solomon syndromes,
//    and full byte-mode payload round-trip decoding
//  - QR cards config parsing, validation, and normalization
#include "qr.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

static int failed = 0;
#define CHECK(cond, msg)                                                      \
  do {                                                                        \
    if (!(cond)) {                                                            \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);           \
      failed++;                                                               \
    }                                                                         \
  } while (0)

// ------------------------------------------------ independent QR verifier

static const uint16_t V_TOTAL_CW[10] = {26, 44, 70, 100, 134, 172, 196, 242, 292, 346};
static const uint8_t V_EC_PER_BLK[4][10] = {
    {7, 10, 15, 20, 26, 18, 20, 24, 30, 18},
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26},
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24},
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28},
};
static const uint8_t V_NUM_BLK[4][10] = {
    {1, 1, 1, 1, 1, 2, 2, 2, 2, 4},
    {1, 1, 1, 2, 2, 4, 4, 4, 5, 5},
    {1, 1, 2, 2, 4, 4, 6, 6, 8, 8},
    {1, 1, 2, 4, 4, 4, 5, 6, 8, 8},
};

static uint8_t gfMulTest(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  for (int i = 0; i < 8; i++) {
    if (b & 1) r ^= a;
    bool hi = (a & 0x80) != 0;
    a <<= 1;
    if (hi) a ^= 0x1D;
    b >>= 1;
  }
  return r;
}

static uint8_t gfPowTest(uint8_t base, int exp) {
  uint8_t r = 1;
  for (int i = 0; i < exp; i++) r = gfMulTest(r, base);
  return r;
}

static bool maskCond(int mask, int r, int c) {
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

// Verifies structural validity, BCH format/version, RS syndromes, and decodes payload.
static bool verifyAndDecode(const QrCode &qr, std::string &decodedOut) {
  if (!qr.ok()) return false;
  int n = qr.size;
  int v = qr.version;

  // 1. Check all three 7x7 finder patterns + 1-module white separators.
  int finders[3][2] = {{3, 3}, {n - 4, 3}, {3, n - 4}};
  for (auto &f : finders) {
    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        int x = f[0] + dx, y = f[1] + dy;
        if (x < 0 || y < 0 || x >= n || y >= n) continue;
        int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
        bool want = (d != 2 && d != 4);
        if (qr.get(x, y) != want) return false;
      }
    }
  }

  // 2. Check timing patterns between separators (8..n-9).
  for (int i = 8; i <= n - 9; i++) {
    bool want = (i % 2) == 0;
    if (qr.get(i, 6) != want) return false;
    if (qr.get(6, i) != want) return false;
  }

  // 3. Check dark module.
  if (!qr.get(8, n - 8)) return false;

  // 4. Check alignment patterns (V2..V10) and build function-module map.
  std::vector<bool> isFunc((size_t)(n * n), false);
  auto markFunc = [&](int x, int y) {
    if (x >= 0 && y >= 0 && x < n && y < n) isFunc[(size_t)(y * n + x)] = true;
  };
  for (int i = 0; i < n; i++) markFunc(6, i), markFunc(i, 6);
  for (auto &f : finders)
    for (int dy = -4; dy <= 4; dy++)
      for (int dx = -4; dx <= 4; dx++) markFunc(f[0] + dx, f[1] + dy);
  if (v >= 2) {
    int pos[3], nPos = v >= 7 ? 3 : 2;
    pos[0] = 6;
    pos[nPos - 1] = n - 7;
    if (nPos == 3) pos[1] = (pos[0] + pos[2]) / 2;
    for (int i = 0; i < nPos; i++) {
      for (int j = 0; j < nPos; j++) {
        if ((i == 0 && j == 0) || (i == 0 && j == nPos - 1) || (i == nPos - 1 && j == 0)) continue;
        for (int dy = -2; dy <= 2; dy++) {
          for (int dx = -2; dx <= 2; dx++) {
            int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            if (qr.get(pos[i] + dx, pos[j] + dy) != (d != 1)) return false;
            markFunc(pos[i] + dx, pos[j] + dy);
          }
        }
      }
    }
  }

  // 5. Read and verify both format info copies + BCH(15, 5).
  int fmt1 = 0, fmt2 = 0;
  for (int i = 0; i <= 5; i++) fmt1 |= (qr.get(8, i) ? 1 : 0) << i, markFunc(8, i);
  fmt1 |= (qr.get(8, 7) ? 1 : 0) << 6;
  fmt1 |= (qr.get(8, 8) ? 1 : 0) << 7;
  fmt1 |= (qr.get(7, 8) ? 1 : 0) << 8;
  markFunc(8, 7), markFunc(8, 8), markFunc(7, 8);
  for (int i = 9; i < 15; i++) fmt1 |= (qr.get(14 - i, 8) ? 1 : 0) << i, markFunc(14 - i, 8);

  for (int i = 0; i < 8; i++) fmt2 |= (qr.get(n - 1 - i, 8) ? 1 : 0) << i, markFunc(n - 1 - i, 8);
  for (int i = 8; i < 15; i++) fmt2 |= (qr.get(8, n - 15 + i) ? 1 : 0) << i, markFunc(8, n - 15 + i);
  markFunc(8, n - 8);

  if (fmt1 != fmt2) return false;
  int rawFmt = fmt1 ^ 0x5412;
  int fmtData = rawFmt >> 10;
  int fmtRem = fmtData;
  for (int i = 0; i < 10; i++) fmtRem = (fmtRem << 1) ^ ((fmtRem >> 9) * 0x537);
  if (((fmtData << 10) | fmtRem) != rawFmt) return false;
  int eccBits = (fmtData >> 3) & 3;
  int mask = fmtData & 7;
  static const int FMT_TO_ECC[4] = {1, 0, 3, 2};  // 0->M, 1->L, 2->H, 3->Q
  int ecc = FMT_TO_ECC[eccBits];
  if (ecc != (int)qr.ecc) return false;

  // 6. Read and verify both version info copies (V7..V10) + BCH(18, 6).
  if (v >= 7) {
    int ver1 = 0, ver2 = 0;
    for (int i = 0; i < 18; i++) {
      int a = n - 11 + (i % 3), b = i / 3;
      ver1 |= (qr.get(a, b) ? 1 : 0) << i;
      ver2 |= (qr.get(b, a) ? 1 : 0) << i;
      markFunc(a, b);
      markFunc(b, a);
    }
    if (ver1 != ver2) return false;
    int verData = ver1 >> 12;
    if (verData != v) return false;
    int verRem = verData;
    for (int i = 0; i < 12; i++) verRem = (verRem << 1) ^ ((verRem >> 11) * 0x1F25);
    if (((verData << 12) | verRem) != ver1) return false;
  }

  // 7. Extract and unmask raw codewords.
  int totalCW = V_TOTAL_CW[v - 1];
  int ecPerBlk = V_EC_PER_BLK[ecc][v - 1];
  int numBlk = V_NUM_BLK[ecc][v - 1];
  int dataCW = totalCW - ecPerBlk * numBlk;

  std::vector<uint8_t> cw((size_t)totalCW, 0);
  int bitIdx = 0;
  for (int right = n - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < n; vert++) {
      for (int j = 0; j < 2; j++) {
        int x = right - j;
        bool upward = (((right + 1) & 2) == 0);
        int y = upward ? (n - 1 - vert) : vert;
        if (!isFunc[(size_t)(y * n + x)] && bitIdx < totalCW * 8) {
          bool dark = qr.get(x, y) ^ maskCond(mask, y, x);
          if (dark) cw[(size_t)(bitIdx >> 3)] |= (uint8_t)(1u << (7 - (bitIdx & 7)));
          bitIdx++;
        }
      }
    }
  }
  if (bitIdx != totalCW * 8) return false;

  // 8. De-interleave blocks and verify Reed-Solomon syndromes == 0 for every block!
  int numShort = numBlk - (totalCW % numBlk);
  int shortLen = totalCW / numBlk;
  int shortData = shortLen - ecPerBlk;

  std::vector<uint8_t> dataStream;
  dataStream.reserve((size_t)dataCW);
  for (int b = 0; b < numBlk; b++) {
    int bData = (b < numShort) ? shortData : (shortData + 1);
    std::vector<uint8_t> block((size_t)(bData + ecPerBlk));
    for (int i = 0; i < bData; i++) {
      int src = (i < shortData) ? (i * numBlk + b) : (shortData * numBlk + (b - numShort));
      block[(size_t)i] = cw[(size_t)src];
      dataStream.push_back(cw[(size_t)src]);
    }
    for (int i = 0; i < ecPerBlk; i++) {
      block[(size_t)(bData + i)] = cw[(size_t)(dataCW + i * numBlk + b)];
    }
    // Evaluate polynomial at roots alpha^0 .. alpha^(ecPerBlk-1). Every syndrome must be 0!
    for (int r = 0; r < ecPerBlk; r++) {
      uint8_t root = gfPowTest(2, r);
      uint8_t val = 0;
      for (uint8_t byte : block) val = gfMulTest(val, root) ^ byte;
      if (val != 0) return false;
    }
  }

  // 9. Decode Byte mode payload.
  int pos = 0;
  auto readBits = [&](int k) -> uint32_t {
    uint32_t out = 0;
    for (int i = 0; i < k; i++) {
      out = (out << 1) | ((dataStream[(size_t)(pos >> 3)] >> (7 - (pos & 7))) & 1u);
      pos++;
    }
    return out;
  };
  uint32_t mode = readBits(4);
  if (mode != 0x4) return false;
  uint32_t len = readBits(v >= 10 ? 16 : 8);
  decodedOut.clear();
  for (uint32_t i = 0; i < len; i++) decodedOut.push_back((char)readBits(8));
  return true;
}

// ---------------------------------------------------------------- tests

static void testWifiEscaping() {
  char out[QR_WIFI_PAYLOAD_MAX];

  // Basic WPA network
  CHECK(qrWifiPayload("Guest-WiFi", "s3cr3tpass", "WPA", false, out, sizeof(out)), "basic WPA");
  CHECK(strcmp(out, "WIFI:T:WPA;S:Guest-WiFi;P:s3cr3tpass;H:false;;") == 0, "basic WPA string");

  // All 5 ZXing special characters: \ ; , : "
  CHECK(qrWifiPayload("A\\B;C,D:E\"F", "p\\;,: \"!", "WPA", true, out, sizeof(out)), "special chars");
  CHECK(strcmp(out, "WIFI:T:WPA;S:A\\\\B\\;C\\,D\\:E\\\"F;P:p\\\\\\;\\,\\: \\\"!;H:true;;") == 0,
        "special chars exact escape");

  // Open network (nopass) strips password even if one was passed
  CHECK(qrWifiPayload("CafeFree", "ignored-pass", "nopass", false, out, sizeof(out)), "open nopass");
  CHECK(strcmp(out, "WIFI:T:nopass;S:CafeFree;P:;H:false;;") == 0, "nopass omits password");

  // WEP + UTF-8 SSID
  CHECK(qrWifiPayload("Küche ☕", "12345", "WEP", false, out, sizeof(out)), "WEP UTF-8");
  CHECK(strcmp(out, "WIFI:T:WEP;S:Küche ☕;P:12345;H:false;;") == 0, "WEP UTF-8 exact");

  // Empty auth defaults to WPA
  CHECK(qrWifiPayload("Home", "pass1234", "", false, out, sizeof(out)), "empty auth defaults WPA");
  CHECK(strcmp(out, "WIFI:T:WPA;S:Home;P:pass1234;H:false;;") == 0, "empty auth -> WPA");

  // Validation failures
  CHECK(!qrWifiPayload("", "pass1234", "WPA", false, out, sizeof(out)), "empty ssid rejected");
  CHECK(!qrWifiPayload(nullptr, "pass1234", "WPA", false, out, sizeof(out)), "null ssid rejected");
  std::string longSsid(33, 'a');
  CHECK(!qrWifiPayload(longSsid.c_str(), "pass1234", "WPA", false, out, sizeof(out)), "33-byte ssid rejected");
  std::string maxSsid(32, 'a');
  std::string maxPass(64, 'b');
  CHECK(qrWifiPayload(maxSsid.c_str(), maxPass.c_str(), "WPA", false, out, sizeof(out)), "32-byte ssid + 64-byte pass ok");
  std::string overPass(65, 'b');
  CHECK(!qrWifiPayload("Home", overPass.c_str(), "WPA", false, out, sizeof(out)), "65-byte pass rejected");
  CHECK(!qrWifiPayload("Home", "pass1234", "WPA2", false, out, sizeof(out)), "invalid auth rejected");
  CHECK(!qrWifiPayload("Home\nEvil", "pass1234", "WPA", false, out, sizeof(out)), "control char in ssid rejected");
  CHECK(!qrWifiPayload("Home", "pass\r\n", "WPA", false, out, sizeof(out)), "control char in pass rejected");
  CHECK(!qrWifiPayload("Home", "pass1234", "WPA", false, out, 10), "tiny buffer rejected");

  // Escape buffer boundary
  char tiny[4];
  CHECK(!qrWifiEscape("a;b", tiny, sizeof(tiny)), "escape overflow rejected");
  CHECK(qrWifiEscape("a;b", out, sizeof(out)) && strcmp(out, "a\\;b") == 0, "escape exact");
}

static void testQrEncoderAllVersions() {
  // Verify every version 1..10 at all 4 ECC levels hits the exact boundary and decodes losslessly.
  const QrEcc levels[4] = {QR_ECC_LOW, QR_ECC_MED, QR_ECC_QUARTILE, QR_ECC_HIGH};
  for (QrEcc ecc : levels) {
    for (int v = 1; v <= 10; v++) {
      int cap = qrMaxBytes(v, ecc);
      CHECK(cap > 0, "capacity positive");
      std::string payload((size_t)cap, ' ');
      for (int i = 0; i < cap; i++) payload[(size_t)i] = (char)('!' + (i * 7 + v) % 90);

      QrCode qr;
      CHECK(qrEncode(payload.c_str(), qr, ecc), "encode max capacity");
      CHECK(qr.version == v, "exact version selected");
      CHECK(qr.size == v * 4 + 17, "exact matrix dimension");

      std::string decoded;
      CHECK(verifyAndDecode(qr, decoded), "ISO/IEC 18004 verification + RS syndromes");
      CHECK(decoded == payload, "decoded payload matches input exactly");
    }
    // Oversized by 1 byte beyond V10 must fail cleanly
    int over = qrMaxBytes(10, ecc) + 1;
    std::string tooBig((size_t)over, 'X');
    QrCode qr;
    CHECK(!qrEncode(tooBig.c_str(), qr, ecc), "oversized payload rejected");
    CHECK(!qr.ok(), "failed encode leaves invalid QrCode");
  }

  // Empty & null rejected
  QrCode qr;
  CHECK(!qrEncode("", qr, QR_ECC_MED), "empty string rejected");
  CHECK(!qrEncode(nullptr, qr, QR_ECC_MED), "null rejected");

  // Real-world URLs, UTF-8, and WiFi QR payloads
  const char *samples[] = {
      "https://sticky-os.space.fast/setup/",
      "https://example.com/menu?lang=ro&item=caf%C3%A9",
      "WIFI:T:WPA;S:Guest\\;Cafe;P:p\\:a\\,s\\\\s\"123;H:false;;",
      "Bună ziua! Parola nu este afișată. Привет мир! 🦊",
      "https://github.com/Sticky-OS/sticky-os/issues/new/choose?template=bug_report.yml&title=QR+code+test",
  };
  for (const char *s : samples) {
    CHECK(qrEncodeAuto(s, qr), "encodeAuto sample");
    std::string decoded;
    CHECK(verifyAndDecode(qr, decoded), "verify sample");
    CHECK(decoded == s, "round-trip UTF-8 sample");
  }

  // Auto-level fallback: 220 bytes exceeds V10 ECC-M (213), falls back to ECC-L (fits V9-L: max 230)
  std::string longUrl = "https://example.com/" + std::string(200, 'a');
  CHECK(!qrEncode(longUrl.c_str(), qr, QR_ECC_MED), "220 bytes exceeds ECC-M");
  CHECK(qrEncodeAuto(longUrl.c_str(), qr), "220 bytes succeeds with auto -> ECC-L");
  CHECK(qr.version == 9 && qr.ecc == QR_ECC_LOW, "auto fell back to V9 ECC-L");
  std::string decoded;
  CHECK(verifyAndDecode(qr, decoded) && decoded == longUrl, "220-byte auto decoded");

  // 250 bytes falls back to V10 ECC-L (231..271 bytes)
  std::string v10Url = "https://example.com/" + std::string(230, 'b');
  CHECK(qrEncodeAuto(v10Url.c_str(), qr), "250 bytes succeeds with auto -> V10 ECC-L");
  CHECK(qr.version == 10 && qr.ecc == QR_ECC_LOW, "auto fell back to V10 ECC-L");
  CHECK(verifyAndDecode(qr, decoded) && decoded == v10Url, "250-byte auto decoded");

  // 272 bytes exceeds even V10 ECC-L -> auto fails cleanly
  std::string huge(272, 'z');
  CHECK(!qrEncodeAuto(huge.c_str(), qr), "272 bytes fails auto");
}

static void testCardsConfig() {
  char err[128], norm[1600];
  QrCard cards[QR_MAX_CARDS];

  // Empty is valid (0 cards)
  CHECK(qrValidateCards("", err, sizeof(err)), "empty cards valid");
  CHECK(qrParseCards("", cards, QR_MAX_CARDS) == 0, "empty parses 0");

  // Mix of labelled, bare URL, spaces around '|', blank lines, and payload containing '|'
  const char *raw =
      "\n"
      "  Website | https://sticky-os.space.fast  \r\n"
      "https://example.com/bare\n"
      "   \n"
      "Note | a | b | c\n"
      "|bare | with pipe\n"
      "Cafenea | Bună ziua!\n";
  CHECK(qrValidateCards(raw, err, sizeof(err)), "valid cards pass");
  int n = qrParseCards(raw, cards, QR_MAX_CARDS);
  CHECK(n == 5, "parsed 5 cards");
  CHECK(strcmp(cards[0].label, "Website") == 0 && strcmp(cards[0].payload, "https://sticky-os.space.fast") == 0, "card 0");
  CHECK(strcmp(cards[1].label, "") == 0 && strcmp(cards[1].payload, "https://example.com/bare") == 0, "card 1 bare");
  CHECK(strcmp(cards[2].label, "Note") == 0 && strcmp(cards[2].payload, "a | b | c") == 0, "card 2 pipe in payload");
  CHECK(strcmp(cards[3].label, "") == 0 && strcmp(cards[3].payload, "bare | with pipe") == 0, "card 3 empty label + pipe");
  CHECK(strcmp(cards[4].label, "Cafenea") == 0 && strcmp(cards[4].payload, "Bună ziua!") == 0, "card 4 UTF-8");

  // Normalization is lossless and idempotent
  CHECK(qrNormalizeCards(raw, norm, sizeof(norm)), "normalize ok");
  QrCard cards2[QR_MAX_CARDS];
  int n2 = qrParseCards(norm, cards2, QR_MAX_CARDS);
  CHECK(n2 == n, "re-parse count matches");
  for (int i = 0; i < n; i++) {
    CHECK(strcmp(cards[i].label, cards2[i].label) == 0, "normalized label matches");
    CHECK(strcmp(cards[i].payload, cards2[i].payload) == 0, "normalized payload matches");
  }

  // Exactly 6 cards valid; 7 rejected
  const char *six = "1|a\n2|b\n3|c\n4|d\n5|e\n6|f";
  const char *seven = "1|a\n2|b\n3|c\n4|d\n5|e\n6|f\n7|g";
  CHECK(qrValidateCards(six, err, sizeof(err)), "6 cards valid");
  CHECK(!qrValidateCards(seven, err, sizeof(err)) && strstr(err, "at most 6"), "7 cards rejected");

  // Label without payload rejected
  CHECK(!qrValidateCards("Orphan |   ", err, sizeof(err)), "empty payload after | rejected");

  // Oversized label (> 32 bytes) rejected
  std::string longLabel = std::string(33, 'L') + "|https://example.com";
  CHECK(!qrValidateCards(longLabel.c_str(), err, sizeof(err)), "33-byte label rejected");

  // Oversized payload (> 200 bytes) rejected; 200 bytes accepted and encodable
  std::string okPayload = "OK|" + std::string(200, 'p');
  std::string badPayload = "TooLong|" + std::string(201, 'p');
  CHECK(qrValidateCards(okPayload.c_str(), err, sizeof(err)), "200-byte payload valid");
  CHECK(!qrValidateCards(badPayload.c_str(), err, sizeof(err)), "201-byte payload rejected");

  // Control characters rejected
  CHECK(!qrValidateCards("Bad|hello\x07world", err, sizeof(err)), "control char rejected");
}

int main() {
  testWifiEscaping();
  testQrEncoderAllVersions();
  testCardsConfig();
  if (failed) {
    fprintf(stderr, "qr_test: %d failed\n", failed);
    return 1;
  }
  printf("qr_test: all tests passed (WiFi escaping, V1..V10 ECC L/M/Q/H RS-verified round-trip, cards config)\n");
  return 0;
}
