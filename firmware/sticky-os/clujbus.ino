// The ClujBus app: Cluj-Napoca's buses, trams and trolleybuses, from the
// timetables kept in flash (clujbus_data.*, made by firmware/tools/gen_clujbus.py)
// and worked out by clujbus_core.* (plain C++, tested on a computer:
// firmware/test/clujbus/run.sh). This tab draws it and takes the taps. No
// network: the time comes from SNTP, and Romania's time zone is the core's own
// (the board's TZ is not Bucharest). Nothing is fetched, so nothing is locked.
//
// Screens (BC_*), each in portrait and landscape:
//   home            the favourite neighbourhood's departures for the next 20
//                   minutes (both ends of every line tagged with it), or, with
//                   no favourite, a hint; the big buttons Lines, Neighborhoods
//   neighborhoods   a paged list, A-Z; a name opens
//                   its table, a star makes it THE favourite (only one)
//   neighborhood    the same table as home, with Back and the star in its header
//   lines           a paged list of every line (urban, then metropolitan, in number order); a star toggles (any number)
//   line            two tables, one per end ("A -> B"), each for 20 minutes
// The table's controls: All / Outbound / Return (Tur / Retur), and a star that
// keeps only the favourite lines. Pages: Back / Next pills and vertical swipes.
//
// Targets, as `clujbus pick <id>` takes them (`clujbus` lists the ones on screen):
//   1 refresh   2 All   3 Outbound   4 Return   5 favourite lines only
//   6 Lines     7 Neighborhoods   8 back (a chevron)   9 the header's star
//   10 page back   11 page next   12 the search field (opens the keyboard)   13 clear the search
//   100 + n     the neighborhood n (AREAS order) opens      200 + n   its star
//   300 + n     the line n (list order of the timetables) opens   500 + n   its star
// Kept in NVS (namespace "sticky"): bc_area (255 none), bc_lines (13 bytes, a bit
// a line), bc_dir (0 all, 1 tur, 2 retur), bc_favonly; written on the loop task,
// only when they changed, never in demo mode.

enum { BC_HOME, BC_AREAS, BC_AREA, BC_LINES, BC_LINE };
static const char *const BC_SCREENS[] = {"home", "neighborhoods", "neighborhood", "lines", "line"};
enum : int {
  BCP_REFRESH = 1, BCP_ALL, BCP_TUR, BCP_RETUR, BCP_FAVONLY, BCP_LINES, BCP_AREAS, BCP_BACK, BCP_STAR, BCP_PREV, BCP_NEXT, BCP_SEARCH, BCP_CLEAR,
  BCP_AREA = 100, BCP_AREA_STAR = 200, BCP_LINE = 300, BCP_LINE_STAR = 500
};

static const int BC_DEMO_EPOCH = 1796194200;  // Wednesday 2 December 2026, 08:50 in Bucharest
static const int BC_CAP = 1024, BC_CAP_B = 256;
static const int BC_PAGER_H = 46;

static uint8_t bcScreen;                       // BC_*
static uint8_t bcFavArea = 255;                // the favourite neighbourhood (AREAS index), 255: none
static uint8_t bcFavLines[bc::FAV_BYTES];      // favourite lines, a bit each
static uint8_t bcDir;                          // 0 all, 1 tur, 2 retur
static bool bcFavOnly;                         // only the favourite lines
static int bcViewArea, bcViewLine;             // the neighbourhood / line opened from a list
static int bcPage, bcPages = 1;                // the page on screen, and how many there are (as last drawn)
static int64_t bcClock;                        // `clujbus time`: the epoch to use, 0: the clock
static bool bcDemo;                            // demo mode: a fixed Wednesday 08:50, made-up favourites, nothing saved
static uint8_t bcSavedArea = 255, bcSavedLines[bc::FAV_BYTES], bcSavedDir, bcSavedFavOnly;  // what NVS holds
static uint8_t bcRealArea, bcRealLines[bc::FAV_BYTES], bcRealDir, bcRealFavOnly;            // the real ones, while demo mode is on
static bc::Dep *bcDeps, *bcDepsB;              // the departures drawn (PSRAM)
static int bcCap, bcCapB;
static bc::Window bcWin, bcWinB;
static String bcQuery, bcFolded;               // the lists' search, as typed and as matched (lower case, no accents)
static bool bcTyping;                          // the keyboard is up for the search
static Keyboard bcKb;                          // its text; Done applies it, Cancel drops it
static int bcRows;                             // rows on the page drawn last, for `clujbus`
struct BcHit { int16_t x, y, w, h, id; };
static std::vector<BcHit> bcHits;              // what can be tapped on the screen drawn last

// ---------------------------------------------------------------- state

static void clujBusBegin() {
  bcDeps = (bc::Dep *)heap_caps_malloc(BC_CAP * sizeof(bc::Dep), MALLOC_CAP_SPIRAM);
  bcDepsB = (bc::Dep *)heap_caps_malloc(BC_CAP_B * sizeof(bc::Dep), MALLOC_CAP_SPIRAM);
  bcCap = bcDeps ? BC_CAP : 0, bcCapB = bcDepsB ? BC_CAP_B : 0;
  uint8_t area = prefs.getUChar("bc_area", 255);
  bcFavArea = area < bc::AREA_COUNT ? area : 255;
  memset(bcFavLines, 0, sizeof bcFavLines);
  if (prefs.getBytesLength("bc_lines") == sizeof bcFavLines) prefs.getBytes("bc_lines", bcFavLines, sizeof bcFavLines);
  bcDir = min<uint8_t>(prefs.getUChar("bc_dir", 0), 2);
  bcFavOnly = prefs.getBool("bc_favonly", false);
  bcSavedArea = bcFavArea, memcpy(bcSavedLines, bcFavLines, sizeof bcFavLines), bcSavedDir = bcDir, bcSavedFavOnly = bcFavOnly;
}

// Writes what changed since the last write (on the loop task, like every flash write).
static void bcSave() {
  if (bcDemo) return;
  if (bcFavArea != bcSavedArea) prefs.putUChar("bc_area", bcFavArea), bcSavedArea = bcFavArea;
  if (memcmp(bcFavLines, bcSavedLines, sizeof bcFavLines)) prefs.putBytes("bc_lines", bcFavLines, sizeof bcFavLines), memcpy(bcSavedLines, bcFavLines, sizeof bcFavLines);
  if (bcDir != bcSavedDir) prefs.putUChar("bc_dir", bcDir), bcSavedDir = bcDir;
  if ((uint8_t)bcFavOnly != bcSavedFavOnly) prefs.putBool("bc_favonly", bcFavOnly), bcSavedFavOnly = bcFavOnly;
}

// Demo mode (screenshots): Wednesday 08:50, Andrei Muresanu and line 32 as favourites; the real ones come back after.
static void clujBusDemo(bool on) {
  if (on == bcDemo) return;
  if (on) {
    bcRealArea = bcFavArea, memcpy(bcRealLines, bcFavLines, sizeof bcFavLines), bcRealDir = bcDir, bcRealFavOnly = bcFavOnly;
    bcDemo = true;
    bcFavArea = 255;
    for (int i = 0; i < bc::AREA_COUNT; i++)
      if (!strcmp(bc::AREAS[i].slug, "andrei-muresanu")) bcFavArea = i;
    memset(bcFavLines, 0, sizeof bcFavLines);
    for (int i = 0; i < bc::DB.nLines; i++)
      if (!strcmp(bc::DB.lines[i].label, "32")) bc::favSet(bcFavLines, i, true);
    bcDir = 0, bcFavOnly = false;
  } else {
    bcDemo = false;
    bcFavArea = bcRealArea, memcpy(bcFavLines, bcRealLines, sizeof bcFavLines), bcDir = bcRealDir, bcFavOnly = bcRealFavOnly;
  }
  bcScreen = BC_HOME, bcPage = 0;
}

static int64_t bcNowUtc() { return bcClock ? bcClock : bcDemo ? BC_DEMO_EPOCH : (int64_t)time(nullptr); }
static bool bcClockKnown() { return bcClock || bcDemo || timeKnown(); }

static const char *bcAreaName(int a) {
  const bc::Area &x = bc::AREAS[a];
  return i18nLang() == L_RO && x.ro ? x.ro : x.en;
}

static int bcAreaBySlug(const char *slug) {
  for (int i = 0; i < bc::AREA_COUNT; i++)
    if (!strcmp(bc::AREAS[i].slug, slug)) return i;
  return -1;
}

// A line by its label ("32B"), case ignored; -1: none.
static int bcLineByLabel(const char *label) {
  for (int i = 0; i < bc::DB.nLines; i++)
    if (!strcasecmp(bc::DB.lines[i].label, label)) return i;
  return -1;
}

// The lines the table on screen shows: the urban lines of the neighbourhood, or only the favourite ones.
static int bcAreaLines(int area, uint16_t *out, int cap) {
  uint16_t all[110];
  int n = bc::linesOfArea(bc::DB, area, all, 110), m = 0;
  for (int i = 0; i < n && m < cap; i++)
    if (!bcFavOnly || bc::favHas(bcFavLines, all[i])) out[m++] = all[i];
  return m;
}

static uint8_t bcDirFilter() { return bcDir == 0 ? bc::DIR_ALL : (uint8_t)(bcDir - 1); }

static void bcSetQuery(String q) {
  q.trim();
  bcQuery = q;
  char f[160];
  bc::foldKey(q.c_str(), f, sizeof f);
  bcFolded = f;
  bcPage = 0;
}

static void bcGo(int screenNext) {
  if (screenNext == BC_HOME) bcSetQuery("");  // the search goes when the list does
  bcTyping = false;
  bcScreen = screenNext;
  bcPage = 0;
  Serial.printf("clujbus: screen %s\n", BC_SCREENS[bcScreen]);
}

// ---------------------------------------------------------------- little pictures

static void bcTarget(int x, int y, int w, int h, int id) { bcHits.push_back({(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, (int16_t)id}); }

// A star, filled or outlined, its tip up.
static void bcStar(int cx, int cy, int r, bool filled) {
  int px[10], py[10];
  for (int i = 0; i < 10; i++) {
    float a = -PI / 2 + i * PI / 5, rr = i % 2 ? r * 0.45f : r;
    px[i] = cx + cosf(a) * rr, py[i] = cy + sinf(a) * rr;
  }
  for (int i = 0; i < 10; i++) {
    if (filled) canvas->fillTriangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], INK);
    else thickLine(px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], 2);
  }
}

// An arrow from x to x + len (or leftwards: dir -1) on the line y: the glyph is not in the fonts.
static void bcArrow(int x, int y, int len, int dir = 1) {
  int tip = dir > 0 ? x + len : x - len, base = dir > 0 ? tip - 10 : tip + 10;
  canvas->fillRect(min(x, base), y - 1, abs(base - x) + 1, 3, INK);
  canvas->fillTriangle(tip, y, base, y - 6, base, y + 6, INK);
}

// Two arrows chasing round a circle: refresh.
static void bcRefreshIcon(int cx, int cy, int r) {
  for (int arc = 0; arc < 2; arc++) {
    float a0 = (arc ? 10 : -170) * PI / 180, a1 = (arc ? 160 : -20) * PI / 180;
    int lx = cx + cosf(a0) * r, ly = cy + sinf(a0) * r;
    for (float a = a0 + 0.2f; a < a1 + 0.01f; a += 0.2f) {
      int x = cx + cosf(a) * r, y = cy + sinf(a) * r;
      thickLine(lx, ly, x, y, 2);
      lx = x, ly = y;
    }
    float nx = cosf(a1), ny = sinf(a1);  // outward; the tangent is (-ny, nx)
    int tx = cx + nx * r + (-ny) * 8, ty = cy + ny * r + nx * 8;
    canvas->fillTriangle(tx, ty, cx + nx * (r + 6), cy + ny * (r + 6), cx + nx * (r - 6), cy + ny * (r - 6), INK);
  }
}

// The biggest of the fonts (listed biggest first) in which `s` fits `room`: names are never cut with "...".
static const GFXfont *bcFont(const GFXfont *const *fonts, int n, const char *s, int room) {
  int w[4];
  n = min(n, 4);
  for (int i = 0; i < n; i++) w[i] = textW(fonts[i], s);
  return fonts[bc::firstFitting(w, n, room)];
}

static void bcButton(int x, int y, int w, int h, const char *label, bool filled, int id, const GFXfont *f = &FreeSansBold12pt7b) {
  const GFXfont *sizes[3] = {f, &FreeSansBold12pt7b, &FreeSansBold9pt7b};
  pillButton(x, y, w, h, label, filled, bcFont(sizes, 3, label, w - 20));
  bcTarget(x, y, w, h, id);
}

// A square button with a star in it: filled when on.
static void bcStarButton(int x, int y, int w, int h, bool on, int id) {
  canvas->fillRoundRect(x, y, w, h, 10, on ? INK : PAPER);
  canvas->drawRoundRect(x, y, w, h, 10, INK);
  canvas->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 9, INK);
  if (on) {  // a paper star on the ink
    int px[10], py[10], r = min(w, h) * 36 / 100, cx = x + w / 2, cy = y + h / 2 + 1;
    for (int i = 0; i < 10; i++) {
      float a = -PI / 2 + i * PI / 5, rr = i % 2 ? r * 0.45f : r;
      px[i] = cx + cosf(a) * rr, py[i] = cy + sinf(a) * rr;
    }
    for (int i = 0; i < 10; i++) canvas->fillTriangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], PAPER);
  } else {
    bcStar(x + w / 2, y + h / 2 + 1, min(w, h) * 36 / 100, false);
  }
  bcTarget(x, y, w, h, id);
}

// A pill with an arrow pointing left: back to the screen before.
static void bcBackButton(int x, int y, int w, int h) {
  canvas->drawRoundRect(x, y, w, h, 20, INK);
  canvas->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 19, INK);
  bcArrow(x + w / 2 + 14, y + h / 2, 28, -1);
  bcTarget(x, y, w, h, BCP_BACK);
}

// A line's number in a rounded box, 2 px lines; w wide, centred on cy.
static void bcPill(int x, int cy, int w, int h, const char *label, const GFXfont *f = &FreeSansBold12pt7b) {
  canvas->drawRoundRect(x, cy - h / 2, w, h, 8, INK);
  canvas->drawRoundRect(x + 1, cy - h / 2 + 1, w - 2, h - 2, 7, INK);
  textCentre(x + w / 2, cy + 8, f, fitted(f, label, w - 8).c_str());
}

// Back, n / N and Next, along y, between x and x + w.
static void bcPager(int x, int y, int w) {
  const int bw = 110, bh = 44;
  char line[16];
  snprintf(line, sizeof line, "%d/%d", bcPage + 1, bcPages);
  textCentre(x + w / 2, y + bh / 2 + 8, &FreeSans12pt7b, line);
  if (bcPage > 0) bcButton(x, y, bw, bh, T(S_BACK), false, BCP_PREV);
  if (bcPage < bcPages - 1) bcButton(x + w - bw, y, bw, bh, T(S_BC_NEXT_PAGE), false, BCP_NEXT);
}

// ---------------------------------------------------------------- the table

// The line's box is as wide as the widest label of the table (bold 12pt, 100 at most is not enough for "39 CREIC").
static int bcPillWidth(const bc::Dep *d, int n) {
  int w = 48;
  for (int i = 0; i < n; i++) w = max(w, textW(&FreeSansBold12pt7b, bc::DB.lines[d[i].line].label) + 20);
  return w;
}

// The names are 9pt (bold for a favourite line): small, but a pair then fits one row for most of them, and the
// longest name is under 230 px, which fits even the landscape column. A name wider than its room wraps, never "...".
static const GFXfont *bcRowFont(const bc::Dep &d) { return bc::favHas(bcFavLines, d.line) ? &FreeSansBold9pt7b : &FreeSans9pt7b; }

static const int BC_ROW1 = 44, BC_LINE_H = 20, BC_INDENT = bc::ARROW_W + 8;
static const int BC_TIME_W = 62;

// How many lines a name takes in `room` pixels.
static int bcNameLines(const GFXfont *f, const char *name, int room) {
  if (textW(f, name) <= room) return 1;
  return max(1, (int)wrapped(f, name, room).size());
}

// A row's height: one row when the pair fits, else the names on their own lines (from; arrow and to).
static int bcRowHeight(const bc::Dep &d, int room) {
  const GFXfont *f = bcRowFont(d);
  const char *from = bc::DB.termini[d.from], *to = bc::DB.termini[d.to];
  if (bc::fitsOneRow(textW(f, from), textW(f, to), room)) return BC_ROW1;
  return max(64, (bcNameLines(f, from, room) + bcNameLines(f, to, room - BC_INDENT)) * BC_LINE_H + 24);
}

// One departure: the time, the line's box, "from -> to"; bold when the line is a favourite.
static void bcRow(int x, int y, int w, const bc::Dep &d, int pw, int h) {
  const GFXfont *f = bcRowFont(d);
  const GFXfont *tf = bc::favHas(bcFavLines, d.line) ? &FreeSansBold12pt7b : &FreeSans12pt7b;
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
    auto a = wrapped(f, from, room), b = wrapped(f, to, room - BC_INDENT);
    int lines = (int)(a.size() + b.size()), ly = y + (h - lines * BC_LINE_H) / 2 + 14;
    for (auto &l : a) text(tx, ly, f, l.c_str()), ly += BC_LINE_H;
    bcArrow(tx, ly - 6, bc::ARROW_W);
    for (size_t i = 0; i < b.size(); i++) text(tx + BC_INDENT, ly, f, b[i].c_str()), ly += BC_LINE_H;
  }
  canvas->drawFastHLine(x, y + h - 1, w, INK);
}

// "Next: 06:00 (tomorrow) . line 32" for a window that came back empty.
static String bcNextText(const bc::Window &w) {
  char hm[8];
  bc::formatHm(w.next.abs, hm);
  const char *label = bc::DB.lines[w.next.line].label;
  int off = w.next.abs >= 0 ? w.next.abs / 1440 : -1;
  if (off <= 0) return TF(S_BC_NEXT_TODAY, hm, label);
  if (off == 1) return TF(S_BC_NEXT_TOMORROW, hm, label);
  struct tm tm = {};
  tm.tm_wday = (bc::bucharest(bcNowUtc()).weekday + off) % 7;
  char day[24];
  tStrftime(day, sizeof day, "%a", &tm);
  return TF(S_BC_NEXT_DAY, hm, day, label);
}

// "No departures in 20 min" and, under it, the next one; centred in the box. `big`: bold 18pt, else 12pt.
static void bcEmpty(int x, int y, int w, int h, const bc::Window &win, bool big) {
  const GFXfont *f = big ? &FreeSansBold18pt7b : &FreeSans12pt7b;
  auto lines = wrapped(f, T(S_BC_NONE), w - 16);
  int lh = big ? 34 : 24, total = (int)lines.size() * lh;
  String next = win.hasNext ? bcNextText(win) : String();
  auto nl = wrapped(&FreeSans12pt7b, next, w - 16);
  if (win.hasNext) total += 12 + (int)nl.size() * 24;
  int cy = y + max(0, (h - total) / 2) + (big ? 26 : 16);
  for (auto &l : lines) textCentre(x + w / 2, cy, f, l.c_str()), cy += lh;
  if (win.hasNext) {
    cy += 4;
    for (auto &l : nl) textCentre(x + w / 2, cy, &FreeSans12pt7b, l.c_str()), cy += 24;
  }
}

// The clock isn't set yet: a card.
static void bcWaiting(int x, int y, int w, int h) {
  int cw = min(w - 16, 360), ch = 96, cx = x + (w - cw) / 2, cy = y + max(0, (h - ch) / 2);
  for (int k = 0; k < 3; k++) canvas->drawRoundRect(cx + k, cy + k, cw - 2 * k, ch - 2 * k, 14 - k, INK);
  textCentre(x + w / 2, cy + ch / 2 + 11, &FreeSansBold18pt7b, fitted(&FreeSansBold18pt7b, T(S_BC_WAIT_TIME), cw - 24).c_str());
}

// The departures table in the box: rows (as many pages as it takes), or why there are none. Sets bcPages.
static void bcDrawTable(int x, int y, int w, int h, const bc::Dep *d, int n, const bc::Window &win) {
  bcRows = 0;
  if (!bcClockKnown()) return bcPages = 1, bcWaiting(x, y, w, h);
  if (!n) return bcPages = 1, bcEmpty(x, y, w, h, win, true);
  const int pw = bcPillWidth(d, n), room = w - BC_TIME_W - 8 - pw - 12;
  std::vector<int> heights(n), starts(n + 1);
  for (int i = 0; i < n; i++) heights[i] = bcRowHeight(d[i], room);
  int pages = bc::paginate(heights.data(), n, h, starts.data());
  if (pages > 1) pages = bc::paginate(heights.data(), n, h - BC_PAGER_H - 6, starts.data());  // the pager takes room
  bcPages = pages;
  bcPage = constrain(bcPage, 0, bcPages - 1);
  int end = bcPage + 1 < bcPages ? starts[bcPage + 1] : n, ry = y;
  for (int i = starts[bcPage]; i < end; i++) {
    bcRow(x, ry, w, d[i], pw, heights[i]);
    ry += heights[i];
    bcRows++;
  }
  if (bcPages > 1) bcPager(x, y + h - BC_PAGER_H, w);
}

// ---------------------------------------------------------------- the controls

// All / Outbound / Return as one box, the chosen one inverted, and the favourite lines' star beside it.
static void bcControls(int x, int y, int w) {
  const int h = 46, sw = 56;
  int cw = (w - sw - 10) / 3, segW = cw * 3;
  const char *labels[3] = {T(S_BC_ALL), T(S_BC_TUR), T(S_BC_RETUR)};
  const GFXfont *sizes[4] = {&FreeSansBold12pt7b, &FreeSans12pt7b, &FreeSansBold9pt7b, &FreeSans9pt7b};
  int fit[4] = {0, 0, 0, 0};  // the biggest size in which every label fits with room round it
  for (int k = 0; k < 4; k++)
    for (auto l : labels) fit[k] = max(fit[k], textW(sizes[k], l));
  const GFXfont *f = sizes[bc::firstFitting(fit, 4, cw - 20)];
  canvas->drawRoundRect(x, y, segW, h, 12, INK);
  canvas->drawRoundRect(x + 1, y + 1, segW - 2, h - 2, 11, INK);
  for (int i = 0; i < 3; i++) {
    int cx = x + i * cw;
    if (i == bcDir) canvas->fillRoundRect(cx, y, cw, h, 12, INK);
    else if (i) canvas->drawFastVLine(cx, y + 2, h - 4, INK);
    canvas->setTextColor(i == bcDir ? PAPER : INK);
    textCentre(cx + cw / 2, y + h / 2 + 8, f, labels[i]);
    canvas->setTextColor(INK);
    bcTarget(cx, y, cw, h, BCP_ALL + i);
  }
  bcStarButton(x + w - sw, y, sw, h, bcFavOnly, BCP_FAVONLY);
}

// "08:50 . Schedule . next 20 minutes", wrapped to `w`.
static int bcStatus(int x, int y, int w) {
  char hm[8] = "";
  if (bcClockKnown()) {
    bc::Local l = bc::bucharest(bcNowUtc());
    bc::formatHm(l.hour * 60 + l.minute, hm);
  } else {
    strlcpy(hm, "--:--", sizeof hm);
  }
  String status = TF(S_BC_STATUS, hm);
  const GFXfont *sizes[2] = {&FreeSans12pt7b, &FreeSans9pt7b};
  const GFXfont *sf = bcFont(sizes, 2, status.c_str(), w);  // one line: the smaller type when the bigger doesn't fit
  auto lines = wrapped(sf, status, w);
  int ly = y + 18;
  for (size_t i = 0; i < lines.size() && i < 2; i++, ly += 24) text(x, ly, sf, lines[i].c_str());
  return max(28, (int)min<size_t>(lines.size(), 2) * 24 + 4);
}

// The neighbourhood table's departures for the next 20 minutes, worked out for the screen.
static void bcComputeArea(int area) {
  uint16_t ls[110];
  int n = bcAreaLines(area, ls, 110);
  bc::departures(bc::DB, bcNowUtc(), ls, n, bcDirFilter(), bc::WINDOW_MIN, bcDeps, bcCap, &bcWin);
}

// The refresh button on the title line: the sync arrows, in a 52 x 48 touch box.
static void bcRefreshButton(int x, int y) {
  bcRefreshIcon(x + 26, y + 24, 13);
  bcTarget(x, y, 52, 48, BCP_REFRESH);
}

// A neighbourhood's name in bold, 18pt when it fits `room`, else 12pt, else 12pt on two lines (never "..."); returns its width.
static int bcTitle(int x, int y, int room, const char *name) {
  const GFXfont *sizes[2] = {&FreeSansBold18pt7b, &FreeSansBold12pt7b};
  const GFXfont *f = bcFont(sizes, 2, name, room);
  if (textW(f, name) <= room) return text(x, y + 35, f, name), textW(f, name);
  auto lines = wrapped(&FreeSansBold12pt7b, name, room);
  int w = 0, ly = y + (lines.size() > 1 ? 20 : 31);
  for (size_t i = 0; i < lines.size() && i < 2; i++, ly += 24) text(x, ly, &FreeSansBold12pt7b, lines[i].c_str()), w = max(w, textW(&FreeSansBold12pt7b, lines[i].c_str()));
  return w;
}

// A neighbourhood's table (home, or one opened from the list), in either orientation.
static void bcDrawAreaScreen(int area, bool home) {
  bcComputeArea(area);
  const int pad = 16;
  const char *name = bcAreaName(area);
  bool tall = TALL;
  int lw = tall ? W - 2 * pad : 352;  // the controls' column
  int y = BODY_Y + 8, tx = pad;
  if (!home) bcBackButton(pad, y, 56, 48), tx = pad + 56 + 12;
  int rightEdge = pad + lw;
  bcRefreshButton(rightEdge - 52, y);  // on the title line, at its right end, away from the star under it
  if (home) {  // the title, and a star: it is the favourite
    int w = bcTitle(tx, y, rightEdge - tx - 52 - 44, name);
    bcStar(tx + w + 24, y + 24, 14, true);
  } else {  // the title, and the star that makes it the favourite
    bcTitle(tx, y, rightEdge - tx - 52 - 8 - 52 - 8, name);
    bcStarButton(rightEdge - 52 - 8 - 52, y, 52, 48, bcFavArea == area, BCP_STAR);
  }
  y += 48 + 4;
  y += bcStatus(pad, y, lw);
  y += 6;
  bcControls(pad, y, lw);
  y += 46 + 10;
  int bottomButtons = home ? 66 + 12 : 0;
  if (tall) {
    int tb = H - 8 - bottomButtons;
    bcDrawTable(pad, y, W - 2 * pad, tb - y, bcDeps, bcWin.n, bcWin);
    if (home) {
      int bw = (W - 2 * pad - 12) / 2, by = H - 12 - 66;
      bcButton(pad, by, bw, 66, T(S_BC_LINES), false, BCP_LINES, &FreeSansBold18pt7b);
      bcButton(pad + bw + 12, by, bw, 66, T(S_BC_AREAS), false, BCP_AREAS, &FreeSansBold18pt7b);
    }
  } else {
    int rx = pad + lw + 16;
    bcDrawTable(rx, BODY_Y + 8, W - rx - pad, H - 8 - (BODY_Y + 8), bcDeps, bcWin.n, bcWin);
    canvas->drawFastVLine(pad + lw + 7, BODY_Y + 8, H - 16 - BODY_Y, INK);
    if (home) {
      int by = H - 12 - 62;
      bcButton(pad, by, lw, 62, T(S_BC_AREAS), false, BCP_AREAS, &FreeSansBold18pt7b);
      bcButton(pad, by - 10 - 62, lw, 62, T(S_BC_LINES), false, BCP_LINES, &FreeSansBold18pt7b);
    }
  }
}

// Home with no favourite: a star and a hint, and the two big buttons.
static void bcDrawNoFavourite() {
  const int pad = 16;
  text(pad, BODY_Y + 8 + 35, &FreeSansBold18pt7b, T(S_APP_CLUJBUS));
  int top = BODY_Y + 64, bh = 66, by = H - 12 - bh, mid = (top + by) / 2;
  bcStar(W / 2, mid - 40, TALL ? 54 : 44, false);
  auto lines = wrapped(&FreeSans18pt7b, T(S_BC_STAR_HINT), W - 2 * pad - 40);
  int ly = mid + 40;
  for (size_t i = 0; i < lines.size() && i < 3; i++, ly += 32) textCentre(W / 2, ly, &FreeSans18pt7b, lines[i].c_str());
  int bw = (W - 2 * pad - 12) / 2;
  bcButton(pad, by, bw, bh, T(S_BC_LINES), false, BCP_LINES, &FreeSansBold18pt7b);
  bcButton(pad + bw + 12, by, bw, bh, T(S_BC_AREAS), false, BCP_AREAS, &FreeSansBold18pt7b);
}

// ---------------------------------------------------------------- the lists

static const char *bcModeName(int mode) {
  static const StrId IDS[] = {S_BC_MODE_BUS, S_BC_MODE_MINIBUS, S_BC_MODE_TRAM, S_BC_MODE_TROLLEYBUS};
  return T(IDS[constrain(mode, 0, 3)]);
}

// The header of a list: back, the title, and the search field (a magnifier, the query or what to search for, a clear
// cross when there is a query); returns the y under it.
static int bcListHeader(const char *title, const char *placeholder) {
  const int pad = 16;
  bcBackButton(pad, BODY_Y + 8, 56, 48);
  text(pad + 56 + 14, BODY_Y + 8 + 35, &FreeSansBold18pt7b, fitted(&FreeSansBold18pt7b, title, W - 100 - 32).c_str());
  int y = BODY_Y + 8 + 48 + 8, w = W - 2 * pad, h = 48;
  canvas->drawRoundRect(pad, y, w, h, 12, INK);
  canvas->drawRoundRect(pad + 1, y + 1, w - 2, h - 2, 11, INK);
  int mx = pad + 24, my = y + 21;  // the magnifier
  canvas->drawCircle(mx, my, 8, INK), canvas->drawCircle(mx, my, 7, INK);
  thickLine(mx + 6, my + 6, mx + 13, my + 13, 3);
  bcTarget(pad, y, bcQuery.length() ? w - 52 : w, h, BCP_SEARCH);
  int tx = pad + 50, room = w - 50 - (bcQuery.length() ? 56 : 14);
  if (bcQuery.length()) {
    String q = bcQuery;  // too long for the field: its end, which is where you are typing
    while (q.length() > 1 && textW(&FreeSansBold12pt7b, q.c_str()) > room) q.remove(0, 1);
    while (q.length() && ((uint8_t)q[0] & 0xC0) == 0x80) q.remove(0, 1);
    text(tx, y + h / 2 + 8, &FreeSansBold12pt7b, q.c_str());
    int cx = pad + w - 28, cy = y + h / 2;  // clear: a cross
    thickLine(cx - 8, cy - 8, cx + 8, cy + 8, 3), thickLine(cx - 8, cy + 8, cx + 8, cy - 8, 3);
    bcTarget(pad + w - 52, y, 52, h, BCP_CLEAR);
  } else {
    text(tx, y + h / 2 + 8, &FreeSans12pt7b, placeholder);
  }
  return y + h + 10;
}

// "No results" where the list would be.
static void bcNoResults(int top) {
  bcPages = 1;
  textCentre(W / 2, top + (H - top) / 3, &FreeSansBold18pt7b, T(S_BC_NO_RESULTS));
}

// How many rows a page holds: columns (two in landscape) of rows from `top`, with the pager's room when it takes several pages.
static int bcPerPage(int total, int top, int pitch, int maxCols, int *cols, int *rows) {
  *cols = TALL ? 1 : maxCols;
  *rows = max(1, (H - 8 - top + 6) / pitch);
  if (total > *cols * *rows) *rows = max(1, (H - 8 - top - BC_PAGER_H - 8 + 6) / pitch);
  return *cols * *rows;
}

static int bcAreaOrder[32];
static int bcAreaCount() {
  int n = 0;
  for (int i = 0; i < bc::AREA_COUNT; i++)
    if (bc::textMatches(bcFolded.c_str(), bcAreaName(i))) bcAreaOrder[n++] = i;
  std::sort(bcAreaOrder, bcAreaOrder + n, [](int a, int b) { return bc::nameCmp(bcAreaName(a), bcAreaName(b)) < 0; });  // A-Z; a favourite keeps its place
  return n;
}

static void bcDrawAreas() {
  int top = bcListHeader(T(S_BC_AREAS), T(S_BC_SEARCH_AREA)), n = bcAreaCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int rowH = 54, pitch = 62, pad = 16;
  int per = bcPerPage(n, top, pitch, 2, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = constrain(bcPage, 0, bcPages - 1);
  int colW = (W - 2 * pad - (cols - 1) * 16) / cols;
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int a = bcAreaOrder[bcPage * per + k], x = pad + (k / rows) * (colW + 16), y = top + (k % rows) * pitch;
    int nw = colW - 52 - 8;
    canvas->drawRoundRect(x, y, nw, rowH, 12, INK);
    canvas->drawRoundRect(x + 1, y + 1, nw - 2, rowH - 2, 11, INK);
    text(x + 16, y + rowH / 2 + 8, a == bcFavArea ? &FreeSansBold12pt7b : &FreeSans12pt7b,
         fitted(a == bcFavArea ? &FreeSansBold12pt7b : &FreeSans12pt7b, bcAreaName(a), nw - 28).c_str());
    bcTarget(x, y, nw, rowH, BCP_AREA + a);
    bcStarButton(x + colW - 52, y, 52, rowH, a == bcFavArea, BCP_AREA_STAR + a);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

static int bcLineOrder[128];
// The query is in the line's number, its route name or its kind (in the language shown).
static bool bcLineMatches(int i) {
  const bc::Line &l = bc::DB.lines[i];
  const char *q = bcFolded.c_str();
  return bc::textMatches(q, l.label) || bc::textMatches(q, l.name) || bc::textMatches(q, bcModeName(l.mode));
}
static int bcLineCount() {
  int n = 0;
  for (int i = 0; i < bc::DB.nLines && n < 128; i++)  // the timetables' order (number, urban first); a favourite keeps its place
    if (bcLineMatches(i)) bcLineOrder[n++] = i;
  return n;
}

// The list of lines: the number in a box, the route's whole name (wrapped: two lines upright, one sideways, a smaller
// type when it takes more), the kind of line under the box (upright) or at the right (sideways), and the star.
static void bcDrawLines() {
  int top = bcListHeader(T(S_BC_LINES), T(S_BC_SEARCH_LINE)), n = bcLineCount(), cols, rows;
  if (!n) return bcNoResults(top);
  const int pad = 16, boxW = 112;
  const int rowH = TALL ? 68 : 52, pitch = rowH + 8;
  int per = bcPerPage(n, top, pitch, 1, &cols, &rows);
  bcPages = (n + per - 1) / per;
  bcPage = constrain(bcPage, 0, bcPages - 1);
  int colW = W - 2 * pad;
  for (int k = 0; k < per && bcPage * per + k < n; k++) {
    int i = bcLineOrder[bcPage * per + k], x = pad, y = top + k * pitch;
    const bc::Line &l = bc::DB.lines[i];
    bool fav = bc::favHas(bcFavLines, i);
    int nw = colW - 52 - 8;
    canvas->drawRoundRect(x, y, nw, rowH, 12, INK);
    canvas->drawRoundRect(x + 1, y + 1, nw - 2, rowH - 2, 11, INK);
    int tx = x + 8 + boxW + 12, right = x + nw - 10;
    const char *mode = bcModeName(l.mode);
    if (TALL) bcPill(x + 8, y + 24, boxW, 30, l.label), textCentre(x + 8 + boxW / 2, y + rowH - 10, &FreeSans9pt7b, mode);
    else bcPill(x + 8, y + rowH / 2, boxW, 30, l.label), textRight(right, y + rowH / 2 + 6, &FreeSans9pt7b, mode), right -= textW(&FreeSans9pt7b, mode) + 14;
    const GFXfont *big = fav ? &FreeSansBold12pt7b : &FreeSans12pt7b, *small = fav ? &FreeSansBold9pt7b : &FreeSans9pt7b;
    const GFXfont *f = big;
    int lh = 24;
    auto lines = wrapped(f, l.name, right - tx);
    if ((int)lines.size() * lh > rowH - 8) f = small, lh = 20, lines = wrapped(f, l.name, right - tx);
    int ly = y + (rowH - (int)lines.size() * lh) / 2 + (f == big ? 17 : 14);
    for (auto &line : lines) text(tx, ly, f, line.c_str()), ly += lh;
    bcTarget(x, y, nw, rowH, BCP_LINE + i);
    bcStarButton(x + colW - 52, y, 52, rowH, fav, BCP_LINE_STAR + i);
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

// ---------------------------------------------------------------- one line

// "A -> B" in bold, on one row when it fits, else on two; returns its height.
static int bcEnds(int x, int y, int w, int from, int to) {
  const GFXfont *f = &FreeSansBold12pt7b;
  const char *a = bc::DB.termini[from], *b = bc::DB.termini[to];
  if (textW(f, a) + 42 + textW(f, b) <= w) {
    int aw = textW(f, a);
    text(x, y + 22, f, a);
    bcArrow(x + aw + 8, y + 15, 26);
    text(x + aw + 42, y + 22, f, b);
    return 36;
  }
  text(x, y + 22, f, fitted(f, a, w).c_str());
  bcArrow(x, y + 45, 26);
  text(x + 34, y + 52, f, fitted(f, b, w - 34).c_str());
  return 66;
}

static void bcDrawLine() {
  const int pad = 16;
  int line = bcViewLine;
  const bc::Line &l = bc::DB.lines[line];
  bool fav = bc::favHas(bcFavLines, line);
  bcBackButton(pad, BODY_Y + 8, 56, 48);
  int pw = max(60, textW(&FreeSansBold18pt7b, l.label) + 24);
  canvas->drawRoundRect(pad + 68, BODY_Y + 8, pw, 48, 10, INK);
  canvas->drawRoundRect(pad + 69, BODY_Y + 9, pw - 2, 46, 9, INK);
  textCentre(pad + 68 + pw / 2, BODY_Y + 8 + 35, &FreeSansBold18pt7b, l.label);
  text(pad + 68 + pw + 14, BODY_Y + 8 + 32, &FreeSans12pt7b, bcModeName(l.mode));
  bcStarButton(W - pad - 52, BODY_Y + 8, 52, 48, fav, BCP_STAR);
  // The route's whole name under the header, wrapped.
  auto nameLines = wrapped(&FreeSansBold12pt7b, l.name, W - 2 * pad);
  int ny = BODY_Y + 8 + 48 + 24;
  for (auto &nl : nameLines) text(pad, ny, &FreeSansBold12pt7b, nl.c_str()), ny += 24;

  uint16_t one[1] = {(uint16_t)line};
  int64_t t = bcNowUtc();
  bc::departures(bc::DB, t, one, 1, 0, bc::WINDOW_MIN, bcDeps, bcCap, &bcWin);
  bc::departures(bc::DB, t, one, 1, 1, bc::WINDOW_MIN, bcDepsB, bcCapB, &bcWinB);
  bcRows = 0;
  int top = ny - 12, bottom = H - 8;
  bool side = !TALL;  // landscape: the two tables side by side
  int colW = side ? (W - 2 * pad - 20) / 2 : W - 2 * pad;
  if (!bcClockKnown()) return bcPages = 1, bcWaiting(pad, top, W - 2 * pad, bottom - top);
  const int rowH = 42;
  int ends[2][2] = {{0, 0}, {0, 0}}, headH[2] = {0, 0};
  const bc::Window *ws[2] = {&bcWin, &bcWinB};
  const bc::Dep *ds[2] = {bcDeps, bcDepsB};
  for (int k = 0; k < 2; k++)
    if (bc::termini(bc::DB, line, k, ws[k]->dayType, &ends[k][0], &ends[k][1])) {
      const GFXfont *f = &FreeSansBold12pt7b;
      headH[k] = textW(f, bc::DB.termini[ends[k][0]]) + 42 + textW(f, bc::DB.termini[ends[k][1]]) <= colW ? 36 : 66;
    }
  int heads = side ? max(headH[0], headH[1]) : headH[0] + headH[1] + 12;
  int most = max(ws[0]->n, ws[1]->n);
  int avail = bottom - top - heads;
  int cap = max(1, (avail / (side ? 1 : 2)) / rowH);
  if (most > cap) {  // pages: the pager's room, and the rows that still fit
    avail = bottom - BC_PAGER_H - 8 - top - heads;
    cap = max(1, (avail / (side ? 1 : 2)) / rowH);
  }
  bcPages = max(1, (most + cap - 1) / cap);
  bcPage = constrain(bcPage, 0, bcPages - 1);
  int y = top;
  for (int k = 0; k < 2; k++) {
    int x = side ? pad + k * (colW + 20) : pad, y0 = side ? top : y;
    if (headH[k]) bcEnds(x, y0, colW, ends[k][0], ends[k][1]);
    int ry = y0 + (side ? max(headH[0], headH[1]) : headH[k]) + 4;
    int n = ws[k]->n, from = bcPage * cap;
    canvas->drawFastHLine(x, ry - 2, colW, INK);
    if (!n) {
      bcEmpty(x, ry, colW, side ? bottom - ry : cap * rowH, *ws[k], false);
    }
    for (int i = from; i < n && i < from + cap; i++) {
      char hm[8];
      bc::formatHm(ds[k][i].abs, hm);
      text(x + 8, ry + rowH / 2 + 8, fav ? &FreeSansBold18pt7b : &FreeSans18pt7b, hm);
      canvas->drawFastHLine(x, ry + rowH - 1, colW, INK);
      ry += rowH;
      bcRows++;
    }
    if (!side) y = max(ry, y0 + headH[k] + 4 + (n ? 0 : cap * rowH)) + 12;
  }
  if (bcPages > 1) bcPager(pad, H - 8 - BC_PAGER_H, W - 2 * pad);
}

// ---------------------------------------------------------------- screen and input

static void drawClujBus() {
  bcHits.clear();
  bcRows = 0;
  if (bcTyping) return keyboardDraw(bcKb, BODY_Y + 4);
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

static void clujBusOpen() {
  bcSetQuery("");
  bcTyping = false;
  bcScreen = BC_HOME, bcPage = 0;
  Serial.printf("clujbus: screen %s\n", BC_SCREENS[bcScreen]);
}

// A button or row pressed, by its id (a tap, or `clujbus pick`). One redraw per action, none when nothing changed.
static void bcPick(int id) {
  bool known = false;
  for (const BcHit &h : bcHits) known = known || h.id == id;
  if (!known) return (void)Serial.printf("clujbus: pick %d is not on screen\n", id);
  if (id == BCP_REFRESH) return render(false);
  if (id == BCP_SEARCH) {  // the keyboard, with the query so far; Done applies what's typed
    keyboardBegin(bcKb, bcQuery, bcScreen == BC_LINES ? T(S_BC_LINES) : T(S_BC_AREAS), bcScreen == BC_LINES ? T(S_BC_SEARCH_LINE) : T(S_BC_SEARCH_AREA), 40);
    bcKb.plain = true, bcKb.shift = 0;
    bcTyping = true;
    Serial.println("clujbus: search keyboard");
    return render(false);
  }
  if (id == BCP_CLEAR) {
    bcSetQuery("");
    Serial.println("clujbus: search cleared");
    return render(false);
  }
  if (id >= BCP_ALL && id <= BCP_RETUR) {
    if (bcDir == id - BCP_ALL) return;
    bcDir = id - BCP_ALL, bcPage = 0;
    Serial.printf("clujbus: direction %s\n", bcDir == 0 ? "all" : bcDir == 1 ? "tur" : "retur");
  } else if (id == BCP_FAVONLY) {
    bcFavOnly = !bcFavOnly, bcPage = 0;
    Serial.printf("clujbus: favourite lines only %s\n", bcFavOnly ? "on" : "off");
  } else if (id == BCP_LINES) {
    bcGo(BC_LINES);
  } else if (id == BCP_AREAS) {
    bcGo(BC_AREAS);
  } else if (id == BCP_BACK) {
    bcGo(bcScreen == BC_AREA ? BC_AREAS : bcScreen == BC_LINE ? BC_LINES : BC_HOME);
  } else if (id == BCP_STAR) {
    if (bcScreen == BC_AREA) {
      bcFavArea = bcFavArea == bcViewArea ? 255 : bcViewArea;
      Serial.printf("clujbus: favourite neighborhood %s\n", bcFavArea < bc::AREA_COUNT ? bc::AREAS[bcFavArea].slug : "none");
    } else if (bcScreen == BC_LINE) {
      bc::favSet(bcFavLines, bcViewLine, !bc::favHas(bcFavLines, bcViewLine));
      Serial.printf("clujbus: line %s favourite %s\n", bc::DB.lines[bcViewLine].label, bc::favHas(bcFavLines, bcViewLine) ? "on" : "off");
    }
  } else if (id == BCP_PREV || id == BCP_NEXT) {
    bcPage = max(0, bcPage + (id == BCP_NEXT ? 1 : -1));
    Serial.printf("clujbus: page %d of %d\n", min(bcPage + 1, bcPages), bcPages);
  } else if (id >= BCP_LINE_STAR) {
    int i = id - BCP_LINE_STAR;
    bc::favSet(bcFavLines, i, !bc::favHas(bcFavLines, i));
    Serial.printf("clujbus: line %s favourite %s\n", bc::DB.lines[i].label, bc::favHas(bcFavLines, i) ? "on" : "off");
  } else if (id >= BCP_LINE) {
    bcViewLine = id - BCP_LINE;
    bcGo(BC_LINE);
    Serial.printf("clujbus: line %s\n", bc::DB.lines[bcViewLine].label);
  } else if (id >= BCP_AREA_STAR) {
    int a = id - BCP_AREA_STAR;
    bcFavArea = bcFavArea == a ? 255 : a;  // one favourite: this one replaces the last
    Serial.printf("clujbus: favourite neighborhood %s\n", bcFavArea < bc::AREA_COUNT ? bc::AREAS[bcFavArea].slug : "none");
  } else if (id >= BCP_AREA) {
    bcViewArea = id - BCP_AREA;
    bcGo(BC_AREA);
    Serial.printf("clujbus: neighborhood %s\n", bc::AREAS[bcViewArea].slug);
  }
  bcSave();
  render(false);
}

// What the keyboard answered: a key (redraw once the typing pauses), Cancel (the query as it was), Done (the new one).
static void bcTypeResult(int r) {
  if (r == KB_CHANGED) return redrawSoon();
  if (r == KB_CANCEL) bcTyping = false;
  else if (r == KB_DONE) {
    bcTyping = false;
    bcSetQuery(bcKb.text);
    Serial.printf("clujbus: search %d characters\n", (int)bcQuery.length());  // not the words themselves
  } else return;
  render(false);
}

static void clujBusTap(int x, int y) {
  if (bcTyping) return bcTypeResult(keyboardTap(bcKb, x, y));
  int best = -1, bestDist = 1 << 20;
  for (const BcHit &h : bcHits) {  // the one under the finger, else the nearest within a finger's slack
    int dx = max(0, max(h.x - x, x - (h.x + h.w))), dy = max(0, max(h.y - y, y - (h.y + h.h)));
    if (dx + dy < bestDist) bestDist = dx + dy, best = h.id;
  }
  if (bestDist <= 10) bcPick(best);
}

// Up and down: the later and earlier pages. True when it was one.
static bool clujBusSwipe(int dx, int dy) {
  if (bcTyping) return true;  // typing: a sloppy swipe mustn't change app
  if (abs(dx) >= abs(dy)) return false;
  int next = bcPage + (dy < 0 ? 1 : -1);
  if (next < 0 || next >= bcPages) return true;
  bcPage = next;
  Serial.printf("clujbus: page %d of %d\n", bcPage + 1, bcPages);
  render(false);
  return true;
}

// UP / DOWN turn the pages while there are some to turn; at the ends they change app as everywhere.
static bool clujBusMove(int move) {
  if (bcTyping) return true;
  int next = bcPage + (move > 0 ? 1 : -1);
  if (bcPages < 2 || next < 0 || next >= bcPages) return false;
  bcPage = next;
  Serial.printf("clujbus: page %d of %d\n", bcPage + 1, bcPages);
  render(false);
  return true;
}

static void clujBusOk() {
  if (bcTyping) return bcTypeResult(KB_DONE);  // OK: Done
  render(true);
}

// ---------------------------------------------------------------- serial

static String bcTimeText() {
  if (!bcClockKnown()) return "clock not set";
  bc::Local l = bc::bucharest(bcNowUtc());
  char s[64];
  snprintf(s, sizeof s, "%04d-%02d-%02d %02d:%02d Bucharest, %s", l.year, l.month, l.day, l.hour, l.minute, bcClock ? "set by clujbus time" : bcDemo ? "demo" : "clock");
  return s;
}

// The serial "clujbus" command: its state; or
//   clujbus time <epoch|off>   the clock to use, test builds only (a dev-* version)
//   clujbus pick <id>          press what has that id (see the top of this file)
//   clujbus up | down          the page after / before
//   clujbus search [<text>|-]  the lists' search (- clears), and how many match
//   clujbus fav <slug|none>    the favourite neighborhood ("andrei-muresanu")
//   clujbus lines <labels|none>  the favourite lines, "32,32B,21"
//   clujbus open <home|areas|lines|area <slug>|line <label>>  a screen
// Not static: sticky-os.ino calls it (the generated prototype).
void clujBusCommand(String args) {
  args.trim();
  if (args.startsWith("time")) {
    String v = args.substring(4);
    v.trim();
    if (strncmp(updVersion(), "dev-", 4) != 0) return (void)Serial.println("clujbus: time is for test builds only");
    if (v == "off") bcClock = 0;
    else if (v.toInt() > 1700000000) bcClock = v.toInt();
    else return (void)Serial.println("clujbus: time <epoch|off>");
    Serial.printf("clujbus: time %s\n", bcTimeText().c_str());
    if (screen == SCREEN_APP && app == APP_CLUJBUS) render(false);
    return;
  }
  bool shown = screen == SCREEN_APP && app == APP_CLUJBUS;
  if (args.startsWith("pick ")) {
    if (shown) bcPick(args.substring(5).toInt());
    else Serial.println("clujbus: not on screen");
    return;
  }
  if (args == "up" || args == "down") {
    if (shown) clujBusSwipe(0, args == "up" ? -100 : 100);
    return;
  }
  if (args == "search" || args.startsWith("search ")) {
    String v = args.substring(6);
    v.trim();
    if (v.length()) {
      bcSetQuery(v == "-" ? "" : v);
      if (shown) render(false);
    }
    Serial.printf("clujbus: search \"%s\": %d of %d lines, %d of %d neighborhoods match\n", bcQuery.c_str(), bcLineCount(), bc::DB.nLines, bcAreaCount(),
                  bc::AREA_COUNT);
    return;
  }
  if (args.startsWith("fav ")) {
    String v = args.substring(4);
    v.trim();
    int a = bcAreaBySlug(v.c_str());
    if (v != "none" && a < 0) return (void)Serial.println("clujbus: no such neighborhood");
    bcFavArea = a < 0 ? 255 : a;
    bcSave();
    Serial.printf("clujbus: favourite neighborhood %s\n", bcFavArea < bc::AREA_COUNT ? bc::AREAS[bcFavArea].slug : "none");
    if (shown) render(false);
    return;
  }
  if (args.startsWith("lines ")) {
    String v = args.substring(6);
    v.trim();
    uint8_t bits[bc::FAV_BYTES] = {};
    if (v != "none") {
      char buf[160];
      strlcpy(buf, v.c_str(), sizeof buf);
      for (char *tok = strtok(buf, ", "); tok; tok = strtok(nullptr, ", ")) {
        int i = bcLineByLabel(tok);
        if (i < 0) return (void)Serial.printf("clujbus: no such line %s\n", tok);
        bc::favSet(bits, i, true);
      }
    }
    memcpy(bcFavLines, bits, sizeof bits);
    bcSave();
    Serial.printf("clujbus: favourite lines set\n");
    if (shown) render(false);
    return;
  }
  if (args.startsWith("open ")) {
    String v = args.substring(5);
    v.trim();
    if (v == "home") bcGo(BC_HOME);
    else if (v == "areas") bcGo(BC_AREAS);
    else if (v == "lines") bcGo(BC_LINES);
    else if (v.startsWith("area ") && bcAreaBySlug(v.c_str() + 5) >= 0) bcViewArea = bcAreaBySlug(v.c_str() + 5), bcGo(BC_AREA);
    else if (v.startsWith("line ") && bcLineByLabel(v.c_str() + 5) >= 0) bcViewLine = bcLineByLabel(v.c_str() + 5), bcGo(BC_LINE);
    else return (void)Serial.println("clujbus: open home|areas|lines|area <slug>|line <label>");
    screen = SCREEN_APP, app = APP_CLUJBUS;
    render(false);
    return;
  }
  // The state.
  String fav = "none";
  for (int i = 0; i < bc::DB.nLines; i++)
    if (bc::favHas(bcFavLines, i)) fav = (fav == "none" ? "" : fav + ",") + bc::DB.lines[i].label;
  Serial.printf("clujbus: screen %s%s, favourite neighborhood %s, favourite lines %s, direction %s, favourite lines only %s\n",
                BC_SCREENS[bcScreen], shown ? "" : " (not on screen)", bcFavArea < bc::AREA_COUNT ? bc::AREAS[bcFavArea].slug : "none", fav.c_str(),
                bcDir == 0 ? "all" : bcDir == 1 ? "tur" : "retur", bcFavOnly ? "on" : "off");
  Serial.printf("clujbus: time %s; page %d of %d, %d rows; %s\n", bcTimeText().c_str(), bcPage + 1, bcPages, bcRows, bcDemo ? "demo" : "not demo");
  String ids;
  for (const BcHit &h : bcHits) ids += String(ids.length() ? " " : "") + h.id;
  Serial.printf("clujbus: ids on screen: %s\n", ids.c_str());
}

// The app's icon: a trolleybus from the front, its two poles up to the wire.
static void clujBusIcon(int cx, int cy, int s, int t) {
  int w = s * 56 / 100, h = s * 62 / 100, x = cx - w / 2, y = cy - h / 2 + s / 12;
  for (int k = 0; k < t; k++) canvas->drawRoundRect(x + k, y + k, w - 2 * k, h - 2 * k, max(2, s / 9 - k), INK);
  int gx = x + t + 4, gw = w - 2 * (t + 4);
  canvas->fillRoundRect(gx, y + t + 5, gw, h * 42 / 100, 3, INK);  // the windscreen
  int ly = y + h - t - s / 8;
  canvas->fillCircle(x + t + s / 10, ly, max(2, s / 18), INK);   // the lights
  canvas->fillCircle(x + w - t - s / 10 - 1, ly, max(2, s / 18), INK);
  int ww = max(4, s / 9), wh = max(4, s / 10);
  canvas->fillRect(x + s / 14, y + h, ww, wh, INK);  // the wheels
  canvas->fillRect(x + w - s / 14 - ww, y + h, ww, wh, INK);
  int wy = cy - s * 44 / 100;  // the wire, and the poles reaching it
  canvas->fillRect(cx - s * 46 / 100, wy, s * 92 / 100, max(2, t / 2), INK);
  thickLine(x + w / 4, y, x + w / 2 - s / 14, wy + 2, max(2, t / 2));
  thickLine(x + w * 3 / 4, y, x + w / 2 + s / 14, wy + 2, max(2, t / 2));
}
