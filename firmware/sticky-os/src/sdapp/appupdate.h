// Pure C++17 helpers for automatic background updates of installed .sapp packages:
// semver comparison, catalog.json parsing, and strict USTAR .sapp unpacking.
// No Arduino dependencies so host unit tests (firmware/sticky-os/test/run.sh) run it directly.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace appupdate {

struct CatalogApp {
  std::string id;
  std::string version;
  int api = 0;
  long size = 0;
  std::string sha256;
  std::string url;
};

// Strict major.minor.patch parsing and comparison.
bool parseVersion(const char *s, int &maj, int &min, int &pat);
bool versionNewer(const char *candidate, const char *current);

// Path & filename safety checks.
bool safeId(const char *id);
bool safeRelPath(const char *path);
bool safeSappName(const char *name);

// Parse catalog.json ("apps": [...]) into `out`. Returns false if malformed.
bool parseCatalog(const char *json, size_t len, std::vector<CatalogApp> &out);

// Unpack a plain uncompressed USTAR .sapp archive into an existing empty `destDir`.
// Rejects unsafe paths, symlinks, bad header checksums, truncated archives, and files > maxFileBytes.
bool unpackSapp(const uint8_t *tar, size_t tarLen, const char *destDir, std::string &err,
                size_t maxFileBytes = 4u * 1024u * 1024u);

}  // namespace appupdate
