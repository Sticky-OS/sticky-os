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
  BCP_AREA = 100, BCP_AREA_STAR = 200, BCP_LINE = 300, BCP_LINE_STAR = 500
};
static const int BC_CAP = 1024, BC_CAP_B = 256;
static const int BC_PAGER_H = 46;

struct Prefs {
  uint8_t area;
  uint8_t lines[bc::FAV_BYTES];
  uint8_t dir, favOnly;
};
static Prefs saved;

static uint8_t bcScreen;
static uint8_t bcFavArea = 255;
static uint8_t bcFavLines[bc::FAV_BYTES];
static uint8_t bcDir;
static bool bcFavOnly;
static int bcViewArea, bcViewLine;
static int bcPage, bcPages = 1;
static bc::Dep *bcDeps, *bcDepsB;
static int bcCap, bcCapB;
static bc::Window bcWin, bcWinB;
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
  if (same) return;
  if (A->save("prefs", &p, sizeof p) == 0) saved = p;
  else A->log("couldn't save the favourites (no card?)");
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

static void bcGo(int next) {
  if (next == BC_HOME) bcSetQuery("");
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
  int r = imin(h / 2, 20);
  if (filled) fillRoundRect(x, y, w, h, r);
  else roundRect(x, y, w, h, r), roundRect(x + 1, y + 1, w - 2, h - 2, r - 1);
  textCentre(x + w / 2, y + h / 2 + 8, f, label, filled ? PAPER : INK);
}

static void bcButton(int x, int y, int w, int h, const char *label, bool filled, int id, int f = F12B) {
  const int sizes[3] = {f, F12B, F9B};
  pillButton(x, y, w, h, label, filled, bcFont(sizes, 3, label, w - 20));
  bcTarget(x, y, w, h, id);
}

static void bcStarButton(int x, int y, int w, int h, bool on, int id) {
  fillRoundRect(x, y, w, h, 10, on ? INK : PAPER);
  roundRect(x, y, w, h, 10);
  roundRect(x + 1, y + 1, w - 2, h - 2, 9);
  if (on) {
    int px[10], py[10], r = imin(w, h) * 36 / 100, cx = x + w / 2, cy = y + h / 2 + 1;
    starPoints(cx, cy, r, px, py);
    for (int i = 0; i < 10; i++) A->triangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], PAPER, 1);
  } else {
    bcStar(x + w / 2, y + h / 2 + 1, imin(w, h) * 36 / 100, false);
  }
  bcTarget(x, y, w, h, id);
}

static void bcBackButton(int x, int y, int w, int h) {
  roundRect(x, y, w, h, 20);
  roundRect(x + 1, y + 1, w - 2, h - 2, 19);
  bcArrow(x + w / 2 + 14, y + h / 2, 28, -1);
  bcTarget(x, y, w, h, BCP_BACK);
}

static void bcPill(int x, int cy, int w, int h, const char *label, int f = F12B) {
  roundRect(x, cy - h / 2, w, h, 8);
  roundRect(x + 1, cy - h / 2 + 1, w - 2, h - 2, 7);
  char cut[64];
  textCentre(x + w / 2, cy + 8, f, fitted(f, label, w - 8, cut, sizeof cut));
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
  int tf = bc::favHas(bcFavLines, d.line) ? F12B : F12;
  char hm[8];
  bc::formatHm(d.abs, hm);
  int cy = y + h / 2;
  text(x, cy + 8, tf, hm);
  bcPill(x + BC_TIME_W + 8, cy, pw, 30, bc::DB.lines[d.line].label);
  int tx = x + BC_TIME_W + 8 + pw + 12, room = x + w - tx;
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
  hline(x, y + h - 1, w);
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
  const int h = 46, sw = 56;
  int cw = (w - sw - 10) / 3, segW = cw * 3;
  const char *labels[3] = {T(S_BC_ALL), T(S_BC_TUR), T(S_BC_RETUR)};
  const int sizes[4] = {F12B, F12, F9B, F9};
  int fit[4] = {0, 0, 0, 0};
  for (int k = 0; k < 4; k++)
    for (auto l : labels) fit[k] = imax(fit[k], textW(sizes[k], l));
  int f = sizes[bc::firstFitting(fit, 4, cw - 20)];
  roundRect(x, y, segW, h, 12);
  roundRect(x + 1, y + 1, segW - 2, h - 2, 11);
  for (int i = 0; i < 3; i++) {
    int cx = x + i * cw;
    if (i == bcDir) fillRoundRect(cx, y, cw, h, 12);
    else if (i) vline(cx, y + 2, h - 4);
    textCentre(cx + cw / 2, y + h / 2 + 8, f, labels[i], i == bcDir ? PAPER : INK);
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
  for (int i = 0; i < lines.n && i < 2; i++, ly += 24) text(x, ly, sf, lines.l[i]);
  return imax(28, imin(lines.n, 2) * 24 + 4);
}

static void bcComputeArea(int area) {
  uint16_t ls[110];
  int n = bcAreaLines(area, ls, 110);
  bc::departures(bc::DB, bcNowUtc(), ls, n, bcDirFilter(), bc::WINDOW_MIN, bcDeps, bcCap, &bcWin);
}

static void bcRefreshButton(int x, int y) {
  bcRefreshIcon(x + 26, y + 24, 13);
  bcTarget(x, y, 52, 48, BCP_REFRESH);
}

static int bcTitle(int x, int y, int room, const char *name) {
  const int sizes[2] = {F18B, F12B};
  int f = bcFont(sizes, 2, name, room);
  if (textW(f, name) <= room) return text(x, y + 35, f, name), textW(f, name);
  static Lines lines;
  wrapped(F12B, name, room, lines);
  int w = 0, ly = y + (lines.n > 1 ? 20 : 31);
  for (int i = 0; i < lines.n && i < 2; i++, ly += 24) text(x, ly, F12B, lines.l[i]), w = imax(w, textW(F12B, lines.l[i]));
  return w;
}

// The first row of the app's part of the screen (the built-in app's BODY_Y + 8).
static int bodyY() { return TOP + 4; }

static void bcDrawAreaScreen(int area, bool home) {
  bcComputeArea(area);
  const int pad = 16;
  const char *name = bcAreaName(area);
  int lw = TALL ? W - 2 * pad : 352;
  int y = bodyY(), tx = pad;
  if (!home) bcBackButton(pad, y, 56, 48), tx = pad + 56 + 12;
  int rightEdge = pad + lw;
  bcRefreshButton(rightEdge - 52, y);
  if (home) {
    int w = bcTitle(tx, y, rightEdge - tx - 52 - 44, name);
    bcStar(tx + w + 24, y + 24, 14, true);
  } else {
    bcTitle(tx, y, rightEdge - tx - 52 - 8 - 52 - 8, name);
    bcStarButton(rightEdge - 52 - 8 - 52, y, 52, 48, bcFavArea == area, BCP_STAR);
  }
  y += 48 + 4;
  y += bcStatus(pad, y, lw);
  y += 6;
  bcControls(pad, y, lw);
  y += 46 + 10;
  int bottomButtons = home ? 66 + 12 : 0;
  if (TALL) {
    int tb = H - 8 - bottomButtons;
    bcDrawTable(pad, y, W - 2 * pad, tb - y, bcDeps, bcWin.n, bcWin);
    if (home) {
      int bw = (W - 2 * pad - 12) / 2, by = H - 12 - 66;
      bcButton(pad, by, bw, 66, T(S_BC_LINES), false, BCP_LINES, F18B);
      bcButton(pad + bw + 12, by, bw, 66, T(S_BC_AREAS), false, BCP_AREAS, F18B);
    }
  } else {
    int rx = pad + lw + 16;
    bcDrawTable(rx, bodyY(), W - rx - pad, H - 8 - bodyY(), bcDeps, bcWin.n, bcWin);
    vline(pad + lw + 7, bodyY(), H - 8 - bodyY());
    if (home) {
      int by = H - 12 - 62;
      bcButton(pad, by, lw, 62, T(S_BC_AREAS), false, BCP_AREAS, F18B);
      bcButton(pad, by - 10 - 62, lw, 62, T(S_BC_LINES), false, BCP_LINES, F18B);
    }
  }
}

static void bcDrawNoFavourite() {
  const int pad = 16;
  text(pad, bodyY() + 35, F18B, T(S_APP_CLUJBUS));
  int top = bodyY() + 56, bh = 66, by = H - 12 - bh, mid = (top + by) / 2;
  bcStar(W / 2, mid - 40, TALL ? 54 : 44, false);
  static Lines lines;
  wrapped(F18, T(S_BC_STAR_HINT), W - 2 * pad - 40, lines);
  int ly = mid + 40;
  for (int i = 0; i < lines.n && i < 3; i++, ly += 32) textCentre(W / 2, ly, F18, lines.l[i]);
  int bw = (W - 2 * pad - 12) / 2;
  bcButton(pad, by, bw, bh, T(S_BC_LINES), false, BCP_LINES, F18B);
  bcButton(pad + bw + 12, by, bw, bh, T(S_BC_AREAS), false, BCP_AREAS, F18B);
}

// ---------------------------------------------------------------- the lists

static const char *bcModeName(int mode) {
  static const int IDS[] = {S_BC_MODE_BUS, S_BC_MODE_MINIBUS, S_BC_MODE_TRAM, S_BC_MODE_TROLLEYBUS};
  return T(IDS[clampi(mode, 0, 3)]);
}

static int bcListHeader(const char *title, const char *placeholder) {
  const int pad = 16;
  bcBackButton(pad, bodyY(), 56, 48);
  char cut[80];
  text(pad + 56 + 14, bodyY() + 35, F18B, fitted(F18B, title, W - 100 - 32, cut, sizeof cut));
  int y = bodyY() + 48 + 8, w = W - 2 * pad, h = 48;
  roundRect(pad, y, w, h, 12);
  roundRect(pad + 1, y + 1, w - 2, h - 2, 11);
  int mx = pad + 24, my = y + 21;  // the magnifier
  A->circle(mx, my, 8, INK, 0), A->circle(mx, my, 7, INK, 0);
  A->thick_line(mx + 6, my + 6, mx + 13, my + 13, 3, INK);
  bcTarget(pad, y, bcQuery[0] ? w - 52 : w, h, BCP_SEARCH);
  int tx = pad + 50, room = w - 50 - (bcQuery[0] ? 56 : 14);
  if (bcQuery[0]) {
    const char *q = bcQuery;  // too long for the field: its end, where you are typing
    while (q[1] && textW(F12B, q) > room) {
      q++;
      while ((*q & 0xC0) == 0x80) q++;
    }
    text(tx, y + h / 2 + 8, F12B, q);
    int cx = pad + w - 28, cy = y + h / 2;  // clear: a cross
    A->thick_line(cx - 8, cy - 8, cx + 8, cy + 8, 3, INK), A->thick_line(cx - 8, cy + 8, cx + 8, cy - 8, 3, INK);
    bcTarget(pad + w - 52, y, 52, h, BCP_CLEAR);
  } else {
    text(tx, y + h / 2 + 8, F12, placeholder);
  }
  return y + h + 10;
}

static void bcNoResults(int top) {
  bcPages = 1;
  textCentre(W / 2, top + (H - top) / 3, F18B, T(S_BC_NO_RESULTS));
}

static int bcPerPage(int total, int top, int pitch, int maxCols, int *cols, int *rows) {
  *cols = TALL ? 1 : maxCols;
  *rows = imax(1, (H - 8 - top + 6) / pitch);
  if (total > *cols * *rows) *rows = imax(1, (H - 8 - top - BC_PAGER_H - 8 + 6) / pitch);
  return *cols * *rows;
}

static int bcAreaOrder[32];
static int bcAreaCount() {
  int n = 0;
  for (int i = 0; i < bc::AREA_COUNT; i++)
    if (bc::textMatches(bcFolded, bcAreaName(i))) bcAreaOrder[n++] = i;
  for (int i = 1; i < n; i++)  // A-Z, the Romanian way (a few dozen: insertion is plenty)
    for (int j = i; j > 0 && bc::nameCmp(bcAreaName(bcAreaOrder[j - 1]), bcAreaName(bcAreaOrder[j])) > 0; j--) {
      int t = bcAreaOrder[j];
      bcAreaOrder[j] = bcAreaOrder[j - 1], bcAreaOrder[j - 1] = t;
    }
  return n;
}

static void bcDrawAreas() {
  int top = bcListHeader(T(S_BC_AREAS), T(S_BC_SEARCH_AREA)), n = bcAreaCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int rowH = 54, pitch = 62, pad = 16;
  int per = bcPerPage(n, top, pitch, 2, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int colW = (W - 2 * pad - (cols - 1) * 16) / cols;
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int a = bcAreaOrder[bcPage * per + k], x = pad + (k / rows) * (colW + 16), y = top + (k % rows) * pitch;
    int nw = colW - 52 - 8;
    roundRect(x, y, nw, rowH, 12);
    roundRect(x + 1, y + 1, nw - 2, rowH - 2, 11);
    int f = a == bcFavArea ? F12B : F12;
    char cut[80];
    text(x + 16, y + rowH / 2 + 8, f, fitted(f, bcAreaName(a), nw - 28, cut, sizeof cut));
    bcTarget(x, y, nw, rowH, BCP_AREA + a);
    bcStarButton(x + colW - 52, y, 52, rowH, a == bcFavArea, BCP_AREA_STAR + a);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

static int bcLineOrder[128];
static bool bcLineMatches(int i) {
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
  int top = bcListHeader(T(S_BC_LINES), T(S_BC_SEARCH_LINE)), n = bcLineCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int pad = 16, boxW = 112;
  const int rowH = TALL ? 68 : 52, pitch = rowH + 8;
  int per = bcPerPage(n, top, pitch, 1, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int colW = W - 2 * pad;
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int i = bcLineOrder[bcPage * per + k], x = pad, y = top + k * pitch;
    const bc::Line &l = bc::DB.lines[i];
    bool fav = bc::favHas(bcFavLines, i);
    int nw = colW - 52 - 8;
    roundRect(x, y, nw, rowH, 12);
    roundRect(x + 1, y + 1, nw - 2, rowH - 2, 11);
    int tx = x + 8 + boxW + 12, right = x + nw - 10;
    const char *mode = bcModeName(l.mode);
    if (TALL) bcPill(x + 8, y + 24, boxW, 30, l.label), textCentre(x + 8 + boxW / 2, y + rowH - 10, F9, mode);
    else bcPill(x + 8, y + rowH / 2, boxW, 30, l.label), textRight(right, y + rowH / 2 + 6, F9, mode), right -= textW(F9, mode) + 14;
    int big = fav ? F12B : F12, small = fav ? F9B : F9;
    int f = big, lh = 24;
    static Lines lines;
    wrapped(f, l.name, right - tx, lines);
    if (lines.n * lh > rowH - 8) f = small, lh = 20, wrapped(f, l.name, right - tx, lines);
    int ly = y + (rowH - lines.n * lh) / 2 + (f == big ? 17 : 14);
    for (int j = 0; j < lines.n; j++) text(tx, ly, f, lines.l[j]), ly += lh;
    bcTarget(x, y, nw, rowH, BCP_LINE + i);
    bcStarButton(x + colW - 52, y, 52, rowH, fav, BCP_LINE_STAR + i);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

// ---------------------------------------------------------------- one line

static int bcEnds(int x, int y, int w, int from, int to) {
  const int f = F12B;
  const char *a = bc::DB.termini[from], *b = bc::DB.termini[to];
  if (textW(f, a) + 42 + textW(f, b) <= w) {
    int aw = textW(f, a);
    text(x, y + 22, f, a);
    bcArrow(x + aw + 8, y + 15, 26);
    text(x + aw + 42, y + 22, f, b);
    return 36;
  }
  char cut[80];
  text(x, y + 22, f, fitted(f, a, w, cut, sizeof cut));
  bcArrow(x, y + 45, 26);
  text(x + 34, y + 52, f, fitted(f, b, w - 34, cut, sizeof cut));
  return 66;
}

static void bcDrawLine() {
  const int pad = 16;
  int line = bcViewLine;
  const bc::Line &l = bc::DB.lines[line];
  bool fav = bc::favHas(bcFavLines, line);
  bcBackButton(pad, bodyY(), 56, 48);
  int pw = imax(60, textW(F18B, l.label) + 24);
  roundRect(pad + 68, bodyY(), pw, 48, 10);
  roundRect(pad + 69, bodyY() + 1, pw - 2, 46, 9);
  textCentre(pad + 68 + pw / 2, bodyY() + 35, F18B, l.label);
  text(pad + 68 + pw + 14, bodyY() + 32, F12, bcModeName(l.mode));
  bcStarButton(W - pad - 52, bodyY(), 52, 48, fav, BCP_STAR);
  static Lines nameLines;
  wrapped(F12B, l.name, W - 2 * pad, nameLines);
  int ny = bodyY() + 48 + 24;
  for (int i = 0; i < nameLines.n; i++) text(pad, ny, F12B, nameLines.l[i]), ny += 24;

  uint16_t one[1] = {(uint16_t)line};
  int64_t t = bcNowUtc();
  bc::departures(bc::DB, t, one, 1, 0, bc::WINDOW_MIN, bcDeps, bcCap, &bcWin);
  bc::departures(bc::DB, t, one, 1, 1, bc::WINDOW_MIN, bcDepsB, bcCapB, &bcWinB);
  int top = ny - 12, bottom = H - 8;
  bool side = !TALL;
  int colW = side ? (W - 2 * pad - 20) / 2 : W - 2 * pad;
  if (!bcClockKnown()) return bcPages = 1, bcWaiting(pad, top, W - 2 * pad, bottom - top);
  const int rowH = 42;
  int ends[2][2] = {{0, 0}, {0, 0}}, headH[2] = {0, 0};
  const bc::Window *ws[2] = {&bcWin, &bcWinB};
  const bc::Dep *ds[2] = {bcDeps, bcDepsB};
  for (int k = 0; k < 2; k++)
    if (bc::termini(bc::DB, line, k, ws[k]->dayType, &ends[k][0], &ends[k][1]))
      headH[k] = textW(F12B, bc::DB.termini[ends[k][0]]) + 42 + textW(F12B, bc::DB.termini[ends[k][1]]) <= colW ? 36 : 66;
  int heads = side ? imax(headH[0], headH[1]) : headH[0] + headH[1] + 12;
  int most = imax(ws[0]->n, ws[1]->n);
  int avail = bottom - top - heads;
  int cap = imax(1, (avail / (side ? 1 : 2)) / rowH);
  if (most > cap) {
    avail = bottom - BC_PAGER_H - 8 - top - heads;
    cap = imax(1, (avail / (side ? 1 : 2)) / rowH);
  }
  bcPages = imax(1, (most + cap - 1) / cap);
  bcPage = clampi(bcPage, 0, bcPages - 1);
  int y = top;
  for (int k = 0; k < 2; k++) {
    int x = side ? pad + k * (colW + 20) : pad, y0 = side ? top : y;
    if (headH[k]) bcEnds(x, y0, colW, ends[k][0], ends[k][1]);
    int ry = y0 + (side ? imax(headH[0], headH[1]) : headH[k]) + 4;
    int n = ws[k]->n, from = bcPage * cap;
    hline(x, ry - 2, colW);
    if (!n) bcEmpty(x, ry, colW, side ? bottom - ry : cap * rowH, *ws[k], false);
    for (int i = from; i < n && i < from + cap; i++) {
      char hm[8];
      bc::formatHm(ds[k][i].abs, hm);
      text(x + 8, ry + rowH / 2 + 8, fav ? F18B : F18, hm);
      hline(x, ry + rowH - 1, colW);
      ry += rowH;
    }
    if (!side) y = imax(ry, y0 + headH[k] + 4 + (n ? 0 : cap * rowH)) + 12;
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

// ---------------------------------------------------------------- the app

static void *cb_open(const sticky_api *api) {
  enter(api);
  const char *code = api->language();
  lang = 0;
  for (int i = 0; i < LANG_COUNT; i++)
    if (code && code[0] == LANG_CODES[i][0] && code[1] == LANG_CODES[i][1] && !code[2]) lang = i;
  bcDeps = (bc::Dep *)api->alloc(BC_CAP * sizeof(bc::Dep));
  bcDepsB = (bc::Dep *)api->alloc(BC_CAP_B * sizeof(bc::Dep));
  bcCap = bcDeps ? BC_CAP : 0, bcCapB = bcDepsB ? BC_CAP_B : 0;
  Prefs p;
  if (api->load("prefs", &p, sizeof p) == (int)sizeof p) {
    bcFavArea = p.area < bc::AREA_COUNT ? p.area : 255;
    for (int i = 0; i < bc::FAV_BYTES; i++) bcFavLines[i] = p.lines[i];
    bcDir = p.dir <= 2 ? p.dir : 0;
    bcFavOnly = p.favOnly != 0;
  }
  saved.area = bcFavArea;
  for (int i = 0; i < bc::FAV_BYTES; i++) saved.lines[i] = bcFavLines[i];
  saved.dir = bcDir, saved.favOnly = bcFavOnly;
  bcSetQuery("");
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
    case BC_AREA: bcDrawAreaScreen(bcViewArea, false); break;
    default:
      if (bcFavArea >= bc::AREA_COUNT) bcDrawNoFavourite(), bcPages = 1;
      else bcDrawAreaScreen(bcFavArea, true);
  }
}

// A button or row pressed: 1 to draw again.
static int bcPick(int id) {
  if (id == BCP_REFRESH) return 1;
  if (id == BCP_SEARCH) {
    bool lines = bcScreen == BC_LINES;
    A->text_input(T(lines ? S_BC_LINES : S_BC_AREAS), T(lines ? S_BC_SEARCH_LINE : S_BC_SEARCH_AREA), bcQuery, 40, STICKY_INPUT_PLAIN);
    return 1;
  }
  if (id == BCP_CLEAR) return bcSetQuery(""), 1;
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
    bcGo(bcScreen == BC_AREA ? BC_AREAS : bcScreen == BC_LINE ? BC_LINES : BC_HOME);
  } else if (id == BCP_STAR) {
    if (bcScreen == BC_AREA) bcFavArea = bcFavArea == bcViewArea ? 255 : bcViewArea;
    else if (bcScreen == BC_LINE) bc::favSet(bcFavLines, bcViewLine, !bc::favHas(bcFavLines, bcViewLine));
  } else if (id == BCP_PREV || id == BCP_NEXT) {
    bcPage = imax(0, bcPage + (id == BCP_NEXT ? 1 : -1));
  } else if (id >= BCP_LINE_STAR) {
    int i = id - BCP_LINE_STAR;
    bc::favSet(bcFavLines, i, !bc::favHas(bcFavLines, i));
  } else if (id >= BCP_LINE) {
    bcViewLine = id - BCP_LINE;
    bcGo(BC_LINE);
  } else if (id >= BCP_AREA_STAR) {
    int a = id - BCP_AREA_STAR;
    bcFavArea = bcFavArea == a ? 255 : a;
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

static const sticky_app clujbus_app = {STICKY_API_VERSION, sizeof(sticky_app), cb_open, cb_draw, cb_tap, cb_close, cb_event};
extern "C" {
STICKY_APP(clujbus_app)
}
