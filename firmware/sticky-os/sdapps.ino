// Installed apps (spike): packages on the board's own flash or on the microSD card.
//
// A package is a folder, /littlefs/apps/<id>/ (the board) or /sd/apps/<id>/ (the
// card), as the release job makes it (src/sdapp/appstore.h says which goes where): manifest.json (id, name, version, api, and the SHA-256 of every file),
// manifest.sig (the store's ECDSA P-256 signature over manifest.json), app.elf
// (position-independent code built with the SDK) and the app's data/ files.
//
// The board opens only what the store signed: the signature must check against
// STORE_KEY, and every file must still hash as the manifest says. app.elf is
// hashed from the very bytes that are then loaded, so a card swapped between
// the check and the load gains nothing. The code runs from PSRAM (Espressif's
// elf_loader, src/elf_loader) and reaches the firmware only through the
// sticky_api table (src/sdapp/sticky_app.h).
//
// If the board resets while an app's code is running (a crash, the watchdog),
// the next boot blocks that app (/littlefs/apps/.blocked) and says so, so a bad
// app can't keep the board in a crash loop.
//
// Each installed app gets its own icon on the home screen (APP_PKG + its index
// here); while one runs, `app` is APP_SDAPPS, the slot that hosts it.

#include "src/elf_loader/esp_elf.h"
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "src/sdapp/sticky_app.h"
#include "src/sdapp/appstore.h"
#include "hass.h"
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <esp_attr.h>
#include <esp_timer.h>
#include <esp_vfs_fat.h>
#include <climits>
#include <algorithm>
#include <dirent.h>

// The store's public key: a package opens only if its manifest is signed by the matching private key,
// which only the app release job's store-signing environment holds (.github/workflows/app-release.yml).
static const char STORE_KEY[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEx5x/2IOZHv31Ip3EGBw/0j+fB6Iz\n"
    "jgryNHWMRCbobJrgixaDQqag6a7s1/8Ap7SdrK1D3IOUAK1ZDIoKMt12MQ==\n"
    "-----END PUBLIC KEY-----\n";

#define APPS_BOARD "/littlefs/apps"
#define APPS_CARD CARD_ROOT "/apps"
static const int SDAPPS_MAX = 24;
static const long APPS_QUOTA = 4L * 1024 * 1024;   // the most apps may take of the board's flash
static const long APPS_RESERVE = 1L * 1024 * 1024; // left free on the board for notes and photos, always
static const int SDAPP_STRIP = 0;  // none: an app has the screen below the status bar, as a built-in one

enum SdPkgState { PKG_OK, PKG_CARD_OUT, PKG_UNSIGNED, PKG_BAD_SIG, PKG_CHANGED, PKG_NEWER_API, PKG_BAD, PKG_BLOCKED };
static const char *const PKG_STATE_TEXT[] = {"Signed by the Sticky OS store", "On the microSD card: put it back in to open it",
                                             "Not signed: it won't open", "Signature doesn't match: it won't open",
                                             "Changed since it was signed: it won't open", "Needs a newer Sticky OS",
                                             "Not a valid package", "Stopped: it crashed the board"};

struct SdPkg {
  char id[25], name[33], version[17];
  int api;
  SdPkgState state;
  uint8_t where;     // appstore::BOARD or CARD
  uint8_t *icon;     // 64x64, a bit a pixel (icon.bin), or null: the app's initial
  bool hidden;       // taken off the home screen (the board's .hidden list, read at the scan)
  bool host;         // its manifest's needs.host: computers send it messages (the cable, the broker)
  bool hass;         // its manifest's needs.hass: it talks to the owner's Home Assistant (v5, hass.cpp)
  char hosts[4][48]; // its manifest's needs.hosts[]: HTTPS hosts allowed for api->http_get (v4)
  uint8_t hostCount;
  int rowY;          // where its row was drawn, for taps
};
static const int ICON_PX = 64;
static SdPkg *sdPkgs = nullptr;  // SDAPPS_MAX of them, in PSRAM (sdAppsBegin): internal RAM is kept for the network
static int sdPkgCount = 0;

// The running app.
static esp_elf_t sdElf;
static bool sdElfLoaded = false;
static const sticky_app *sdApp = nullptr;
static void *sdAppState = nullptr;
static int sdRunning = -1;  // index into sdPkgs
static char sdLastId[25] = "";
static char sdRunId[25] = "";   // the id of the app whose code is loaded (the guard and the log use it, not an index)  // the app last opened, for the home screen's ring and UP / DOWN
static std::vector<void *> sdAllocs;
static char sdOpenError[96] = "";

// The crash guard: set while the app's code runs, survives a reset (not a power cut).
static RTC_NOINIT_ATTR uint32_t sdGuardMagic;
static RTC_NOINIT_ATTR char sdGuardId[25];
static const uint32_t SD_GUARD = 0x5DA9917Eu;
static char sdBlockedNote[64] = "";
// A hung app (a loop that never returns) doesn't crash: a timer on the other core restarts the board when
// one call has run SD_HANG_MS, marking it so it's stopped as a crash would be. The app API has no
// network or long calls, so no app call needs that long.
static RTC_NOINIT_ATTR uint32_t sdGuardHung;
static const uint32_t SD_HUNG = 0x4A9A1C0Du, SD_HANG_MS = 10000;
static volatile uint32_t sdGuardSince;
static void sdGuardSet() { strlcpy(sdGuardId, sdRunId, sizeof sdGuardId), sdGuardSince = millis(), sdGuardMagic = SD_GUARD; }
static void sdGuardClear() { sdGuardMagic = 0; }
static void sdHangCheck(void *) {
  if (sdGuardMagic != SD_GUARD || millis() - sdGuardSince < SD_HANG_MS) return;
  sdGuardHung = SD_HUNG;
  esp_rom_printf("sdapps: %s hung for %u ms: restarting\n", sdGuardId, (unsigned)SD_HANG_MS);
  esp_restart();
}

// ---------------------------------------------------------------- where apps are

// stat, not access(): the LittleFS driver has no access(), so on the board it always fails.
static bool sdExists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}
static bool sdBoardFs() { return LittleFS.totalBytes() > 0; }
static appstore::Roots sdLists() { return {APPS_BOARD, APPS_CARD, false}; }  // .blocked, .hidden: on the board
static appstore::Roots sdRoots() { return {APPS_BOARD, APPS_CARD, cardMount()}; }  // cardMount: lets go of a card taken out
static String sdDir(const SdPkg &p) { return String(p.where == appstore::CARD ? APPS_CARD : APPS_BOARD) + "/" + p.id; }
static long sdCardFree() {
  uint64_t t = 0, f = 0;
  if (!cardMount() || esp_vfs_fat_info(CARD_ROOT, &t, &f) != ESP_OK) return 0;
  return (long)min<uint64_t>(f, LONG_MAX);
}
static appstore::Space sdSpace() {
  appstore::Space s;
  s.boardApps = appstore::treeBytes(APPS_BOARD);
  s.boardQuota = APPS_QUOTA;
  s.boardFree = sdBoardFs() ? (long)(LittleFS.totalBytes() - LittleFS.usedBytes()) : 0;
  s.reserve = APPS_RESERVE;
  s.cardIn = cardMount();
  s.cardFree = s.cardIn ? sdCardFree() : 0;
  return s;
}

// ---------------------------------------------------------------- checks

static bool sdHashFile(const char *path, uint8_t out[32], uint8_t **keep = nullptr, size_t *keepLen = nullptr) {
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n <= 0 || n > 4 * 1024 * 1024) return fclose(f), false;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(keep ? n : 4096, MALLOC_CAP_SPIRAM);
  if (!buf) return fclose(f), false;
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  long done = 0;
  bool ok = true;
  while (done < n) {
    size_t want = keep ? n - done : min<long>(4096, n - done);
    size_t got = fread(keep ? buf + done : buf, 1, want, f);
    if (got != want) { ok = false; break; }
    mbedtls_sha256_update(&c, keep ? buf + done : buf, got);
    done += got;
  }
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
  fclose(f);
  if (ok && keep) *keep = buf, *keepLen = n;
  else heap_caps_free(buf);
  return ok;
}

static bool sdHexIs(const String &hex, const uint8_t h[32]) {
  if (hex.length() != 64) return false;
  char two[3];
  for (int i = 0; i < 32; i++) {
    snprintf(two, sizeof two, "%02x", h[i]);
    if (hex[2 * i] != two[0] || hex[2 * i + 1] != two[1]) return false;
  }
  return true;
}

static String sdReadSmall(const char *path, size_t max) {
  FILE *f = fopen(path, "rb");
  if (!f) return String();
  String s;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0 && s.length() < max) s.concat(buf, n);
  fclose(f);
  return s.length() <= max ? s : String();
}

// Signatures already checked: SHA-256 of (store key, manifest, signature) for
// each that passed, newest first, kept in NVS. The same bytes always give the
// same answer, so a package checked once isn't checked again at every start
// (ECDSA P-256 in software: ~250 ms each). Any change to the manifest, the
// signature or the store key misses the list and is checked in full. NVS, not
// the file system: "fsput" can write files over USB, not this.
static const int SIG_SEEN_MAX = 16;
static uint8_t sigSeen[SIG_SEEN_MAX][32];
static int sigSeenN = -1;  // -1: not read yet
static uint32_t sigChecks, sigSkips;

static void sigSeenKey(const String &manifest, const uint8_t *sig, size_t sn, uint8_t out[32]) {
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t *)STORE_KEY, sizeof STORE_KEY);
  mbedtls_sha256_update(&c, (const uint8_t *)manifest.c_str(), manifest.length());
  mbedtls_sha256_update(&c, sig, sn);
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
}

static bool sigSeenHas(const uint8_t key[32]) {
  if (sigSeenN < 0) {
    sigSeenN = 0;
    size_t n = prefs.getBytesLength("sigok");
    if (n && n % 32 == 0 && n <= sizeof sigSeen) sigSeenN = prefs.getBytes("sigok", sigSeen, n) / 32;
  }
  for (int i = 0; i < sigSeenN; i++)
    if (!memcmp(sigSeen[i], key, 32)) return true;
  return false;
}

static void sigSeenAdd(const uint8_t key[32]) {
  if (sigSeenN < 0) sigSeenN = 0;
  memmove(sigSeen[1], sigSeen[0], 32 * min(sigSeenN, SIG_SEEN_MAX - 1));
  memcpy(sigSeen[0], key, 32);
  if (sigSeenN < SIG_SEEN_MAX) sigSeenN++;
  prefs.putBytes("sigok", sigSeen, 32 * sigSeenN);
}

static bool sdSignatureOk(const String &manifest, const char *sigPath) {
  uint8_t sig[80];
  FILE *f = fopen(sigPath, "rb");
  if (!f) return false;
  size_t sn = fread(sig, 1, sizeof sig, f);
  fclose(f);
  uint8_t seen[32];
  sigSeenKey(manifest, sig, sn, seen);
  if (sigSeenHas(seen)) return sigSkips++, true;
  sigChecks++;
  uint8_t h[32];
  mbedtls_sha256((const uint8_t *)manifest.c_str(), manifest.length(), h, 0);
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  int r = mbedtls_pk_parse_public_key(&pk, (const uint8_t *)STORE_KEY, sizeof STORE_KEY);
  if (!r) r = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, h, sizeof h, sig, sn);
  mbedtls_pk_free(&pk);
  if (r == 0) sigSeenAdd(seen);
  return r == 0;
}

// The manifest's "files": {"name": "sha256", ...}, in order.
static std::vector<std::pair<String, String>> sdManifestFiles(const String &m) {
  std::vector<std::pair<String, String>> out;
  int at = m.indexOf("\"files\"");
  if (at < 0 || (at = m.indexOf('{', at)) < 0) return out;
  int end = m.indexOf('}', at);
  while (end > 0) {
    int k0 = m.indexOf('"', at + 1);
    if (k0 < 0 || k0 > end) break;
    int k1 = m.indexOf('"', k0 + 1), v0 = m.indexOf('"', k1 + 1), v1 = m.indexOf('"', v0 + 1);
    if (k1 < 0 || v0 < 0 || v1 < 0 || v1 > end) break;
    out.push_back({m.substring(k0 + 1, k1), m.substring(v0 + 1, v1)});
    at = v1;
  }
  return out;
}

static bool sdSafeName(const String &n) {
  return n.length() && n.length() < 64 && n[0] != '/' && n.indexOf("..") < 0 && n.indexOf('\\') < 0;
}

static bool sdBlocked(const char *id) { return appstore::listHas(sdLists(), ".blocked", id); }

// Check one package folder (p.id, p.where set): fills the rest of p. deep: every file's SHA-256
// too, and, for an app about to open, app.elf's bytes, hashed as they're read. Not deep (the
// home screen's list): the manifest's signature, and the icon's hash.
static void sdCheck(SdPkg &p, bool deep, uint8_t **elf = nullptr, size_t *elfLen = nullptr) {
  if (p.icon) heap_caps_free(p.icon), p.icon = nullptr;
  strlcpy(p.name, p.id, sizeof p.name);
  p.version[0] = 0, p.api = 0, p.host = false, p.hass = false, p.hostCount = 0;
  String dir = sdDir(p);
  uint32_t pt0 = micros();  // perf: where a scan's time goes
  String m = sdReadSmall((dir + "/manifest.json").c_str(), 4096);
  uint32_t ptManifest = micros() - pt0;
  if (!m.length()) return void(p.state = PKG_BAD);
  strlcpy(p.name, jsonString(m, "name").c_str(), sizeof p.name);
  strlcpy(p.version, jsonString(m, "version").c_str(), sizeof p.version);
  p.api = jsonInt(m, "api");
  int needs = m.indexOf("\"needs\"");
  p.host = needs >= 0 && jsonTrue(m, "host", needs);
  p.hass = needs >= 0 && jsonTrue(m, "hass", needs);
  if (needs >= 0) {
    int hp = m.indexOf("\"hosts\"", needs);
    if (hp >= 0) {
      int lb = m.indexOf('[', hp), rb = lb >= 0 ? m.indexOf(']', lb) : -1;
      for (int pos = lb + 1; lb >= 0 && rb > lb && pos < rb && p.hostCount < 4;) {
        int q1 = m.indexOf('"', pos);
        if (q1 < 0 || q1 >= rb) break;
        int q2 = m.indexOf('"', q1 + 1);
        if (q2 < 0 || q2 >= rb) break;
        String h = m.substring(q1 + 1, q2);
        h.toLowerCase();
        if (h.length() > 0 && h.length() < sizeof(p.hosts[0])) strlcpy(p.hosts[p.hostCount++], h.c_str(), sizeof(p.hosts[0]));
        pos = q2 + 1;
      }
    }
  }
  String sig = dir + "/manifest.sig";
  if (!sdExists(sig.c_str())) return void(p.state = PKG_UNSIGNED);
  uint32_t pt1 = micros();
  if (!sdSignatureOk(m, sig.c_str())) return void(p.state = PKG_BAD_SIG);
  uint32_t ptSig = micros() - pt1, pt2 = micros();
  if (jsonString(m, "id") != p.id) return void(p.state = PKG_BAD);  // a signed package copied under another name
  bool sawElf = false;
  for (auto &f : sdManifestFiles(m)) {
    if (!sdSafeName(f.first)) return void(p.state = PKG_BAD);
    bool isElf = f.first == "app.elf", isIcon = f.first == "icon.bin";
    sawElf |= isElf;
    if (!deep && !isIcon) continue;
    uint8_t h[32], *bytes = nullptr;
    size_t n = 0;
    bool keep = (isElf && elf) || isIcon;
    if (!sdHashFile((dir + "/" + f.first).c_str(), h, keep ? &bytes : nullptr, keep ? &n : nullptr) || !sdHexIs(f.second, h)) {
      if (bytes) heap_caps_free(bytes);
      if (isIcon && !deep) continue;  // a bad icon: the initial instead (opening it checks it all)
      return void(p.state = PKG_CHANGED);
    }
    if (isElf && elf) *elf = bytes, *elfLen = n;
    else if (isIcon && n == ICON_PX * ICON_PX / 8 && !p.icon) p.icon = bytes;
    else if (bytes) heap_caps_free(bytes);
  }
  Serial.printf("perf: sdCheck %s (%s): manifest %lu ms, signature %lu ms, files %lu ms\n", p.id,
                p.where == appstore::CARD ? "card" : "board", (unsigned long)(ptManifest / 1000),
                (unsigned long)(ptSig / 1000), (unsigned long)((micros() - pt2) / 1000));
  if (p.api < 1 || p.api > STICKY_API_VERSION) p.state = PKG_NEWER_API;
  else if (sdBlocked(p.id)) p.state = PKG_BLOCKED;
  else p.state = sawElf ? PKG_OK : PKG_BAD;
  if (p.state != PKG_OK && elf && *elf) heap_caps_free(*elf), *elf = nullptr;
}

static unsigned sdScanSerial = 0;  // goes up at every scan: indices into sdPkgs from before are stale
static bool sdScanSettling = false;  // the card was still going in at the last scan: look again
static unsigned sdScanCard = 0;  // cardGeneration() at the last scan
static bool sdScanCardIn = false;  // the card was mounted at the last scan
static bool sdScanSlot = false;    // a card was in the slot at the last scan (mounted or not: one it can't read stays unread)

// Both places, as appstore::scan finds them, sorted by name; the card's apps are
// remembered on the board, so their icons stay (Card out) while it's out.
// The icons of the apps on the card, kept on the board (<board>/.icons/<id>.bin, 512 bytes each, from
// a checked package), so a card-out app keeps its icon. Written only when it changed.
static const int ICON_BYTES = ICON_PX * ICON_PX / 8;
static String sdIconCopy(const char *id) { return String(APPS_BOARD "/.icons/") + id + ".bin"; }
static void sdIconKeep(const SdPkg &p) {
  if (!p.icon || !sdBoardFs()) return;
  String path = sdIconCopy(p.id);
  uint8_t old[ICON_BYTES];
  FILE *f = fopen(path.c_str(), "rb");
  bool same = f && fread(old, 1, ICON_BYTES, f) == (size_t)ICON_BYTES && !memcmp(old, p.icon, ICON_BYTES);
  if (f) fclose(f);
  if (same) return;
  mkdir(APPS_BOARD "/.icons", 0777);
  if ((f = fopen(path.c_str(), "wb"))) fwrite(p.icon, 1, ICON_BYTES, f), fclose(f);
}
static uint8_t *sdIconKept(const char *id) {
  FILE *f = fopen(sdIconCopy(id).c_str(), "rb");
  if (!f) return nullptr;
  uint8_t *b = (uint8_t *)heap_caps_malloc(ICON_BYTES, MALLOC_CAP_SPIRAM);
  if (b && fread(b, 1, ICON_BYTES, f) != (size_t)ICON_BYTES) heap_caps_free(b), b = nullptr;
  fclose(f);
  return b;
}
// With the card in: drop the kept icons of apps no longer on it.
static void sdIconsTidy(const std::vector<std::pair<std::string, std::string>> &onCard) {
  DIR *d = opendir(APPS_BOARD "/.icons");
  if (!d) return;
  std::vector<std::string> gone;
  while (struct dirent *e = readdir(d)) {
    std::string n = e->d_name;
    if (n.size() < 5 || n.compare(n.size() - 4, 4, ".bin")) continue;
    std::string id = n.substr(0, n.size() - 4);
    if (std::none_of(onCard.begin(), onCard.end(), [&](const std::pair<std::string, std::string> &a) { return a.first == id; })) gone.push_back(n);
  }
  closedir(d);
  for (auto &n : gone) remove((String(APPS_BOARD "/.icons/") + n.c_str()).c_str());
}

static void sdScan() {
  if (!sdPkgs) return;
  for (int i = 0; i < sdPkgCount; i++)
    if (sdPkgs[i].icon) heap_caps_free(sdPkgs[i].icon), sdPkgs[i].icon = nullptr;
  sdPkgCount = 0, sdRunning = -1;
  sdScanSerial++;
  appstore::Roots r = sdRoots();
  sdScanCardIn = r.cardIn, sdScanSlot = cardIn(), sdScanCard = cardGeneration(), sdScanSettling = cardSettling();
  if (!sdBoardFs() && !r.cardIn) {
    if (sdApp || sdElfLoaded) sdAppClose();
    return;
  }
  std::vector<std::pair<std::string, std::string>> onCard;
  for (auto &f : appstore::scan(r)) {
    if (sdPkgCount >= SDAPPS_MAX) break;
    SdPkg &p = sdPkgs[sdPkgCount++];
    memset(&p, 0, sizeof p);
    strlcpy(p.id, f.id.c_str(), sizeof p.id);
    p.where = f.where;
    if (!f.present) {
      strlcpy(p.name, f.name.c_str(), sizeof p.name);
      p.state = PKG_CARD_OUT;
      p.icon = sdIconKept(p.id);
      p.hidden = appstore::listHas(r, ".hidden", p.id);
      continue;
    }
    sdCheck(p, false);
    p.hidden = appstore::listHas(r, ".hidden", p.id);
    if (p.where == appstore::CARD) onCard.push_back({p.id, p.name}), sdIconKeep(p);
  }
  if (r.cardIn && sdBoardFs()) appstore::saveCardRecord(r, onCard), sdIconsTidy(onCard);
  std::sort(sdPkgs, sdPkgs + sdPkgCount, [](const SdPkg &a, const SdPkg &b) { return strcasecmp(a.name, b.name) < 0; });
  for (int i = 0; sdRunId[0] && i < sdPkgCount; i++)
    if (!strcmp(sdPkgs[i].id, sdRunId)) sdRunning = i;
  if (sdRunning < 0 && (sdApp || sdElfLoaded)) sdAppClose();  // the running app is gone (removed, its card out): unload it
}

static int sdFind(const char *id) {
  for (int i = 0; i < sdPkgCount; i++)
    if (!strcmp(sdPkgs[i].id, id)) return i;
  return -1;
}

// For the home screen and Settings (sticky-os.ino).
static int sdPkgTotal() { return sdPkgCount; }
static const char *sdPkgName(int k) { return k >= 0 && k < sdPkgCount ? sdPkgs[k].name : "?"; }
static bool sdPkgHidden(int k) { return k < 0 || k >= sdPkgCount || sdPkgs[k].hidden; }  // no file read: it's drawn often
static void sdPkgSetHidden(int k, bool hidden) {
  if (k < 0 || k >= sdPkgCount) return;
  if (appstore::listSet(sdLists(), ".hidden", sdPkgs[k].id, hidden)) sdPkgs[k].hidden = hidden;
  Serial.printf("settings: %s %s\n", sdPkgs[k].id, hidden ? "hidden" : "shown");
}
static bool sdPkgOnCard(int k) { return k >= 0 && k < sdPkgCount && sdPkgs[k].where == appstore::CARD; }
static int sdPkgState(int k) { return k >= 0 && k < sdPkgCount ? sdPkgs[k].state : PKG_BAD; }
// The state in the board's language (PKG_STATE_TEXT: the log and the setup app).
static const char *sdStateT(int st) {
  static const StrId IDS[] = {S_SDAPPS_ST_OK, S_SDAPPS_ST_CARD_OUT, S_SDAPPS_ST_UNSIGNED, S_SDAPPS_ST_BAD_SIG,
                              S_SDAPPS_ST_CHANGED, S_SDAPPS_ST_NEWER_API, S_SDAPPS_ST_BAD, S_SDAPPS_ST_BLOCKED};
  return T(IDS[st]);
}
static const char *sdPkgStateText(int k) { return sdStateT(sdPkgState(k)); }
// An installed app that takes over a built-in one: the clujbus package replaces the built-in ClujBus on Home.
static bool sdPkgInstalled(const char *id) { return sdFind(id) >= 0; }
static bool sdPkgCardOut(int k) { return sdPkgState(k) == PKG_CARD_OUT; }
static int sdPkgCurrent() { return sdLastId[0] ? sdFind(sdLastId) : -1; }  // the one open, or last opened

// ---------------------------------------------------------------- the API the apps get

static const GFXfont *sdFont(int f) {
  switch (f) {
    case STICKY_FONT_SMALL: return &FreeSans9pt7b;
    case STICKY_FONT_BOLD: return &FreeSansBold12pt7b;
    case STICKY_FONT_TITLE: return &FreeSansBold18pt7b;
    case STICKY_FONT_LARGE: return &FreeSans18pt7b;
    case STICKY_FONT_SMALL_BOLD: return &FreeSansBold9pt7b;
    default: return &FreeSans12pt7b;
  }
}
static uint16_t sdInk(int c) { return c == STICKY_PAPER ? PAPER : INK; }
static int sdTop() { return BODY_Y + SDAPP_STRIP; }

static void apiFillRect(int x, int y, int w, int h, int c) { canvas->fillRect(x, max(y, sdTop()), w, h - max(0, sdTop() - y), sdInk(c)); }
static void apiRect(int x, int y, int w, int h, int c) { canvas->drawRect(x, y, w, h, sdInk(c)); }
static void apiRoundRect(int x, int y, int w, int h, int r, int c, int filled) {
  if (filled) canvas->fillRoundRect(x, y, w, h, r, sdInk(c));
  else canvas->drawRoundRect(x, y, w, h, r, sdInk(c));
}
static void apiLine(int x0, int y0, int x1, int y1, int c) { canvas->drawLine(x0, y0, x1, y1, sdInk(c)); }
static void apiCircle(int cx, int cy, int r, int c, int filled) {
  if (filled) canvas->fillCircle(cx, cy, r, sdInk(c));
  else canvas->drawCircle(cx, cy, r, sdInk(c));
}
static void apiText(int x, int y, int f, int c, const char *s) {
  canvas->setTextColor(sdInk(c));
  text(x, y, sdFont(f), s ? s : "");
  canvas->setTextColor(INK);
}
static int apiTextWidth(int f, const char *s) { return textW(sdFont(f), s ? s : ""); }
static uint32_t apiMillis() { return millis(); }
static int apiLocalTime(int *h, int *m, int *s, int *wd) {
  time_t now = time(nullptr);
  if (now < 1700000000) return 0;
  struct tm t;
  localtime_r(&now, &t);
  if (h) *h = t.tm_hour;
  if (m) *m = t.tm_min;
  if (s) *s = t.tm_sec;
  if (wd) *wd = t.tm_wday;
  return 1;
}
static void apiLog(const char *line) { Serial.printf("sdapp %s: %s\n", sdRunId[0] ? sdRunId : "?", line ? line : ""); }
static volatile bool sdWantDraw = false;
static void apiRedraw() { sdWantDraw = true, redrawSoon(); }
static void *apiAlloc(uint32_t n) {
  if (n > 2 * 1024 * 1024) return nullptr;
  void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
  if (p) sdAllocs.push_back(p);
  return p;
}
static void apiFree(void *p) {
  auto it = std::find(sdAllocs.begin(), sdAllocs.end(), p);
  if (it == sdAllocs.end()) return;  // not the app's: ignored
  sdAllocs.erase(it);
  heap_caps_free(p);
}
static int apiFormat(char *buf, uint32_t n, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(buf, n, fmt, ap);
  va_end(ap);
  return r;
}
static int apiReadFile(const char *name, uint32_t off, void *buf, uint32_t n) {
  if (sdRunning < 0 || !name || !sdSafeName(name)) return -1;
  String path = sdDir(sdPkgs[sdRunning]) + "/" + name;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return -1;
  int got = fseek(f, off, SEEK_SET) == 0 ? (int)fread(buf, 1, n, f) : -1;
  fclose(f);
  return got;
}

// ---- v2

static int64_t apiUtc() { return timeKnown() ? (int64_t)time(nullptr) : 0; }
static const char *apiLanguage() { return LANGS[i18nLang()].code; }
static void apiTriangle(int x0, int y0, int x1, int y1, int x2, int y2, int c, int filled) {
  if (filled) canvas->fillTriangle(x0, y0, x1, y1, x2, y2, sdInk(c));
  else canvas->drawTriangle(x0, y0, x1, y1, x2, y2, sdInk(c));
}
static void apiThickLine(int x0, int y0, int x1, int y1, int t, int c) { thickLine(x0, y0, x1, y1, constrain(t, 1, 12), sdInk(c)); }

// An app's settings live with it, <its folder>/.state/<key>, not in NVS: the board's NVS (20 KB)
// holds its own settings and the WiFi, and an app filling it would break those; in its folder
// each app has only its own, and removing the package removes its settings with it.
// (.state is not in the manifest, so it is never part of the signed files.)
static bool sdKeyOk(const char *k) {
  int n = 0;
  for (; k && k[n]; n++)
    if (!((k[n] >= 'a' && k[n] <= 'z') || (k[n] >= '0' && k[n] <= '9') || k[n] == '_')) return false;
  return n >= 1 && n <= 24;
}
static int apiLoad(const char *key, void *buf, uint32_t n) {
  if (sdRunning < 0 || !sdKeyOk(key) || !buf) return -1;
  String path = sdDir(sdPkgs[sdRunning]) + "/.state/" + key;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return -1;
  int got = (int)fread(buf, 1, min<uint32_t>(n, 1024), f);
  fclose(f);
  return got;
}
static int apiSave(const char *key, const void *buf, uint32_t n) {
  if (sdRunning < 0 || !sdKeyOk(key) || (!buf && n) || n > 1024) return -1;
  if (sdPkgs[sdRunning].where == appstore::CARD && !cardMount()) return -1;
  char dir[96], path[128], tmp[132];
  snprintf(dir, sizeof dir, "%s/.state", sdDir(sdPkgs[sdRunning]).c_str());
  mkdir(dir, 0777);
  snprintf(path, sizeof path, "%s/%s", dir, key);
  snprintf(tmp, sizeof tmp, "%s.new", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return -1;
  bool ok = fwrite(buf, 1, n, f) == n;
  ok = fclose(f) == 0 && ok;
  if (ok) remove(path), ok = rename(tmp, path) == 0;  // FAT: rename doesn't replace
  if (!ok) remove(tmp);
  return ok ? 0 : -1;
}

static Keyboard sdKb;
static bool sdTyping = false;  // the keyboard is up, for the app
static void apiTextInput(const char *title, const char *hint, const char *initial, int maxLen, int flags) {
  if (sdRunning < 0) return;
  keyboardBegin(sdKb, initial ? initial : "", title ? title : "", hint ? hint : "", constrain(maxLen, 1, 200));
  if (flags & STICKY_INPUT_PLAIN) sdKb.plain = true, sdKb.shift = 0;
  sdTyping = true;
  sdWantDraw = true;
}

// What computers sent an app: over the cable (the setup protocol's app_data, sdinstall.ino) or left
// on the owner's broker (sdHostNetTick). The newest message of each sender (its channel), for one
// app at a time, in RAM. The app reads them with host_read; one that is open hears of each at once.
static const size_t SD_HOST_MAX = 4096;
static const int SD_HOST_CHANNELS = 8;
struct SdHostMsg {
  char channel[32];
  uint16_t len;
  bool broker;  // it came from the broker: it goes when the broker no longer has it
  bool told;    // the app was sent it (not while the keyboard was up: then it is told once that closes)
  uint32_t at;
  char text[SD_HOST_MAX + 1];
};
static SdHostMsg *sdHost = nullptr;  // SD_HOST_CHANNELS of them, PSRAM, made when the first message comes
static int sdHostCount = 0;
static char sdHostId[25] = "";
static int apiHostRead(int i, char *channel, uint32_t cn, char *buf, uint32_t n, uint32_t *ageMs) {
  if (sdRunning < 0 || !sdHost || strcmp(sdHostId, sdPkgs[sdRunning].id) || i < 0 || i >= sdHostCount) return -1;
  const SdHostMsg &m = sdHost[i];
  if (channel && cn) strlcpy(channel, m.channel, cn);
  size_t k = 0;
  if (buf && n) {
    k = min<size_t>(m.len, n - 1);
    memcpy(buf, m.text, k);
    buf[k] = 0;
  }
  if (ageMs) *ageMs = millis() - m.at;
  return (int)m.len;  // the whole message's bytes, as snprintf: more than n - 1 says it was cut
}

static bool sdHostAllowed(const char *url) {
  if (sdRunning < 0 || !sdPkgs || !url || strncmp(url, "https://", 8) != 0) return false;
  const char *h = url + 8, *end = h;
  while (*end && *end != '/' && *end != '?' && *end != ':' && *end != '#') end++;
  size_t len = (size_t)(end - h);
  if (len == 0 || len >= 48) return false;
  char host[48];
  for (size_t i = 0; i < len; i++) host[i] = (char)tolower((unsigned char)h[i]);
  host[len] = 0;
  const SdPkg &p = sdPkgs[sdRunning];
  for (uint8_t i = 0; i < p.hostCount; i++)
    if (strcmp(p.hosts[i], host) == 0) return true;
  return false;
}

static int apiHttpReq(const char *method, const char *url, const char *body, char *buf, uint32_t cap, int *httpStatus) {
  if (httpStatus) *httpStatus = 0;
  if (!method || !buf || cap < 2 || !sdHostAllowed(url)) return -1;
  bool isPost = strcmp(method, "POST") == 0;
  if (!isPost && strcmp(method, "GET") != 0) return -1;
  buf[0] = 0;
  if (!netUp()) return -2;
  sdGuardClear();  // bounded HTTPS request may take a few seconds
  int ret = -2;
  {
    HTTPClient http;
    WiFiClientSecure tls;
    netTrust(tls, false);
    http.setReuse(false);
    http.setUserAgent("StickyOS/1.20");
    http.setConnectTimeout(5000);
    http.setTimeout(6000);
    if (http.begin(tls, url)) {
      int code = -1;
      if (isPost) {
        http.addHeader("Content-Type", "application/json");
        http.addHeader("Accept", "application/json");
        code = http.POST(body ? String(body) : String(""));
      } else {
        code = http.GET();
      }
      if (httpStatus) *httpStatus = code;
      if (code > 0) {
        WiFiClient *stream = http.getStreamPtr();
        uint32_t limit = min<uint32_t>(cap - 1, 65535u);
        uint32_t got = 0;
        int remain = http.getSize();  // -1 if chunked
        uint32_t t0 = millis();
        while (http.connected() && got < limit && (remain < 0 || remain > 0) && millis() - t0 < 6000) {
          size_t avail = stream ? stream->available() : 0;
          if (avail) {
            size_t want = min<size_t>(avail, limit - got);
            int n = stream->readBytes(buf + got, want);
            if (n > 0) {
              got += (uint32_t)n;
              if (remain > 0) remain -= n;
            }
          } else {
            delay(5);
          }
        }
        buf[got] = 0;
        ret = (int)got;
      }
      http.end();
    }
  }
  sdGuardSet();
  return ret;
}

// v5: the owner's Home Assistant, for an app that asked for it (hass.cpp holds the connection).
static bool sdHassAllowed() { return sdRunning >= 0 && sdPkgs && sdPkgs[sdRunning].hass; }
static int apiHassSend(const char *json) { return sdHassAllowed() ? hassSend(json) : -1; }
static int apiHassRedraw() { return (int)cfg::num("hass.redraw"); }
static int apiHassState(char *why, uint32_t n) {
  if (!sdHassAllowed()) {
    if (why && n) strlcpy(why, "This app didn't ask for Home Assistant", n);
    return STICKY_HASS_FAILED;
  }
  return hassState(why, n);
}

static sticky_api sdApi;
static void sdApiFill() {
  sdApi = sticky_api{STICKY_API_VERSION, sizeof(sticky_api), (int16_t)W, (int16_t)H, (int16_t)sdTop(),
                     apiFillRect, apiRect, apiRoundRect, apiLine, apiCircle, apiText, apiTextWidth,
                     apiMillis, apiLocalTime, apiLog, apiRedraw, apiAlloc, apiFree, apiFormat, apiReadFile,
                     apiUtc, apiLanguage, apiTriangle, apiThickLine, apiLoad, apiSave, apiTextInput,
                     apiHostRead, apiHttpReq, apiHassSend, apiHassState, apiHassRedraw};
}

// ---------------------------------------------------------------- open and close

static void sdAppClose() {
  if (sdApp && sdApp->close) {
    sdGuardSet();
    sdApp->close(sdAppState, &sdApi);
    sdGuardClear();
  }
  for (void *p : sdAllocs) heap_caps_free(p);
  sdAllocs.clear();
  if (sdElfLoaded) esp_elf_deinit(&sdElf);
  if (sdRunId[0] && (sdApp || sdElfLoaded)) Serial.printf("sdapps: closed %s\n", sdRunId);
  sdElfLoaded = false, sdApp = nullptr, sdAppState = nullptr, sdRunning = -1, sdTyping = false, sdRunId[0] = 0;
  hassEnd();  // whichever app it was: no one is listening now
}


// An event for the running app (v2 apps; a v1 app has none): SD_TOOK when it took it,
// SD_DREW when the screen was drawn for it (so the caller doesn't draw it again).
// draw false: the screen is left alone, and SD_WANTS says the app asked for it (the caller draws once).
enum { SD_TOOK = 1, SD_DREW = 2, SD_WANTS = 4 };
static int sdSendEv(int type, int a, int b, const char *text, bool draw = true) {
  if (sdRunning < 0 || !sdApp || sdApp->size < offsetof(sticky_app, event) + sizeof(sdApp->event) || !sdApp->event) return 0;
  sticky_event e = {type, a, b, text};
  sdApiFill();
  sdGuardSet();
  int r = sdApp->event(sdAppState, &sdApi, &e);
  sdGuardClear();
  int out = (r & STICKY_HANDLED) ? SD_TOOK : 0;
  if ((r & STICKY_REDRAW) == STICKY_REDRAW || sdWantDraw) {
    sdWantDraw = false;
    if (draw) render(false), out |= SD_DREW;
    else out |= SD_WANTS;
  }
  return out;
}
static bool sdSend(int type, int a, int b, const char *text) { return sdSendEv(type, a, b, text) & SD_TOOK; }

static bool sdChannelOk(const char *c) {
  int n = 0;
  for (; c[n]; n++)
    if (!((c[n] >= 'a' && c[n] <= 'z') || (c[n] >= '0' && c[n] <= '9') || c[n] == '_' || c[n] == '-')) return false;
  return n <= 31;
}

// Whether the running app is on screen and can be sent an event now.
static bool sdHostShown() {
  return !setupMode && screen == SCREEN_APP && app == APP_SDAPPS && sdRunning >= 0 && sdApp && !sdTyping;
}
// A message from a computer for an app: kept, and told to the app if it's the one on screen.
// Its place among the app's channels; -1: no such app installed or a ninth channel; -2: no memory;
// -3: another app is open (its messages are the ones kept). draw false: see sdSendEv; *wants is
// set when the app asked for a redraw.
static int sdHostMessage(const char *id, const char *channel, const char *text, size_t len, bool broker = false,
                         bool draw = true, bool *wants = nullptr) {
  if (sdFind(id) < 0 || !sdChannelOk(channel)) return -1;
  if (sdRunning >= 0 && strcmp(sdPkgs[sdRunning].id, id)) return -3;
  if (!sdHost) sdHost = (SdHostMsg *)heap_caps_malloc(sizeof(SdHostMsg) * SD_HOST_CHANNELS, MALLOC_CAP_SPIRAM);
  if (!sdHost) return -2;
  if (strcmp(sdHostId, id)) sdHostCount = 0, strlcpy(sdHostId, id, sizeof sdHostId);  // another app's turn
  int k = 0;
  while (k < sdHostCount && strcmp(sdHost[k].channel, channel)) k++;
  if (k == SD_HOST_CHANNELS) return -1;
  len = min(len, SD_HOST_MAX);
  SdHostMsg &m = sdHost[k];
  bool same = k < sdHostCount && m.len == len && !memcmp(m.text, text, len);
  if (k == sdHostCount) sdHostCount++, m.told = false, m.broker = false;
  if (broker) m.broker = true;  // once the broker has it, the broker taking it away takes it off the board, cable or not
  if (same && m.told) return k;  // the broker's retained message, read again: nothing new for the app
  if (!same) {
    strlcpy(m.channel, channel, sizeof m.channel);
    memcpy(m.text, text, len);
    m.text[len] = 0, m.len = len, m.told = false;
    m.at = millis();
  }
  if (sdHostShown()) {
    m.told = true;
    int r = sdSendEv(STICKY_EV_HOST, k, 0, m.text, draw);
    if (wants && (r & SD_WANTS)) *wants = true;
  }
  return k;
}

// A sender taken away by cable (app_data with no data): its channel goes, and the app reads them all again.
static bool sdHostRemove(const char *id, const char *channel) {
  if (!sdHost || strcmp(sdHostId, id)) return false;
  for (int k = 0; k < sdHostCount; k++) {
    if (strcmp(sdHost[k].channel, channel)) continue;
    memmove(&sdHost[k], &sdHost[k + 1], sizeof(SdHostMsg) * (sdHostCount - 1 - k));
    sdHostCount--;
    if (sdHostShown() && !strcmp(sdPkgs[sdRunning].id, id)) sdSendEv(STICKY_EV_HOST, -1, 0, nullptr);
    return true;
  }
  return false;
}

// The broker's side of it. On the network task: while an app that takes messages (needs.host) is
// on screen and a broker is set, its retained messages are read once a minute.
static AppMessage *sdMqttIn = nullptr;       // SD_HOST_CHANNELS, PSRAM: the network task fills it...
static volatile int sdMqttInCount = 0;       // ...then raises this, and leaves it alone until the loop took them
static char sdMqttInId[25] = "";
static char sdMqttErr[96] = "";             // why the broker couldn't be read, for the app to say
static volatile bool sdMqttErrReady = false;
static volatile bool sdMqttInReady = false;  // ...and this too: 0 messages is an answer as well (all were taken away)
static uint32_t sdHostNextAt;
static uint8_t sdHostFails;
static void sdHostNetTick() {
  static char lastId[25];
  if (setupMode || !(screen == SCREEN_APP && app == APP_SDAPPS) || sdRunning < 0 || !appBrokerConfigured()) return;
  if (sdMqttInReady) return;  // the loop hasn't taken the last ones yet
  char id[25];
  strlcpy(id, sdRunId, sizeof id);  // the loop's own copy of the id: sdPkgs can be sorted under us
  int k = sdFind(id);
  if (k < 0 || !sdPkgs[k].host) return;
  if (!strcmp(id, lastId) && sdHostNextAt && (int32_t)(millis() - sdHostNextAt) < 0) return;
  if (aiOnNetwork()) return;  // one TLS session at a time
  if (!sdMqttIn) sdMqttIn = (AppMessage *)heap_caps_malloc(sizeof(AppMessage) * SD_HOST_CHANNELS, MALLOC_CAP_SPIRAM);
  if (!sdMqttIn) return;
  String error;
  int n = fetchAppMessages(id, sdMqttIn, SD_HOST_CHANNELS, error);
  sdHostFails = n >= 0 ? 0 : min<uint8_t>(sdHostFails + 1, 3);  // on screen only: never long between tries
  sdHostNextAt = millis() + (n >= 0 ? 60000UL : backoffMs(sdHostFails));
  if (!sdHostNextAt) sdHostNextAt = 1;
  strlcpy(lastId, id, sizeof lastId);
  if (n < 0) {
    Serial.printf("sdapps: no messages for %s from the broker: %s\n", id, error.c_str());
    if (!sdMqttErrReady) strlcpy(sdMqttErr, error.c_str(), sizeof sdMqttErr), strlcpy(sdMqttInId, id, sizeof sdMqttInId), sdMqttErrReady = true;
    return;
  }
  Serial.printf("sdapps: %d message(s) for %s on the broker\n", n, id);
  strlcpy(sdMqttInId, id, sizeof sdMqttInId);
  sdMqttInCount = n;
  sdMqttInReady = true;
}
// On the loop: what the network task read goes to the app, and the screen is drawn once for all of it.
static void sdHostPoll() {
  bool wants = false;
  if (sdMqttErrReady) {  // the app can say why nothing comes
    if (sdHostShown() && !strcmp(sdMqttInId, sdPkgs[sdRunning].id) && (sdSendEv(STICKY_EV_HOST, -2, 0, sdMqttErr, false) & SD_WANTS))
      wants = true;
    sdMqttErrReady = false;
  }
  if (sdMqttInReady) {
    int n = sdMqttInCount;
    if (sdRunning >= 0 && !strcmp(sdMqttInId, sdPkgs[sdRunning].id)) {  // else: read for an app since closed
      for (int i = 0; i < n; i++)
        sdHostMessage(sdMqttInId, sdMqttIn[i].channel, sdMqttIn[i].text, sdMqttIn[i].len, true, false, &wants);
      // What the broker no longer has (its sender was taken off it) goes, and the app reads them all again.
      bool gone = false;
      if (sdHost && !strcmp(sdHostId, sdMqttInId))
        for (int k = sdHostCount - 1; k >= 0; k--) {
          if (!sdHost[k].broker) continue;
          int i = 0;
          while (i < n && strcmp(sdMqttIn[i].channel, sdHost[k].channel)) i++;
          if (i < n) continue;
          memmove(&sdHost[k], &sdHost[k + 1], sizeof(SdHostMsg) * (sdHostCount - 1 - k));
          sdHostCount--, gone = true;
        }
      if (gone && sdHostShown() && (sdSendEv(STICKY_EV_HOST, -1, 0, nullptr, false) & SD_WANTS)) wants = true;
    }
    sdMqttInReady = false;
  }
  // What came while the keyboard was up.
  if (sdHost && sdHostShown() && !strcmp(sdHostId, sdPkgs[sdRunning].id))
    for (int k = 0; k < sdHostCount; k++)
      if (!sdHost[k].told) {
        sdHost[k].told = true;
        if (sdSendEv(STICKY_EV_HOST, k, 0, sdHost[k].text, false) & SD_WANTS) wants = true;
      }
  if (wants) render(false);
}

// On the loop: what came from Home Assistant goes to the app on screen (held while its keyboard is up),
// and the screen is drawn once for all of it. 64 messages a turn at most, so the loop keeps turning.
static void sdHassPoll() {
  if (!sdHassAllowed() || !sdHostShown()) return;
  bool wants = false;
  if (hassStateChanged() && (sdSendEv(STICKY_EV_HASS, -1, 0, nullptr, false) & SD_WANTS)) wants = true;
  for (int i = 0; i < 64; i++) {
    size_t len = 0;
    char *m = hassTake(&len);
    if (!m) break;
    if (sdSendEv(STICKY_EV_HASS, 0, (int)len, m, false) & SD_WANTS) wants = true;
    hassFree(m);
  }
  if (wants) render(false);
}

// The keyboard's answer: a key (redraw once the typing pauses), Cancel or Done (to the app).
static void sdTypeResult(int r) {
  if (r == KB_CHANGED) return redrawSoon();
  if (r != KB_DONE && r != KB_CANCEL) return;
  sdTyping = false;
  String text = sdKb.text;
  if (!sdSendEv(STICKY_EV_TEXT, r == KB_DONE, 0, text.c_str())) render(false);  // neither took nor drew: the app's screen again
}

// The buttons and swipes, from sticky-os.ino: true when the app took them.
static bool sdAppsMove(int move) {
  if (sdRunning < 0) return false;
  if (sdTyping) return true;
  return sdSend(STICKY_EV_MOVE, move > 0 ? 1 : -1, 0, nullptr);
}
static bool sdAppsSwipe(int dx, int dy) {
  if (sdRunning < 0) return false;
  if (sdTyping) return true;  // typing: a sloppy swipe mustn't change app
  return sdSend(STICKY_EV_SWIPE, dx, dy, nullptr);
}
static void sdAppsOk() {
  if (sdTyping) return sdTypeResult(KB_DONE);  // OK: Done
  int r = sdSendEv(STICKY_EV_OK, 0, 0, nullptr);
  if (!(r & SD_TOOK) && !(r & SD_DREW)) render(true);  // not the app's: OK's full refresh, once
}

static bool sdAppOpen(int i) {
  sdAppClose();
  sdOpenError[0] = 0;
  uint32_t t0 = millis();
  size_t before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), beforeInt = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  uint8_t *elf = nullptr;
  size_t elfLen = 0;
  SdPkg p;
  memset(&p, 0, sizeof p);
  strlcpy(p.id, sdPkgs[i].id, sizeof p.id);
  strlcpy(sdLastId, p.id, sizeof sdLastId);
  p.where = sdPkgs[i].where, p.rowY = sdPkgs[i].rowY;
  if (sdPkgs[i].state == PKG_CARD_OUT && !cardMount()) p = sdPkgs[i];
  else {
    if (sdPkgs[i].icon) heap_caps_free(sdPkgs[i].icon), sdPkgs[i].icon = nullptr;
    sdCheck(p, true, &elf, &elfLen);  // all of it, now: the files may have changed since the list
    sdPkgs[i] = p;
  }
  if (p.state != PKG_OK || !elf) {
    if (elf) heap_caps_free(elf);
    snprintf(sdOpenError, sizeof sdOpenError, "%s: %s", p.name, sdStateT(p.state));
    Serial.printf("sdapps: refused %s (%s)\n", p.id, PKG_STATE_TEXT[p.state]);
    return false;
  }
  uint32_t tCheck = millis() - t0;
  sdRunning = i;
  sdHostNextAt = 0, sdHostFails = 0;  // its messages are read from the broker straight away
  strlcpy(sdRunId, p.id, sizeof sdRunId);
  sdApiFill();
  sdGuardSet();
  esp_elf_init(&sdElf);
  int r = esp_elf_relocate(&sdElf, elf, elfLen);
  heap_caps_free(elf);
  const sticky_app *desc = nullptr;
  if (r == 0) {
    sdElfLoaded = true;
    char *argv[1] = {(char *)&desc};
    r = esp_elf_request(&sdElf, 0, 1, argv);
  }
  if (r != 0 || !desc || desc->api < 1 || desc->api > STICKY_API_VERSION || desc->size < offsetof(sticky_app, event) || !desc->draw) {
    sdGuardClear();
    snprintf(sdOpenError, sizeof sdOpenError, "%s couldn't start (%d)", p.name, r);
    Serial.printf("sdapps: %s didn't load: %d\n", p.id, r);
    if (sdElfLoaded) esp_elf_deinit(&sdElf);
    sdElfLoaded = false, sdRunning = -1, sdRunId[0] = 0;
    return false;
  }
  sdApp = desc;
  if (p.hass && desc->api >= 5) hassBegin();  // before open: the app may ask how it is straight away
  sdAppState = sdApp->open ? sdApp->open(&sdApi) : nullptr;
  sdGuardClear();
  Serial.printf("sdapps: opened %s %s in %u ms (checks %u ms): PSRAM %d B, internal %d B in use\n", p.id, p.version,
                (unsigned)(millis() - t0), (unsigned)tCheck, (int)(before - heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                (int)(beforeInt - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  return true;
}

// ---------------------------------------------------------------- the app's screens

static void sdAppsBegin() {
  if (sdGuardMagic == SD_GUARD) {
    sdGuardId[sizeof sdGuardId - 1] = 0;
    esp_reset_reason_t why = esp_reset_reason();
    bool hung = why == ESP_RST_SW && sdGuardHung == SD_HUNG;
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT || hung) {
      strlcpy(sdBlockedNote, sdGuardId, sizeof sdBlockedNote);  // the id; the screen says it in the board's language
      Serial.printf("sdapps: %s crashed the board and was stopped\n", sdGuardId);
      appstore::listSet(sdLists(), ".blocked", sdGuardId, true);
    }
  }
  sdGuardClear();
  sdGuardHung = 0;
  if (rtcHassApp[0] && !sdLastId[0]) strlcpy(sdLastId, rtcHassApp, sizeof sdLastId);  // woken on it: opened again
  static esp_timer_handle_t hangTimer;
  if (!hangTimer) {
    esp_timer_create_args_t a = {};
    a.callback = sdHangCheck, a.name = "sdhang";
    if (esp_timer_create(&a, &hangTimer) == ESP_OK) esp_timer_start_periodic(hangTimer, 1000000);
  }
  if (!sdPkgs) sdPkgs = (SdPkg *)heap_caps_calloc(SDAPPS_MAX, sizeof(SdPkg), MALLOC_CAP_SPIRAM);
  mkdir(APPS_BOARD, 0777);
  sdScan();  // the home screen's icons
}

// Opening the host slot: package k (its icon on the home screen), or, with none, the list.
static void sdAppsOpen(int k) {
  if (k < 0) {
    if (sdRunning < 0) sdScan();
    return;
  }
  if (k >= sdPkgCount) return;
  if (sdRunning == k && sdApp) return;  // already open: as it was
  sdAppOpen(k);
}

// Leaving the app for another or for home: it's closed, its memory freed.
// The open app's id when it is a Home Assistant one (deepSleep(): a wake comes back to it).
static void sdAppsHassId(char *out, size_t n) {
  if (sdRunning >= 0 && sdPkgs && sdPkgs[sdRunning].hass) strlcpy(out, sdPkgs[sdRunning].id, n);
}
static void sdAppsLeave() {
  if (sdApp || sdElfLoaded) sdAppClose();
}
static bool sdAppLoaded() { return sdApp || sdElfLoaded; }

// A card put in or taken out: the icons follow (sticky-os.ino's loop, about once a second).
static bool sdAppsPoll() {
  bool in = cardIn();
  if (in == sdScanSlot && !sdScanSettling && (!sdScanCardIn || cardGeneration() == sdScanCard)) return false;
  if (sdRunning >= 0 && sdPkgs[sdRunning].where == appstore::CARD && !in) {
    Serial.printf("sdapps: the card came out under %s: closed\n", sdRunId);
    sdAppClose();
  }
  cardMount();  // out: unmounts it, so the next card mounts afresh; in: mounts it
  sdScan();
  Serial.printf("sdapps: card %s: %d app(s)\n", cardIn() ? "in" : "out", sdPkgCount);
  return true;
}

// A package's icon: its icon.bin, else its initial; a card-out one gets a small card at the corner.
static void sdPkgIcon(int k, int cx, int cy, int s) {
  if (k < 0 || k >= sdPkgCount) return;
  SdPkg &p = sdPkgs[k];
  if (p.icon && s >= 48) canvas->drawBitmap(cx - ICON_PX / 2, cy - ICON_PX / 2, p.icon, ICON_PX, ICON_PX, INK);
  else if (p.icon) {  // a list row's 32 x 32: half size, a pixel inked when any of its four is
    const int h = ICON_PX / 2;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < h; x++) {
        bool ink = false;
        for (int d = 0; d < 4 && !ink; d++) {
          int px = x * 2 + (d & 1), py = y * 2 + (d >> 1);
          ink = p.icon[py * (ICON_PX / 8) + px / 8] & (0x80 >> (px & 7));
        }
        if (ink) canvas->drawPixel(cx - h / 2 + x, cy - h / 2 + y, INK);
      }
  } else {
    char ini[8] = "";
    int n = 1;
    unsigned char c0 = (unsigned char)p.name[0];
    if (c0 >= 0xC0) n = c0 >= 0xF0 ? 4 : c0 >= 0xE0 ? 3 : 2;  // a whole UTF-8 letter
    memcpy(ini, p.name, min<int>(n, strlen(p.name)));
    if (ini[0] >= 'a' && ini[0] <= 'z') ini[0] -= 32;
    const GFXfont *f = s >= 48 ? &FreeSansBold24pt7b : &FreeSansBold12pt7b;
    textCentre(cx, cy + (s >= 48 ? 17 : 9), f, ini);
  }
  if (p.state == PKG_CARD_OUT) {  // a little card, crossed: put it back in
    int w = s / 3, h = s * 2 / 5, x = cx + s / 2 - w + 4, y = cy + s / 2 - h + 4;
    canvas->fillRect(x - 3, y - 3, w + 6, h + 6, PAPER);
    canvas->drawRect(x, y, w, h, INK);
    canvas->drawRect(x + 1, y + 1, w - 2, h - 2, INK);
    canvas->drawLine(x, y + h - 1, x + w - 1, y, INK);
    canvas->drawLine(x + 1, y + h - 1, x + w - 1, y + 1, INK);
  }
}

static const char *sdBarTitle() { return sdRunning >= 0 ? sdPkgs[sdRunning].name : sdLastId[0] && sdFind(sdLastId) >= 0 ? sdPkgs[sdFind(sdLastId)].name : "Apps"; }

static void sdAppsIcon(int cx, int cy, int s, int t) {
  // A microSD card: a tall card with its top-right corner cut, contacts at the top.
  int w = s * 56 / 100, h = s * 74 / 100, x = cx - w / 2, y = cy - h / 2, cut = w / 3;
  for (int k = 0; k < t; k++) {
    canvas->drawLine(x + k, y + h - 1, x + k, y + k, INK);                         // left
    canvas->drawLine(x + k, y + k, x + w - cut, y + k, INK);                        // top
    canvas->drawLine(x + w - cut, y + k, x + w - 1 - k, y + cut, INK);              // the cut
    canvas->drawLine(x + w - 1 - k, y + cut, x + w - 1 - k, y + h - 1, INK);        // right
    canvas->drawLine(x, y + h - 1 - k, x + w - 1, y + h - 1 - k, INK);              // bottom
  }
  int cw = max(2, w / 9), gap = (w - cut - 2 * t - 3 * cw) / 4;
  for (int i = 0; i < 3; i++) canvas->fillRect(x + t + gap + i * (cw + gap), y + t + h / 10, cw, h / 5, INK);
  textCentre(cx, y + h * 3 / 4, &FreeSansBold9pt7b, "SD");
}

static void drawSdApps() {
  if (sdRunning >= 0 && sdApp && sdTyping) return keyboardDraw(sdKb, BODY_Y + 4);
  if (sdRunning >= 0 && sdApp) {
    sdApiFill();
    sdGuardSet();
    sdApp->draw(sdAppState, &sdApi);
    sdGuardClear();
    canvas->setTextColor(INK);
    return;
  }
  // Nothing loaded but the app is fine (just installed or moved, back from quick settings): open it again.
  int k = sdPkgCurrent();
  if (k >= 0 && sdPkgs[k].state == PKG_OK && !sdOpenError[0] && sdAppOpen(k)) return drawSdApps();
  // It didn't open: why, and what to do.
  int y = BODY_Y + (H - BODY_Y) / 3;
  if (k >= 0) {
    textCentre(W / 2, y, &FreeSansBold18pt7b, sdPkgs[k].name);
    const char *why = sdOpenError[0] ? strchr(sdOpenError, ':') ? strchr(sdOpenError, ':') + 2 : sdOpenError : sdStateT(sdPkgs[k].state);
    if (sdPkgs[k].state == PKG_CARD_OUT) why = T(S_SDAPPS_CARD_OUT);
    int ly = y + 50;
    for (const String &l : wrapped(&FreeSans12pt7b, why, W - 40)) textCentre(W / 2, ly, &FreeSans12pt7b, l.c_str()), ly += 30;
    if (sdPkgs[k].state == PKG_BLOCKED) textCentre(W / 2, ly + 10, &FreeSans9pt7b, T(S_SDAPPS_BLOCKED_HINT));
    // Not the store's package as it signed it: a fresh copy from the store is the fix, or a newer Sticky OS if that one is refused too.
    int st = sdPkgs[k].state;
    if (st == PKG_UNSIGNED || st == PKG_BAD_SIG || st == PKG_CHANGED || st == PKG_BAD) {
      ly += 10;
      for (const String &l : wrapped(&FreeSans9pt7b, TF(S_SDAPPS_REINSTALL_HINT, SETUP_URL_SHORT), W - 40)) textCentre(W / 2, ly, &FreeSans9pt7b, l.c_str()), ly += 24;
    }
  } else {
    textCentre(W / 2, y, &FreeSans12pt7b, sdOpenError[0] ? sdOpenError : "No app here");
  }
  if (sdBlockedNote[0]) {
    char note[96];
    snprintf(note, sizeof note, T(S_SDAPPS_CRASHED), sdBlockedNote);
    textCentre(W / 2, H - 40, &FreeSans9pt7b, note);
  }
}

static void sdAppsTap(int x, int y) {
  if (sdRunning >= 0 && sdApp && sdTyping) return sdTypeResult(keyboardTap(sdKb, x, y));
  if (sdRunning >= 0 && sdApp) {
    int again = 0;
    if (sdApp->tap) {
      sdGuardSet();
      again = sdApp->tap(sdAppState, &sdApi, x, y);
      sdGuardClear();
    }
    if (again || sdWantDraw) sdWantDraw = false, render(false);
    return;
  }
  int k = sdPkgCurrent();  // not open: a tap tries again (the card may be back)
  if (k >= 0) sdAppsPoll(), k = sdPkgCurrent();
  if (k >= 0) sdAppOpen(k), render(false);
}

// Settings > Home screen apps: let every blocked app open again.
static void sdUnblockAll() {
  appstore::listClear(sdLists(), ".blocked");
  sdBlockedNote[0] = 0;
  sdScan();
}
static bool sdAnyBlocked() {
  for (int i = 0; i < sdPkgCount; i++)
    if (sdPkgs[i].state == PKG_BLOCKED) return true;
  return false;
}
static String sdStorageLine() {
  // Walking the apps' folder (a stat for every file) takes ~250 ms on LittleFS,
  // and Settings draws this line at every redraw: counted again only after a
  // scan (an install, a removal, a card in or out all scan).
  static unsigned countedAt = ~0u;
  static long bytes;
  if (countedAt != sdScanSerial) bytes = appstore::treeBytes(APPS_BOARD), countedAt = sdScanSerial;
  char v[96];
  snprintf(v, sizeof v, T(S_SDAPPS_STORAGE), (int)(bytes / 1024), (int)(APPS_QUOTA / 1024));
  return v;
}

// Serial: "sdapps" lists, "sdapps open <id>", "sdapps close", "sdapps unblock", "sdapps crash".
static void sdAppsCommand(const String &line) {
  String arg = line.substring(6);
  arg.trim();
  if (arg.startsWith("open ")) {
    String id = arg.substring(5);
    sdScan();
    for (int i = 0; i < sdPkgCount; i++)
      if (id == sdPkgs[i].id) {
        return openApp(APP_PKG + i);
      }
    Serial.printf("sdapps: no %s installed\n", id.c_str());
    return;
  }
  if (arg == "close") {
    sdAppClose();
    if (screen == SCREEN_APP && app == APP_SDAPPS) goHome();
    return;
  }
  if (arg == "unblock") {
    sdUnblockAll();
    Serial.println("sdapps: block list cleared");
    return;
  }
  if (arg == "update") {
    appAutoCheckAsk = true;
    Serial.println("sdapps: checking for app updates");
    return;
  }
  if (arg == "hang") {  // test the hang check: a guarded call that never returns
    if (sdRunning < 0) return void(Serial.println("sdapps: open an app first"));
    sdGuardSet();
    Serial.println("sdapps: hanging on purpose");
    Serial.flush();
    for (volatile uint32_t n = 0;; n++) {}  // busy, as a stuck app would be: it never yields
  }
  if (arg == "crash") {  // test the guard: crash inside a guarded call, as a bad app would
    if (sdRunning < 0) return void(Serial.println("sdapps: open an app first"));
    sdGuardSet();
    Serial.println("sdapps: crashing on purpose");
    Serial.flush();
    abort();
  }
  sdScan();
  Serial.printf("sdapps: %d app(s), %ld KB of %ld KB on the board, card %s%s%s\n", sdPkgCount, appstore::treeBytes(APPS_BOARD) / 1024,
                APPS_QUOTA / 1024, cardIn() ? "in" : "out", sdRunning >= 0 ? ", running " : "", sdRunning >= 0 ? sdPkgs[sdRunning].id : "");
  for (int i = 0; i < sdPkgCount; i++)
    Serial.printf("  %-12s %-16s %-8s api %d  %-5s %s%s%s\n", sdPkgs[i].id, sdPkgs[i].name, sdPkgs[i].version, sdPkgs[i].api,
                  sdPkgs[i].where == appstore::CARD ? "card" : "board", PKG_STATE_TEXT[sdPkgs[i].state],
                  sdPkgs[i].icon ? ", icon" : "", sdPkgHidden(i) ? ", hidden" : "");
}
