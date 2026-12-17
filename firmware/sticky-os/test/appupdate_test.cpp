// Host tests for appupdate.cpp (semver, catalog.json parsing, and USTAR .sapp unpacking).
#include "appupdate.h"
#include "appstore.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

static int failed = 0, passed = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    if (cond) passed++;                                                          \
    else fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond), failed++; \
  } while (0)

static std::vector<uint8_t> makeTarEntry(const char *name, const std::string &body, char type = '0') {
  std::vector<uint8_t> blk(512, 0);
  strncpy((char *)blk.data(), name, 100);
  snprintf((char *)blk.data() + 100, 8, "%07o", 0644);
  snprintf((char *)blk.data() + 108, 8, "%07o", 0);
  snprintf((char *)blk.data() + 116, 8, "%07o", 0);
  snprintf((char *)blk.data() + 124, 12, "%011lo", (unsigned long)body.size());
  snprintf((char *)blk.data() + 136, 12, "%011lo", 0UL);
  memset(blk.data() + 148, ' ', 8);
  blk[156] = (uint8_t)type;
  memcpy(blk.data() + 257, "ustar", 6);
  blk[263] = '0', blk[264] = '0';
  unsigned sum = 0;
  for (int i = 0; i < 512; i++) sum += blk[i];
  snprintf((char *)blk.data() + 148, 8, "%06o", sum);
  blk[154] = 0;
  blk[155] = ' ';
  size_t padded = (body.size() + 511u) & ~size_t(511u);
  blk.resize(512 + padded, 0);
  if (!body.empty()) memcpy(blk.data() + 512, body.data(), body.size());
  return blk;
}

static std::vector<uint8_t> finishTar(std::vector<uint8_t> tar) {
  tar.resize(tar.size() + 1024, 0);
  return tar;
}

static std::string readAll(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string out;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
  fclose(f);
  return out;
}

int main() {
  using namespace appupdate;

  // Semver comparison
  CHECK(versionNewer("1.1.0", "1.0.1"));
  CHECK(versionNewer("1.10.0", "1.2.9"));
  CHECK(versionNewer("2.0.0", "1.99.99"));
  CHECK(!versionNewer("1.0.1", "1.0.1"));
  CHECK(!versionNewer("1.0.0", "1.0.1"));
  CHECK(!versionNewer("1.1", "1.0.0"));
  CHECK(!versionNewer("1.1.0-rc1", "1.0.0"));
  CHECK(!versionNewer("", "1.0.0"));

  // Safety checks
  CHECK(safeId("clujbus"));
  CHECK(safeId("sysmon_2-a"));
  CHECK(!safeId(""));
  CHECK(!safeId("ClujBus"));
  CHECK(!safeId("../bad"));

  CHECK(safeRelPath("manifest.json"));
  CHECK(safeRelPath("data/routes.bin"));
  CHECK(!safeRelPath(""));
  CHECK(!safeRelPath("/etc/passwd"));
  CHECK(!safeRelPath("../escape"));
  CHECK(!safeRelPath("data/../../escape"));
  CHECK(!safeRelPath("a//b"));
  CHECK(!safeRelPath("a\\b"));

  CHECK(safeSappName("clujbus-1.1.0.sapp"));
  CHECK(!safeSappName("clujbus-1.1.0.tar"));
  CHECK(!safeSappName("../clujbus-1.1.0.sapp"));
  CHECK(!safeSappName("sub/clujbus-1.1.0.sapp"));
  CHECK(!safeSappName("https://evil.com/x.sapp"));

  // Catalog parsing
  const char *cat = R"({
    "v": 2,
    "apps": [
      {
        "id": "clujbus",
        "name": "ClujBus",
        "version": "1.1.0",
        "api": 2,
        "tags": ["bus", "tram"],
        "needs": {"hosts": ["clujbus.live"]},
        "size": 86016,
        "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "url": "clujbus-1.1.0.sapp"
      },
      {
        "id": "../bad",
        "version": "9.9.9",
        "api": 1,
        "size": 1024,
        "sha256": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        "url": "bad-9.9.9.sapp"
      }
    ],
    "categories": [{"id": "transport", "name": "Getting around"}]
  })";
  std::vector<CatalogApp> apps;
  CHECK(parseCatalog(cat, strlen(cat), apps));
  CHECK(apps.size() == 1);
  CHECK(apps[0].id == "clujbus");
  CHECK(apps[0].version == "1.1.0");
  CHECK(apps[0].api == 2);
  CHECK(apps[0].size == 86016);
  CHECK(apps[0].url == "clujbus-1.1.0.sapp");

  // USTAR .sapp unpack
  char tmpl[] = "/tmp/appupdate_test_XXXXXX";
  char *dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  std::vector<uint8_t> tar = makeTarEntry("manifest.json", "{\"id\":\"clujbus\"}");
  auto e2 = makeTarEntry("data/sub/info.txt", "hello sticky");
  tar.insert(tar.end(), e2.begin(), e2.end());
  tar = finishTar(tar);

  std::string err;
  CHECK(unpackSapp(tar.data(), tar.size(), dir, err));
  CHECK(err.empty());
  CHECK(readAll(std::string(dir) + "/manifest.json") == "{\"id\":\"clujbus\"}");
  CHECK(readAll(std::string(dir) + "/data/sub/info.txt") == "hello sticky");

  // Reject path traversal
  std::vector<uint8_t> badTar = finishTar(makeTarEntry("../evil.txt", "nope"));
  CHECK(!unpackSapp(badTar.data(), badTar.size(), dir, err));

  // Reject symlink
  std::vector<uint8_t> symTar = finishTar(makeTarEntry("link", "", '2'));
  CHECK(!unpackSapp(symTar.data(), symTar.size(), dir, err));

  // Reject bad checksum
  std::vector<uint8_t> corruptTar = tar;
  corruptTar[10] ^= 0xFF;
  CHECK(!unpackSapp(corruptTar.data(), corruptTar.size(), dir, err));

  // Reject truncated tar
  CHECK(!unpackSapp(tar.data(), tar.size() - 10, dir, err));

  appstore::rmTree(dir);
  printf("appupdate: %d checks passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
