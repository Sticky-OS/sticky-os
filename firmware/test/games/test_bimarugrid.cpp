// Bimaru (firmware/sticky-os/bimarugrid.h): many puzzles at each size, each a proper fleet (the
// size's ships, straight, apart), its counts and givens matching it, and only one solution, by
// the solver and by an independent square-by-square search; a seed gives the same puzzle again;
// and the helpers the game uses (tap, fill a line, solved, the pieces drawn, the ships found, the
// next square). Prints the host's times and the solver's steps.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "bimarugrid.h"

static int checks = 0, failures = 0;
#define CHECK(c)                                                           \
  do {                                                                     \
    checks++;                                                              \
    if (!(c)) failures++, std::printf("FAIL line %d: %s\n", __LINE__, #c); \
  } while (0)

namespace bg = bimarugrid;

static bg::Solver &solver() {
  static bg::Solver s;
  return s;
}

// The ships of a grid (1 a ship's square) as lengths, longest first; false when two touch or one bends.
static bool fleetOf(const uint8_t *ship, int n, int lens[], int &count) {
  count = 0;
  auto at = [&](int r, int c) { return r >= 0 && r < n && c >= 0 && c < n && ship[r * n + c]; };
  for (int r = 0; r < n; r++)
    for (int c = 0; c < n; c++) {
      if (!at(r, c)) continue;
      if (at(r - 1, c - 1) || at(r - 1, c + 1) || at(r + 1, c - 1) || at(r + 1, c + 1)) return false;  // corners touch
      if ((at(r, c - 1) || at(r, c + 1)) && (at(r - 1, c) || at(r + 1, c))) return false;           // bends
      if (at(r, c - 1) || at(r - 1, c)) continue;                                                     // not a start
      int L = 1;
      bool down = at(r + 1, c);
      while (down ? at(r + L, c) : at(r, c + L)) L++;
      lens[count++] = L;
    }
  std::sort(lens, lens + count, [](int a, int b) { return a > b; });
  return true;
}

static bool isFleet(const uint8_t *ship, int level) {
  const bg::Size &z = bg::kSize[level];
  int lens[64], count;
  if (!fleetOf(ship, z.n, lens, count) || count != z.ships) return false;
  for (int k = 0; k < count; k++)
    if (lens[k] != z.len[k]) return false;
  return true;
}

// A second solver, another way: // Lays the fleet ship by ship, longest first; ships of the same length in rising order of
// place, so no layout is counted twice. A place is tried only if its squares are free, not
// beside a ship already laid, keep the rows' and columns' counts, and agree with the givens
// (a given piece's shape, given water, no given piece in the ship's surroundings). After each
// ship: every row and column must still have room for what it lacks, and every given piece not
// yet covered must still be coverable.

struct PlaceSolver {
  const bg::Game *g;
  int n, ships;
  uint8_t len[bg::kMaxShips];
  uint8_t occ[bg::kMaxCells], block[bg::kMaxCells];  // a ship's square; how many ships' squares or surroundings cover it
  uint8_t rowUsed[bg::kMaxN], colUsed[bg::kMaxN];
  int lastPos[bg::kMaxShips];
  int found, limit;
  uint32_t nodes, budget;
  bool outOfBudget;
  uint8_t sol[2][bg::kMaxCells];  // the first two solutions found

  // What piece the j-th square of a ship of length L is.
  static uint8_t pieceAt(int L, int j, bool across) {
    if (L == 1) return bg::kSingle;
    if (j == 0) return across ? bg::kLeft : bg::kTop;
    if (j == L - 1) return across ? bg::kRight : bg::kBottom;
    return bg::kMiddle;
  }

  bool fits(int L, int r, int c, bool across) const {
    int dr = across ? 0 : 1, dc = across ? 1 : 0;
    int er = r + dr * (L - 1), ec = c + dc * (L - 1);
    if (er >= n || ec >= n) return false;
    if (across) {
      if (rowUsed[r] + L > g->rowCount[r]) return false;
    } else if (colUsed[c] + L > g->colCount[c]) {
      return false;
    }
    for (int j = 0; j < L; j++) {
      int rr = r + dr * j, cc = c + dc * j, i = rr * n + cc;
      if (occ[i] || block[i]) return false;
      uint8_t gv = g->given[i];
      if (gv == bg::kWater) return false;
      if (gv != bg::kNone && gv != pieceAt(L, j, across)) return false;
      if (across ? colUsed[cc] + 1 > g->colCount[cc] : rowUsed[rr] + 1 > g->rowCount[rr]) return false;
    }
    // no given piece in the ship's surroundings
    for (int rr = r - 1; rr <= er + 1; rr++)
      for (int cc = c - 1; cc <= ec + 1; cc++) {
        if (rr < 0 || rr >= n || cc < 0 || cc >= n) continue;
        if (rr >= r && rr <= er && cc >= c && cc <= ec) continue;
        if (bg::isShip(g->given[rr * n + cc])) return false;
      }
    return true;
  }

  void lay(int L, int r, int c, bool across, int d) {
    int dr = across ? 0 : 1, dc = across ? 1 : 0;
    int er = r + dr * (L - 1), ec = c + dc * (L - 1);
    for (int rr = r - 1; rr <= er + 1; rr++)
      for (int cc = c - 1; cc <= ec + 1; cc++)
        if (rr >= 0 && rr < n && cc >= 0 && cc < n) block[rr * n + cc] += d;
    for (int j = 0; j < L; j++) {
      int rr = r + dr * j, cc = c + dc * j;
      occ[rr * n + cc] = d > 0;
      rowUsed[rr] += d, colUsed[cc] += d;
    }
  }

  // Can the rest still be laid? Room in every line, and every uncovered given piece free.
  bool hopeful() const {
    for (int k = 0; k < n; k++) {
      int needR = g->rowCount[k] - rowUsed[k], needC = g->colCount[k] - colUsed[k], freeR = 0, freeC = 0;
      if (!needR && !needC) continue;
      for (int j = 0; j < n; j++) {
        int a = k * n + j, b = j * n + k;
        freeR += !block[a] && g->given[a] != bg::kWater;
        freeC += !block[b] && g->given[b] != bg::kWater;
      }
      if (needR > freeR || needC > freeC) return false;
    }
    for (int i = 0; i < n * n; i++)
      if (bg::isShip(g->given[i]) && !occ[i] && block[i]) return false;
    return true;
  }

  void search(int k) {
    if (found >= limit || outOfBudget) return;
    if (++nodes > budget) {
      outOfBudget = true;
      return;
    }
    if (k == ships) {
      // every row and column is full (the counts add up to the fleet) and every given piece covered
      for (int i = 0; i < n * n; i++)
        if (bg::isShip(g->given[i]) && !occ[i]) return;
      if (found < 2)
        for (int i = 0; i < n * n; i++) sol[found][i] = occ[i];
      found++;
      return;
    }
    int L = len[k];
    int from = (k > 0 && len[k - 1] == L) ? lastPos[k - 1] + 1 : 0;
    for (int pos = from; pos < 2 * n * n; pos++) {
      bool across = pos < n * n;
      if (L == 1 && !across) break;  // a one-square ship lies only one way
      int at = pos % (n * n), r = at / n, c = at % n;
      if (!fits(L, r, c, across)) continue;
      lay(L, r, c, across, +1);
      lastPos[k] = pos;
      if (hopeful()) search(k + 1);
      lay(L, r, c, across, -1);
      if (found >= limit || outOfBudget) return;
    }
  }

  // Solutions of the puzzle, counted up to `limit`; -1 when it took more than `budget` steps.
  int run(const bg::Game &game, int lim, uint32_t bud) {
    g = &game, n = game.n, limit = lim, budget = bud;
    const bg::Size &z = bg::kSize[game.level];
    ships = z.ships;
    for (int k = 0; k < ships; k++) len[k] = z.len[k];
    for (int i = 0; i < bg::kMaxCells; i++) occ[i] = block[i] = 0;
    for (int k = 0; k < bg::kMaxN; k++) rowUsed[k] = colUsed[k] = 0;
    found = 0, nodes = 0, outOfBudget = false;
    if (hopeful()) search(0);
    return outOfBudget ? -1 : found;
  }
};

// An independent search: square by square in reading order, ship or water, keeping every line's
// count, no ship touching another at a corner, no bend, no ship longer than four, the givens'
// pieces; a whole grid then must be the size's fleet with the given pieces. Counts up to 2.
struct Brute {
  const bg::Game *g;
  int n, found;
  uint8_t s[bg::kMaxCells];
  int rowLeft[bg::kMaxN], colLeft[bg::kMaxN], rowFree[bg::kMaxN], colFree[bg::kMaxN];
  bool at(int r, int c) const { return r >= 0 && r < n && c >= 0 && c < n && s[r * n + c]; }
  void go(int i) {
    if (found >= 2) return;
    if (i == n * n) {
      if (!isFleet(s, g->level)) return;
      for (int k = 0; k < n * n; k++)
        if (g->given[k] != bg::kNone && bg::pieceOf(s, n, k / n, k % n) != g->given[k]) return;
      found++;
      return;
    }
    int r = i / n, c = i % n;
    for (int v = 0; v < 2; v++) {
      uint8_t gv = g->given[i];
      if (v && gv == bg::kWater) continue;
      if (!v && bg::isShip(gv)) continue;
      if (v && (!rowLeft[r] || !colLeft[c])) continue;
      if (!v && (rowLeft[r] > rowFree[r] - 1 || colLeft[c] > colFree[c] - 1)) continue;
      if (v && (at(r - 1, c - 1) || at(r - 1, c + 1))) continue;
      if (v && at(r, c - 1) && at(r - 1, c)) continue;
      if (v) {  // no run longer than four
        int a = 0, b = 0;
        while (at(r, c - 1 - a)) a++;
        while (at(r - 1 - b, c)) b++;
        if (a >= 4 || b >= 4) continue;
      }
      s[i] = (uint8_t)v;
      rowFree[r]--, colFree[c]--;
      rowLeft[r] -= v, colLeft[c] -= v;
      go(i + 1);
      rowFree[r]++, colFree[c]++;
      rowLeft[r] += v, colLeft[c] += v;
      s[i] = 0;
    }
  }
  int run(const bg::Game &game) {
    g = &game, n = game.n, found = 0;
    std::memset(s, 0, sizeof s);
    for (int k = 0; k < n; k++) rowLeft[k] = game.rowCount[k], colLeft[k] = game.colCount[k], rowFree[k] = colFree[k] = n;
    go(0);
    return found;
  }
};

static void testPuzzles() {
  static const int kMany[bg::kSizes] = {300, 200, 150}, kBrute[bg::kSizes] = {100, 20, 0};
  static const char *const kNames[] = {"easy", "medium", "hard"};
  for (int diff = 0; diff < bg::kDifficulties; diff++)
  for (int level = 0; level < bg::kSizes; level++) {
    const bg::Size &z = bg::kSize[level];
    int segs = 0;
    for (int k = 0; k < z.ships; k++) segs += z.len[k];
    uint32_t maxNodes = 0;
    double totalMs = 0, maxMs = 0;
    int totalGivens = 0, maxGivens = 0, minGivens = 99, bruteRuns = 0, longProofs = 0, byRules = 0;
    for (int t = 0; t < kMany[level]; t++) {
      static bg::Game g;
      auto t0 = std::chrono::steady_clock::now();
      bg::start(g, level, diff, 1000u * (level + 1) + (uint32_t)t * 7919u + 1 + 100000u * (uint32_t)diff, solver());
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      totalMs += ms, maxMs = std::max(maxMs, ms), maxNodes = std::max(maxNodes, g.solverNodes);
      CHECK(g.n == z.n && g.level == level && g.difficulty == diff);
      CHECK(isFleet(g.ship, level));
      int rs = 0, cs = 0;
      for (int k = 0; k < g.n; k++) {
        rs += g.rowCount[k], cs += g.colCount[k];
        int a = 0, b = 0;
        for (int j = 0; j < g.n; j++) a += g.ship[k * g.n + j], b += g.ship[j * g.n + k];
        CHECK(a == g.rowCount[k] && b == g.colCount[k]);
      }
      CHECK(rs == segs && cs == segs);
      int givens = 0;
      for (int i = 0; i < bg::cells(g); i++) {
        if (g.given[i] == bg::kNone) {
          CHECK(g.mark[i] == bg::kUnknown);
          continue;
        }
        givens++;
        CHECK(g.given[i] == bg::pieceOf(g.ship, g.n, i / g.n, i % g.n));
        CHECK(g.mark[i] == (bg::isShip(g.given[i]) ? bg::kShip : bg::kSea));
      }
      totalGivens += givens, maxGivens = std::max(maxGivens, givens), minGivens = std::min(minGivens, givens);
      bg::Solver &s = solver();
      CHECK(s.run(g, 2, 50000000) == 1);
      CHECK(std::memcmp(s.sol[0], g.ship, bg::cells(g)) == 0);
      static PlaceSolver p;  // the other way round: lay ships, not squares
      CHECK(p.run(g, 2, 50000000) == 1);
      CHECK(std::memcmp(p.sol[0], g.ship, bg::cells(g)) == 0);
      // Easy and Medium: the rules alone decide every square, and each Medium given is needed for that.
      int left = s.byRules(g);
      if (left == 0) byRules++;
      if (diff != bg::kHard) CHECK(left == 0);
      if (diff == bg::kMedium && t < 30)
        for (int i = 0; i < bg::cells(g); i++) {
          if (g.given[i] == bg::kNone) continue;
          static bg::Game h;
          h = g;
          h.given[i] = bg::kNone;
          CHECK(s.byRules(h) != 0);
        }
      // Hard: givens the solver didn't need, kept when the trimming's steps ran out: counted, to watch.
      if (diff == bg::kHard && t < 30)
        for (int i = 0; i < bg::cells(g); i++) {
          if (g.given[i] == bg::kNone) continue;
          static bg::Game h;
          h = g;
          h.given[i] = bg::kNone;
          if (s.run(h, 2, 50000000) == 1) longProofs++;  // kept: the trimming ran out of steps, or the proof is long
        }
      if (t < kBrute[level]) {
        static Brute b;
        CHECK(b.run(g) == 1);
        bruteRuns++;
      }
    }
    std::printf("  %-6s %dx%d: %d puzzles, by the rules alone %d, givens %d..%d (mean %.1f), made in %.2f ms mean, "
                "%.2f ms most, solver steps %u most; %d checked by brute force; %d givens kept only for a long proof\n",
                kNames[diff], z.n, z.n, kMany[level], byRules, minGivens, maxGivens, (double)totalGivens / kMany[level],
                totalMs / kMany[level], maxMs, maxNodes, bruteRuns, longProofs);
  }
}

static void testSameSeedSamePuzzle() {
  static bg::Game a, b;
  for (int level = 0; level < bg::kSizes; level++) {
    bg::start(a, level, bg::kMedium, 4242, solver()), bg::start(b, level, bg::kMedium, 4242, solver());
    CHECK(std::memcmp(a.ship, b.ship, sizeof a.ship) == 0 && std::memcmp(a.given, b.given, sizeof a.given) == 0);
    bg::start(b, level, bg::kMedium, 4243, solver());
    CHECK(std::memcmp(a.ship, b.ship, sizeof a.ship) != 0);
  }
}

static void testPieces() {
  // A row: a one-square ship, a gap, a three-square ship.
  uint8_t s[16] = {1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0};
  CHECK(bg::pieceOf(s, 4, 0, 0) == bg::kSingle);
  CHECK(bg::pieceOf(s, 4, 0, 1) == bg::kWater);
  CHECK(bg::pieceOf(s, 4, 2, 0) == bg::kLeft);
  CHECK(bg::pieceOf(s, 4, 2, 1) == bg::kMiddle);
  CHECK(bg::pieceOf(s, 4, 2, 2) == bg::kRight);
  uint8_t v[9] = {0, 1, 0, 0, 1, 0, 0, 0, 0};
  CHECK(bg::pieceOf(v, 3, 0, 1) == bg::kTop);
  CHECK(bg::pieceOf(v, 3, 1, 1) == bg::kBottom);
}

static void testPlaying() {
  static bg::Game g;
  bg::start(g, 0, bg::kMedium, 777, solver());
  int n = g.n, free = -1, given = -1;
  for (int i = 0; i < bg::cells(g); i++) {
    if (g.given[i] == bg::kNone && free < 0) free = i;
    if (g.given[i] != bg::kNone && given < 0) given = i;
  }
  CHECK(free >= 0);
  // taps go blank, water, ship, blank
  CHECK(bg::tap(g, free) && g.mark[free] == bg::kSea);
  CHECK(bg::tap(g, free) && g.mark[free] == bg::kShip);
  CHECK(bg::tap(g, free) && g.mark[free] == bg::kUnknown);
  if (given >= 0) {
    uint8_t was = g.mark[given];
    CHECK(!bg::tap(g, given) && g.mark[given] == was);
  }
  CHECK(!bg::tap(g, -1) && !bg::tap(g, bg::cells(g)));
  CHECK(!bg::solved(g));
  // Played to the end with `next`: never more steps than squares, then solved.
  int steps = 0;
  uint8_t m = 0;
  for (int i; (i = bg::nextSquare(g, m)) >= 0 && steps < 200; steps++) CHECK(bg::setMark(g, i, m));
  CHECK(bg::solved(g) && steps <= bg::cells(g));
  int found[5];
  bg::shipsFound(g, found);  // blank water doesn't close a ship, so not all are found yet
  // every row's ships are marked: its count fills it with water; then the fleet shows whole
  for (int r = 0; r < n; r++) {
    CHECK(bg::rowShips(g, r) == g.rowCount[r]);
    CHECK(bg::rowFillable(g, r) == (bg::rowUnknown(g, r) > 0));
    bg::fillRow(g, r);
    CHECK(!bg::rowFillable(g, r) && !bg::rowUnknown(g, r));
  }
  CHECK(bg::solved(g));
  bg::shipsFound(g, found);
  const bg::Size &z = bg::kSize[0];
  int want[5] = {};
  for (int k = 0; k < z.ships; k++) want[z.len[k]]++;
  for (int L = 1; L <= 4; L++) CHECK(found[L] == want[L]);
  // with everything marked, each ship's square is drawn as the piece it is
  for (int i = 0; i < bg::cells(g); i++)
    if (g.ship[i]) CHECK(bg::markedPiece(g, i / n, i % n) == bg::pieceOf(g.ship, n, i / n, i % n));
  // a wrong ship mark: not solved, and `next` points at it to take it off
  int sea = -1;
  for (int i = 0; i < bg::cells(g) && sea < 0; i++)
    if (!g.ship[i] && g.given[i] == bg::kNone) sea = i;
  CHECK(sea >= 0 && bg::setMark(g, sea, bg::kShip) && !bg::solved(g));
  CHECK(bg::nextSquare(g, m) == sea && m == bg::kSea);
  // a column with a wrong ship over its count isn't fillable
  CHECK(!bg::colFillable(g, sea % n));
}

static void testMarkedPiece() {
  static bg::Game g;
  bg::start(g, 0, bg::kMedium, 31337, solver());
  for (int i = 0; i < bg::cells(g); i++) g.given[i] = bg::kNone, g.mark[i] = bg::kUnknown;
  // a lone ship mark in the open: shape not known yet
  CHECK(bg::setMark(g, 2 * 6 + 2, bg::kShip) && bg::markedPiece(g, 2, 2) == bg::kNone);
  // water all round: a one-square ship
  for (int i : {1 * 6 + 2, 3 * 6 + 2, 2 * 6 + 1, 2 * 6 + 3}) bg::setMark(g, i, bg::kSea);
  CHECK(bg::markedPiece(g, 2, 2) == bg::kSingle);
  // in the corner, a ship going right, closed by the edge on the left: its left end
  bg::setMark(g, 0, bg::kShip), bg::setMark(g, 1, bg::kShip);
  CHECK(bg::markedPiece(g, 0, 0) == bg::kLeft);
  CHECK(bg::markedPiece(g, 0, 1) == bg::kNone);  // its right isn't closed yet
  bg::setMark(g, 2, bg::kSea);
  CHECK(bg::markedPiece(g, 0, 1) == bg::kRight);
  int found[5];
  bg::shipsFound(g, found);
  CHECK(found[1] == 1 && found[2] == 0);  // the two-square ship's underside isn't water yet
  bg::setMark(g, 6, bg::kSea), bg::setMark(g, 7, bg::kSea);
  bg::shipsFound(g, found);
  CHECK(found[1] == 1 && found[2] == 1);
}

static void testDemo() {
  static bg::Game a, b;
  for (int level = 0; level < bg::kSizes; level++) {
    bg::demo(a, level, solver()), bg::demo(b, level, solver());
    CHECK(std::memcmp(a.mark, b.mark, sizeof a.mark) == 0 && !bg::solved(a));
    // its marks are right: ships on ships, water off them
    for (int i = 0; i < bg::cells(a); i++)
      if (a.mark[i] != bg::kUnknown) CHECK((a.mark[i] == bg::kShip) == (a.ship[i] != 0));
  }
}

// Hints: following them (a wrong mark taken off, else the square marked as the hint says)
// always solves the puzzle; every hint agrees with the answer; most steps come from a rule.
static void testHints() {
  static bg::Game g;
  int steps = 0, byRule = 0, tries = 0, wrongs = 0;
  for (int diff = 0; diff < bg::kDifficulties; diff++)
  for (int level = 0; level < bg::kSizes; level++)
    for (int t = 0; t < 20; t++) {
      bg::start(g, level, diff, 555u + (uint32_t)t * 101u + (uint32_t)level + 7777u * (uint32_t)diff, solver());
      // a few wrong marks to begin with
      int put = 0;
      for (int i = 0; i < bg::cells(g) && put < 2; i++)
        if (g.given[i] == bg::kNone && !g.ship[i] && (i * 7 + t) % 11 == 0) bg::setMark(g, i, bg::kShip), put++;
      int k = 0;
      for (; k < 2 * bg::cells(g) && !bg::solved(g); k++) {
        bg::Hint h = bg::hint(g, solver());
        CHECK(h.cell >= 0 && h.cell < bg::cells(g) && g.given[h.cell] == bg::kNone);
        if (h.cell < 0) break;
        CHECK((h.mark == bg::kShip) == (g.ship[h.cell] != 0));
        if (h.rule == bg::kRuleWrong) {
          CHECK(g.mark[h.cell] != bg::kUnknown && g.mark[h.cell] != h.mark);
          wrongs++;
          bg::setMark(g, h.cell, bg::kUnknown);
        } else {
          CHECK(g.mark[h.cell] == bg::kUnknown);
          (h.rule == bg::kRuleTry ? tries : byRule)++;
          if (diff != bg::kHard) CHECK(h.rule != bg::kRuleTry);  // Easy and Medium: never a guess
          bg::setMark(g, h.cell, h.mark);
        }
        steps++;
      }
      CHECK(bg::solved(g));
    }
  CHECK(wrongs > 0 && byRule > 10 * tries);
  std::printf("  hints: %d steps to solve 180 puzzles (60 a difficulty): %d by a rule, %d a guess, %d wrong marks\n", steps, byRule, tries, wrongs);
}

int main() {
  testPieces();
  testPlaying();
  testMarkedPiece();
  testSameSeedSamePuzzle();
  testDemo();
  testHints();
  testPuzzles();
  std::printf("bimarugrid: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
