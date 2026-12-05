// Compact MIT-licensed QR code encoder (ISO/IEC 18004, Versions 1..10,
// UTF-8 byte mode) plus WiFi QR payload builder and QR card config parser.
//
// Plain C++ with no Arduino or ESP32 headers, so it runs identically on the
// ESP32-S3 and in the host test suite (firmware/test/qr/run.sh). Uses small
// bounded buffers with zero heap allocation.
#pragma once
#include <stddef.h>
#include <stdint.h>

static const int QR_MIN_VERSION = 1;
static const int QR_MAX_VERSION = 10;
static const int QR_MAX_SIZE = QR_MAX_VERSION * 4 + 17;               // 57x57 modules
static const int QR_MAX_BITS_BYTES = (QR_MAX_SIZE * QR_MAX_SIZE + 7) / 8;  // 407 bytes

static const int QR_MAX_CARDS = 6;
static const int QR_CARD_LABEL_MAX = 32;     // UTF-8 bytes
static const int QR_CARD_PAYLOAD_MAX = 200;  // UTF-8 bytes (always fits V10 ECC-M: max 213 bytes)
static const int QR_WIFI_SSID_MAX = 32;      // UTF-8 bytes
static const int QR_WIFI_PASS_MAX = 64;      // UTF-8 bytes
static const int QR_WIFI_PAYLOAD_MAX = 256;  // escaped WIFI:T:...;S:...;P:...;H:...;;

enum QrEcc : uint8_t {
  QR_ECC_LOW = 0,       // ~7% recovery  (up to 271 bytes at V10)
  QR_ECC_MED = 1,       // ~15% recovery (up to 213 bytes at V10)
  QR_ECC_QUARTILE = 2,  // ~25% recovery (up to 151 bytes at V10)
  QR_ECC_HIGH = 3,      // ~30% recovery (up to 119 bytes at V10)
};

// A generated QR matrix. Modules are packed 1 bit each, row-major (y * size + x).
struct QrCode {
  int version = 0;  // 1..10, or 0 if not encoded
  int size = 0;     // 21..57
  QrEcc ecc = QR_ECC_MED;
  uint8_t bits[QR_MAX_BITS_BYTES] = {};

  bool ok() const { return version >= QR_MIN_VERSION && version <= QR_MAX_VERSION && size == version * 4 + 17; }
  bool get(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size) return false;
    int idx = y * size + x;
    return (bits[idx >> 3] >> (idx & 7)) & 1;
  }
};

// Encodes UTF-8 byte data into the smallest QR version (1..10) that fits at `ecc`.
// Returns false if data is null/empty or exceeds V10 capacity for `ecc`.
bool qrEncodeBytes(const uint8_t *data, size_t len, QrCode &out, QrEcc ecc = QR_ECC_MED);

// Convenience wrapper for a NUL-terminated UTF-8 string.
bool qrEncode(const char *text, QrCode &out, QrEcc ecc = QR_ECC_MED);

// Auto-level encoder: tries ECC-M first (up to 213 bytes), falling back to
// ECC-L (up to 271 bytes) for long payloads so valid V10 payloads still encode.
bool qrEncodeAuto(const char *text, QrCode &out);

// Maximum byte capacity for a given version (1..10) and ECC level in Byte mode.
int qrMaxBytes(int version, QrEcc ecc);

// Valid WiFi QR auth strings: "WPA", "WEP", "nopass".
bool qrValidWifiAuth(const char *auth);

// Escapes a single WiFi QR field (\, ;, ,, :, ") into `out` (NUL-terminated).
// Returns false if `out` is too small.
bool qrWifiEscape(const char *in, char *out, size_t outCap);

// Builds "WIFI:T:<auth>;S:<escaped_ssid>;P:<escaped_pass>;H:<true|false>;;".
// For auth == "nopass", P: is always left empty.
// Returns false if ssid is empty/too long, auth is invalid, or outCap is too small.
bool qrWifiPayload(const char *ssid, const char *pass, const char *auth, bool hidden, char *out, size_t outCap);

// One configured custom QR card from qr.cards ("label|payload" per line).
struct QrCard {
  char label[QR_CARD_LABEL_MAX + 1];
  char payload[QR_CARD_PAYLOAD_MAX + 1];
};

// Parses `value` (newline-separated "label|payload" or bare "payload" lines)
// into at most `maxCards` entries. Skips blank lines. Returns count parsed.
int qrParseCards(const char *value, QrCard *out, int maxCards);

// Validates a qr.cards setting string (count, lengths, UTF-8, no control chars,
// non-empty payload per line). On error, writes a plain message to `err` (if non-null).
bool qrValidateCards(const char *value, char *err, size_t errCap);

// Normalizes a qr.cards string (trims lines and around '|', drops blank lines).
// Returns false if `out` is too small.
bool qrNormalizeCards(const char *value, char *out, size_t outCap);
