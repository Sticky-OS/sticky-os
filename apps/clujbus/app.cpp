// ClujBus as a Sticky OS package: Cluj-Napoca's buses, trams and trolleybuses
// from the timetables in this package (clujbus_data.cpp, made by the firmware's
// tools/gen_clujbus.py), worked out by clujbus_core.cpp (the same file as the
// built-in app's, tested on a computer by firmware/test/clujbus/run.sh).
//
// The screens are the built-in app's (firmware/sticky-os/clujbus.ino), drawn
// through the API instead of the firmware's canvas:
//   home            the favourite neighbourhood's departures for the next 20 minutes, or a hint
//   neighborhoods   a paged list, A-Z, with a search; a name opens it, a star makes it THE favourite
//   neighborhood    the same table as home, with Back and the star in its header
//   lines           a paged list of every line, with a search; a star toggles (any number)
//   line            two tables, one per end ("A -> B"), each for 20 minutes
// The table's controls: All / Outbound / Return, and a star that keeps only the favourite lines.
// Pages: Back / Next pills, vertical swipes and UP / DOWN.
//
// Kept with the package on the card (api->save): "prefs", 16 bytes: the favourite
// neighbourhood (255 none), the favourite lines (13 bytes, a bit each), the direction
// (0 all, 1 tur, 2 retur), favourite lines only.

#include "sticky_app.h"
#include "clujbus_core.h"
#include "clujbus_data.h"
#include "strings.h"

namespace bc = clujbus;

// ---------------------------------------------------------------- the API, and little helpers

static const sticky_api *A;  // set at every call in from the firmware
static int W, H, TOP;        // the app's part of the screen
static bool TALL;
static int lang;             // index into LANG_COUNT

enum Font { F9 = STICKY_FONT_SMALL, F12 = STICKY_FONT_BODY, F12B = STICKY_FONT_BOLD, F18B = STICKY_FONT_TITLE,
            F18 = STICKY_FONT_LARGE, F9B = STICKY_FONT_SMALL_BOLD };
static const int INK = STICKY_INK, PAPER = STICKY_PAPER;

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int iabs(int a) { return a < 0 ? -a : a; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void enter(const sticky_api *api) {
  A = api;
  W = api->width, H = api->height, TOP = api->top, TALL = H > W;
}

static const char *T(int id) {
  const char *s = STRINGS[lang][id];
  return s ? s : STRINGS[0][id];
}
// One item of a '|' list ("Sun|Mon|..."), into out.
static const char *TItem(int id, int index, char *out, int cap) {
  const char *s = T(id);
  for (int k = 0; k < index && *s; s++)
    if (*s == '|') k++;
  int n = 0;
  while (s[n] && s[n] != '|' && n < cap - 1) out[n] = s[n], n++;
  out[n] = 0;
  return out;
}

static int textW(int f, const char *s) { return A->text_width(f, s); }
static void text(int x, int y, int f, const char *s, int colour = INK) { A->text(x, y, f, colour, s); }
static void textCentre(int cx, int y, int f, const char *s, int colour = INK) { text(cx - textW(f, s) / 2, y, f, s, colour); }
static void textRight(int right, int y, int f, const char *s) { text(right - textW(f, s), y, f, s); }
static void hline(int x, int y, int w) { A->fill_rect(x, y, w, 1, INK); }
static void vline(int x, int y, int h) { A->fill_rect(x, y, 1, h, INK); }
static void roundRect(int x, int y, int w, int h, int r, int colour = INK) { A->round_rect(x, y, w, h, r, colour, 0); }
static void fillRoundRect(int x, int y, int w, int h, int r, int colour = INK) { A->round_rect(x, y, w, h, r, colour, 1); }

static int prevChar(const char *s, int i) {  // the start of the UTF-8 character before byte i
  while (i > 0 && ((uint8_t)s[--i] & 0xC0) == 0x80) {}
  return i;
}

// `s` cut with "..." to fit `room` (the firmware's fitted()).
static const char *fitted(int f, const char *s, int room, char *out, int cap) {
  if (textW(f, s) <= room) return s;
  int n = 0;
  while (s[n] && n < cap - 4) out[n] = s[n], n++;
  out[n] = 0;
  while (n > 0) {
    n = prevChar(out, n);
    out[n] = 0;
    static char t[200];  // static: apps run on the firmware's loop stack, which is small
    A->format(t, sizeof t, "%s...", out);
    if (textW(f, t) <= room) {
      A->format(out, cap, "%s", t);
      return out;
    }
  }
  return "";
}

// Words onto lines of `room` pixels (the firmware's wrapped()); a word wider than a line is broken.
struct Lines {
  int n;
  char l[6][120];
};
static void wrapped(int f, const char *s, int room, Lines &out) {
  out.n = 0;
  static char cur[120], word[120], trial[240];  // static: the loop stack is small
  cur[0] = 0;
  int i = 0;
  while (s[i] && out.n < 6) {
    while (s[i] == ' ') i++;
    if (!s[i]) break;
    int j = i;
    while (s[j] && s[j] != ' ') j++;
    int wl = imin(j - i, 119);
    for (int k = 0; k < wl; k++) word[k] = s[i + k];
    word[wl] = 0;
    A->format(trial, sizeof trial, cur[0] ? "%s %s" : "%s%s", cur, word);
    if (textW(f, trial) <= room) {
      A->format(cur, sizeof cur, "%s", trial);
    } else if (cur[0]) {
      A->format(out.l[out.n++], sizeof out.l[0], "%s", cur);
      cur[0] = 0;
      continue;  // the word again, on a line of its own
    } else {     // one word wider than the line: as much of it as fits
      int n = wl;
      while (n > 1 && textW(f, (word[n] = 0, word)) > room) n = prevChar(word, n);
      word[n] = 0;
      A->format(out.l[out.n++], sizeof out.l[0], "%s", word);
      i += n;
      continue;
    }
    i = j;
  }
  if (cur[0] && out.n < 6) A->format(out.l[out.n++], sizeof out.l[0], "%s", cur);
}

// sin and cos without libm: a few terms are plenty for icons.
static float fsin(float x) {
  const float PI_ = 3.14159265f;
  while (x > PI_) x -= 2 * PI_;
  while (x < -PI_) x += 2 * PI_;
  float x2 = x * x;
  return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72))));
}
static float fcos(float x) { return fsin(x + 1.57079633f); }
static const float PI = 3.14159265f;

// ---------------------------------------------------------------- state

enum { BC_HOME, BC_AREAS, BC_AREA, BC_LINES, BC_LINE };
enum : int {
  BCP_REFRESH = 1, BCP_ALL, BCP_TUR, BCP_RETUR, BCP_FAVONLY, BCP_LINES, BCP_AREAS, BCP_BACK, BCP_STAR, BCP_PREV, BCP_NEXT, BCP_SEARCH, BCP_CLEAR,
  BCP_LINE_DIR, BCP_DAY0, BCP_DAY1, BCP_DAY2,
  BCP_TAB_LINES, BCP_TAB_AREAS, BCP_HOME_DIR, BCP_LINE_VIEW_NOW, BCP_LINE_VIEW_SCHED, BCP_LIST_FAV,
  BCP_AREA = 100, BCP_AREA_STAR = 200, BCP_AREA_SWITCH = 250, BCP_LINE = 300, BCP_LINE_STAR = 500
};
static const int BC_CAP = 1024;
static const int BC_PAGER_H = 44;

struct Prefs {
  uint8_t area;
  uint8_t lines[bc::FAV_BYTES];
  uint8_t dir, favOnly;
};
static Prefs saved;
static uint32_t savedAreas = 0;

static uint8_t bcScreen, bcLineBack = BC_LINES;
static uint8_t bcHomeTab = 0;      // 0 = Bookmarked Lines, 1 = Bookmarked Areas
static uint8_t bcHomeLineDir = 0;  // 0 = Outbound, 1 = Return (for Home Lines cards)
static uint8_t bcLineView = 0;     // 0 = Now, 1 = Full Schedule (Portrait BC_LINE)
static bool bcListFavOnly = false; // ★ Saved filter in BC_LINES / BC_AREAS
static uint8_t bcFavArea = 255;
static uint32_t bcFavAreas = 0;
static uint8_t bcFavLines[bc::FAV_BYTES];
static uint8_t bcDir;
static bool bcFavOnly;
static int bcViewArea, bcViewLine;
static uint8_t bcLineDir = 0, bcLineDay = 0;
static bool bcLineAutoPage = true;
static int bcPage, bcPages = 1;
static bc::Dep *bcDeps;
static int bcCap;
static bc::Window bcWin;
static char *bcLiveJson = nullptr;
static const uint32_t BC_LIVE_CAP = 12288;  // MCP structuredContent responses are ~1.5-4 KB
static uint32_t bcLiveAt = 0;
static int bcLiveLine = -1;
static bool bcLiveOk = false;
static bc::McpLineInfo bcMcpLine;

static void bcFetchLive(bool force) {
  if (!A || A->version < 4 || !A->http_req || !bcLiveJson) return;
  if (bcViewLine < 0 || bcViewLine >= bc::DB.nLines) return;
  uint32_t now = A->millis();
  if (!force && bcLiveLine == bcViewLine && bcLiveAt && (uint32_t)(now - bcLiveAt) < 30000u) return;
  char req[160];
  A->format(req, sizeof req,
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"line_info\",\"arguments\":{\"line\":\"%s\"}}}",
            bc::DB.lines[bcViewLine].label);
  int st = 0;
  int n = A->http_req("POST", "https://clujbus.live/mcp", req, bcLiveJson, BC_LIVE_CAP, &st);
  bcLiveAt = A->millis();
  bcLiveLine = bcViewLine;
  bcLiveOk = (n > 0 && st == 200 && bc::parseMcpLineInfo(bcLiveJson, &bcMcpLine));
}
static char bcQuery[64], bcFolded[64];
struct BcHit { int16_t x, y, w, h, id; };
static BcHit bcHits[200];
static int bcHitN;

static void bcSave() {
  Prefs p;
  p.area = bcFavArea;
  for (int i = 0; i < bc::FAV_BYTES; i++) p.lines[i] = bcFavLines[i];
  p.dir = bcDir, p.favOnly = bcFavOnly;
  const uint8_t *a = (const uint8_t *)&p, *b = (const uint8_t *)&saved;
  bool same = true;
  for (unsigned i = 0; i < sizeof p; i++) same = same && a[i] == b[i];
  if (!same) {
    if (A->save("prefs", &p, sizeof p) == 0) saved = p;
    else A->log("couldn't save the favourites (no card?)");
  }
  if (bcFavAreas != savedAreas) {
    if (A->save("areas2", &bcFavAreas, sizeof bcFavAreas) == 0) savedAreas = bcFavAreas;
  }
}

static bool bcAnyFavLine() {
  for (int i = 0; i < bc::FAV_BYTES; i++)
    if (bcFavLines[i]) return true;
  return false;
}

static int bcFavLineList(uint16_t *out, int cap) {
  int n = 0;
  for (int i = 0; i < bc::DB.nLines && n < cap; i++)
    if (bc::favHas(bcFavLines, i)) out[n++] = (uint16_t)i;
  return n;
}

static int bcFavAreaList(int *out, int cap) {
  int n = 0;
  for (int i = 0; i < bc::AREA_COUNT && n < cap; i++)
    if (bcFavAreas & (1u << i)) out[n++] = i;
  return n;
}

static void bcToggleFavArea(int a) {
  if (a < 0 || a >= bc::AREA_COUNT) return;
  uint32_t bit = 1u << a;
  if (bcFavAreas & bit) {
    bcFavAreas &= ~bit;
    if (bcFavArea == a) {
      bcFavArea = 255;
      for (int i = 0; i < bc::AREA_COUNT; i++)
        if (bcFavAreas & (1u << i)) { bcFavArea = (uint8_t)i; break; }
    }
  } else {
    bcFavAreas |= bit;
    bcFavArea = (uint8_t)a;
  }
}

static int64_t bcNowUtc() { return A->utc(); }
static bool bcClockKnown() { return A->utc() != 0; }

static const char *bcAreaName(int a) {
  const bc::Area &x = bc::AREAS[a];
  return LANG_CODES[lang][0] == 'r' && LANG_CODES[lang][1] == 'o' && x.ro ? x.ro : x.en;
}

static int bcAreaLines(int area, uint16_t *out, int cap) {
  uint16_t all[110];
  int n = bc::linesOfArea(bc::DB, area, all, 110), m = 0;
  for (int i = 0; i < n && m < cap; i++)
    if (!bcFavOnly || bc::favHas(bcFavLines, all[i])) out[m++] = all[i];
  return m;
}

static uint8_t bcDirFilter() { return bcDir == 0 ? bc::DIR_ALL : (uint8_t)(bcDir - 1); }

static void bcSetQuery(const char *q) {
  while (*q == ' ') q++;
  A->format(bcQuery, sizeof bcQuery, "%s", q);
  int n = 0;
  while (bcQuery[n]) n++;
  while (n > 0 && bcQuery[n - 1] == ' ') bcQuery[--n] = 0;
  bc::foldKey(bcQuery, bcFolded, sizeof bcFolded);
  bcPage = 0;
}

static bool bcIsRo() { return LANG_CODES[lang][0] == 'r' && LANG_CODES[lang][1] == 'o'; }

static void bcGo(int next) {
  if (next == BC_HOME) bcSetQuery("");
  if (next == BC_LINES || next == BC_AREAS) bcListFavOnly = false;
  bcScreen = next;
  bcPage = 0;
}

// ---------------------------------------------------------------- little pictures

static void bcTarget(int x, int y, int w, int h, int id) {
  if (bcHitN < (int)(sizeof bcHits / sizeof bcHits[0])) bcHits[bcHitN++] = {(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, (int16_t)id};
}

static void starPoints(int cx, int cy, int r, int *px, int *py) {
  for (int i = 0; i < 10; i++) {
    float a = -PI / 2 + i * PI / 5, rr = i % 2 ? r * 0.45f : r;
    px[i] = cx + (int)(fcos(a) * rr), py[i] = cy + (int)(fsin(a) * rr);
  }
}

static void bcStar(int cx, int cy, int r, bool filled) {
  int px[10], py[10];
  starPoints(cx, cy, r, px, py);
  for (int i = 0; i < 10; i++) {
    if (filled) A->triangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], INK, 1);
    else A->thick_line(px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], 2, INK);
  }
}

static void bcArrow(int x, int y, int len, int dir = 1) {
  int tip = dir > 0 ? x + len : x - len, base = dir > 0 ? tip - 10 : tip + 10;
  A->fill_rect(imin(x, base), y - 1, iabs(base - x) + 1, 3, INK);
  A->triangle(tip, y, base, y - 6, base, y + 6, INK, 1);
}

static void bcRefreshIcon(int cx, int cy, int r) {
  for (int arc = 0; arc < 2; arc++) {
    float a0 = (arc ? 10 : -170) * PI / 180, a1 = (arc ? 160 : -20) * PI / 180;
    int lx = cx + (int)(fcos(a0) * r), ly = cy + (int)(fsin(a0) * r);
    for (float a = a0 + 0.2f; a < a1 + 0.01f; a += 0.2f) {
      int x = cx + (int)(fcos(a) * r), y = cy + (int)(fsin(a) * r);
      A->thick_line(lx, ly, x, y, 2, INK);
      lx = x, ly = y;
    }
    float nx = fcos(a1), ny = fsin(a1);
    int tx = cx + (int)(nx * r + (-ny) * 8), ty = cy + (int)(ny * r + nx * 8);
    A->triangle(tx, ty, cx + (int)(nx * (r + 6)), cy + (int)(ny * (r + 6)), cx + (int)(nx * (r - 6)), cy + (int)(ny * (r - 6)), INK, 1);
  }
}

static int bcFont(const int *fonts, int n, const char *s, int room) {
  int w[4];
  n = imin(n, 4);
  for (int i = 0; i < n; i++) w[i] = textW(fonts[i], s);
  return fonts[bc::firstFitting(w, n, room)];
}

static void pillButton(int x, int y, int w, int h, const char *label, bool filled, int f) {
  int r = imin(h / 2, 12);
  if (filled) fillRoundRect(x, y, w, h, r);
  else roundRect(x, y, w, h, r);
  textCentre(x + w / 2, y + h / 2 + 7, f, label, filled ? PAPER : INK);
}

static void bcButton(int x, int y, int w, int h, const char *label, bool filled, int id, int f = F12B) {
  const int sizes[3] = {f, F12B, F9B};
  pillButton(x, y, w, h, label, filled, bcFont(sizes, 3, label, w - 16));
  bcTarget(x, y, w, h, id);
}

static void bcStarIcon(int cx, int cy, int r, bool on, int id, int hx, int hy, int hw, int hh) {
  bcStar(cx, cy, r, on);
  bcTarget(hx, hy, hw, hh, id);
}

static void bcStarButton(int x, int y, int w, int h, bool on, int id) {
  fillRoundRect(x, y, w, h, 8, on ? INK : PAPER);
  roundRect(x, y, w, h, 8);
  if (on) {
    int px[10], py[10], r = imin(w, h) * 34 / 100, cx = x + w / 2, cy = y + h / 2 + 1;
    starPoints(cx, cy, r, px, py);
    for (int i = 0; i < 10; i++) A->triangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], PAPER, 1);
  } else {
    bcStar(x + w / 2, y + h / 2 + 1, imin(w, h) * 34 / 100, false);
  }
  bcTarget(x, y, w, h, id);
}

static void bcBackButton(int x, int y, int w, int h) {
  roundRect(x, y, w, h, imin(w, h) / 2);
  bcArrow(x + w / 2 + 12, y + h / 2, 24, -1);
  bcTarget(x, y, w, h, BCP_BACK);
}

static void bcLineBadge(int x, int y, int w, int h, const char *label, bool solid, int f = F18B) {
  if (solid) fillRoundRect(x, y, w, h, 8, INK);
  else roundRect(x, y, w, h, 8);
  const int sizes[2] = {f, F12B};
  int uf = bcFont(sizes, 2, label, w - 8);
  char cut[32];
  textCentre(x + w / 2, y + h / 2 + (uf == F18B ? 10 : 7), uf, fitted(uf, label, w - 8, cut, sizeof cut), solid ? PAPER : INK);
}

static void bcPill(int x, int cy, int w, int h, const char *label, int f = F12B) {
  roundRect(x, cy - h / 2, w, h, 8);
  char cut[64];
  textCentre(x + w / 2, cy + 7, f, fitted(f, label, w - 8, cut, sizeof cut));
}

static void bcSwapGlyph(int x, int cy) {
  bcArrow(x, cy - 4, 14, 1);
  bcArrow(x + 14, cy + 4, 14, -1);
}

static void bcPager(int x, int y, int w) {
  const int bw = 110, bh = 44;
  char line[16];
  A->format(line, sizeof line, "%d/%d", bcPage + 1, bcPages);
  textCentre(x + w / 2, y + bh / 2 + 8, F12, line);
  if (bcPage > 0) bcButton(x, y, bw, bh, T(S_BACK), false, BCP_PREV);
  if (bcPage < bcPages - 1) bcButton(x + w - bw, y, bw, bh, T(S_BC_NEXT_PAGE), false, BCP_NEXT);
}

// ---------------------------------------------------------------- the table

static int bcPillWidth(const bc::Dep *d, int n) {
  int w = 48;
  for (int i = 0; i < n; i++) w = imax(w, textW(F12B, bc::DB.lines[d[i].line].label) + 20);
  return w;
}

static int bcRowFont(const bc::Dep &d) { return bc::favHas(bcFavLines, d.line) ? F9B : F9; }

static const int BC_ROW1 = 44, BC_LINE_H = 20, BC_INDENT = bc::ARROW_W + 8;
static const int BC_TIME_W = 62;

static int bcNameLines(int f, const char *name, int room) {
  if (textW(f, name) <= room) return 1;
  static Lines l;
  wrapped(f, name, room, l);
  return imax(1, l.n);
}

static int bcRowHeight(const bc::Dep &d, int room) {
  int f = bcRowFont(d);
  const char *from = bc::DB.termini[d.from], *to = bc::DB.termini[d.to];
  if (bc::fitsOneRow(textW(f, from), textW(f, to), room)) return BC_ROW1;
  return imax(64, (bcNameLines(f, from, room) + bcNameLines(f, to, room - BC_INDENT)) * BC_LINE_H + 24);
}

static void bcRow(int x, int y, int w, const bc::Dep &d, int pw, int h) {
  int f = bcRowFont(d);
  bool fav = bc::favHas(bcFavLines, d.line);
  int tf = fav ? F12B : F12;
  char hm[8];
  bc::formatHm(d.abs, hm);
  int cy = y + h / 2;
  text(x, cy + 8, tf, hm);
  if (fav) {
    fillRoundRect(x + BC_TIME_W + 8, cy - 15, pw, 30, 8, INK);
    char cut[64];
    textCentre(x + BC_TIME_W + 8 + pw / 2, cy + 8, F12B, fitted(F12B, bc::DB.lines[d.line].label, pw - 8, cut, sizeof cut), PAPER);
  } else {
    bcPill(x + BC_TIME_W + 8, cy, pw, 30, bc::DB.lines[d.line].label);
  }
  int tx = x + BC_TIME_W + 8 + pw + 10, room = x + w - tx - 14;
  const char *from = bc::DB.termini[d.from], *to = bc::DB.termini[d.to];
  if (h == BC_ROW1) {
    int aw = textW(f, from);
    text(tx, cy + 6, f, from);
    bcArrow(tx + aw + bc::ARROW_GAP, cy, bc::ARROW_W);
    text(tx + aw + bc::ARROW_GAP + bc::ARROW_W + bc::ARROW_GAP, cy + 6, f, to);
  } else {
    static Lines a, b;
    wrapped(f, from, room, a), wrapped(f, to, room - BC_INDENT, b);
    int lines = a.n + b.n, ly = y + (h - lines * BC_LINE_H) / 2 + 14;
    for (int i = 0; i < a.n; i++) text(tx, ly, f, a.l[i]), ly += BC_LINE_H;
    bcArrow(tx, ly - 6, bc::ARROW_W);
    for (int i = 0; i < b.n; i++) text(tx + BC_INDENT, ly, f, b.l[i]), ly += BC_LINE_H;
  }
  textRight(x + w - 2, cy + 7, F12, ">");
  hline(x, y + h - 1, w);
  bcTarget(x, y, w, h, BCP_LINE + d.line);
}

static void bcNextText(const bc::Window &w, char *out, int cap) {
  char hm[8];
  bc::formatHm(w.next.abs, hm);
  const char *label = bc::DB.lines[w.next.line].label;
  int off = w.next.abs >= 0 ? w.next.abs / 1440 : -1;
  if (off <= 0) return (void)A->format(out, cap, T(S_BC_NEXT_TODAY), hm, label);
  if (off == 1) return (void)A->format(out, cap, T(S_BC_NEXT_TOMORROW), hm, label);
  char day[24];
  TItem(S_DAYS_SHORT, (bc::bucharest(bcNowUtc()).weekday + off) % 7, day, sizeof day);
  A->format(out, cap, T(S_BC_NEXT_DAY), hm, day, label);
}

static void bcEmpty(int x, int y, int w, int h, const bc::Window &win, bool big) {
  int f = big ? F18B : F12;
  static Lines lines, nl;
  wrapped(f, T(S_BC_NONE), w - 16, lines);
  int lh = big ? 34 : 24, total = lines.n * lh;
  char next[120] = "";
  nl.n = 0;
  if (win.hasNext) bcNextText(win, next, sizeof next), wrapped(F12, next, w - 16, nl), total += 12 + nl.n * 24;
  int cy = y + imax(0, (h - total) / 2) + (big ? 26 : 16);
  for (int i = 0; i < lines.n; i++) textCentre(x + w / 2, cy, f, lines.l[i]), cy += lh;
  if (win.hasNext) {
    cy += 4;
    for (int i = 0; i < nl.n; i++) textCentre(x + w / 2, cy, F12, nl.l[i]), cy += 24;
  }
}

static void bcWaiting(int x, int y, int w, int h) {
  int cw = imin(w - 16, 360), ch = 96, cx = x + (w - cw) / 2, cy = y + imax(0, (h - ch) / 2);
  for (int k = 0; k < 3; k++) roundRect(cx + k, cy + k, cw - 2 * k, ch - 2 * k, 14 - k);
  char cut[80];
  textCentre(x + w / 2, cy + ch / 2 + 11, F18B, fitted(F18B, T(S_BC_WAIT_TIME), cw - 24, cut, sizeof cut));
}

static void bcDrawTable(int x, int y, int w, int h, const bc::Dep *d, int n, const bc::Window &win) {
  if (!bcClockKnown()) return bcPages = 1, bcWaiting(x, y, w, h);
  if (!n) return bcPages = 1, bcEmpty(x, y, w, h, win, true);
  const int pw = bcPillWidth(d, n), room = w - BC_TIME_W - 8 - pw - 12;
  int *heights = (int *)A->alloc(sizeof(int) * (2 * n + 1)), *starts = heights + n;
  if (!heights) return;
  for (int i = 0; i < n; i++) heights[i] = bcRowHeight(d[i], room);
  int pages = bc::paginate(heights, n, h, starts);
  if (pages > 1) pages = bc::paginate(heights, n, h - BC_PAGER_H - 6, starts);
  bcPages = pages;
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int end = bcPage + 1 < bcPages ? starts[bcPage + 1] : n, ry = y;
  for (int i = starts[bcPage]; i < end; i++) {
    bcRow(x, ry, w, d[i], pw, heights[i]);
    ry += heights[i];
  }
  A->free(heights);
  if (bcPages > 1) bcPager(x, y + h - BC_PAGER_H, w);
}

// ---------------------------------------------------------------- the controls

static void bcControls(int x, int y, int w) {
  const int h = 38, sw = 44;
  int cw = (w - sw - 10) / 3, segW = cw * 3;
  const char *labels[3] = {T(S_BC_ALL), T(S_BC_TUR), T(S_BC_RETUR)};
  const int sizes[4] = {F12B, F12, F9B, F9};
  int fit[4] = {0, 0, 0, 0};
  for (int k = 0; k < 4; k++)
    for (auto l : labels) fit[k] = imax(fit[k], textW(sizes[k], l));
  int f = sizes[bc::firstFitting(fit, 4, cw - 16)];
  roundRect(x, y, segW, h, 8);
  for (int i = 0; i < 3; i++) {
    int cx = x + i * cw;
    if (i == bcDir) fillRoundRect(cx, y, cw, h, 8);
    else if (i) vline(cx, y + 2, h - 4);
    textCentre(cx + cw / 2, y + h / 2 + 7, f, labels[i], i == bcDir ? PAPER : INK);
    bcTarget(cx, y, cw, h, BCP_ALL + i);
  }
  bcStarButton(x + w - sw, y, sw, h, bcFavOnly, BCP_FAVONLY);
}

static int bcStatus(int x, int y, int w) {
  char hm[8] = "--:--";
  if (bcClockKnown()) {
    bc::Local l = bc::bucharest(bcNowUtc());
    bc::formatHm(l.hour * 60 + l.minute, hm);
  }
  char status[120];
  A->format(status, sizeof status, T(S_BC_STATUS), hm);
  const int sizes[2] = {F12, F9};
  int sf = bcFont(sizes, 2, status, w);
  static Lines lines;
  wrapped(sf, status, w, lines);
  int ly = y + 18;
  for (int i = 0; i < lines.n && i < 2; i++, ly += 22) text(x, ly, sf, lines.l[i]);
  return imax(24, imin(lines.n, 2) * 22 + 4);
}

static void bcComputeArea(int area) {
  uint16_t ls[110];
  int n = bcAreaLines(area, ls, 110);
  bc::departures(bc::DB, bcNowUtc(), ls, n, bcDirFilter(), bc::WINDOW_MIN, bcDeps, bcCap, &bcWin);
}

static void bcRefreshButton(int x, int y) {
  bcRefreshIcon(x + 22, y + 22, 11);
  bcTarget(x, y, 44, 44, BCP_REFRESH);
}

static int bcTitle(int x, int y, int room, const char *name) {
  const int sizes[2] = {F18B, F12B};
  int f = bcFont(sizes, 2, name, room);
  if (textW(f, name) <= room) return text(x, y + 32, f, name), textW(f, name);
  static Lines lines;
  wrapped(F12B, name, room, lines);
  int w = 0, ly = y + (lines.n > 1 ? 18 : 28);
  for (int i = 0; i < lines.n && i < 2; i++, ly += 22) text(x, ly, F12B, lines.l[i]), w = imax(w, textW(F12B, lines.l[i]));
  return w;
}

// The first row of the app's part of the screen (the built-in app's BODY_Y + 8).
static int bodyY() { return TOP + 4; }

static void bcFormatEta(int diff, int32_t absMin, char *out, int cap) {
  char hm[8];
  bc::formatHm(absMin, hm);
  if (diff <= 0) A->format(out, cap, bcIsRo() ? "Acum" : "Now");
  else if (diff < 60) A->format(out, cap, bcIsRo() ? "În %d min" : "In %d min", diff);
  else if (absMin < 1440) A->format(out, cap, "%s", hm);
  else A->format(out, cap, bcIsRo() ? "Mâine %s" : "Tmrw %s", hm);
}

static void bcDrawHomeTabBar(int pad, int y, int w) {
  const char *lTab = T(S_BC_LINES);
  const char *aTab = bcIsRo() ? "Cartiere" : "Areas";
  int lw = textW(F18B, lTab);
  int aw = textW(F18B, aTab);
  int x1 = pad, x2 = pad + lw + 28;
  text(x1, y + 32, bcHomeTab == 0 ? F18B : F18, lTab);
  if (bcHomeTab == 0) A->fill_rect(x1, y + 41, lw, 3, INK);
  bcTarget(x1 - 4, y, lw + 12, 44, BCP_TAB_LINES);

  text(x2, y + 32, bcHomeTab == 1 ? F18B : F18, aTab);
  if (bcHomeTab == 1) A->fill_rect(x2, y + 41, aw, 3, INK);
  bcTarget(x2 - 4, y, aw + 12, 44, BCP_TAB_AREAS);

  if (TALL) {
    bcRefreshButton(pad + w - 44, y);
  } else {
    // Landscape: + Lines and + Areas live inline in the top bar to save vertical space
    char bL[24], bA[24];
    A->format(bL, sizeof bL, "+ %s", T(S_BC_LINES));
    A->format(bA, sizeof bA, "+ %s", bcIsRo() ? "Cartiere" : "Areas");
    int bwA = imax(96, textW(F9B, bA) + 22);
    int bwL = imax(96, textW(F9B, bL) + 22);
    int ax = pad + w - bwA;
    int lx = ax - 10 - bwL;
    bcButton(ax, y + 5, bwA, 34, bA, false, BCP_AREAS, F9B);
    bcButton(lx, y + 5, bwL, 34, bL, false, BCP_LINES, F9B);
    int rx = lx - 48;
    bcRefreshButton(rx, y);
    if (bcHomeTab == 0) {
      const char *dl = bcHomeLineDir == 0 ? T(S_BC_TUR) : T(S_BC_RETUR);
      int dw = textW(F9B, dl) + 24;
      int dx = rx - dw - 8;
      text(dx, y + 27, F9B, dl);
      bcSwapGlyph(dx + textW(F9B, dl) + 6, y + 22);
      bcTarget(dx - 4, y + 4, dw + 8, 36, BCP_HOME_DIR);
    }
  }
  hline(0, y + 45, W);
}

static void bcDrawHomeBottomBar(int pad) {
  hline(0, H - 64, W);
  char bL[24], bA[24];
  A->format(bL, sizeof bL, "+ %s", T(S_BC_LINES));
  A->format(bA, sizeof bA, "+ %s", bcIsRo() ? "Cartiere" : "Areas");
  int bw = (W - 2 * pad - 14) / 2, by = H - 54;
  bcButton(pad, by, bw, 44, bL, false, BCP_LINES, F12B);
  bcButton(pad + bw + 14, by, bw, 44, bA, false, BCP_AREAS, F12B);
}

static void bcDrawHomeLineCard(int x, int y, int w, int h, int lineIdx, int64_t t, bool compact) {
  const bc::Line &l = bc::DB.lines[lineIdx];
  int32_t upAbs[3] = {0, 0, 0};
  int nowMin = 0, todayType = bc::DAY_LV;
  int upN = bcClockKnown() ? bc::upcomingForLine(bc::DB, t, lineIdx, bcHomeLineDir, upAbs, 3, &nowMin, &todayType) : 0;

  int bw = imax(compact ? 52 : 56, textW(F18B, l.label) + 18);
  bw = imin(bw, compact ? 74 : 84);
  bcLineBadge(x, y + 14, bw, 36, l.label, true, F18B);

  char eta[24] = "--:--";
  if (bcClockKnown() && upN > 0) bcFormatEta(upAbs[0] - nowMin, upAbs[0], eta, sizeof eta);
  else if (bcClockKnown()) A->format(eta, sizeof eta, "—");
  int ew = textW(F18B, eta);
  textRight(x + w - 2, y + 40, F18B, eta);

  int from = 0, to = 0;
  char dest[80];
  int tx = x + bw + 12, destRoom = w - bw - 12 - ew - 10;
  if (bc::termini(bc::DB, lineIdx, bcHomeLineDir, todayType, &from, &to)) {
    bcArrow(tx, y + 32, 12);
    text(tx + 18, y + 38, F12B, fitted(F12B, bc::DB.termini[to], imax(20, destRoom - 18), dest, sizeof dest));
  } else {
    text(tx, y + 38, F12B, fitted(F12B, l.name, imax(20, destRoom), dest, sizeof dest));
  }

  char times[64] = "";
  if (bcClockKnown() && upN > 0) {
    int pos = 0;
    for (int i = 0; i < upN && i < 3; i++) {
      char th[8];
      bc::formatHm(upAbs[i], th);
      if (i > 0 && pos + 5 < (int)sizeof times) {
        times[pos++] = ' '; times[pos++] = '\xc2'; times[pos++] = '\xb7'; times[pos++] = ' ';
      }
      for (int k = 0; th[k] && pos + 1 < (int)sizeof times; k++) times[pos++] = th[k];
      times[pos] = 0;
    }
  } else if (!bcClockKnown()) {
    A->format(times, sizeof times, "%s", T(S_BC_WAIT_TIME));
  } else {
    A->format(times, sizeof times, "%s", T(S_BC_NONE));
  }
  int subX = compact ? x : tx;
  char cut[64];
  text(subX, y + h - 22, F12, fitted(F12, times, x + w - subX - 20, cut, sizeof cut));
  textRight(x + w - 2, y + h - 22, F12B, ">");
  hline(x, y + h - 1, w);
  bcTarget(x, y, w, h, BCP_LINE + lineIdx);
}

static void bcDrawHomeLines(int pad, int top) {
  uint16_t favs[64];
  int n = bcFavLineList(favs, 64);
  int64_t t = bcNowUtc();
  if (TALL) {
    char hm[8] = "--:--";
    if (bcClockKnown()) {
      bc::Local l = bc::bucharest(t);
      bc::formatHm(l.hour * 60 + l.minute, hm);
    }
    char sub[64];
    A->format(sub, sizeof sub, "%s · %s", hm, bcIsRo() ? "Salvate" : "Bookmarked");
    text(pad, top + 20, F9, sub);
    const char *dl = bcHomeLineDir == 0 ? T(S_BC_TUR) : T(S_BC_RETUR);
    int dw = textW(F9B, dl);
    int dx = W - pad - dw - 22;
    text(dx, top + 20, F9B, dl);
    bcSwapGlyph(W - pad - 16, top + 15);
    bcTarget(dx - 8, top, dw + 34, 30, BCP_HOME_DIR);
    hline(pad, top + 30, W - 2 * pad);
    top += 32;

    int bottom = H - 68;
    if (!n) {
      bcPages = 1;
      textCentre(W / 2, (top + bottom) / 2, F12, bcIsRo() ? "Marchează linii cu stea din + Linii." : "Star lines from + Lines to see them here.");
      bcDrawHomeBottomBar(pad);
      return;
    }
    const int cardH = 108;
    int cap = imax(1, (bottom - top) / cardH);
    if (n > cap) cap = imax(1, (bottom - top - BC_PAGER_H - 6) / cardH);
    bcPages = imax(1, (n + cap - 1) / cap);
    bcPage = clampi(bcPage, 0, bcPages - 1);
    int y = top;
    for (int i = bcPage * cap; i < n && i < (bcPage + 1) * cap; i++) {
      bcDrawHomeLineCard(pad, y, W - 2 * pad, cardH, favs[i], t, false);
      y += cardH;
    }
    if (bcPages > 1) bcPager(pad, bottom - BC_PAGER_H, W - 2 * pad);
    bcDrawHomeBottomBar(pad);
  } else {
    int bottom = H - 8;
    if (!n) {
      bcPages = 1;
      textCentre(W / 2, (top + bottom) / 2, F12, bcIsRo() ? "Marchează linii cu stea din + Linii." : "Star lines from + Lines to see them here.");
      return;
    }
    const int cardH = 108, rows = 3, per = 6;
    bcPages = imax(1, (n + per - 1) / per);
    bcPage = clampi(bcPage, 0, bcPages - 1);
    int colW = (W - 2 * pad - 32) / 2;
    vline(W / 2, top + 4, rows * cardH - 8);
    for (int k = 0; k < per && bcPage * per + k < n; k++) {
      int col = k % 2, row = k / 2;
      int cx = col == 0 ? pad : W / 2 + 16;
      int cy = top + row * cardH;
      bcDrawHomeLineCard(cx, cy, colW, cardH, favs[bcPage * per + k], t, true);
    }
    if (bcPages > 1) bcPager(pad, H - 4 - BC_PAGER_H, W - 2 * pad);
  }
}

static int bcDrawAreaTabs(int x, int y, int w) {
  int areas[16];
  int n = bcFavAreaList(areas, 16);
  if (n < 2) return 0;
  int lx = x;
  for (int i = 0; i < n; i++) {
    const char *nm = bcAreaName(areas[i]);
    bool active = areas[i] == bcFavArea;
    int f = active ? F12B : F12;
    int tw = textW(f, nm);
    if (lx + tw > x + w) break;
    text(lx, y + 22, f, nm);
    if (active) A->fill_rect(lx, y + 28, tw, 2, INK);
    bcTarget(lx - 4, y, tw + 8, 32, BCP_AREA_SWITCH + areas[i]);
    lx += tw + 18;
  }
  return 34;
}

static void bcDrawHomeAreas(int pad, int top) {
  if (bcFavArea >= bc::AREA_COUNT) {
    bcPages = 1;
    int bottom = TALL ? H - 68 : H - 8;
    textCentre(W / 2, (top + bottom) / 2, F12, T(S_BC_STAR_HINT));
    if (TALL) bcDrawHomeBottomBar(pad);
    return;
  }
  bcComputeArea(bcFavArea);
  if (TALL) {
    int y = top + 4;
    y += bcDrawAreaTabs(pad, y, W - 2 * pad);
    y += bcStatus(pad, y, W - 2 * pad);
    bcControls(pad, y, W - 2 * pad);
    y += 38 + 8;
    int bottom = H - 68;
    bcDrawTable(pad, y, W - 2 * pad, bottom - y, bcDeps, bcWin.n, bcWin);
    bcDrawHomeBottomBar(pad);
  } else {
    int lw = 256, y = top + 8;
    int areas[16], na = bcFavAreaList(areas, 16);
    if (na >= 2) {
      for (int i = 0; i < na && i < 5; i++) {
        bool act = areas[i] == bcFavArea;
        char cut[48];
        text(pad, y + 22, act ? F12B : F12, fitted(act ? F12B : F12, bcAreaName(areas[i]), lw - 8, cut, sizeof cut));
        if (act) A->fill_rect(pad, y + 28, imin(lw, textW(F12B, cut)), 2, INK);
        bcTarget(pad, y, lw, 32, BCP_AREA_SWITCH + areas[i]);
        y += 34;
      }
      y += 6;
    } else {
      bcTitle(pad, y, lw, bcAreaName(bcFavArea));
      y += 42;
    }
    y += bcStatus(pad, y, lw);
    y += 4;
    bcControls(pad, y, lw);
    vline(pad + lw + 12, top + 4, H - 10 - top);
    int rx = pad + lw + 24;
    bcDrawTable(rx, top + 6, W - rx - pad, H - 10 - (top + 6), bcDeps, bcWin.n, bcWin);
  }
}

static void bcDrawHome() {
  const int pad = 20;
  int y = bodyY();
  bcDrawHomeTabBar(pad, y, W - 2 * pad);
  int top = y + 46;
  if (bcHomeTab == 0) bcDrawHomeLines(pad, top);
  else bcDrawHomeAreas(pad, top);
}

static void bcDrawAreaScreen(int area) {
  bcComputeArea(area);
  const int pad = 20;
  const char *name = bcAreaName(area);
  int lw = TALL ? W - 2 * pad : 332;
  int y = bodyY(), tx = pad + 44 + 12;
  bcBackButton(pad, y, 44, 44);
  int rightEdge = pad + lw;
  bcRefreshButton(rightEdge - 44, y);
  bcStarIcon(rightEdge - 44 - 24, y + 22, 13, (bcFavAreas & (1u << area)) != 0, BCP_STAR, rightEdge - 92, y, 44, 44);
  bcTitle(tx, y + 2, rightEdge - tx - 96, name);
  y += 50;
  y += bcStatus(pad, y, lw);
  y += 4;
  bcControls(pad, y, lw);
  y += 38 + 8;
  if (TALL) {
    bcDrawTable(pad, y, W - 2 * pad, H - 8 - y, bcDeps, bcWin.n, bcWin);
  } else {
    int rx = pad + lw + 20;
    bcDrawTable(rx, bodyY(), W - rx - pad, H - 8 - bodyY(), bcDeps, bcWin.n, bcWin);
    vline(pad + lw + 10, bodyY(), H - 8 - bodyY());
  }
}

static void bcDrawNoFavourite() {
  const int pad = 20;
  text(pad, bodyY() + 34, F18B, T(S_APP_CLUJBUS));
  int top = bodyY() + 56, bh = 54, by = H - 16 - bh, mid = (top + by) / 2;
  bcStar(W / 2, mid - 36, TALL ? 48 : 38, false);
  static Lines lines;
  wrapped(F18, T(S_BC_STAR_HINT), W - 2 * pad - 40, lines);
  int ly = mid + 34;
  for (int i = 0; i < lines.n && i < 3; i++, ly += 32) textCentre(W / 2, ly, F18, lines.l[i]);
  int bw = (W - 2 * pad - 14) / 2;
  bcButton(pad, by, bw, bh, T(S_BC_LINES), false, BCP_LINES, F12B);
  bcButton(pad + bw + 14, by, bw, bh, T(S_BC_AREAS), false, BCP_AREAS, F12B);
}

// ---------------------------------------------------------------- the lists

static const char *bcModeName(int mode) {
  static const int IDS[] = {S_BC_MODE_BUS, S_BC_MODE_MINIBUS, S_BC_MODE_TRAM, S_BC_MODE_TROLLEYBUS};
  return T(IDS[clampi(mode, 0, 3)]);
}

static int bcListHeader(const char *title, const char *placeholder, int savedCount) {
  const int pad = 20;
  int y = bodyY();
  bcBackButton(pad, y, 42, 42);
  char favLbl[32];
  A->format(favLbl, sizeof favLbl, "%s (%d)", bcIsRo() ? "Salvate" : "Saved", savedCount);
  int fw = imax(108, textW(F9B, favLbl) + 36);
  int fx = W - pad - fw;
  if (bcListFavOnly) fillRoundRect(fx, y + 4, fw, 34, 10, INK);
  else roundRect(fx, y + 4, fw, 34, 10);
  if (bcListFavOnly) {
    int px[10], py[10];
    starPoints(fx + 16, y + 21, 7, px, py);
    for (int i = 0; i < 10; i++) A->triangle(fx + 16, y + 21, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], PAPER, 1);
  } else {
    bcStar(fx + 16, y + 21, 7, true);
  }
  text(fx + 28, y + 26, F9B, favLbl, bcListFavOnly ? PAPER : INK);
  bcTarget(fx, y + 2, fw, 38, BCP_LIST_FAV);

  char cut[80];
  text(pad + 54, y + 31, F18B, fitted(F18B, title, fx - (pad + 54) - 10, cut, sizeof cut));

  int sy = y + 42 + 10, w = W - 2 * pad, h = 42;
  roundRect(pad, sy, w, h, 10);
  int mx = pad + 20, my = sy + 19;
  A->circle(mx, my, 7, INK, 0);
  A->thick_line(mx + 5, my + 5, mx + 11, my + 11, 2, INK);
  bcTarget(pad, sy, bcQuery[0] ? w - 48 : w, h, BCP_SEARCH);
  int tx = pad + 44, room = w - 44 - (bcQuery[0] ? 52 : 12);
  if (bcQuery[0]) {
    const char *q = bcQuery;
    while (q[1] && textW(F12B, q) > room) {
      q++;
      while ((*q & 0xC0) == 0x80) q++;
    }
    text(tx, sy + h / 2 + 7, F12B, q);
    int cx = pad + w - 24, cy = sy + h / 2;
    A->thick_line(cx - 7, cy - 7, cx + 7, cy + 7, 2, INK), A->thick_line(cx - 7, cy + 7, cx + 7, cy - 7, 2, INK);
    bcTarget(pad + w - 48, sy, 48, h, BCP_CLEAR);
  } else {
    text(tx, sy + h / 2 + 7, F12, placeholder);
  }
  hline(pad, sy + h + 8, w);
  return sy + h + 10;
}

static void bcNoResults(int top) {
  bcPages = 1;
  textCentre(W / 2, top + (H - top) / 3, F18B, T(S_BC_NO_RESULTS));
}

static int bcPerPage(int total, int top, int pitch, int maxCols, int *cols, int *rows) {
  *cols = TALL ? 1 : maxCols;
  *rows = imax(1, (H - 8 - top) / pitch);
  if (total > *cols * *rows) *rows = imax(1, (H - 8 - top - BC_PAGER_H - 6) / pitch);
  return *cols * *rows;
}

static int bcAreaOrder[32];
static int bcAreaCount() {
  int n = 0;
  for (int i = 0; i < bc::AREA_COUNT; i++) {
    if (bcListFavOnly && !(bcFavAreas & (1u << i))) continue;
    if (bc::textMatches(bcFolded, bcAreaName(i))) bcAreaOrder[n++] = i;
  }
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && bc::nameCmp(bcAreaName(bcAreaOrder[j - 1]), bcAreaName(bcAreaOrder[j])) > 0; j--) {
      int t = bcAreaOrder[j];
      bcAreaOrder[j] = bcAreaOrder[j - 1], bcAreaOrder[j - 1] = t;
    }
  return n;
}

static void bcDrawAreas() {
  int favAreas[32];
  int top = bcListHeader(T(S_BC_AREAS), T(S_BC_SEARCH_AREA), bcFavAreaList(favAreas, 32));
  int n = bcAreaCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int rowH = TALL ? 58 : 52, pad = 20;
  int per = bcPerPage(n, top, rowH, 2, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int colW = (W - 2 * pad - (cols - 1) * 24) / cols;
  if (cols == 2) vline(W / 2, top + 4, rows * rowH - 8);
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int a = bcAreaOrder[bcPage * per + k];
    int x = pad + (k / rows) * (colW + 24), y = top + (k % rows) * rowH;
    bool starred = (bcFavAreas & (1u << a)) != 0;
    int f = starred ? F12B : F12;
    char cut[80];
    text(x, y + 25, f, fitted(f, bcAreaName(a), colW - 56, cut, sizeof cut));
    uint16_t tmp[110];
    int nl = bc::linesOfArea(bc::DB, a, tmp, 110);
    char sub[32];
    A->format(sub, sizeof sub, bcIsRo() ? "%d linii" : "%d lines", nl);
    text(x, y + 46, F9, sub);
    bcTarget(x, y, colW - 48, rowH, BCP_AREA + a);
    bcStarIcon(x + colW - 20, y + rowH / 2, 12, starred, BCP_AREA_STAR + a, x + colW - 48, y, 48, rowH);
    hline(x, y + rowH - 1, colW);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

static int bcLineOrder[128];
static bool bcLineMatches(int i) {
  if (bcListFavOnly && !bc::favHas(bcFavLines, i)) return false;
  const bc::Line &l = bc::DB.lines[i];
  return bc::textMatches(bcFolded, l.label) || bc::textMatches(bcFolded, l.name) || bc::textMatches(bcFolded, bcModeName(l.mode));
}
static int bcLineCount() {
  int n = 0;
  for (int i = 0; i < bc::DB.nLines && n < 128; i++)
    if (bcLineMatches(i)) bcLineOrder[n++] = i;
  return n;
}

static void bcDrawLines() {
  uint16_t favs[128];
  int top = bcListHeader(T(S_BC_LINES), T(S_BC_SEARCH_LINE), bcFavLineList(favs, 128));
  int n = bcLineCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int pad = 20, rowH = TALL ? 64 : 54;
  int per = bcPerPage(n, top, rowH, 2, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int colW = (W - 2 * pad - (cols - 1) * 24) / cols;
  if (cols == 2) vline(W / 2, top + 4, rows * rowH - 8);
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int i = bcLineOrder[bcPage * per + k];
    int x = pad + (k / rows) * (colW + 24), y = top + (k % rows) * rowH;
    const bc::Line &l = bc::DB.lines[i];
    bool fav = bc::favHas(bcFavLines, i);
    int bw = TALL ? 62 : 52;
    bcLineBadge(x, y + (rowH - 36) / 2, bw, 36, l.label, fav, TALL ? F18B : F12B);
    int tx = x + bw + 12, room = colW - bw - 12 - 48;
    char cut[80];
    int nf = fav ? F12B : F12;
    text(tx, y + (TALL ? 26 : 23), nf, fitted(nf, l.name, room, cut, sizeof cut));
    text(tx, y + (TALL ? 48 : 43), F9, bcModeName(l.mode));
    bcTarget(x, y, colW - 48, rowH, BCP_LINE + i);
    bcStarIcon(x + colW - 20, y + rowH / 2, 12, fav, BCP_LINE_STAR + i, x + colW - 48, y, 48, rowH);
    hline(x, y + rowH - 1, colW);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

// ---------------------------------------------------------------- one line

static void bcDrawDayTabs(int x, int y, int w, int h) {
  int cw = w / 3;
  static const char *DAYS[3] = {"LV", "S", "D"};
  roundRect(x, y, cw * 3, h, 8);
  for (int i = 0; i < 3; i++) {
    int cx = x + i * cw;
    if (i == bcLineDay) fillRoundRect(cx, y, cw, h, 8);
    else if (i) vline(cx, y + 2, h - 4);
    textCentre(cx + cw / 2, y + h / 2 + 7, F12B, DAYS[i], i == bcLineDay ? PAPER : INK);
    bcTarget(cx, y, cw, h, BCP_DAY0 + i);
  }
}

static void bcDrawHourGrid(int x, int y, int w, int h, int line, int dir, int dayType, int nextAbs, bool viewingToday, bool showDayTabs) {
  int dayW = showDayTabs ? 144 : 0;
  int from = 0, to = 0;
  int hdrH = showDayTabs ? 38 : 24;
  if (bc::termini(bc::DB, line, dir, dayType, &from, &to)) {
    const char *a = bc::DB.termini[from], *b = bc::DB.termini[to];
    int tw = w - (dayW ? dayW + 10 : 0);
    char cutA[64], cutB[64];
    int half = (tw - 28) / 2;
    const char *fa = fitted(F9B, a, half, cutA, sizeof cutA);
    int aw = textW(F9B, fa);
    int ty = y + (showDayTabs ? 24 : 16);
    text(x, ty, F9B, fa);
    bcArrow(x + aw + 5, ty - 5, 14);
    text(x + aw + 24, ty, F9B, fitted(F9B, b, imax(20, tw - aw - 26), cutB, sizeof cutB));
  }
  if (showDayTabs) bcDrawDayTabs(x + w - dayW, y + 2, dayW, 34);
  y += hdrH;
  h -= hdrH;
  hline(x, y, w);
  y += 4;
  h -= 4;

  uint8_t hrs[30];
  int nh = bc::activeHours(bc::DB, line, dir, dayType, hrs, 30);
  if (!nh) {
    bcPages = 1;
    bcWin.hasNext = false;
    bcEmpty(x, y, w, h, bcWin, false);
    return;
  }

  const int rowH = TALL ? 48 : 44;
  int cap = imax(1, h / rowH);
  if (nh > cap) cap = imax(1, (h - BC_PAGER_H - 4) / rowH);
  bcPages = imax(1, (nh + cap - 1) / cap);

  int nextH = (viewingToday && nextAbs >= 0 && nextAbs < 1440) ? nextAbs / 60 : -1;
  int nextM = (viewingToday && nextAbs >= 0 && nextAbs < 1440) ? nextAbs % 60 : -1;
  if (bcLineAutoPage) {
    bcLineAutoPage = false;
    int idx = 0;
    if (nextH >= 0) {
      for (int i = 0; i < nh; i++)
        if (hrs[i] >= nextH) { idx = i; break; }
    }
    bcPage = clampi(idx / cap, 0, bcPages - 1);
  }
  bcPage = clampi(bcPage, 0, bcPages - 1);

  const int hrW = 46, colStep = TALL ? 54 : 48;
  int maxCols = imax(1, (w - hrW - 8) / colStep);
  int start = bcPage * cap;
  int ry = y;
  for (int i = start; i < nh && i < start + cap; i++) {
    int hr = hrs[i];
    bool curRow = (hr == nextH);
    char htxt[6];
    A->format(htxt, sizeof htxt, "%02d", hr % 24);
    text(x + 4, ry + rowH / 2 + 7, curRow ? F12B : F12, htxt);
    vline(x + hrW, ry + 5, rowH - 10);

    uint8_t mins[60];
    int nm = bc::hourDepartures(bc::DB, line, dir, dayType, hr, mins, 60);
    int mx = x + hrW + 12;
    for (int k = 0; k < nm && k < maxCols; k++) {
      char mtxt[6];
      A->format(mtxt, sizeof mtxt, "%02d", mins[k]);
      if (curRow && mins[k] == nextM) {
        fillRoundRect(mx - 5, ry + (rowH - 30) / 2, 38, 30, 7, INK);
        textCentre(mx + 14, ry + rowH / 2 + 7, F12B, mtxt, PAPER);
      } else {
        text(mx, ry + rowH / 2 + 7, curRow ? F12B : F12, mtxt);
      }
      mx += colStep;
    }
    if (nm > maxCols) text(x + w - 16, ry + rowH / 2 + 7, F9, "+");
    hline(x, ry + rowH - 1, w);
    ry += rowH;
  }
  if (bcPages > 1) bcPager(x, y + h - BC_PAGER_H, w);
}

static void bcDrawLine() {
  const int pad = 20;
  int line = bcViewLine;
  const bc::Line &l = bc::DB.lines[line];
  bool fav = bc::favHas(bcFavLines, line);
  int64_t t = bcNowUtc();
  int32_t upAbs[6] = {0, 0, 0, 0, 0, 0};
  int nowMin = 0, todayType = bc::DAY_LV;
  int upN = bcClockKnown() ? bc::upcomingForLine(bc::DB, t, line, bcLineDir, upAbs, 6, &nowMin, &todayType) : 0;
  bool hasLive = bcLiveOk && bcLiveLine == line;
  char hm[8] = "--:--";
  if (bcClockKnown()) bc::formatHm(nowMin, hm);

  int from = 0, to = 0;
  bool hasTerm = bc::termini(bc::DB, line, bcLineDir, todayType, &from, &to);

  if (TALL) {
    int y = bodyY();
    bcBackButton(pad, y, 42, 42);
    int pw = imax(56, textW(F18B, l.label) + 20);
    bcLineBadge(pad + 54, y + 2, pw, 38, l.label, true, F18B);
    text(pad + 54 + pw + 12, y + 28, F12, bcModeName(l.mode));
    bcStarIcon(W - pad - 18, y + 21, 14, fav, BCP_STAR, W - pad - 44, y, 44, 44);
    y += 50;

    char cut[80];
    text(pad, y + 18, F12B, fitted(F12B, l.name, W - 2 * pad, cut, sizeof cut));
    y += 28;

    // Direction + compact 1px Flip button
    int flipW = 92;
    if (hasTerm) {
      bcArrow(pad, y + 14, 14);
      text(pad + 20, y + 20, F12, fitted(F12, bc::DB.termini[to], W - 2 * pad - flipW - 30, cut, sizeof cut));
    } else {
      text(pad, y + 20, F12, bcLineDir == 0 ? T(S_BC_TUR) : T(S_BC_RETUR));
    }
    int fx = W - pad - flipW;
    roundRect(fx, y + 1, flipW, 30, 8);
    bcSwapGlyph(fx + 10, y + 16);
    text(fx + 32, y + 21, F9B, bcIsRo() ? "Schimbă" : "Flip");
    bcTarget(fx - 4, y - 2, flipW + 8, 36, BCP_LINE_DIR);
    y += 38;

    // Now | Full Schedule underline tabs
    const char *nowTab = bcIsRo() ? "Acum" : "Now";
    const char *schTab = bcIsRo() ? "Orar complet" : "Full Schedule";
    int nw = textW(F12B, nowTab), sw = textW(F12B, schTab);
    text(pad, y + 24, bcLineView == 0 ? F12B : F12, nowTab);
    if (bcLineView == 0) A->fill_rect(pad, y + 32, nw, 3, INK);
    bcTarget(pad - 4, y, nw + 16, 36, BCP_LINE_VIEW_NOW);
    int sx = pad + nw + 28;
    text(sx, y + 24, bcLineView == 1 ? F12B : F12, schTab);
    if (bcLineView == 1) A->fill_rect(sx, y + 32, sw, 3, INK);
    bcTarget(sx - 4, y, sw + 16, 36, BCP_LINE_VIEW_SCHED);
    hline(0, y + 35, W);
    y += 42;

    if (bcLineView == 0) {
      bcPages = 1;
      char hdr[64];
      A->format(hdr, sizeof hdr, "%s · %s", bcIsRo() ? "URMĂTOAREA PLECARE" : "NEXT DEPARTURE", hm);
      text(pad, y + 18, F9B, hdr);
      bcRefreshIcon(W - pad - 14, y + 12, 9);
      bcTarget(W - pad - 40, y - 4, 44, 36, BCP_REFRESH);

      if (!bcClockKnown()) {
        text(pad, y + 66, F12B, T(S_BC_WAIT_TIME));
      } else if (upN <= 0) {
        text(pad, y + 66, F12B, T(S_BC_NONE));
      } else {
        char eta[24], nextHm[8];
        bcFormatEta(upAbs[0] - nowMin, upAbs[0], eta, sizeof eta);
        bc::formatHm(upAbs[0], nextHm);
        text(pad, y + 68, F18B, eta);
        textRight(W - pad, y + 68, F18, nextHm);
      }

      if (hasLive) {
        A->circle(pad + 6, y + 102, 5, INK, 1);
        char liveLine[96];
        int v = bcMcpLine.vehiclesNow;
        if (v <= 0) A->format(liveLine, sizeof liveLine, "0 active buses right now · clujbus.live");
        else if (v == 1) A->format(liveLine, sizeof liveLine, "1 active bus on route · clujbus.live");
        else A->format(liveLine, sizeof liveLine, "%d active buses on route · clujbus.live", v);
        text(pad + 20, y + 108, F12, fitted(F12, liveLine, W - 2 * pad - 20, cut, sizeof cut));
        y += 126;
      } else {
        y += 90;
      }
      hline(pad, y, W - 2 * pad);
      y += 22;

      text(pad, y + 12, F9B, bcIsRo() ? "PLECĂRI URMĂTOARE" : "FOLLOWING DEPARTURES");
      y += 24;
      int ctaY = H - 68;
      int rowH = 52;
      for (int i = 1; i < upN && y + rowH <= ctaY - 10; i++) {
        char th[8], rel[28];
        bc::formatHm(upAbs[i], th);
        int diff = upAbs[i] - nowMin;
        if (diff < 60) A->format(rel, sizeof rel, bcIsRo() ? "în %d min" : "in %d min", diff);
        else A->format(rel, sizeof rel, bcIsRo() ? "în %d h %d min" : "in %d h %d min", diff / 60, diff % 60);
        text(pad, y + 32, F12B, th);
        textRight(W - pad, y + 32, F12, rel);
        hline(pad, y + rowH - 1, W - 2 * pad);
        y += rowH;
      }
      bcButton(pad, ctaY, W - 2 * pad, 48,
               bcIsRo() ? "Orar complet (LV / S / D)   >" : "Full schedule (LV / S / D)   >",
               false, BCP_LINE_VIEW_SCHED, F12B);
    } else {
      bcDrawHourGrid(pad, y, W - 2 * pad, H - 8 - y, line, bcLineDir, bcLineDay, upN > 0 ? upAbs[0] : -1,
                     bcClockKnown() && bcLineDay == todayType, true);
    }
  } else {
    // Landscape: calm borderless left summary pane + 1px divider + right full hour grid
    int lw = 320, y = bodyY();
    bcBackButton(pad, y, 40, 40);
    int pw = imax(52, textW(F18B, l.label) + 18);
    bcLineBadge(pad + 50, y + 1, pw, 38, l.label, true, F18B);
    text(pad + 50 + pw + 10, y + 26, F9, bcModeName(l.mode));
    bcStarIcon(pad + lw - 16, y + 20, 13, fav, BCP_STAR, pad + lw - 40, y, 40, 40);
    y += 48;

    char cut[80];
    text(pad, y + 18, F12B, fitted(F12B, l.name, lw, cut, sizeof cut));
    y += 28;

    int flipW = 72;
    if (hasTerm) {
      bcArrow(pad, y + 12, 12);
      text(pad + 18, y + 18, F9B, fitted(F9B, bc::DB.termini[to], lw - flipW - 24, cut, sizeof cut));
    } else {
      text(pad, y + 18, F9B, bcLineDir == 0 ? T(S_BC_TUR) : T(S_BC_RETUR));
    }
    int fx = pad + lw - flipW;
    roundRect(fx, y, flipW, 28, 7);
    bcSwapGlyph(fx + 8, y + 14);
    text(fx + 28, y + 19, F9B, bcIsRo() ? "Tur" : "Flip");
    bcTarget(fx - 4, y - 2, flipW + 8, 32, BCP_LINE_DIR);
    y += 38;
    hline(pad, y, lw);
    y += 18;

    char hdr[48];
    A->format(hdr, sizeof hdr, "%s · %s", bcIsRo() ? "URMĂTORUL" : "NEXT", hm);
    text(pad, y + 16, F9B, hdr);
    bcRefreshIcon(pad + lw - 14, y + 10, 9);
    bcTarget(pad + lw - 38, y - 4, 40, 32, BCP_REFRESH);
    y += 26;

    if (!bcClockKnown()) {
      text(pad, y + 36, F12B, T(S_BC_WAIT_TIME));
    } else if (upN <= 0) {
      text(pad, y + 36, F12B, T(S_BC_NONE));
    } else {
      char eta[24], nextHm[8], atLine[24];
      bcFormatEta(upAbs[0] - nowMin, upAbs[0], eta, sizeof eta);
      bc::formatHm(upAbs[0], nextHm);
      A->format(atLine, sizeof atLine, bcIsRo() ? "la %s" : "at %s", nextHm);
      text(pad, y + 34, F18B, eta);
      text(pad, y + 66, F18, atLine);
      if (upN > 1) {
        char thenBuf[96] = "Then ";
        int pos = 5;
        for (int i = 1; i < upN && i < 4; i++) {
          char th[8];
          bc::formatHm(upAbs[i], th);
          if (i > 1 && pos + 5 < (int)sizeof thenBuf) {
            thenBuf[pos++] = ' '; thenBuf[pos++] = '\xc2'; thenBuf[pos++] = '\xb7'; thenBuf[pos++] = ' ';
          }
          for (int k = 0; th[k] && pos + 1 < (int)sizeof thenBuf; k++) thenBuf[pos++] = th[k];
          thenBuf[pos] = 0;
        }
        text(pad, y + 106, F12, fitted(F12, thenBuf, lw, cut, sizeof cut));
      }
    }

    if (hasLive) {
      int ly = H - 54;
      hline(pad, ly, lw);
      A->circle(pad + 6, ly + 24, 5, INK, 1);
      char liveLine[80];
      int v = bcMcpLine.vehiclesNow;
      if (v <= 0) A->format(liveLine, sizeof liveLine, "0 active buses · live");
      else if (v == 1) A->format(liveLine, sizeof liveLine, "1 active bus · clujbus.live");
      else A->format(liveLine, sizeof liveLine, "%d active buses · clujbus.live", v);
      text(pad + 18, ly + 30, F9B, fitted(F9B, liveLine, lw - 18, cut, sizeof cut));
    }

    vline(pad + lw + 16, bodyY(), H - 8 - bodyY());
    int rx = pad + lw + 32;
    bcDrawHourGrid(rx, bodyY(), W - rx - pad, H - 8 - bodyY(), line, bcLineDir, bcLineDay, upN > 0 ? upAbs[0] : -1,
                   bcClockKnown() && bcLineDay == todayType, true);
  }
}

// ---------------------------------------------------------------- the app

static void *cb_open(const sticky_api *api) {
  enter(api);
  const char *code = api->language();
  lang = 0;
  for (int i = 0; i < LANG_COUNT; i++)
    if (code && code[0] == LANG_CODES[i][0] && code[1] == LANG_CODES[i][1] && !code[2]) lang = i;
  bcDeps = (bc::Dep *)api->alloc(BC_CAP * sizeof(bc::Dep));
  bcCap = bcDeps ? BC_CAP : 0;
  bcLiveJson = (api->version >= 4 && api->http_req) ? (char *)api->alloc(BC_LIVE_CAP) : nullptr;
  bcLiveAt = 0;
  bcLiveLine = -1;
  bcLiveOk = false;
  Prefs p;
  if (api->load("prefs", &p, sizeof p) == (int)sizeof p) {
    bcFavArea = p.area < bc::AREA_COUNT ? p.area : 255;
    for (int i = 0; i < bc::FAV_BYTES; i++) bcFavLines[i] = p.lines[i];
    bcDir = p.dir <= 2 ? p.dir : 0;
    bcFavOnly = p.favOnly != 0;
  }
  uint32_t areasMask = 0;
  if (api->load("areas2", &areasMask, sizeof areasMask) == (int)sizeof areasMask) {
    bcFavAreas = areasMask & ((1u << bc::AREA_COUNT) - 1u);
  } else {
    bcFavAreas = bcFavArea < bc::AREA_COUNT ? (1u << bcFavArea) : 0;
  }
  if (bcFavArea < bc::AREA_COUNT) bcFavAreas |= (1u << bcFavArea);
  saved.area = bcFavArea;
  for (int i = 0; i < bc::FAV_BYTES; i++) saved.lines[i] = bcFavLines[i];
  saved.dir = bcDir, saved.favOnly = bcFavOnly;
  savedAreas = bcFavAreas;
  bcSetQuery("");
  bcHomeTab = (!bcAnyFavLine() && bcFavArea < bc::AREA_COUNT) ? 1 : 0;
  bcHomeLineDir = 0;
  bcLineView = 0;
  bcListFavOnly = false;
  bcScreen = BC_HOME, bcPage = 0;
  return nullptr;
}

static void cb_draw(void *, const sticky_api *api) {
  enter(api);
  bcHitN = 0;
  switch (bcScreen) {
    case BC_AREAS: bcDrawAreas(); break;
    case BC_LINES: bcDrawLines(); break;
    case BC_LINE: bcDrawLine(); break;
    case BC_AREA: bcDrawAreaScreen(bcViewArea); break;
    default:
      if (bcFavArea >= bc::AREA_COUNT && !bcAnyFavLine()) bcDrawNoFavourite(), bcPages = 1;
      else bcDrawHome();
  }
}

// A button or row pressed: 1 to draw again.
static int bcPick(int id) {
  if (id == BCP_REFRESH) {
    if (bcScreen == BC_LINE) bcFetchLive(true);
    return 1;
  }
  if (id == BCP_SEARCH) {
    bool lines = bcScreen == BC_LINES;
    A->text_input(T(lines ? S_BC_LINES : S_BC_AREAS), T(lines ? S_BC_SEARCH_LINE : S_BC_SEARCH_AREA), bcQuery, 40, STICKY_INPUT_PLAIN);
    return 1;
  }
  if (id == BCP_CLEAR) return bcSetQuery(""), 1;
  if (id == BCP_TAB_LINES) {
    if (bcHomeTab == 0) return 0;
    bcHomeTab = 0, bcPage = 0;
    return 1;
  }
  if (id == BCP_TAB_AREAS) {
    if (bcHomeTab == 1) return 0;
    bcHomeTab = 1, bcPage = 0;
    return 1;
  }
  if (id == BCP_HOME_DIR) {
    bcHomeLineDir = bcHomeLineDir ? 0 : 1;
    return 1;
  }
  if (id == BCP_LINE_VIEW_NOW) {
    if (bcLineView == 0) return 0;
    bcLineView = 0, bcPage = 0;
    return 1;
  }
  if (id == BCP_LINE_VIEW_SCHED) {
    if (bcLineView == 1) return 0;
    bcLineView = 1, bcLineAutoPage = true;
    return 1;
  }
  if (id == BCP_LIST_FAV) {
    bcListFavOnly = !bcListFavOnly, bcPage = 0;
    return 1;
  }
  if (id >= BCP_ALL && id <= BCP_RETUR) {
    if (bcDir == id - BCP_ALL) return 0;
    bcDir = id - BCP_ALL, bcPage = 0;
  } else if (id == BCP_FAVONLY) {
    bcFavOnly = !bcFavOnly, bcPage = 0;
  } else if (id == BCP_LINES) {
    bcGo(BC_LINES);
  } else if (id == BCP_AREAS) {
    bcGo(BC_AREAS);
  } else if (id == BCP_BACK) {
    if (bcScreen == BC_LINES && bcAnyFavLine()) bcHomeTab = 0;
    else if (bcScreen == BC_AREAS && bcFavArea < bc::AREA_COUNT && !bcAnyFavLine()) bcHomeTab = 1;
    bcGo(bcScreen == BC_AREA ? BC_AREAS : bcScreen == BC_LINE ? bcLineBack : BC_HOME);
  } else if (id == BCP_LINE_DIR) {
    bcLineDir = bcLineDir ? 0 : 1;
    bcLineAutoPage = true;
  } else if (id >= BCP_DAY0 && id <= BCP_DAY2) {
    bcLineDay = (uint8_t)(id - BCP_DAY0);
    bcLineAutoPage = true;
  } else if (id == BCP_STAR) {
    if (bcScreen == BC_AREA) bcToggleFavArea(bcViewArea);
    else if (bcScreen == BC_LINE) bc::favSet(bcFavLines, bcViewLine, !bc::favHas(bcFavLines, bcViewLine));
  } else if (id == BCP_PREV || id == BCP_NEXT) {
    bcPage = imax(0, bcPage + (id == BCP_NEXT ? 1 : -1));
  } else if (id >= BCP_LINE_STAR) {
    int i = id - BCP_LINE_STAR;
    bc::favSet(bcFavLines, i, !bc::favHas(bcFavLines, i));
  } else if (id >= BCP_LINE) {
    bcLineBack = bcScreen;
    bcViewLine = id - BCP_LINE;
    bcLineDir = (bcScreen == BC_HOME && bcHomeTab == 0) ? bcHomeLineDir : 0;
    bcLineDay = bcClockKnown() ? (uint8_t)bc::dayTypeOf(bc::bucharest(bcNowUtc()).weekday) : bc::DAY_LV;
    bcLineView = 0;
    bcLineAutoPage = true;
    bcFetchLive(false);
    bcGo(BC_LINE);
  } else if (id >= BCP_AREA_SWITCH) {
    int a = id - BCP_AREA_SWITCH;
    if (a >= 0 && a < bc::AREA_COUNT) bcFavArea = (uint8_t)a, bcPage = 0;
  } else if (id >= BCP_AREA_STAR) {
    bcToggleFavArea(id - BCP_AREA_STAR);
  } else if (id >= BCP_AREA) {
    bcViewArea = id - BCP_AREA;
    bcGo(BC_AREA);
  }
  bcSave();
  return 1;
}

static int cb_tap(void *, const sticky_api *api, int x, int y) {
  enter(api);
  int best = -1, bestDist = 1 << 20;
  for (int i = 0; i < bcHitN; i++) {  // the one under the finger, else the nearest within a finger's slack
    const BcHit &h = bcHits[i];
    int dx = imax(0, imax(h.x - x, x - (h.x + h.w))), dy = imax(0, imax(h.y - y, y - (h.y + h.h)));
    if (dx + dy < bestDist) bestDist = dx + dy, best = h.id;
  }
  return bestDist <= 10 ? bcPick(best) : 0;
}

static int cb_event(void *, const sticky_api *api, const sticky_event *e) {
  enter(api);
  switch (e->type) {
    case STICKY_EV_SWIPE: {  // up / down: the pages; sideways: the firmware's (another app)
      if (iabs(e->a) >= iabs(e->b)) return STICKY_IGNORED;
      int next = bcPage + (e->b < 0 ? 1 : -1);
      if (next < 0 || next >= bcPages) return STICKY_HANDLED;
      bcPage = next;
      return STICKY_REDRAW;
    }
    case STICKY_EV_MOVE: {  // UP / DOWN: the pages while there are some; at the ends, the firmware's
      int next = bcPage + e->a;
      if (bcPages < 2 || next < 0 || next >= bcPages) return STICKY_IGNORED;
      bcPage = next;
      return STICKY_REDRAW;
    }
    case STICKY_EV_TEXT:  // the search keyboard: Done applies it, Cancel keeps the old one
      if (e->a) bcSetQuery(e->text ? e->text : "");
      return STICKY_REDRAW;
    default:  // OK: the firmware redraws the whole screen, the table as of now
      return STICKY_IGNORED;
  }
}

static void cb_close(void *, const sticky_api *api) {
  enter(api);
  bcSave();
}

static const sticky_app clujbus_app = {2, sizeof(sticky_app), cb_open, cb_draw, cb_tap, cb_close, cb_event};
extern "C" {
STICKY_APP(clujbus_app)
}
