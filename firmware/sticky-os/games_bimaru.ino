// ---------------------------------------------------------------- Bimaru
//
// Bimaru (battleship solitaire): find the fleet hidden in the grid. The number beside each row and above each
// column says how many of its squares are ships; ships lie straight and never touch, not even at a corner.
// bimarugrid.h makes the puzzles (one solution each), in three sizes: 6 x 6, 8 x 8 and 10 x 10, at three
// difficulties (Easy and Medium solved by the hints' rules alone, Hard possibly needing a square tried out).
// This tab draws them and takes the taps, like Mines (gHeader, gButton, gTarget; games.ino). Its state lives
// in PSRAM (bimS, bimEnsure()).
//
// A tap on a square marks it water, a second a ship, a third clears it. A ship's square takes its shape from
// the marks around it (an end, a middle, a one-square ship). A row's or column's number is ringed when all its
// ships are marked and squares are left: a tap on it fills them with water; it turns black when the line has
// too many ships. The fleet under (or beside) the board fills in as its ships are found whole. Given squares
// carry a dot (a ship's piece) or bold waves (water) and can't be changed. Hint (or OK with nothing ringed)
// rings the next step, a square, and says what it is and why, without marking it (bimarugrid::hint(): a wrong
// mark first, then what the rules decide, else a ship to find); a solve with any hint sets no best time. Check
// crosses out the marks that are wrong (each until it changes), or says there are none; it counts as help too.
// Undo takes back the last change (a tap, a line filled), as far back as the puzzle's start.
// OK starts the next puzzle once one is solved. The clock counts seconds between taps (minesgrid::Clock),
// drawn only when something changes. Squares left blank count as water: the puzzle is solved when the ships
// marked are the fleet.
//
// Ids, for taps, the ring and `game pick <id>`:
//   0..n*n-1     a square: row * n + col
//   202 Hint, 203 Check (crosses out every wrong mark until it changes),
//   204 Undo (the last change, back to the start)
//   210 / 211 / 212  a new puzzle, 6 x 6 / 8 x 8 / 10 x 10 (on the New game card)
//   220 / 221 / 222  Easy / Medium / Hard (on the New game card: picks it for the next puzzle)
//   300 + row, 320 + col   a line's number: fill the rest of it with water
//   ID_NEW (901) the New game card; ID_CANCEL (905) closes it; ID_BACK (900) the launcher
// `game peek`: "bimaru <size> <n>x<n> <easy|medium|hard>, state playing|won, givens G, time Ts, hints H (Hint
// and Check taps), checked <wrong marks crossed or -1>, undo <changes Undo can take back>, hint
// <id>=<ship|water> <rule number, bimarugrid::Rule> (or hint -1), card no|yes, found <ships found
// whole>/<fleet>, made <solver steps> steps <ms>ms, next <id>=<ship|water or -1>, rows <counts, ','> cols
// <counts> grid <rows, '|' between>": '.' unknown, 's' ship, '~' water, 'S' a given piece, 'W' given water;
// then " answer <rows of # and .>".
// Demo mode (`demo on`): every puzzle is bimarugrid::demo() (half the ships marked, with the water
// beside them), the clock at 2:47 and stopped.
#include "bimarugrid.h"
#include "minesgrid.h"  // its Clock

enum { BIM_HINT = 202, BIM_CHECK = 203, BIM_UNDO = 204, BIM_SIZE = 210, BIM_DIFF = 220, BIM_ROW = 300, BIM_COL = 320 };

struct BimaruState {
  bimarugrid::Game g;
  minesgrid::Clock clock;
  int level = 0;          // the puzzle's size, 0..2
  int diff = 1;           // its difficulty (bimarugrid::kEasy..kHard)
  int pickDiff = 1;       // the difficulty picked on the New game card
  bool live = false;      // a puzzle was made
  bool started = false;   // the clock runs from the first tap
  bimarugrid::Hint hint;  // the step ringed (cell -1: none)
  int hints = 0;          // Hint and Check taps on this puzzle (help: no best time)
  uint8_t crossed[bimarugrid::kMaxCells] = {};  // marks Check found wrong, until they change
  int checked = -1;       // what the last Check found: -1 none shown, else the wrong marks (0: all right so far)
  // Undo: the marks before each change (a tap, a line filled), the latest last; the oldest go past kUndo.
  static const int kUndo = 160;
  uint8_t undo[kUndo][bimarugrid::kMaxCells];
  int undos = 0;
  bool choosing = false;  // the New game card is up
  bool won = false, newBest = false;
  uint32_t madeMs = 0;    // how long making the puzzle took
};
static BimaruState *bimS = nullptr;
// Made on first use. No function takes or returns BimaruState: the sketch's generated
// prototypes come before this tab, so they can't name its types.
static void bimEnsure() {
  if (bimS) return;
  void *p = heap_caps_malloc(sizeof(BimaruState), MALLOC_CAP_SPIRAM);
  bimS = p ? new (p) BimaruState() : new BimaruState();
}

static String bimSizeName(int l) { return String(bimarugrid::kSize[l].n) + " x " + bimarugrid::kSize[l].n; }
static StrId bimDiffName(int d) { return d == 0 ? S_FOUR_EASY : d == 1 ? S_FOUR_MEDIUM : S_FOUR_HARD; }
static uint32_t bimSecs() { return minesgrid::clockShown(bimS->clock, millis()) / 1000; }
static String bimTime(uint32_t secs) {
  char b[16];
  snprintf(b, sizeof b, "%lu:%02lu", (unsigned long)(secs / 60), (unsigned long)(secs % 60));
  return b;
}

// The solver's room (3.6 KB) while it works, in internal RAM (quicker), else PSRAM; heap_caps_free() it after.
static void *bimRoom() {
  void *room = heap_caps_malloc(sizeof(bimarugrid::Solver), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return room ? room : heap_caps_malloc(sizeof(bimarugrid::Solver), MALLOC_CAP_SPIRAM);
}

static void bimStart(int level, int diff) {
  BimaruState &m = *bimS;
  m.level = constrain(level, 0, bimarugrid::kSizes - 1);
  m.diff = m.pickDiff = constrain(diff, 0, bimarugrid::kDifficulties - 1);
  memset(m.crossed, 0, sizeof m.crossed), m.checked = -1, m.undos = 0;
  m.live = true, m.hint = bimarugrid::Hint(), m.hints = 0, m.choosing = false, m.won = false, m.newBest = false, m.started = false;
  m.clock = minesgrid::Clock();
  void *room = bimRoom();
  if (!room) return (void)(m.live = false);  // no memory at all: try again next time
  bimarugrid::Solver &solver = *new (room) bimarugrid::Solver();
  uint32_t t0 = millis();
  if (demoMode) {
    bimarugrid::demo(m.g, m.level, solver);
    m.diff = m.pickDiff = bimarugrid::kMedium;
    m.clock.elapsedMs = 167000;  // 2:47, and stopped: the same picture every time
  } else {
    bimarugrid::start(m.g, m.level, m.diff, esp_random() | 1, solver);
  }
  m.madeMs = millis() - t0;
  heap_caps_free(room);
  Serial.printf("bimaru: %dx%d %s made in %lu ms, %lu solver steps, %d givens\n", m.g.n, m.g.n,
                i18nRaw(L_EN, bimDiffName(m.diff)), (unsigned long)m.madeMs,
                (unsigned long)m.g.solverNodes, bimarugrid::givenCount(m.g));
  GameProgress &p = gameProgress();
  if (p.bimaruLevel != m.level || p.bimaruDiff != m.diff) p.bimaruLevel = m.level, p.bimaruDiff = m.diff, gamesChanged();
}

// Demo mode ended (crossplayDemoEnded): the next open deals afresh.
static void bimaruForget() {
  if (bimS) bimS->live = false;
}

static void bimaruOpen() {
  bimEnsure();
  bimS->choosing = false;
  if (demoMode || !bimS->live) bimStart(gameProgress().bimaruLevel, gameProgress().bimaruDiff);
}

// ---- geometry: the board with its counts (a column of row counts on the left, a row of column
// counts on top), each a square's size

static int bimStripY() { return gTop() + 2; }  // upright: the switch and the clock

static void bimGeometry(int &x0, int &y0, int &c) {
  int span = bimS->g.n + 1;
  if (TALL) {
    int top = bimStripY() + 64, room = H - 150 - top;  // the fleet and a line of help under it
    c = min((W - 16) / span, room / span);
    x0 = (W - span * c) / 2, y0 = top;
  } else {  // the panel beside the board
    int room = BODY_H - 16;
    c = min(room / span, (W - 16 - 24 - 300) / span);
    x0 = 16, y0 = BODY_Y + 8 + (room - span * c) / 2;
  }
}

// Where square (row, col) is: its top left corner.
static void bimCellXY(int row, int col, int &x, int &y) {
  int x0, y0, c;
  bimGeometry(x0, y0, c);
  x = x0 + (col + 1) * c, y = y0 + (row + 1) * c;
}

// ---- pictures

// Waves: water. Bold for given water, a single thin one for the player's mark.
static void bimWaves(int cx, int cy, int s, bool bold) {
  int lines = bold ? 2 : 1, t = bold ? max(2, s / 14) : max(1, s / 20), amp = max(2, s / 12), w = s * 26 / 100;
  for (int k = 0; k < lines; k++) {
    int y = cy + (lines == 2 ? (k ? s / 9 : -s / 9) : 0);
    int px = cx - w, py = y;
    for (int i = 1; i <= 8; i++) {
      int x = cx - w + i * 2 * w / 8, yy = y + (int)(sinf(i * PI / 2) * amp);
      thickLine(px, py, x, yy, t);
      px = x, py = yy;
    }
  }
}

// A ship's piece in the square at (x, y), side c. Joins (bits: 1 up, 2 down, 4 left, 8 right)
// run it to the square's edge towards the next piece; the rounded end faces away.
static void bimPiece(int x, int y, int c, uint8_t piece, int joins, uint16_t ink) {
  using namespace bimarugrid;
  int m = max(3, c / 7), w = c - 2 * m, cx = x + c / 2, cy = y + c / 2;
  switch (piece) {
    case kSingle: canvas->fillCircle(cx, cy, w / 2, ink); break;
    case kTop: canvas->fillCircle(cx, y + m + w / 2, w / 2, ink), canvas->fillRect(x + m, y + m + w / 2, w, c - m - w / 2 + 1, ink); break;
    case kBottom: canvas->fillCircle(cx, y + c - m - w / 2, w / 2, ink), canvas->fillRect(x + m, y, w, c - m - w / 2, ink); break;
    case kLeft: canvas->fillCircle(x + m + w / 2, cy, w / 2, ink), canvas->fillRect(x + m + w / 2, y + m, c - m - w / 2 + 1, w, ink); break;
    case kRight: canvas->fillCircle(x + c - m - w / 2, cy, w / 2, ink), canvas->fillRect(x, y + m, c - m - w / 2, w, ink); break;
    default: canvas->fillRect(x + m, y + m, w, w, ink); break;  // a middle, or a shape not told yet
  }
  if (joins & 1) canvas->fillRect(x + m, y, w, c / 2, ink);
  if (joins & 2) canvas->fillRect(x + m, cy, w, c - c / 2 + 1, ink);
  if (joins & 4) canvas->fillRect(x, y + m, c / 2, w, ink);
  if (joins & 8) canvas->fillRect(cx, y + m, c - c / 2 + 1, w, ink);
}

static void bimaruIcon(int cx, int cy, int s, int t) {
  using namespace bimarugrid;
  int c = s * 30 / 100, x = cx - c * 3 / 2, y = cy - c * 3 / 4;
  bimPiece(x, y, c, kLeft, 0, INK);
  bimPiece(x + c, y, c, kMiddle, 0, INK);
  bimPiece(x + 2 * c, y, c, kRight, 0, INK);
  (void)t;
  bimWaves(cx, cy + c * 70 / 100, s * 80 / 100, false);
}

static void bimDrawCell(int row, int col) {
  using namespace bimarugrid;
  const Game &g = bimS->g;
  int x, y, x0, y0, c, i = row * g.n + col;
  bimCellXY(row, col, x, y);
  bimGeometry(x0, y0, c);
  canvas->drawRect(x, y, c + 1, c + 1, INK);  // the grid
  bool given = g.given[i] != kNone;
  if (g.mark[i] == kSea) {
    bimWaves(x + c / 2, y + c / 2, c, given);
    if (bimS->crossed[i]) gGlyphX(x + c / 2, y + c / 2, c * 32 / 100, 3);  // Check: wrong
    return;
  }
  if (g.mark[i] != kShip) return;
  auto ship = [&](int r, int cc) { return inside(g, r, cc) && g.mark[r * g.n + cc] == kShip; };
  int joins = (ship(row - 1, col) ? 1 : 0) | (ship(row + 1, col) ? 2 : 0) | (ship(row, col - 1) ? 4 : 0) | (ship(row, col + 1) ? 8 : 0);
  uint8_t p = markedPiece(g, row, col);
  // A piece's own shape decides its ends; a join is drawn only where the next square is a ship too.
  if (p == kTop) joins &= 2;
  else if (p == kBottom) joins &= 1;
  else if (p == kLeft) joins &= 8;
  else if (p == kRight) joins &= 4;
  else if (p == kSingle) joins = 0;
  bimPiece(x + 1, y + 1, c - 1, p, joins, INK);
  if (given) canvas->fillCircle(x + c / 2, y + c / 2, max(3, c / 9), PAPER);  // a given piece's rivet
  if (bimS->crossed[i]) {  // Check: wrong, a white cross on the black ship ringed in black
    gGlyphX(x + c / 2, y + c / 2, c * 30 / 100, 3, PAPER);
    canvas->drawRect(x + 2, y + 2, c - 3, c - 3, PAPER);
  }
}

// A line's count at the centre (cx, cy): bold; quiet when the line is done; ringed when its ships
// are all marked and a tap fills it; black when it has too many.
static void bimCount(int cx, int cy, int c, int want, int ships, int unknown, int id, bool targets) {
  char d[4];
  snprintf(d, sizeof d, "%d", want);
  bool big = c >= 46;
  const GFXfont *f = big ? &FreeSansBold18pt7b : &FreeSansBold12pt7b;
  int base = cy + (big ? 12 : 8);
  if (ships > want) {
    int s = c - 10;
    canvas->fillRoundRect(cx - s / 2, cy - s / 2, s, s, 8, INK);
    canvas->setTextColor(PAPER);
    textCentre(cx, base, f, d);
    canvas->setTextColor(INK);
    return;
  }
  if (ships == want && !unknown) {
    textCentre(cx, base, big ? &FreeSans18pt7b : &FreeSans12pt7b, d);
    return;
  }
  textCentre(cx, base, f, d);
  if (ships == want && targets) {
    ring(cx, cy, c / 2 - 5, 2);
    gTarget(cx - c / 2 + 2, cy - c / 2 + 2, c - 4, c - 4, id);
  }
}

// The fleet, as little ships in rows from (x, y), within width w: the ones found whole black,
// the rest outlined. Returns the y under it.
static int bimFleet(int x, int y, int w, int s) {
  const bimarugrid::Size &z = bimarugrid::kSize[bimS->level];
  int found[5];
  bimarugrid::shipsFound(bimS->g, found);
  int px = x, gap = s * 2 / 3;
  for (int k = 0; k < z.ships; k++) {
    int L = z.len[k], sw = L * s;
    if (px + sw > x + w) px = x, y += s + gap;
    bool whole = found[L] > 0;
    if (whole) found[L]--;
    if (L == 1) {
      if (whole) canvas->fillCircle(px + s / 2, y + s / 2, s / 2 - 1, INK);
      else canvas->drawCircle(px + s / 2, y + s / 2, s / 2 - 1, INK), canvas->drawCircle(px + s / 2, y + s / 2, s / 2 - 2, INK);
    } else {
      int r = s / 2;
      if (whole) canvas->fillRoundRect(px, y, sw, s, r, INK);
      else canvas->drawRoundRect(px, y, sw, s, r, INK), canvas->drawRoundRect(px + 1, y + 1, sw - 2, s - 2, r - 1, INK);
      for (int j = 1; j < L; j++) canvas->drawFastVLine(px + j * s, y + 3, s - 6, whole ? PAPER : INK);
    }
    px += sw + gap;
  }
  return y + s;
}

// The hint, in words (bimarugrid::hint()'s rule).
static String bimHintSay() {
  using namespace bimarugrid;
  const Hint &h = bimS->hint;
  bool ship = h.mark == kShip;
  switch (h.rule) {
    case kRuleWrong: return T(S_BIM_H_WRONG);
    case kRuleGiven: return T(ship ? S_BIM_H_GIVEN_SHIP : S_BIM_H_GIVEN_WATER);
    case kRuleCorner: return T(S_BIM_H_CORNER);
    case kRuleRowDone: return T(S_BIM_H_ROW_DONE);
    case kRuleColDone: return T(S_BIM_H_COL_DONE);
    case kRuleRowFill: return T(S_BIM_H_ROW_FILL);
    case kRuleColFill: return T(S_BIM_H_COL_FILL);
    case kRuleFleet: return T(S_BIM_H_FLEET);
    default: return T(S_BIM_H_TRY);
  }
}

static String bimSay() {
  if (bimS->won) {
    if (bimS->hints) return TF(S_BIM_WON_HELP, bimTime(bimSecs()).c_str());
    return TF(bimS->newBest ? S_BIM_WON_BEST : S_BIM_WON, bimTime(bimSecs()).c_str());
  }
  if (bimS->hint.cell >= 0) return bimHintSay();
  if (bimS->checked == 0) return T(S_BIM_CHECK_OK);
  if (bimS->checked > 0) return TF(S_BIM_CHECK_WRONG, bimS->checked);
  return T(S_BIM_HOW);
}

// The hinted square's ring: thick, around the square, so its mark (or blank) still shows.
static void bimHintRing() {
  if (bimS->hint.cell < 0) return;
  int x, y, x0, y0, c, n = bimS->g.n;
  bimCellXY(bimS->hint.cell / n, bimS->hint.cell % n, x, y);
  bimGeometry(x0, y0, c);
  for (int k = 0; k < 4; k++) canvas->drawRoundRect(x - 4 - k, y - 4 - k, c + 9 + 2 * k, c + 9 + 2 * k, 10 + k, INK);
  canvas->drawRoundRect(x - 3, y - 3, c + 7, c + 7, 9, PAPER);
}

// The New game card: the three difficulties (the one picked black), then the three sizes, each
// with its ships and best time at that difficulty (tapping one starts it), Cancel.
static void bimChooser() {
  GameProgress &p = gameProgress();
  int bw = min(W - 48, 400), bh = 392, bx = (W - bw) / 2, by = BODY_Y + (BODY_H - bh) / 2, d = bimS->pickDiff;
  canvas->fillRoundRect(bx - 6, by - 6, bw + 12, bh + 12, 22, PAPER);
  for (int k = 0; k < 3; k++) canvas->drawRoundRect(bx + k, by + k, bw - 2 * k, bh - 2 * k, 18 - k, INK);
  textCentre(W / 2, by + 44, &FreeSansBold18pt7b, T(S_G_NEW_GAME));
  int pw = (bw - 48 - 2 * 10) / 3;
  for (int k = 0; k < bimarugrid::kDifficulties; k++)
    gButton(bx + 24 + k * (pw + 10), by + 62, pw, 44, T(bimDiffName(k)), k == d, BIM_DIFF + k, &FreeSansBold9pt7b);
  int y = by + 122;
  for (int l = 0; l < bimarugrid::kSizes; l++, y += 70) {
    gButton(bx + 24, y, bw - 48, 44, bimSizeName(l).c_str(), false, BIM_SIZE + l);
    const bimarugrid::Size &z = bimarugrid::kSize[l];
    String line = TF(S_BIM_SIZE_LINE, z.n, z.n, z.ships);
    if (p.bimaruBest[d][l]) line += "   " + TF(S_MINES_BEST, bimTime(p.bimaruBest[d][l]).c_str());
    textCentre(W / 2, y + 62, &FreeSans9pt7b, fitted(&FreeSans9pt7b, line, bw - 40).c_str());
  }
  gButton(bx + 24, by + bh - 56, bw - 48, 44, T(S_G_CANCEL), false, ID_CANCEL);
}

// Hint, Check and Undo in a row: bold 9pt with less room at the ends than gButton leaves, so
// every language's words fit (~96 px upright, ~88 sideways).
static void bimTools(int x, int y, int w, int h) {
  const int gap = 6, bw = (w - 2 * gap) / 3;
  const StrId label[3] = {S_BIM_HINT, S_BIM_CHECK, S_SUDOKU_UNDO};
  for (int k = 0; k < 3; k++) {
    int bx = x + k * (bw + gap), ww = k < 2 ? bw : w - 2 * (bw + gap);
    pillButton(bx, y, ww, h, fitted(&FreeSansBold9pt7b, T(label[k]), ww - 16).c_str(), false, &FreeSansBold9pt7b);
    gTarget(bx, y, ww, h, k == 0 ? BIM_HINT : k == 1 ? BIM_CHECK : BIM_UNDO);
  }
}

static void drawBimaru() {
  using namespace bimarugrid;
  bimEnsure();
  if (!bimS->live) bimStart(gameProgress().bimaruLevel, gameProgress().bimaruDiff);
  BimaruState &m = *bimS;
  const Game &g = m.g;
  int x0, y0, c;
  bimGeometry(x0, y0, c);
  bool targets = !m.choosing, playing = targets && !m.won;
  if (TALL) {  // the header with New game; under it Hint (or how it ended) and the clock
    gHeader(T(bimDiffName(m.diff)), "", 130);  // the status bar says Bimaru
    if (targets) gButton(W - 16 - 124, BODY_Y + 10, 124, 48, T(S_G_NEW_GAME), m.won, ID_NEW, &FreeSansBold9pt7b);
    int sy = bimStripY();
    if (m.won) gLeft(16, sy + 26, &FreeSansBold12pt7b, bimSay(), 300, 24, 2);
    else if (targets) {
      bimTools(16, sy + 4, 350, 52);
    }
    textRight(W - 20, sy + 44, &FreeSansBold18pt7b, bimTime(bimSecs()).c_str());
  }
  // The counts, then the squares: those a tap can change are targets, in reading order.
  for (int k = 0; k < g.n; k++)
    bimCount(x0 + (k + 1) * c + c / 2, y0 + c / 2, c, g.colCount[k], colShips(g, k), colUnknown(g, k), BIM_COL + k, playing);
  for (int r = 0; r < g.n; r++) {
    bimCount(x0 + c / 2, y0 + (r + 1) * c + c / 2, c, g.rowCount[r], rowShips(g, r), rowUnknown(g, r), BIM_ROW + r, playing);
    for (int col = 0; col < g.n; col++) {
      bimDrawCell(r, col);
      if (playing && g.given[r * g.n + col] == kNone) {
        int x, y;
        bimCellXY(r, col, x, y);
        gTarget(x + 3, y + 3, c - 5, c - 5, r * g.n + col);
      }
    }
  }
  int gx = x0 + c, gy = y0 + c, side = g.n * c;
  for (int k = 0; k < 2; k++) canvas->drawRect(gx - 1 - k, gy - 1 - k, side + 3 + 2 * k, side + 3 + 2 * k, INK);
  if (playing) bimHintRing();
  if (TALL) {  // under the board: the fleet, then a line of help
    int fy = gy + side + 22, s = 22;
    int end = bimFleet(16, fy, W - 32, s);
    const GFXfont *sf = m.hint.cell >= 0 || m.checked >= 0 ? &FreeSansBold9pt7b : &FreeSans9pt7b;
    if (!m.won && end + 30 <= H - 6) gCentred(W / 2, end + 28, sf, bimSay(), W - 32, 20, 3);
  } else {  // beside the board: Back, the clock, Hint, the fleet, what's happening, the size, New game
    int px = x0 + (g.n + 1) * c + 24, pw = W - 16 - px;
    if (targets) gButton(px, BODY_Y + 10, 116, 48, T(S_G_BACK), false, ID_BACK);
    textRight(W - 16, BODY_Y + 46, &FreeSansBold18pt7b, bimTime(bimSecs()).c_str());
    if (playing) {
      bimTools(px, BODY_Y + 72, pw, 52);
    }
    int end = bimFleet(px, BODY_Y + 140, pw, 20);
    const GFXfont *sf = m.won ? &FreeSansBold12pt7b : m.hint.cell >= 0 || m.checked >= 0 ? &FreeSansBold9pt7b : &FreeSans9pt7b;
    gLeft(px, end + 30, sf, bimSay(), pw, m.won ? 26 : 20, m.won ? 2 : 5);
    const Size &z = kSize[m.level];
    String line = String(T(bimDiffName(m.diff))) + ", " + TF(S_BIM_SIZE_LINE, z.n, z.n, z.ships);
    text(px, H - 92, &FreeSans9pt7b, fitted(&FreeSans9pt7b, line, pw).c_str());
    if (targets) gButton(px, H - 76, pw, 60, T(S_G_NEW_GAME), m.won, ID_NEW);
  }
  if (m.choosing) bimChooser();
}

// Solved: the blanks become water, the tally and the best time, a sound.
static void bimWon() {
  using namespace bimarugrid;
  BimaruState &m = *bimS;
  GameProgress &p = gameProgress();
  for (int i = 0; i < cells(m.g); i++)
    if (m.g.mark[i] == kUnknown) m.g.mark[i] = kSea;
  minesgrid::clockStop(m.clock, millis());
  m.won = true;
  if (!demoMode) {
    int secs = max(1, (int)bimSecs());
    p.bimaruWon[m.level]++;
    int &best = p.bimaruBest[m.diff][m.level];
    m.newBest = !m.hints && (!best || secs < best);
    if (m.newBest) best = secs;
    gamesChanged();
  }
  beep(2400, 120);
  gs->gFocusId = -1;
}

// A change made: the hint goes, the clock, then solved or not.
static void bimChanged() {
  BimaruState &m = *bimS;
  m.hint = bimarugrid::Hint(), m.checked = -1;
  uint32_t now = millis();
  if (!m.started && !demoMode) minesgrid::clockStart(m.clock, now), m.started = true;
  else if (m.clock.running) minesgrid::clockTick(m.clock, now);
  if (bimarugrid::solved(m.g)) {
    bimWon();
    return render(true);
  }
  beep(2600, 15);
  render(false);
}

static void actBimaru(int id) {
  using namespace bimarugrid;
  bimEnsure();
  BimaruState &m = *bimS;
  if (id == ID_BACK) {
    if (m.choosing) return m.choosing = false, gs->gFocusId = -1, render(false);
    return gs->gGame = -1, gs->gFocusId = -1, render(false);
  }
  if (id == ID_NEW) return m.choosing = true, m.pickDiff = m.diff, gs->gFocusId = -1, render(false);
  if (id == ID_CANCEL) {
    if (!m.choosing) return;
    return m.choosing = false, gs->gFocusId = -1, render(false);
  }
  if (id >= BIM_SIZE && id < BIM_SIZE + kSizes) return bimStart(id - BIM_SIZE, m.pickDiff), gs->gFocusId = -1, render(true);
  if (id >= BIM_DIFF && id < BIM_DIFF + kDifficulties) {
    if (!m.choosing || m.pickDiff == id - BIM_DIFF) return;
    return m.pickDiff = id - BIM_DIFF, render(false);
  }
  if (m.choosing || m.won) return;
  if (id == BIM_HINT) {
    void *room = bimRoom();
    if (!room) return;
    m.hint = hint(m.g, *new (room) Solver()), m.checked = -1;
    heap_caps_free(room);
    if (m.hint.cell < 0) return;
    m.hints++;
    gs->gFocusId = -1;
    return render(false);
  }
  if (id == BIM_CHECK) {
    int wrong = 0;
    for (int i = 0; i < cells(m.g); i++) {
      bool bad = m.g.mark[i] != kUnknown && (m.g.mark[i] == kShip) != (m.g.ship[i] != 0);
      m.crossed[i] = bad, wrong += bad;
    }
    m.checked = wrong, m.hints++, m.hint = Hint();
    gs->gFocusId = -1;
    return render(false);
  }
  if (id == BIM_UNDO) {
    if (!m.undos) return;
    const uint8_t *was = m.undo[--m.undos];
    for (int i = 0; i < cells(m.g); i++)
      if (m.g.mark[i] != was[i]) m.g.mark[i] = was[i], m.crossed[i] = 0;
    return bimChanged();
  }
  uint8_t before[kMaxCells];
  memcpy(before, m.g.mark, sizeof before);
  bool changed = false;
  if (id >= BIM_ROW && id < BIM_ROW + m.g.n) changed = fillRow(m.g, id - BIM_ROW);
  else if (id >= BIM_COL && id < BIM_COL + m.g.n) changed = fillCol(m.g, id - BIM_COL);
  else if (id >= 0 && id < cells(m.g)) changed = tap(m.g, id);
  if (changed && id >= 0 && id < cells(m.g)) m.crossed[id] = 0;  // a crossed mark changed: its cross goes
  if (changed) bimRemember(before), bimChanged();
}

// Keeps the marks before a change for Undo (the oldest go when it's full).
static void bimRemember(const uint8_t *before) {
  BimaruState &m = *bimS;
  if (m.undos == BimaruState::kUndo) memmove(m.undo[0], m.undo[1], sizeof m.undo[0] * (BimaruState::kUndo - 1)), m.undos--;
  memcpy(m.undo[m.undos++], before, sizeof m.undo[0]);
}

// OK with nothing ringed: on the card, its size; after a win, the next puzzle; else a hint.
static bool bimaruOk() {
  bimEnsure();
  BimaruState &m = *bimS;
  if (m.choosing || m.won) {
    bimStart(m.level, m.choosing ? m.pickDiff : m.diff);
    gs->gFocusId = -1;
    render(true);
    return true;
  }
  actBimaru(BIM_HINT);
  return true;
}

// The serial port's `game right` / `game wrong`: the next square gets its right mark, or the other.
static bool bimaruAnswer(bool right) {
  using namespace bimarugrid;
  bimEnsure();
  BimaruState &m = *bimS;
  uint8_t mark = kUnknown;
  int i = nextSquare(m.g, mark);
  if (m.choosing || m.won || i < 0) return false;
  if (!right) mark = mark == kShip ? kSea : kShip;
  uint8_t before[kMaxCells];
  memcpy(before, m.g.mark, sizeof before);
  if (setMark(m.g, i, mark)) m.crossed[i] = 0, bimRemember(before), bimChanged();
  return true;
}

static String bimaruLine() {
  bimEnsure();
  GameProgress &p = gameProgress();
  if (bimS->live && bimS->started && !bimS->won) return T(S_BIM_L_UNDER_WAY);
  int won = p.bimaruWon[0] + p.bimaruWon[1] + p.bimaruWon[2];
  if (won) return TF(S_BIM_L_WON, won);
  return T(S_BIM_L_HINT);
}

static void bimaruPeek(String &s) {
  using namespace bimarugrid;
  bimEnsure();
  BimaruState &m = *bimS;
  const Game &g = m.g;
  static const char *const SIZES[] = {"small", "medium", "large"};
  uint8_t mark = kUnknown;
  int next = nextSquare(g, mark), found[5], whole = 0;
  shipsFound(g, found);
  for (int L = 1; L <= 4; L++) whole += found[L];
  char head[256];
  static const char *const DIFFS[] = {"easy", "medium", "hard"};
  snprintf(head, sizeof head,
           "bimaru %s %dx%d %s, state %s, givens %d, time %lus, hints %d, checked %d, undo %d, hint %d=%s %d, "
           "card %s, found %d/%d, made %lu steps %lums, next %d=%s, rows ",
           SIZES[m.level], g.n, g.n, DIFFS[m.diff], m.won ? "won" : "playing", givenCount(g), (unsigned long)bimSecs(),
           m.hints, m.checked, m.undos, m.hint.cell, m.hint.mark == kShip ? "ship" : "water", m.hint.rule,
           m.choosing ? "yes" : "no", whole, kSize[m.level].ships, (unsigned long)g.solverNodes, (unsigned long)m.madeMs, next,
           next < 0 ? "-" : mark == kShip ? "ship" : "water");
  s += head;
  for (int k = 0; k < g.n; k++) s += (k ? "," : "") + String(g.rowCount[k]);
  s += " cols ";
  for (int k = 0; k < g.n; k++) s += (k ? "," : "") + String(g.colCount[k]);
  s += " grid ";
  for (int r = 0; r < g.n; r++) {
    if (r) s += '|';
    for (int c = 0; c < g.n; c++) {
      int i = r * g.n + c;
      bool given = g.given[i] != kNone;
      s += g.mark[i] == kShip ? (given ? 'S' : 's') : g.mark[i] == kSea ? (given ? 'W' : '~') : '.';
    }
  }
  s += " answer ";
  for (int r = 0; r < g.n; r++) {
    if (r) s += '|';
    for (int c = 0; c < g.n; c++) s += g.ship[r * g.n + c] ? '#' : '.';
  }
}
