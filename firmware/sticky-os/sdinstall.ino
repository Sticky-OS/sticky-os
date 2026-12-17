// Installing apps from the setup app (a test, beside sdapps.ino).
//
// The setup page lists the store's catalog and sends a package here, a file at
// a time, over the same link as photos (USB or Bluetooth):
//   app_list                                  the apps, where each is, and the room in both places
//   app_begin   {app, size, where}             start: size is the package's bytes; where "auto"
//                                             (the board if it fits, else the card), "board" or
//                                             "card". An empty <root>/.incoming/<id>/ there.
//   app_file    {path, size, sha256}          one file of the package, then
//   app_chunk   {offset, data}                its bytes (base64), in order, until it's all there
//   app_install {app}                          check the package as a board opening it would (the
//                                             store's signature, every file's SHA-256), then put it
//                                             in <root>/<id>/ in place of the old one (and the
//                                             copy in the other place, if any, goes)
//   app_move    {app, to}                     to "board" or "card": copied, checked, then the old copy deleted
//   app_remove  {app}   app_abort
// ("app", not "id": a request's "id" is the setup protocol's own, matching answers to requests.)
// The page is only the courier: nothing it sends is trusted until app_install
// has checked the signature, so a page that lies gets a refused package.

#include "src/sdapp/appupdate.h"

static const int APPUP_CHUNK = 3072;  // as photos: bytes per app_chunk before base64
static const long APPUP_FILE_MAX = 4L * 1024 * 1024;
static struct {
  bool on = false;      // an install under way (app_begin done)
  char id[25] = "";
  uint8_t where = 0;    // appstore::BOARD or CARD
  String root;          // APPS_BOARD or APPS_CARD
  FILE *f = nullptr;    // the file being written
  String path;
  long size = 0, got = 0;
  uint8_t want[32];
  mbedtls_sha256_context sha;
  uint32_t at = 0;      // last request, for the timeout
} appUp;
static uint8_t *appUpBuf = nullptr;

static bool appFail(String &rest, const String &why) {
  rest = ",\"error\":" + pj::esc(why);
  return false;
}

static bool appIdOk(const String &id) {
  if (!id.length() || id.length() > 24) return false;
  for (char c : id)
    if (!(isdigit((unsigned char)c) || (c >= 'a' && c <= 'z') || c == '_' || c == '-')) return false;
  return true;
}

static bool appRmTree(const String &dir) { return appstore::rmTree(dir.c_str()); }
static String appRoot(uint8_t where) { return where == appstore::CARD ? APPS_CARD : APPS_BOARD; }
static String appIncoming() { return appUp.root + "/.incoming/" + appUp.id; }
static const char *whereName(uint8_t w) { return w == appstore::CARD ? "card" : "board"; }

static void appUpStop(const char *why) {
  if (appUp.f) fclose(appUp.f), appUp.f = nullptr;
  if (appUp.on) {
    Serial.printf("sdapps: install of %s dropped: %s\n", appUp.id, why);
    appRmTree(appIncoming());
  }
  appUp.on = false;
}

// mkdir -p for the folders of `path` below `base`.
static bool appMkdirs(const String &base, const String &path) {
  int at = 0;
  while ((at = path.indexOf('/', at)) > 0) {
    String d = base + "/" + path.substring(0, at);
    if (mkdir(d.c_str(), 0777) != 0 && errno != EEXIST) return false;
    at++;
  }
  return true;
}

// The room in both places: "storage":{"board":{"apps","quota","free","reserve"},"card":{"free","total"}|null}
static String appStorageJson() {
  appstore::Space sp = sdSpace();
  String s = String(",\"storage\":{\"board\":{\"apps\":") + sp.boardApps + ",\"quota\":" + sp.boardQuota + ",\"free\":" + sp.boardFree +
             ",\"reserve\":" + sp.reserve + "},\"card\":";
  // The card's real size: a long is 32 bits here, so sdSpace() stops at 2 GB (enough to pick a place, not to show).
  uint64_t t = 0, f = 0;
  if (sp.cardIn && esp_vfs_fat_info(CARD_ROOT, &t, &f) == ESP_OK) {
    char c[64];
    snprintf(c, sizeof c, "{\"free\":%llu,\"total\":%llu}", (unsigned long long)f, (unsigned long long)t);
    s += c;
  } else s += "null";
  return s + "}";
}

static String appListJson() {
  sdScan();
  String s = ",\"card\":" + String(sdScanCardIn ? "true" : "false") + ",\"api\":" + STICKY_API_VERSION + appStorageJson() + ",\"apps\":[";
  for (int i = 0; i < sdPkgCount; i++) {
    const SdPkg &p = sdPkgs[i];
    s += String(i ? "," : "") + "{\"id\":" + pj::esc(p.id) + ",\"name\":" + pj::esc(p.name) + ",\"version\":" + pj::esc(p.version) +
         ",\"ok\":" + (p.state == PKG_OK ? "true" : "false") + ",\"state\":" + pj::esc(PKG_STATE_TEXT[p.state]) +
         ",\"where\":\"" + whereName(p.where) + "\",\"present\":" + (p.state == PKG_CARD_OUT ? "false" : "true") +
         ",\"bytes\":" + (p.state == PKG_CARD_OUT ? 0 : appstore::treeBytes(sdDir(p).c_str())) + "}";
  }
  return s + "]";
}

// Where an app of `bytes` goes (want: -1 auto, BOARD, CARD); the room an old copy takes counts as free.
static appstore::Pick appPick(const String &id, long bytes, int want) {
  appstore::Space sp = sdSpace();
  long onBoard = appstore::treeBytes((String(APPS_BOARD "/") + id).c_str());
  long onCard = sp.cardIn ? appstore::treeBytes((String(APPS_CARD "/") + id).c_str()) : 0;
  return appstore::pick(sp, bytes + 8192, want, onBoard, onCard);  // + 8 KB: folders, and the app's settings later
}

static int appWant(const pj::Val &doc, const char *key) {
  pj::Val v;
  String w;
  if (!pj::member(doc, key, v) || !pj::str(v, w)) return -1;
  return w == "board" ? appstore::BOARD : w == "card" ? appstore::CARD : -1;
}

static bool appNoRoom(String &rest, appstore::Pick p, long bytes) {
  appstore::Space sp = sdSpace();
  rest = String(",\"error\":") + pj::esc(appstore::pickText(p)) + ",\"room\":{\"need\":" + bytes + ",\"why\":\"" +
         (p == appstore::NEEDS_CARD ? "needs-card" : p == appstore::NO_ROOM_BOARD ? "board-full" : "card-full") + "\"}" + appStorageJson();
  (void)sp;
  return false;
}

static bool appOpBegin(const pj::Val &doc, String &rest) {
  pj::Val v;
  String id;
  if (!pj::member(doc, "app", v) || !pj::str(v, id) || !appIdOk(id)) return appFail(rest, "id: a-z, 0-9, _ and -, up to 24");
  long bytes = 0;
  if (pj::member(doc, "size", v) && (!pj::num(v, bytes) || bytes < 0 || bytes > 16L * 1024 * 1024)) return appFail(rest, "size: the package's bytes");
  if (!bytes) bytes = 512L * 1024;  // an older page that doesn't say: a guess big enough for most
  appstore::Pick pk = appPick(id, bytes, appWant(doc, "where"));
  if (pk != appstore::PICK_BOARD && pk != appstore::PICK_CARD) return appNoRoom(rest, pk, bytes);
  appUpStop("a new install started");
  appUp.where = pk == appstore::PICK_CARD ? appstore::CARD : appstore::BOARD;
  appUp.root = appRoot(appUp.where);
  strlcpy(appUp.id, id.c_str(), sizeof appUp.id);
  mkdir(appUp.root.c_str(), 0777);
  mkdir((appUp.root + "/.incoming").c_str(), 0777);
  String dir = appIncoming();
  appRmTree(dir);  // what a dropped install left
  if (mkdir(dir.c_str(), 0777) != 0) return appFail(rest, String("can't make a folder ") + appstore::pickText(pk));
  if (!appUpBuf) appUpBuf = (uint8_t *)heap_caps_malloc(APPUP_CHUNK + 8, MALLOC_CAP_SPIRAM);
  if (!appUpBuf) return appFail(rest, "no memory");
  appUp.on = true, appUp.at = millis();
  Serial.printf("sdapps: install of %s (%ld bytes) started, %s\n", appUp.id, bytes, appstore::pickText(pk));
  rest = String(",\"chunk\":") + APPUP_CHUNK + ",\"where\":\"" + whereName(appUp.where) + "\"";
  return true;
}

static bool appOpFile(const pj::Val &doc, String &rest) {
  if (!appUp.on) return appFail(rest, "no install on: start with app_begin");
  pj::Val v;
  String path, hex;
  long size;
  if (!pj::member(doc, "path", v) || !pj::str(v, path) || !sdSafeName(path)) return appFail(rest, "path: a name in the package");
  if (!pj::member(doc, "size", v) || !pj::num(v, size) || size < 0 || size > APPUP_FILE_MAX) return appFail(rest, "size: up to 4 MB");
  if (!pj::member(doc, "sha256", v) || !pj::str(v, hex) || hex.length() != 64) return appFail(rest, "sha256: 64 hex digits");
  hex.toLowerCase();
  for (int i = 0; i < 32; i++) appUp.want[i] = strtoul(hex.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
  if (appUp.f) fclose(appUp.f), appUp.f = nullptr;
  String base = appIncoming();
  if (!appMkdirs(base, path)) return appFail(rest, "can't make a folder for it");
  appUp.f = fopen((base + "/" + path).c_str(), "wb");
  if (!appUp.f) return appFail(rest, String("can't write ") + (appUp.where == appstore::CARD ? "to the card" : "on the board"));
  appUp.path = path, appUp.size = size, appUp.got = 0, appUp.at = millis();
  mbedtls_sha256_init(&appUp.sha);
  mbedtls_sha256_starts(&appUp.sha, 0);
  if (size == 0) return appUpFileDone(rest);
  rest = ",\"next\":0";
  return true;
}

static bool appUpFileDone(String &rest) {
  uint8_t got[32];
  mbedtls_sha256_finish(&appUp.sha, got);
  mbedtls_sha256_free(&appUp.sha);
  fclose(appUp.f), appUp.f = nullptr;
  if (memcmp(got, appUp.want, 32)) {
    String why = appUp.path + " arrived damaged (its SHA-256 differs)";
    appUpStop(why.c_str());
    return appFail(rest, why + ". Try again.");
  }
  rest = String(",\"next\":") + appUp.got + ",\"done\":true";
  return true;
}

static bool appOpChunk(const pj::Val &doc, String &rest) {
  if (!appUp.on || !appUp.f) return appFail(rest, "no file under way: send app_file first");
  pj::Val v;
  long offset;
  if (!pj::member(doc, "offset", v) || !pj::num(v, offset)) return appFail(rest, "no offset");
  if (offset != appUp.got) {
    rest = String(",\"error\":\"expected offset ") + appUp.got + "\",\"next\":" + appUp.got;
    return false;
  }
  if (!pj::member(doc, "data", v) || v.type != pj::STR) return appFail(rest, "no data");
  const unsigned char *b64 = (const unsigned char *)v.p + 1;
  size_t b64n = v.n - 2, n = 0;
  if (b64n > (APPUP_CHUNK + 2) / 3 * 4 || memchr(b64, '\\', b64n) ||
      mbedtls_base64_decode(appUpBuf, APPUP_CHUNK + 8, &n, b64, b64n) != 0 || n == 0 || n > (size_t)APPUP_CHUNK)
    return appFail(rest, String("data: base64 of 1 to ") + APPUP_CHUNK + " bytes");
  if (appUp.got + (long)n > appUp.size) {
    appUpStop("more data than its size");
    return appFail(rest, "more data than the size given: install dropped");
  }
  if (fwrite(appUpBuf, 1, n, appUp.f) != n) {
    appUpStop("write failed");
    return appFail(rest, String("Couldn't write ") + (appUp.where == appstore::CARD ? "to the card (is it full?)" : "on the board (is it full?)") + ". Install dropped.");
  }
  mbedtls_sha256_update(&appUp.sha, appUpBuf, n);
  appUp.got += n, appUp.at = millis();
  if (appUp.got == appUp.size) return appUpFileDone(rest);
  rest = String(",\"next\":") + appUp.got;
  return true;
}

// A package in a folder (.incoming), checked as sdapps.ino checks one before opening it.
static const char *appVerifyIncoming(const String &dir, const char *id, String &name, String &version) {
  String m = sdReadSmall((dir + "/manifest.json").c_str(), 4096);
  if (!m.length()) return "no manifest.json";
  if (!sdSignatureOk(m, (dir + "/manifest.sig").c_str())) return "the store's signature doesn't match: not installed";
  if (jsonString(m, "id") != id) return "the package is for another id";
  long api = jsonInt(m, "api");
  if (api < 1 || api > STICKY_API_VERSION) return "it needs a newer Sticky OS: update the board first";
  bool sawElf = false;
  for (auto &f : sdManifestFiles(m)) {
    if (!sdSafeName(f.first)) return "a file name in the manifest isn't allowed";
    uint8_t h[32];
    if (!sdHashFile((dir + "/" + f.first).c_str(), h) || !sdHexIs(f.second, h)) return "a file is missing or differs from the manifest";
    sawElf |= f.first == "app.elf";
  }
  if (!sawElf) return "no app.elf in the package";
  name = jsonString(m, "name"), version = jsonString(m, "version");
  return nullptr;
}

static bool appOpInstall(const pj::Val &doc, String &rest) {
  pj::Val v;
  String id;
  if (!pj::member(doc, "app", v) || !pj::str(v, id) || !appIdOk(id)) return appFail(rest, "no id");
  if (!appUp.on || id != appUp.id) return appFail(rest, "no install of " + id + " under way");
  if (appUp.f) {
    appUpStop("a file was cut short");
    return appFail(rest, "a file was cut short: install dropped");
  }
  String name, version;
  uint32_t t0 = millis();
  const char *why = appVerifyIncoming(appIncoming(), appUp.id, name, version);
  if (why) {
    appUpStop(why);
    return appFail(rest, String("Not installed: ") + why);
  }
  // In place of the old one: close it if it's open, then swap the folders.
  if (sdRunning >= 0 && !strcmp(sdPkgs[sdRunning].id, appUp.id)) sdAppClose();
  String dst = appUp.root + "/" + appUp.id, src = appIncoming();
  // The app's saved settings carry over: from the copy it replaces, or from its copy in the other place.
  String other = appRoot(appUp.where == appstore::CARD ? appstore::BOARD : appstore::CARD) + "/" + appUp.id;
  bool otherOk = appUp.where == appstore::CARD || cardMount();
  if (sdExists((dst + "/.state").c_str())) rename((dst + "/.state").c_str(), (src + "/.state").c_str());
  else if (otherOk && sdExists((other + "/.state").c_str())) appstore::copyTree((other + "/.state").c_str(), (src + "/.state").c_str());
  else clujBusSeedState(appUp.id, src);  // ClujBus, the first time: the built-in one's favourites
  appRmTree(dst);
  if (rename(src.c_str(), dst.c_str()) != 0) {
    appUpStop("rename failed");
    return appFail(rest, "couldn't move the app into place");
  }
  // A copy in the other place goes: one copy of each app.
  if (otherOk) appRmTree(other);
  appstore::listSet(sdLists(), ".blocked", appUp.id, false);  // a new version gets a new chance
  appUp.on = false;
  Serial.printf("sdapps: installed %s %s %s (checked in %u ms)\n", id.c_str(), version.c_str(),
                appUp.where == appstore::CARD ? "on the card" : "on the board", (unsigned)(millis() - t0));
  rest = ",\"app\":{\"id\":" + pj::esc(id) + ",\"name\":" + pj::esc(name) + ",\"version\":" + pj::esc(version) + ",\"where\":\"" +
         whereName(appUp.where) + "\"}" + appListJson();
  appRedrawAfterChange();
  return true;
}

// After an install, move or removal: the screens that show installed apps are drawn again
// (Home's icons, Settings > Home screen apps, the app itself, reopened from its new copy).
static void appRedrawAfterChange() {
  if (setupMode) return;
  if (screen == SCREEN_HOME || (screen == SCREEN_APP && (app == APP_SDAPPS || (app == APP_SETTINGS && settingsPage == SP_APPS)))) render(false);
}

static bool ok_moved(String &rest, const String &) {
  rest = appListJson();
  appRedrawAfterChange();
  return true;
}

// Moves an app between the board and the card: copied into .incoming there, checked as an
// install is, put in place, and only then the old copy deleted.
static bool appOpMove(const pj::Val &doc, String &rest) {
  pj::Val v;
  String id;
  if (!pj::member(doc, "app", v) || !pj::str(v, id) || !appIdOk(id)) return appFail(rest, "no id");
  int to = appWant(doc, "to");
  if (to < 0) return appFail(rest, "to: \"board\" or \"card\"");
  sdScan();
  int k = sdFind(id.c_str());
  if (k < 0) return appFail(rest, "no " + id + " on the board or the card");
  if (sdPkgs[k].state == PKG_CARD_OUT) return appFail(rest, "Put the microSD card back in first: the app is on it.");
  if (sdPkgs[k].where == to) return ok_moved(rest, id);
  String src = sdDir(sdPkgs[k]);
  long bytes = appstore::treeBytes(src.c_str());
  appstore::Pick pk = appPick(id, bytes, to);
  if (pk != appstore::PICK_BOARD && pk != appstore::PICK_CARD) return appNoRoom(rest, pk, bytes);
  appUpStop("an app is being moved");
  if (sdRunning == k) sdAppClose();
  String root = appRoot(to), tmp = root + "/.incoming/" + id, dst = root + "/" + id;
  mkdir(root.c_str(), 0777);
  mkdir((root + "/.incoming").c_str(), 0777);
  appRmTree(tmp);
  String name, version;
  errno = 0;
  bool copied = appstore::copyTree(src.c_str(), tmp.c_str());
  if (!copied) Serial.printf("sdapps: copy %s -> %s failed at %s: errno %d %s\n", src.c_str(), tmp.c_str(), appstore::lastError().c_str(), errno, strerror(errno));
  const char *why = copied ? appVerifyIncoming(tmp, id.c_str(), name, version) : "the copy failed (is it full?)";
  if (!why) {
    appRmTree(dst);
    if (rename(tmp.c_str(), dst.c_str()) != 0) why = "couldn't put it in place";
  }
  if (why) {
    appRmTree(tmp);
    return appFail(rest, String("Not moved: ") + why);
  }
  appRmTree(src);
  Serial.printf("sdapps: moved %s to the %s (%ld bytes)\n", id.c_str(), whereName(to), bytes);
  return ok_moved(rest, id);
}

static bool appOpRemove(const pj::Val &doc, String &rest) {
  pj::Val v;
  String id;
  if (!pj::member(doc, "app", v) || !pj::str(v, id) || !appIdOk(id)) return appFail(rest, "no id");
  sdScan();
  int k = sdFind(id.c_str());
  if (k < 0) return ok_moved(rest, id);  // already gone
  if (sdPkgs[k].state == PKG_CARD_OUT) return appFail(rest, "Put the microSD card back in to remove it: the app is on it.");
  if (sdRunning == k) sdAppClose();
  if (!appRmTree(sdDir(sdPkgs[k]))) return appFail(rest, String("couldn't delete it from the ") + whereName(sdPkgs[k].where));
  // An older copy in the other place (left on a card that was out when it was installed on the board) goes too.
  if (sdPkgs[k].where == appstore::CARD) appRmTree(String(APPS_BOARD "/") + id);
  else if (cardMount()) appRmTree(String(APPS_CARD "/") + id);
  appstore::listSet(sdLists(), ".hidden", id.c_str(), false);
  appstore::listSet(sdLists(), ".blocked", id.c_str(), false);
  Serial.printf("sdapps: removed %s\n", id.c_str());
  rest = appListJson();
  if (!setupMode && screen == SCREEN_APP && app == APP_SDAPPS && sdPkgCurrent() < 0) goHome();
  else appRedrawAfterChange();
  return true;
}

// app_data: a message from the computer for an installed app ({"app": id, "data": up to 4 KB of
// text, "channel": the sender's name, optional}). The app reads it with host_read, and hears of it at
// once when it's the one open (STICKY_EV_HOST).
static bool appOpData(const pj::Val &doc, String &rest) {
  pj::Val v;
  String id, data, channel;
  if (!pj::member(doc, "app", v) || !pj::str(v, id) || !appIdOk(id)) return appFail(rest, "no id");
  if (!pj::member(doc, "data", v) || !pj::str(v, data) || data.length() > SD_HOST_MAX || strlen(data.c_str()) != data.length()) return appFail(rest, "data: text, up to 4096 bytes");
  if (pj::member(doc, "channel", v) && (!pj::str(v, channel) || !sdChannelOk(channel.c_str()))) return appFail(rest, "channel: a-z, 0-9, _ and -, up to 31");
  int at = sdFind(id.c_str());
  if (at < 0) return appFail(rest, id + " isn't installed");
  if (!sdPkgs[at].host) return appFail(rest, id + " takes no messages");
  if (!data.length()) {  // no text: this sender is taken away
    sdHostRemove(id.c_str(), channel.c_str());
    rest = String(",\"open\":") + (sdRunning >= 0 && !strcmp(sdPkgs[sdRunning].id, id.c_str()) ? "true" : "false");
    return true;
  }
  int k = sdHostMessage(id.c_str(), channel.c_str(), data.c_str(), data.length());
  if (k < 0) return appFail(rest, k == -2 ? "no memory" : k == -3 ? "another app is open" : "no room: 8 senders at most");
  bool open = sdRunning >= 0 && !strcmp(sdPkgs[sdRunning].id, id.c_str());
  rest = String(",\"open\":") + (open ? "true" : "false");
  return true;
}

bool sdAppOp(const String &op, const pj::Val &doc, bool readOnly, bool &ok, String &rest) {
  if (!op.startsWith("app_")) return false;
  rest = "";
  if (appUp.on && millis() - appUp.at > 60000) appUpStop("nothing came for a minute");
  if (op == "app_list") return ok = true, rest = appListJson(), true;
  bool known = op == "app_begin" || op == "app_file" || op == "app_chunk" || op == "app_install" || op == "app_remove" ||
               op == "app_move" || op == "app_abort" || op == "app_data";
  if (!known) return false;
  if (readOnly) return ok = appFail(rest, "read-only"), true;
  if (op == "app_begin") ok = appOpBegin(doc, rest);
  else if (op == "app_file") ok = appOpFile(doc, rest);
  else if (op == "app_chunk") ok = appOpChunk(doc, rest);
  else if (op == "app_install") ok = appOpInstall(doc, rest);
  else if (op == "app_remove") ok = appOpRemove(doc, rest);
  else if (op == "app_move") ok = appOpMove(doc, rest);
  else if (op == "app_data") ok = appOpData(doc, rest);
  else {
    bool was = appUp.on;
    appUpStop("the setup app stopped it");
    rest = String(",\"aborted\":") + (was ? "true" : "false");
    ok = true;
  }
  return true;
}

// The setup app's extra requests: photos (photostore.cpp), apps, the home screen, the card's files (sdfiles.ino).
bool setupExtraOp(const String &op, const pj::Val &doc, bool readOnly, bool &ok, String &rest) {
  return photoStoreOp(op, doc, readOnly, ok, rest) || sdAppOp(op, doc, readOnly, ok, rest) || homeOp(op, doc, readOnly, ok, rest) ||
         fileOp(op, doc, readOnly, ok, rest);
}
void setupExtraInfo(String &s) {
  photoStoreInfo(s);
  // v 2: apps live on the board too (app_begin's size and where, app_move, app_list's storage).
  s += String(",\"apps\":{\"v\":2,\"api\":") + STICKY_API_VERSION + ",\"chunk\":" + APPUP_CHUNK + ",\"card\":" + (cardIn() ? "true" : "false") + ",\"board\":true}";
  s += ",\"home\":1";  // home_list / home_set (sdhome.ino): Show / Hide on the home screen
  filesInfo(s);  // ,"files":{...} (sdfiles.ino)
}

// ---------------------------------------------------------------- automatic background updates for installed apps
// Runs on netTask right alongside firmware update checks (2 min after boot/update, once a day,
// or on Check now / `sdapps update`). Downloads and cryptographically verifies newer .sapp packages
// into <root>/.autoup/<id>/ on netTask, then hands off to loop() for an atomic swap when the app
// isn't open on screen. Never installs new apps the user didn't choose.

static const char *APP_CATALOG_BASE = "https://stickyos.org/apps/";
static const size_t APP_CATALOG_MAX = 32768;
static const size_t APP_AUTO_MAX_BYTES = 4u * 1024u * 1024u;

struct AppAutoPending {
  char id[25];
  char version[24];
  uint8_t where;
  bool valid;
};
static portMUX_TYPE appAutoMux = portMUX_INITIALIZER_UNLOCKED;
static AppAutoPending appAutoQ[8];
static volatile int appAutoQCount = 0;

static bool appAutoEnqueued(const char *id) {
  portENTER_CRITICAL(&appAutoMux);
  bool found = false;
  for (int i = 0; i < 8; i++)
    if (appAutoQ[i].valid && !strcmp(appAutoQ[i].id, id)) found = true;
  portEXIT_CRITICAL(&appAutoMux);
  return found;
}

static bool appAutoEnqueue(const char *id, const char *version, uint8_t where) {
  portENTER_CRITICAL(&appAutoMux);
  int slot = -1;
  for (int i = 0; i < 8; i++) {
    if (appAutoQ[i].valid && !strcmp(appAutoQ[i].id, id)) { slot = i; break; }
    if (!appAutoQ[i].valid && slot < 0) slot = i;
  }
  if (slot >= 0) {
    bool was = appAutoQ[slot].valid;
    strlcpy(appAutoQ[slot].id, id, sizeof appAutoQ[slot].id);
    strlcpy(appAutoQ[slot].version, version, sizeof appAutoQ[slot].version);
    appAutoQ[slot].where = where;
    appAutoQ[slot].valid = true;
    if (!was) appAutoQCount = appAutoQCount + 1;
  }
  portEXIT_CRITICAL(&appAutoMux);
  return slot >= 0;
}

static bool appAutoFetchHttps(const char *url, uint8_t *buf, size_t cap, size_t *outLen) {
  *outLen = 0;
  WiFiClientSecure tls;
  netTrust(tls, false);
  tls.setTimeout(15000);
  NetTls use;
  HTTPClient http;
  http.setReuse(false);
  http.setTimeout(15000);
  http.setConnectTimeout(10000);
  http.setUserAgent(String("sticky-os/") + updVersion());
  if (!http.begin((WiFiClient &)tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }
  int len = http.getSize();
  if (len > 0 && (size_t)len > cap) {
    http.end();
    return false;
  }
  WiFiClient *st = http.getStreamPtr();
  size_t got = 0;
  uint32_t last = millis();
  while (http.connected() || st->available() > 0) {
    int avail = st->available();
    if (avail > 0) {
      size_t want = (size_t)avail;
      if (got + want > cap) {
        http.end();
        return false;
      }
      int r = st->readBytes(buf + got, want);
      if (r > 0) got += (size_t)r, last = millis();
    } else {
      if (len >= 0 && got >= (size_t)len) break;
      if (millis() - last > 15000) {
        http.end();
        return false;
      }
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
  http.end();
  if (len >= 0 && got != (size_t)len) return false;
  *outLen = got;
  return got > 0;
}

static bool appAutoCheckOnNet() {
  if (!netUp() || appUp.on) return false;
  struct AppInstalledSnap {
    std::string id;
    std::string version;
    uint8_t where;
  };
  std::vector<AppInstalledSnap> inst;
  auto scanDir = [&](const char *root, uint8_t where) {
    DIR *d = opendir(root);
    if (!d) return;
    while (struct dirent *e = readdir(d)) {
      if (e->d_name[0] == '.') continue;
      if (!appupdate::safeId(e->d_name)) continue;
      bool dup = false;
      for (auto &x : inst)
        if (x.id == e->d_name) dup = true;
      if (dup) continue;
      String m = sdReadSmall((String(root) + "/" + e->d_name + "/manifest.json").c_str(), 4096);
      if (!m.length()) continue;
      String ver = jsonString(m, "version");
      if (!ver.length()) continue;
      inst.push_back({e->d_name, ver.c_str(), where});
    }
    closedir(d);
  };
  scanDir(APPS_BOARD, appstore::BOARD);
  if (cardIn()) scanDir(APPS_CARD, appstore::CARD);
  if (inst.empty()) return true;

  uint8_t *catBuf = (uint8_t *)heap_caps_malloc(APP_CATALOG_MAX + 1, MALLOC_CAP_SPIRAM);
  if (!catBuf) return false;
  size_t catLen = 0;
  String catUrl = String(APP_CATALOG_BASE) + "catalog.json";
  bool ok = appAutoFetchHttps(catUrl.c_str(), catBuf, APP_CATALOG_MAX, &catLen);
  if (!ok) {
    free(catBuf);
    Serial.println("sdapps: auto-update couldn't reach catalog.json");
    return false;
  }
  catBuf[catLen] = 0;
  std::vector<appupdate::CatalogApp> catalog;
  bool parsed = appupdate::parseCatalog((const char *)catBuf, catLen, catalog);
  free(catBuf);
  if (!parsed) {
    Serial.println("sdapps: auto-update catalog.json malformed");
    return false;
  }

  int staged = 0;
  for (const auto &cur : inst) {
    if (appAutoEnqueued(cur.id.c_str())) continue;
    const appupdate::CatalogApp *cand = nullptr;
    for (const auto &c : catalog)
      if (c.id == cur.id) { cand = &c; break; }
    if (!cand) continue;
    if (cand->api < 1 || cand->api > STICKY_API_VERSION) continue;
    if (!appupdate::versionNewer(cand->version.c_str(), cur.version.c_str())) continue;
    if (cand->size <= 0 || (size_t)cand->size > APP_AUTO_MAX_BYTES) continue;

    // Check available space before downloading
    appstore::Pick pk = appPick(cur.id.c_str(), cand->size, cur.where);
    if (pk != appstore::PICK_BOARD && pk != appstore::PICK_CARD) {
      Serial.printf("sdapps: auto-update %s %s skipped (no room)\n", cur.id.c_str(), cand->version.c_str());
      continue;
    }
    uint8_t targetWhere = pk == appstore::PICK_CARD ? appstore::CARD : appstore::BOARD;

    uint8_t *tarBuf = (uint8_t *)heap_caps_malloc((size_t)cand->size, MALLOC_CAP_SPIRAM);
    if (!tarBuf) continue;
    size_t tarLen = 0;
    String sappUrl = String(APP_CATALOG_BASE) + cand->url.c_str();
    Serial.printf("sdapps: auto-update fetching %s %s -> %s (%ld bytes)\n",
                  cur.id.c_str(), cur.version.c_str(), cand->version.c_str(), cand->size);
    bool got = appAutoFetchHttps(sappUrl.c_str(), tarBuf, (size_t)cand->size, &tarLen);
    if (!got || tarLen != (size_t)cand->size) {
      free(tarBuf);
      Serial.printf("sdapps: auto-update %s download failed\n", cur.id.c_str());
      continue;
    }
    uint8_t hash[32];
    mbedtls_sha256(tarBuf, tarLen, hash, 0);
    if (!sdHexIs(String(cand->sha256.c_str()), hash)) {
      free(tarBuf);
      Serial.printf("sdapps: auto-update %s archive SHA-256 mismatch\n", cur.id.c_str());
      continue;
    }

    String root = appRoot(targetWhere);
    mkdir(root.c_str(), 0777);
    mkdir((root + "/.autoup").c_str(), 0777);
    String stage = root + "/.autoup/" + cur.id.c_str();
    appRmTree(stage);
    if (mkdir(stage.c_str(), 0777) != 0) {
      free(tarBuf);
      continue;
    }
    std::string uerr;
    bool unpacked = appupdate::unpackSapp(tarBuf, tarLen, stage.c_str(), uerr, APP_AUTO_MAX_BYTES);
    free(tarBuf);
    if (!unpacked) {
      appRmTree(stage);
      Serial.printf("sdapps: auto-update %s unpack failed: %s\n", cur.id.c_str(), uerr.c_str());
      continue;
    }

    String name, ver;
    const char *why = appVerifyIncoming(stage, cur.id.c_str(), name, ver);
    if (why) {
      appRmTree(stage);
      Serial.printf("sdapps: auto-update %s rejected: %s\n", cur.id.c_str(), why);
      continue;
    }
    if (appAutoEnqueue(cur.id.c_str(), ver.c_str(), targetWhere)) {
      staged++;
      Serial.printf("sdapps: auto-update %s %s verified, ready to swap\n", cur.id.c_str(), ver.c_str());
    } else {
      appRmTree(stage);
    }
  }
  if (!staged) Serial.println("sdapps: installed apps are up to date");
  return true;
}

static void appAutoApplyOnLoop() {
  if (appAutoQCount <= 0 || appUp.on) return;
  bool anySwapped = false;
  for (int i = 0; i < 8; i++) {
    AppAutoPending item{};
    portENTER_CRITICAL(&appAutoMux);
    if (appAutoQ[i].valid) item = appAutoQ[i];
    portEXIT_CRITICAL(&appAutoMux);
    if (!item.valid) continue;
    // Never interrupt an app that is currently open on screen; wait until the user leaves it.
    if (sdRunning >= 0 && !strcmp(sdPkgs[sdRunning].id, item.id)) continue;

    String root = appRoot(item.where);
    String src = root + "/.autoup/" + item.id;
    String dst = root + "/" + item.id;
    String other = appRoot(item.where == appstore::CARD ? appstore::BOARD : appstore::CARD) + "/" + item.id;
    bool otherOk = item.where == appstore::CARD || cardMount();

    if (sdExists((dst + "/.state").c_str())) rename((dst + "/.state").c_str(), (src + "/.state").c_str());
    else if (otherOk && sdExists((other + "/.state").c_str())) appstore::copyTree((other + "/.state").c_str(), (src + "/.state").c_str());

    appRmTree(dst);
    if (rename(src.c_str(), dst.c_str()) == 0) {
      if (otherOk) appRmTree(other);
      appstore::listSet(sdLists(), ".blocked", item.id, false);
      Serial.printf("sdapps: auto-updated %s to %s on %s\n", item.id, item.version, whereName(item.where));
      anySwapped = true;
    } else {
      appRmTree(src);
      Serial.printf("sdapps: auto-update swap failed for %s\n", item.id);
    }
    portENTER_CRITICAL(&appAutoMux);
    if (appAutoQ[i].valid) {
      appAutoQ[i].valid = false;
      appAutoQCount = appAutoQCount - 1;
    }
    portEXIT_CRITICAL(&appAutoMux);
  }
  if (anySwapped) {
    sdScan();
    appRedrawAfterChange();
  }
}
