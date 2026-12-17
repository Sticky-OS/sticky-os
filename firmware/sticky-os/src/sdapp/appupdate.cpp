#include "appupdate.h"
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

namespace appupdate {

bool parseVersion(const char *s, int &maj, int &min, int &pat) {
  if (!s || !*s) return false;
  int v[3] = {0, 0, 0};
  const char *p = s;
  for (int part = 0; part < 3; part++) {
    if (!isdigit((unsigned char)*p)) return false;
    long n = 0;
    int digits = 0;
    while (isdigit((unsigned char)*p)) {
      n = n * 10 + (*p - '0');
      if (n > 99999) return false;
      p++, digits++;
    }
    if (!digits) return false;
    v[part] = (int)n;
    if (part < 2) {
      if (*p != '.') return false;
      p++;
    }
  }
  if (*p != '\0') return false;
  maj = v[0], min = v[1], pat = v[2];
  return true;
}

bool versionNewer(const char *candidate, const char *current) {
  int a0, a1, a2, b0, b1, b2;
  if (!parseVersion(candidate, a0, a1, a2) || !parseVersion(current, b0, b1, b2)) return false;
  if (a0 != b0) return a0 > b0;
  if (a1 != b1) return a1 > b1;
  return a2 > b2;
}

bool safeId(const char *id) {
  if (!id || !*id) return false;
  size_t n = 0;
  for (const char *p = id; *p; p++, n++) {
    unsigned char c = (unsigned char)*p;
    if (!(isdigit(c) || (c >= 'a' && c <= 'z') || c == '_' || c == '-')) return false;
  }
  return n >= 1 && n <= 24;
}

bool safeRelPath(const char *path) {
  if (!path || !*path) return false;
  size_t n = strlen(path);
  if (n > 120 || path[0] == '/' || path[n - 1] == '/') return false;
  const char *p = path;
  while (*p) {
    const char *seg = p;
    while (*p && *p != '/') {
      unsigned char c = (unsigned char)*p;
      if (c < 0x20 || c == '\\' || c == ':') return false;
      p++;
    }
    size_t slen = (size_t)(p - seg);
    if (slen == 0) return false;  // "//"
    if ((slen == 1 && seg[0] == '.') || (slen == 2 && seg[0] == '.' && seg[1] == '.')) return false;
    if (*p == '/') p++;
  }
  return true;
}

bool safeSappName(const char *name) {
  if (!name || !*name) return false;
  size_t n = strlen(name);
  if (n < 6 || n > 64) return false;
  if (strcmp(name + n - 5, ".sapp") != 0) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)name[i];
    if (!(isdigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-'))
      return false;
  }
  if (strstr(name, "..") != nullptr) return false;
  return true;
}

// Minimal JSON scanner for catalog.json (no heap blowup, no external parser needed).
namespace {

struct Scanner {
  const char *p;
  const char *end;
  void ws() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
  }
  bool eat(char c) {
    ws();
    if (p < end && *p == c) {
      p++;
      return true;
    }
    return false;
  }
  bool str(std::string &out) {
    ws();
    if (p >= end || *p != '"') return false;
    p++;
    out.clear();
    while (p < end && *p != '"') {
      if (*p == '\\') {
        p++;
        if (p >= end) return false;
        char e = *p++;
        if (e == '"' || e == '\\' || e == '/') out.push_back(e);
        else if (e == 'n') out.push_back('\n');
        else if (e == 'r') out.push_back('\r');
        else if (e == 't') out.push_back('\t');
        else if (e == 'u') {
          if (p + 4 > end) return false;
          p += 4;
          out.push_back('?');
        } else return false;
      } else {
        out.push_back(*p++);
      }
    }
    if (p >= end || *p != '"') return false;
    p++;
    return true;
  }
  bool num(long &out) {
    ws();
    if (p >= end) return false;
    bool neg = false;
    if (*p == '-') neg = true, p++;
    if (p >= end || !isdigit((unsigned char)*p)) return false;
    long v = 0;
    while (p < end && isdigit((unsigned char)*p)) {
      if (v > 200000000L) return false;
      v = v * 10 + (*p++ - '0');
    }
    if (p < end && (*p == '.' || *p == 'e' || *p == 'E')) {
      while (p < end && (isdigit((unsigned char)*p) || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) p++;
    }
    out = neg ? -v : v;
    return true;
  }
  bool skipVal(int depth = 0) {
    if (depth > 12) return false;
    ws();
    if (p >= end) return false;
    if (*p == '"') {
      std::string dummy;
      return str(dummy);
    }
    if (*p == '{') {
      p++;
      if (eat('}')) return true;
      for (;;) {
        std::string k;
        if (!str(k) || !eat(':') || !skipVal(depth + 1)) return false;
        if (eat('}')) return true;
        if (!eat(',')) return false;
      }
    }
    if (*p == '[') {
      p++;
      if (eat(']')) return true;
      for (;;) {
        if (!skipVal(depth + 1)) return false;
        if (eat(']')) return true;
        if (!eat(',')) return false;
      }
    }
    if (*p == '-' || isdigit((unsigned char)*p)) {
      long dummy = 0;
      return num(dummy);
    }
    if (end - p >= 4 && memcmp(p, "true", 4) == 0) return p += 4, true;
    if (end - p >= 5 && memcmp(p, "false", 5) == 0) return p += 5, true;
    if (end - p >= 4 && memcmp(p, "null", 4) == 0) return p += 4, true;
    return false;
  }
  bool parseAppObj(CatalogApp &a) {
    if (!eat('{')) return false;
    if (eat('}')) return true;
    for (;;) {
      std::string k;
      if (!str(k) || !eat(':')) return false;
      if (k == "id") {
        if (!str(a.id)) return false;
      } else if (k == "version") {
        if (!str(a.version)) return false;
      } else if (k == "sha256") {
        if (!str(a.sha256)) return false;
      } else if (k == "url") {
        if (!str(a.url)) return false;
      } else if (k == "api") {
        long v = 0;
        if (!num(v)) return false;
        a.api = (int)v;
      } else if (k == "size") {
        long v = 0;
        if (!num(v)) return false;
        a.size = v;
      } else {
        if (!skipVal()) return false;
      }
      if (eat('}')) return true;
      if (!eat(',')) return false;
    }
  }
};

bool mkdirsForFile(const std::string &base, const std::string &rel) {
  size_t pos = 0;
  while ((pos = rel.find('/', pos)) != std::string::npos) {
    std::string d = base + "/" + rel.substr(0, pos);
    if (mkdir(d.c_str(), 0777) != 0 && errno != EEXIST) return false;
    pos++;
  }
  return true;
}

bool parseOctal(const uint8_t *p, size_t n, size_t &out) {
  size_t i = 0;
  while (i < n && (p[i] == ' ' || p[i] == '\0')) i++;
  if (i == n) {
    out = 0;
    return true;
  }
  size_t v = 0;
  bool any = false;
  while (i < n && p[i] != '\0' && p[i] != ' ') {
    if (p[i] < '0' || p[i] > '7') return false;
    if (v > (size_t(-1) >> 3)) return false;
    v = (v << 3) | (size_t)(p[i] - '0');
    any = true;
    i++;
  }
  out = v;
  return any;
}

bool isZeroBlock(const uint8_t *blk) {
  for (int i = 0; i < 512; i++)
    if (blk[i] != 0) return false;
  return true;
}

bool headerChecksumOk(const uint8_t *blk) {
  size_t want = 0;
  if (!parseOctal(blk + 148, 8, want)) return false;
  size_t sum = 0;
  for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? (size_t)' ' : (size_t)blk[i];
  return sum == want;
}

}  // namespace

bool parseCatalog(const char *json, size_t len, std::vector<CatalogApp> &out) {
  out.clear();
  if (!json || !len) return false;
  Scanner sc{json, json + len};
  if (!sc.eat('{')) return false;
  bool sawApps = false;
  if (sc.eat('}')) return false;
  for (;;) {
    std::string k;
    if (!sc.str(k) || !sc.eat(':')) return false;
    if (k == "apps") {
      sawApps = true;
      if (!sc.eat('[')) return false;
      if (!sc.eat(']')) {
        for (;;) {
          CatalogApp a;
          if (!sc.parseAppObj(a)) return false;
          if (safeId(a.id.c_str()) && safeSappName(a.url.c_str()) && a.sha256.size() == 64 && a.size > 0 && a.api > 0)
            out.push_back(std::move(a));
          if (sc.eat(']')) break;
          if (!sc.eat(',')) return false;
        }
      }
    } else {
      if (!sc.skipVal()) return false;
    }
    if (sc.eat('}')) break;
    if (!sc.eat(',')) return false;
  }
  return sawApps;
}

bool unpackSapp(const uint8_t *tar, size_t tarLen, const char *destDir, std::string &err, size_t maxFileBytes) {
  err.clear();
  if (!tar || !destDir || !*destDir) {
    err = "bad args";
    return false;
  }
  if (tarLen < 512 || (tarLen % 512) != 0) {
    err = "bad tar size";
    return false;
  }
  size_t off = 0;
  int files = 0;
  while (off + 512 <= tarLen) {
    const uint8_t *hdr = tar + off;
    if (isZeroBlock(hdr)) break;
    if (!headerChecksumOk(hdr)) {
      err = "bad tar checksum";
      return false;
    }
    // Extract NUL-terminated name (plus optional USTAR prefix).
    char nameBuf[101];
    memcpy(nameBuf, hdr, 100);
    nameBuf[100] = 0;
    std::string rel(nameBuf);
    if (hdr[345] != 0) {
      char prefBuf[156];
      memcpy(prefBuf, hdr + 345, 155);
      prefBuf[155] = 0;
      rel = std::string(prefBuf) + "/" + rel;
    }
    // Strip leading "./" if present
    while (rel.size() >= 2 && rel[0] == '.' && rel[1] == '/') rel.erase(0, 2);

    char type = (char)hdr[156];
    size_t fsize = 0;
    if (!parseOctal(hdr + 124, 12, fsize)) {
      err = "bad file size";
      return false;
    }
    off += 512;
    size_t padded = (fsize + 511u) & ~size_t(511u);
    if (fsize > maxFileBytes || padded < fsize || off + padded > tarLen) {
      err = "file out of bounds";
      return false;
    }
    if (type == '5') {
      // Directory entry: strip trailing '/' and ensure safe path
      while (!rel.empty() && rel.back() == '/') rel.pop_back();
      if (!rel.empty()) {
        if (!safeRelPath(rel.c_str())) {
          err = "unsafe dir path";
          return false;
        }
        std::string d = std::string(destDir) + "/" + rel;
        if (!mkdirsForFile(destDir, rel) || (mkdir(d.c_str(), 0777) != 0 && errno != EEXIST)) {
          err = "mkdir failed";
          return false;
        }
      }
    } else if (type == '0' || type == '\0') {
      if (!safeRelPath(rel.c_str())) {
        err = "unsafe file path";
        return false;
      }
      if (!mkdirsForFile(destDir, rel)) {
        err = "mkdir failed";
        return false;
      }
      std::string full = std::string(destDir) + "/" + rel;
      FILE *f = fopen(full.c_str(), "wb");
      if (!f) {
        err = "fopen failed";
        return false;
      }
      bool wok = (fsize == 0) || (fwrite(tar + off, 1, fsize, f) == fsize);
      if (fclose(f) != 0 || !wok) {
        err = "write failed";
        return false;
      }
      files++;
    } else {
      err = "unsupported tar entry type";
      return false;
    }
    off += padded;
  }
  if (files == 0) {
    err = "empty archive";
    return false;
  }
  return true;
}

}  // namespace appupdate
