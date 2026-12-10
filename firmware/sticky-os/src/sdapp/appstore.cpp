// See appstore.h.
#include "appstore.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace appstore {

static bool idOk(const char *n) {
  size_t len = strlen(n);
  if (!len || len > 24) return false;
  for (const char *c = n; *c; c++)
    if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return false;
  return true;
}

static bool isDir(const std::string &p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string dir(const Roots &r, Where w, const std::string &id) { return (w == BOARD ? r.board : r.card) + "/" + id; }

static void ids(const std::string &root, std::vector<std::string> &out) {
  DIR *d = opendir(root.c_str());
  if (!d) return;
  while (struct dirent *e = readdir(d))
    if (e->d_name[0] != '.' && idOk(e->d_name) && isDir(root + "/" + e->d_name)) out.push_back(e->d_name);
  closedir(d);
  std::sort(out.begin(), out.end());
}

static std::string readAll(const std::string &path, size_t max = 8192) {
  std::string s;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return s;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0 && s.size() <= max) s.append(buf, n);
  fclose(f);
  return s;
}

// Writes a small file whole: to <path>.new, then in place (FAT's rename doesn't replace).
static bool writeAll(const std::string &path, const std::string &s) {
  std::string tmp = path + ".new";
  FILE *f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
  ok = fclose(f) == 0 && ok;
  if (ok) remove(path.c_str()), ok = rename(tmp.c_str(), path.c_str()) == 0;
  if (!ok) remove(tmp.c_str());
  return ok;
}

std::vector<Found> scan(const Roots &r) {
  std::vector<Found> out;
  std::vector<std::string> b, c;
  ids(r.board, b);
  for (auto &id : b) out.push_back({id, "", BOARD, true});
  if (r.cardIn) {
    ids(r.card, c);
    for (auto &id : c)
      if (!std::binary_search(b.begin(), b.end(), id)) out.push_back({id, "", CARD, true});
  } else {
    // The card is out: what it had, as the board last saw it.
    std::string rec = readAll(r.board + "/.oncard");
    size_t at = 0;
    while (at < rec.size()) {
      size_t nl = rec.find('\n', at);
      if (nl == std::string::npos) nl = rec.size();
      std::string line = rec.substr(at, nl - at);
      at = nl + 1;
      size_t tab = line.find('\t');
      std::string id = line.substr(0, tab), name = tab == std::string::npos ? id : line.substr(tab + 1);
      if (idOk(id.c_str()) && !std::binary_search(b.begin(), b.end(), id)) out.push_back({id, name, CARD, false});
    }
  }
  return out;
}

bool saveCardRecord(const Roots &r, const std::vector<std::pair<std::string, std::string>> &cardApps) {
  mkdir(r.board.c_str(), 0777);
  std::string s;
  for (auto &a : cardApps) {
    std::string name = a.second;
    std::replace(name.begin(), name.end(), '\n', ' ');
    std::replace(name.begin(), name.end(), '\t', ' ');
    s += a.first + "\t" + name + "\n";
  }
  if (readAll(r.board + "/.oncard") == s) return true;  // unchanged: don't wear the flash
  return writeAll(r.board + "/.oncard", s);
}

long treeBytes(const std::string &d) {
  DIR *dd = opendir(d.c_str());
  if (!dd) return 0;
  long n = 0;
  while (struct dirent *e = readdir(dd)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    std::string p = d + "/" + e->d_name;
    struct stat st;
    if (stat(p.c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) n += 4096 + treeBytes(p);
    else n += (st.st_size + 4095) / 4096 * 4096;
  }
  closedir(dd);
  return n;
}

bool rmTree(const std::string &d) {
  DIR *dd = opendir(d.c_str());
  if (!dd) return errno == ENOENT;
  bool ok = true;
  while (struct dirent *e = readdir(dd)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    std::string p = d + "/" + e->d_name;
    ok &= isDir(p) ? rmTree(p) : remove(p.c_str()) == 0;
  }
  closedir(dd);
  return ok && rmdir(d.c_str()) == 0;
}

static std::string lastErr;
std::string lastError() { return lastErr; }

bool copyTree(const std::string &src, const std::string &dst) {
  DIR *dd = opendir(src.c_str());
  if (!dd) return lastErr = "opendir " + src, false;
  bool ok = mkdir(dst.c_str(), 0777) == 0 || errno == EEXIST;
  if (!ok) lastErr = "mkdir " + dst;
  std::vector<char> buf(4096);  // on the heap, only while copying
  while (ok) {
    struct dirent *e = readdir(dd);
    if (!e) break;
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    std::string s = src + "/" + e->d_name, t = dst + "/" + e->d_name;
    if (isDir(s)) { ok = copyTree(s, t); continue; }
    FILE *in = fopen(s.c_str(), "rb"), *out = in ? fopen(t.c_str(), "wb") : nullptr;
    if (!in) lastErr = "open " + s;
    else if (!out) lastErr = "create " + t;
    size_t n;
    while (in && out && (n = fread(buf.data(), 1, buf.size(), in)) > 0)
      if (fwrite(buf.data(), 1, n, out) != n) ok = false, lastErr = "write " + t;
    ok &= in && out;
    if (in) fclose(in);
    if (out && fclose(out) != 0) ok = false, lastErr = "close " + t;
  }
  closedir(dd);
  return ok;
}

bool mkdirs(const std::string &base, const std::string &rel) {
  size_t at = 0;
  while ((at = rel.find('/', at)) != std::string::npos) {
    std::string d = base + "/" + rel.substr(0, at);
    if (mkdir(d.c_str(), 0777) != 0 && errno != EEXIST) return false;
    at++;
  }
  return true;
}

Pick pick(const Space &s, long bytes, int want, long replacingBoard, long replacingCard) {
  bool fitsBoard = s.boardApps - replacingBoard + bytes <= s.boardQuota && s.boardFree + replacingBoard - bytes >= s.reserve;
  bool fitsCard = s.cardIn && s.cardFree + replacingCard - bytes >= 1024L * 1024;
  if (want == BOARD) return fitsBoard ? PICK_BOARD : NO_ROOM_BOARD;
  if (want == CARD) return !s.cardIn ? NEEDS_CARD : fitsCard ? PICK_CARD : NO_ROOM_CARD;
  if (fitsBoard) return PICK_BOARD;
  if (!s.cardIn) return NEEDS_CARD;
  return fitsCard ? PICK_CARD : NO_ROOM_CARD;
}

const char *pickText(Pick p) {
  switch (p) {
    case PICK_BOARD: return "on the board";
    case PICK_CARD: return "on the microSD card";
    case NO_ROOM_BOARD: return "There isn't room for it on the board.";
    case NEEDS_CARD: return "There isn't room for it on the board: put a microSD card in the board to install it there.";
    default: return "There isn't room for it on the board or on the microSD card.";
  }
}

bool listHas(const Roots &r, const char *file, const std::string &id) {
  std::string s = "\n" + readAll(r.board + "/" + file);
  return s.find("\n" + id + "\n") != std::string::npos;
}

bool listSet(const Roots &r, const char *file, const std::string &id, bool on) {
  if (!idOk(id.c_str())) return false;
  if (listHas(r, file, id) == on) return true;
  mkdir(r.board.c_str(), 0777);
  std::string s = readAll(r.board + "/" + file), out;
  size_t at = 0;
  while (at < s.size()) {
    size_t nl = s.find('\n', at);
    if (nl == std::string::npos) nl = s.size();
    std::string line = s.substr(at, nl - at);
    at = nl + 1;
    if (line.size() && line != id) out += line + "\n";
  }
  if (on) out += id + "\n";
  return writeAll(r.board + "/" + file, out);
}

bool listClear(const Roots &r, const char *file) { return remove((r.board + "/" + file).c_str()) == 0 || errno == ENOENT; }

}  // namespace appstore
