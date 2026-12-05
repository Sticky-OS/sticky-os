// Bimaru (battleship solitaire): a fleet hidden in a square grid. The numbers beside each row
// and above each column say how many of its squares are ships; ships lie straight, across or
// down, and never touch, not even at a corner. A few squares are given: water, or a piece of a
// ship whose shape says which way it goes on. Find the whole fleet.
//
// Pure: no screen, no Arduino; tested on the computer by firmware/test/games/test_bimarugrid.cpp.
// games_bimaru.ino draws it and takes the taps.
//
// A puzzle is made from a seed: the fleet laid at random, then squares given one at a time
// (where two solutions still differ) until the solver finds only one solution, then givens
// taken away again while it stays the only one (as far as the solver can tell within its budget,
// which keeps the puzzles to ones a player can reason out). So every puzzle has exactly one answer.
//
// A square's id is row * n + col.
#pragma once
#include <stdint.h>
#include <string.h>
#include <initializer_list>

// The board's build optimises for size (-Os); the solver is built for speed, which makes a puzzle much quicker to make.
#pragma GCC push_options
#pragma GCC optimize("O2")

namespace bimarugrid {

static const int kMaxN = 10, kMaxCells = kMaxN * kMaxN, kMaxShips = 10;

struct Size {
  uint8_t n, ships;
  uint8_t len[kMaxShips];  // longest first
};
// Small 6 x 6 (10 ship squares), medium 8 x 8 (17), large 10 x 10 (the classic fleet, 20).
static const int kSizes = 3;
static const Size kSize[kSizes] = {
    {6, 6, {3, 2, 2, 1, 1, 1}},
    {8, 8, {4, 3, 3, 2, 2, 1, 1, 1}},
    {10, 10, {4, 3, 3, 2, 2, 2, 1, 1, 1, 1}},
};

// What a given square shows: water, or a ship's piece by its shape (Top: the ship goes on
// down from it; Left: on to the right; Single: a one-square ship).
enum Piece : uint8_t { kNone = 0, kWater, kSingle, kTop, kBottom, kLeft, kRight, kMiddle };
inline bool isShip(uint8_t p) { return p >= kSingle; }

// The player's mark on a square.
enum Mark : uint8_t { kUnknown = 0, kShip = 1, kSea = 2 };

struct Game {
  uint8_t level = 0, n = 6, difficulty = 1;  // level: the size (0..2); difficulty: kEasy..kHard
  uint8_t ship[kMaxCells] = {};   // the answer: 1 a ship's square
  uint8_t given[kMaxCells] = {};  // Piece: what the puzzle shows (kNone: nothing)
  uint8_t mark[kMaxCells] = {};   // Mark: the player's (a given square holds its own)
  uint8_t rowCount[kMaxN] = {}, colCount[kMaxN] = {};
  uint32_t solverNodes = 0;       // what making it took, for the tests and the serial port
};

inline int cells(const Game &g) { return g.n * g.n; }
inline bool inside(const Game &g, int r, int c) { return r >= 0 && r < g.n && c >= 0 && c < g.n; }

// ---- random numbers (xorshift32), so a seed always makes the same puzzle
inline uint32_t nextRandom(uint32_t &s) {
  if (!s) s = 0x9E3779B9u;
  s ^= s << 13, s ^= s >> 17, s ^= s << 5;
  return s;
}
inline int randomBelow(uint32_t &s, int n) { return n <= 1 ? 0 : (int)(nextRandom(s) % (uint32_t)n); }

// The piece square (r, c) of a ship grid is (ship: 1 a ship's square, row by row, n across).
inline uint8_t pieceOf(const uint8_t *ship, int n, int r, int c) {
  if (!ship[r * n + c]) return kWater;
  auto at = [&](int rr, int cc) { return rr >= 0 && rr < n && cc >= 0 && cc < n && ship[rr * n + cc]; };
  bool up = at(r - 1, c), down = at(r + 1, c), left = at(r, c - 1), right = at(r, c + 1);
  if ((up && down) || (left && right)) return kMiddle;
  if (down) return kTop;
  if (up) return kBottom;
  if (right) return kLeft;
  if (left) return kRight;
  return kSingle;
}

// ---------------------------------------------------------------- the solver
//
// Works the way a player does, then guesses only when stuck. Each square is unknown, ship or
// water; these are applied until nothing changes:
//   - the givens, and what a given piece says about its neighbours (a Top's square below is
//     ship, the rest around it water; a Middle goes on both ways, across or down);
//   - the squares touching a ship's square at a corner are water;
//   - a row or column with all its ships has water in the rest; one with just enough unknown
//     squares left has ships in them all;
//   - the fleet: a ship closed at both ends is found; more of a length than the fleet has, or a
//     run longer than the longest ship still to find, is impossible; a run as long as the
//     longest still to find is closed at its ends.
// Then it picks an unknown square (beside a ship part first) and tries ship, then water. A
// whole grid is checked against the fleet and the givens.

// A hint: the square, its mark, and why (the rule, and the row, column or ship length it's about).
enum Rule : uint8_t { kRuleWrong, kRuleGiven, kRuleCorner, kRuleRowDone, kRuleColDone, kRuleRowFill, kRuleColFill, kRuleFleet, kRuleTry };
struct Hint {
  int cell = -1;
  uint8_t mark = 0, rule = 0, line = 0;  // line: a row or column from 0, or a ship's length (kRuleFleet)
};

struct Solver {
  enum : uint8_t { U = 0, S = 1, W = 2 };
  static const int kMaxDepth = 32;  // guesses inside guesses: deeper counts as too long
  // The puzzle, copied in: the solver reads only its own memory (internal RAM on the board, while it runs).
  struct { uint8_t given[kMaxCells], rowCount[kMaxN], colCount[kMaxN]; } p, *g = &p;
  int n, found, limit, depth;
  uint8_t fleet[5];  // how many ships of each length (1..4)
  uint32_t nodes, budget;
  bool outOfBudget;
  uint8_t sol[2][kMaxCells];         // the first two solutions found (1 a ship's square)
  uint8_t st[kMaxDepth][kMaxCells];  // the grid at each guess (in internal RAM on the board while it runs: games_bimaru.ino)
  // For a hint: the first square a rule decides, and that rule (set before each rule is applied).
  Hint *note = nullptr;
  mutable uint8_t rule = 0, line = 0;

  // Sets square (r, c) of a to v: false when it already holds something else.
  bool set(uint8_t *a, int r, int c, uint8_t v, bool &changed) const {
    if (r < 0 || r >= n || c < 0 || c >= n) return v == W;  // off the grid is water
    uint8_t &x = a[r * n + c];
    if (x == v) return true;
    if (x != U) return false;
    x = v, changed = true;
    if (note && note->cell < 0) note->cell = r * n + c, note->mark = v == S ? kShip : kSea, note->rule = rule, note->line = line;
    return true;
  }
  bool shipAt(const uint8_t *a, int r, int c) const { return r >= 0 && r < n && c >= 0 && c < n && a[r * n + c] == S; }
  bool closedAt(const uint8_t *a, int r, int c) const { return r < 0 || r >= n || c < 0 || c >= n || a[r * n + c] == W; }

  // Settles the puzzle by the rules alone, from nothing marked (in st[0]): how many squares are
  // left undecided (0: solved without a guess), or -1 on a contradiction.
  int byRules(const Game &game) {
    load(game);
    note = nullptr, nodes = 1;
    uint8_t *a = st[0];
    for (int i = 0; i < n * n; i++) a[i] = U;
    if (!settle(a)) return -1;
    int left = 0;
    for (int i = 0; i < n * n; i++) left += a[i] == U;
    return left;
  }

  // What a given piece says about its neighbours.
  bool piece(uint8_t *a, int r, int c, uint8_t p, bool &ch) const {
    // the sides that go on (ship) and the ones that don't (water): up, down, left, right
    int on = 0;
    switch (p) {
      case kSingle: on = 0; break;
      case kTop: on = 2; break;
      case kBottom: on = 1; break;
      case kLeft: on = 8; break;
      case kRight: on = 4; break;
      case kMiddle: {
        bool across = closedAt(a, r - 1, c) || closedAt(a, r + 1, c) || shipAt(a, r, c - 1) || shipAt(a, r, c + 1);
        bool down = closedAt(a, r, c - 1) || closedAt(a, r, c + 1) || shipAt(a, r - 1, c) || shipAt(a, r + 1, c);
        if (across && down) return false;
        if (!across && !down) return true;
        on = across ? 12 : 3;
        break;
      }
      default: return true;
    }
    return set(a, r - 1, c, on & 1 ? S : W, ch) && set(a, r + 1, c, on & 2 ? S : W, ch) && set(a, r, c - 1, on & 4 ? S : W, ch) &&
           set(a, r, c + 1, on & 8 ? S : W, ch);
  }

  // One pass of every rule: false on a contradiction.
  bool pass(uint8_t *a, bool &ch) const {
    for (int i = 0; i < n * n; i++) {
      uint8_t gv = g->given[i];
      int r = i / n, c = i % n;
      rule = kRuleGiven;
      if (gv == kWater && !set(a, r, c, W, ch)) return false;
      if (isShip(gv) && (!set(a, r, c, S, ch) || !piece(a, r, c, gv, ch))) return false;
      rule = kRuleCorner;
      if (a[i] == S && !(set(a, r - 1, c - 1, W, ch) && set(a, r - 1, c + 1, W, ch) &&
                         set(a, r + 1, c - 1, W, ch) && set(a, r + 1, c + 1, W, ch)))
        return false;
    }
    for (int k = 0; k < n; k++)
      for (int across = 0; across < 2; across++) {
        int ships = 0, unknown = 0, want = across ? g->rowCount[k] : g->colCount[k];
        for (int j = 0; j < n; j++) {
          uint8_t v = across ? a[k * n + j] : a[j * n + k];
          ships += v == S, unknown += v == U;
        }
        if (ships > want || ships + unknown < want) return false;
        if (!unknown || (ships != want && ships + unknown != want)) continue;
        uint8_t v = ships == want ? W : S;
        rule = ships == want ? (across ? kRuleRowDone : kRuleColDone) : (across ? kRuleRowFill : kRuleColFill), line = (uint8_t)k;
        for (int j = 0; j < n; j++) set(a, across ? k : j, across ? j : k, v, ch);
      }
    // The fleet: runs of ship squares (straight: the corner rule keeps them so).
    int whole[5] = {}, most = 0;
    for (int i = 0; i < n * n; i++) {
      int r = i / n, c = i % n;
      if (a[i] != S || shipAt(a, r - 1, c) || shipAt(a, r, c - 1)) continue;  // not a run's start
      int dr = shipAt(a, r + 1, c) ? 1 : 0, dc = 1 - dr, L = 1;
      while (shipAt(a, r + dr * L, c + dc * L)) L++;
      if (L > 4) return false;
      bool closed = closedAt(a, r - dr, c - dc) && closedAt(a, r + dr * L, c + dc * L);
      if (L == 1) closed = closed && closedAt(a, r - dc, c - dr) && closedAt(a, r + dc, c + dr);
      if (closed && ++whole[L] > fleet[L]) return false;
    }
    for (int L = 4; L >= 1 && !most; L--)
      if (whole[L] < fleet[L]) most = L;
    // Open runs: none longer than the longest ship to find; one as long is closed.
    for (int i = 0; i < n * n; i++) {
      int r = i / n, c = i % n;
      if (a[i] != S || shipAt(a, r - 1, c) || shipAt(a, r, c - 1)) continue;
      int dr = shipAt(a, r + 1, c) ? 1 : 0, dc = 1 - dr, L = 1;
      while (shipAt(a, r + dr * L, c + dc * L)) L++;
      bool closed = closedAt(a, r - dr, c - dc) && closedAt(a, r + dr * L, c + dc * L);
      if (L == 1) closed = closed && closedAt(a, r - dc, c - dr) && closedAt(a, r + dc, c + dr);
      if (closed) continue;
      if (L > most) return false;
      if (L == most) {
        rule = kRuleFleet, line = (uint8_t)L;
        if (!set(a, r - dr, c - dc, W, ch) || !set(a, r + dr * L, c + dc * L, W, ch)) return false;
        if (L == 1 && (!set(a, r - dc, c - dr, W, ch) || !set(a, r + dc, c + dr, W, ch))) return false;
      }
    }
    return true;
  }

  bool settle(uint8_t *a) const {
    for (bool ch = true; ch;) {
      ch = false;
      if (!pass(a, ch)) return false;
    }
    return true;
  }

  // A whole grid: the fleet exactly, the givens' pieces.
  bool whole(const uint8_t *a) const {
    int count[5] = {};
    for (int i = 0; i < n * n; i++) {
      int r = i / n, c = i % n;
      if (a[i] != S || shipAt(a, r - 1, c) || shipAt(a, r, c - 1)) continue;
      int dr = shipAt(a, r + 1, c) ? 1 : 0, dc = 1 - dr, L = 1;
      while (shipAt(a, r + dr * L, c + dc * L)) L++;
      if (L > 4) return false;
      count[L]++;
    }
    for (int L = 1; L <= 4; L++)
      if (count[L] != fleet[L]) return false;
    uint8_t ship[kMaxCells];
    for (int i = 0; i < n * n; i++) ship[i] = a[i] == S;
    for (int i = 0; i < n * n; i++)
      if (g->given[i] != kNone && pieceOf(ship, n, i / n, i % n) != g->given[i]) return false;
    return true;
  }

  void search(int d) {
    if (found >= limit || outOfBudget) return;
    if (++nodes > budget || d >= kMaxDepth) {
      outOfBudget = true;
      return;
    }
    uint8_t *a = st[d];
    if (!settle(a)) return;
    // the unknown square to guess: beside a ship's square if there is one, else the first
    int pick = -1;
    for (int i = 0; i < n * n && pick < 0; i++) {
      int r = i / n, c = i % n;
      if (a[i] == U && (shipAt(a, r - 1, c) || shipAt(a, r + 1, c) || shipAt(a, r, c - 1) || shipAt(a, r, c + 1))) pick = i;
    }
    for (int i = 0; i < n * n && pick < 0; i++)
      if (a[i] == U) pick = i;
    if (pick < 0) {
      if (!whole(a)) return;
      if (found < 2)
        for (int i = 0; i < n * n; i++) sol[found][i] = a[i] == S;
      found++;
      return;
    }
    for (uint8_t v : {S, W}) {
      for (int i = 0; i < n * n; i++) st[d + 1][i] = a[i];
      st[d + 1][pick] = v;
      search(d + 1);
      if (found >= limit || outOfBudget) return;
    }
  }

  // Solutions of the puzzle, counted up to `limit`; -1 when it took more than `budget` steps.
  void load(const Game &game) {
    g = &p, n = game.n;
    for (int i = 0; i < kMaxCells; i++) p.given[i] = game.given[i];
    for (int k = 0; k < kMaxN; k++) p.rowCount[k] = game.rowCount[k], p.colCount[k] = game.colCount[k];
    const Size &z = kSize[game.level];
    for (int L = 0; L < 5; L++) fleet[L] = 0;
    for (int k = 0; k < z.ships; k++) fleet[z.len[k]]++;
  }

  int run(const Game &game, int lim, uint32_t bud) {
    load(game);
    limit = lim, budget = bud, note = nullptr;
    for (int i = 0; i < kMaxCells; i++) st[0][i] = U;
    found = 0, nodes = 0, outOfBudget = false;
    search(0);
    return outOfBudget ? -1 : found;
  }
};

// The steps the solver may take on one question while a puzzle is made, and on taking givens
// away in all (a step is about 90 us on the board: a 10 x 10 takes 0.15 s or so, rarely up to about 1 s).
static const uint32_t kBudget = 3000, kTrimBudget = 3000;

// ---------------------------------------------------------------- making a puzzle

inline void countLines(Game &g) {
  for (int k = 0; k < g.n; k++) g.rowCount[k] = g.colCount[k] = 0;
  for (int r = 0; r < g.n; r++)
    for (int c = 0; c < g.n; c++)
      if (g.ship[r * g.n + c]) g.rowCount[r]++, g.colCount[c]++;
}

// The fleet laid at random, ships apart.
inline void layFleet(Game &g, uint32_t &rng) {
  const Size &z = kSize[g.level];
  int n = g.n;
  for (;;) {
    for (int i = 0; i < kMaxCells; i++) g.ship[i] = 0;
    bool ok = true;
    for (int k = 0; k < z.ships && ok; k++) {
      int L = z.len[k];
      ok = false;
      for (int tries = 0; tries < 300 && !ok; tries++) {
        bool across = randomBelow(rng, 2);
        int r = randomBelow(rng, across ? n : n - L + 1), c = randomBelow(rng, across ? n - L + 1 : n);
        int er = across ? r : r + L - 1, ec = across ? c + L - 1 : c;
        bool clear = true;
        for (int rr = r - 1; rr <= er + 1 && clear; rr++)
          for (int cc = c - 1; cc <= ec + 1 && clear; cc++)
            if (rr >= 0 && rr < n && cc >= 0 && cc < n && g.ship[rr * n + cc]) clear = false;
        if (!clear) continue;
        for (int j = 0; j < L; j++) g.ship[(across ? r : r + j) * n + (across ? c + j : c)] = 1;
        ok = true;
      }
    }
    if (ok) return;
  }
}

// Gives square i: its piece, or water.
inline void give(Game &g, int i) { g.given[i] = pieceOf(g.ship, g.n, i / g.n, i % g.n); }

// The difficulties. Easy and Medium are solved by the rules alone (the hints' rules: pieces,
// corners, full lines, the fleet), never a guess; Easy has a few givens more. Hard has just
// enough givens for one solution, which may take trying a square out.
enum Difficulty : uint8_t { kEasy = 0, kMedium = 1, kHard = 2 };
static const int kDifficulties = 3;

inline void shuffle(int *v, int m, uint32_t &rng) {
  for (int i = m - 1; i > 0; i--) {
    int j = randomBelow(rng, i + 1), t = v[i];
    v[i] = v[j], v[j] = t;
  }
}

// Easy and Medium: squares given (ships' first) until the rules alone decide every square, then
// the givens the rules don't need taken away; Easy then gets a few more back.
inline void makeByRules(Game &g, uint32_t &rng, Solver &s) {
  int n2 = cells(g);
  for (;;) {
    int left = s.byRules(g);
    g.solverNodes += s.nodes;
    if (left == 0) break;
    auto open = [&](int i) { return left < 0 ? g.given[i] == kNone : s.st[0][i] == Solver::U; };
    int ships = 0, others = 0;
    for (int i = 0; i < n2; i++)
      if (open(i)) (g.ship[i] ? ships : others)++;
    bool wantShip = ships > 0;
    int nth = randomBelow(rng, wantShip ? ships : others), pick = -1;
    for (int i = 0; i < n2 && pick < 0; i++)
      if (open(i) && (g.ship[i] != 0) == wantShip && !nth--) pick = i;
    if (pick < 0) break;  // can't be: the givens are the fleet's own
    give(g, pick);
  }
  int order[kMaxCells], m = 0;
  for (int i = 0; i < n2; i++)
    if (g.given[i] != kNone) order[m++] = i;
  shuffle(order, m, rng);
  for (int k = 0; k < m; k++) {
    uint8_t was = g.given[order[k]];
    g.given[order[k]] = kNone;
    if (s.byRules(g) != 0) g.given[order[k]] = was;
    g.solverNodes += s.nodes;
  }
  if (g.difficulty != kEasy) return;
  // Easy: a few more, ships' squares and water in turn (2 on 6 x 6, 3 on 8 x 8, 4 on 10 x 10)
  for (int extra = g.n / 2 - 1, k = 0; extra > 0 && k < 8; k++) {
    int want = k % 2 == 0, count = 0;
    for (int i = 0; i < n2; i++) count += g.given[i] == kNone && (g.ship[i] != 0) == want;
    if (!count) continue;
    int nth = randomBelow(rng, count);
    for (int i = 0; i < n2; i++)
      if (g.given[i] == kNone && (g.ship[i] != 0) == want && !nth--) {
        give(g, i);
        break;
      }
    extra--;
  }
}

// s: the solver's room (3.6 KB), kept by the caller (in internal RAM on the board while it works).
inline void start(Game &g, int level, int difficulty, uint32_t seed, Solver &s) {
  if (level < 0 || level >= kSizes) level = 0;
  if (difficulty < 0 || difficulty >= kDifficulties) difficulty = kMedium;
  g.level = (uint8_t)level, g.n = kSize[level].n, g.difficulty = (uint8_t)difficulty;
  uint32_t rng = seed ? seed : 1;
  layFleet(g, rng);
  countLines(g);
  for (int i = 0; i < kMaxCells; i++) g.given[i] = kNone, g.mark[i] = kUnknown;
  g.solverNodes = 0;
  int n2 = cells(g);
  if (difficulty != kHard) {
    makeByRules(g, rng, s);
    for (int i = 0; i < n2; i++)
      if (g.given[i] != kNone) g.mark[i] = isShip(g.given[i]) ? kShip : kSea;
    return;
  }
  // Give squares until there is one solution: where a second solution differs from the fleet,
  // preferring a ship's square (more telling than water).
  for (;;) {
    int found = s.run(g, 2, kBudget);
    g.solverNodes += s.nodes;
    if (found == 1) break;
    int pick = -1;
    if (found == 2) {
      bool differs = false;  // the solution that isn't the fleet
      for (int i = 0; i < n2; i++) differs |= s.sol[0][i] != g.ship[i];
      int other = differs ? 0 : 1;
      int ships = 0, waters = 0;
      for (int i = 0; i < n2; i++)
        if (s.sol[other][i] != g.ship[i]) (g.ship[i] ? ships : waters)++;
      bool wantShip = ships > 0;
      int nth = randomBelow(rng, wantShip ? ships : waters);
      for (int i = 0; i < n2 && pick < 0; i++)
        if (s.sol[other][i] != g.ship[i] && (g.ship[i] != 0) == wantShip && !nth--) pick = i;
    } else {  // too long to tell (or, impossibly, none): give a ship's square not given yet
      int left = 0;
      for (int i = 0; i < n2; i++) left += g.ship[i] && g.given[i] == kNone;
      if (!left) break;
      int nth = randomBelow(rng, left);
      for (int i = 0; i < n2 && pick < 0; i++)
        if (g.ship[i] && g.given[i] == kNone && !nth--) pick = i;
    }
    give(g, pick);
  }
  // Then take away the givens that aren't needed, in a random order.
  int order[kMaxCells], m = 0;
  for (int i = 0; i < n2; i++)
    if (g.given[i] != kNone) order[m++] = i;
  shuffle(order, m, rng);
  uint32_t trimmed = 0;
  for (int k = 0; k < m && trimmed < kTrimBudget; k++) {
    uint8_t was = g.given[order[k]];
    g.given[order[k]] = kNone;
    uint32_t left = kTrimBudget - trimmed;
    int found = s.run(g, 2, left < kBudget ? left : kBudget);
    g.solverNodes += s.nodes, trimmed += s.nodes;
    if (found != 1) g.given[order[k]] = was;
  }
  for (int i = 0; i < n2; i++)
    if (g.given[i] != kNone) g.mark[i] = isShip(g.given[i]) ? kShip : kSea;
}

// ---------------------------------------------------------------- playing

inline int givenCount(const Game &g) {
  int k = 0;
  for (int i = 0; i < cells(g); i++) k += g.given[i] != kNone;
  return k;
}

// The player's mark on square i: true when it changed (a given square never does).
inline bool setMark(Game &g, int i, uint8_t m) {
  if (i < 0 || i >= cells(g) || g.given[i] != kNone || g.mark[i] == m) return false;
  g.mark[i] = m;
  return true;
}

// A tap: blank, then water, then ship, then blank again.
inline bool tap(Game &g, int i) {
  if (i < 0 || i >= cells(g) || g.given[i] != kNone) return false;
  return setMark(g, i, g.mark[i] == kUnknown ? (uint8_t)kSea : g.mark[i] == kSea ? (uint8_t)kShip : (uint8_t)kUnknown);
}

inline int rowShips(const Game &g, int r) {
  int k = 0;
  for (int c = 0; c < g.n; c++) k += g.mark[r * g.n + c] == kShip;
  return k;
}
inline int colShips(const Game &g, int c) {
  int k = 0;
  for (int r = 0; r < g.n; r++) k += g.mark[r * g.n + c] == kShip;
  return k;
}
inline int rowUnknown(const Game &g, int r) {
  int k = 0;
  for (int c = 0; c < g.n; c++) k += g.mark[r * g.n + c] == kUnknown;
  return k;
}
inline int colUnknown(const Game &g, int c) {
  int k = 0;
  for (int r = 0; r < g.n; r++) k += g.mark[r * g.n + c] == kUnknown;
  return k;
}

// A line whose ships are all marked: its count may be tapped to fill the rest with water.
inline bool rowFillable(const Game &g, int r) { return rowShips(g, r) == g.rowCount[r] && rowUnknown(g, r) > 0; }
inline bool colFillable(const Game &g, int c) { return colShips(g, c) == g.colCount[c] && colUnknown(g, c) > 0; }
inline bool fillRow(Game &g, int r) {
  if (r < 0 || r >= g.n || !rowFillable(g, r)) return false;
  for (int c = 0; c < g.n; c++) setMark(g, r * g.n + c, g.mark[r * g.n + c] == kUnknown ? (uint8_t)kSea : g.mark[r * g.n + c]);
  return true;
}
inline bool fillCol(Game &g, int c) {
  if (c < 0 || c >= g.n || !colFillable(g, c)) return false;
  for (int r = 0; r < g.n; r++) setMark(g, r * g.n + c, g.mark[r * g.n + c] == kUnknown ? (uint8_t)kSea : g.mark[r * g.n + c]);
  return true;
}

// Solved: the ships marked are the fleet (squares left blank count as water).
inline bool solved(const Game &g) {
  for (int i = 0; i < cells(g); i++)
    if ((g.mark[i] == kShip) != (g.ship[i] != 0)) return false;
  return true;
}

// How a marked ship's square is drawn: its shape as far as the marks around it tell. A side
// is closed when it's the edge or marked water; kNone when it can't be told yet (a plain square).
inline uint8_t markedPiece(const Game &g, int r, int c) {
  int i = r * g.n + c;
  if (g.given[i] != kNone) return g.given[i];
  if (g.mark[i] != kShip) return kNone;
  auto ship = [&](int rr, int cc) { return inside(g, rr, cc) && g.mark[rr * g.n + cc] == kShip; };
  auto closed = [&](int rr, int cc) { return !inside(g, rr, cc) || g.mark[rr * g.n + cc] == kSea; };
  bool up = ship(r - 1, c), down = ship(r + 1, c), left = ship(r, c - 1), right = ship(r, c + 1);
  if ((up && down) || (left && right)) return kMiddle;
  if (down && closed(r - 1, c)) return kTop;
  if (up && closed(r + 1, c)) return kBottom;
  if (right && closed(r, c - 1)) return kLeft;
  if (left && closed(r, c + 1)) return kRight;
  if (!up && !down && !left && !right && closed(r - 1, c) && closed(r + 1, c) && closed(r, c - 1) && closed(r, c + 1)) return kSingle;
  return kNone;
}

// The ships the marks show whole: a straight run of ship marks closed at both ends (edge or
// water) and along its sides. found[L] counts them by length (L 1..4; longer runs aren't ships).
inline void shipsFound(const Game &g, int found[5]) {
  for (int k = 0; k < 5; k++) found[k] = 0;
  int n = g.n;
  auto ship = [&](int r, int c) { return inside(g, r, c) && g.mark[r * n + c] == kShip; };
  auto closed = [&](int r, int c) { return !inside(g, r, c) || g.mark[r * n + c] == kSea; };
  for (int r = 0; r < n; r++)
    for (int c = 0; c < n; c++) {
      if (!ship(r, c)) continue;
      bool across = ship(r, c + 1), down = ship(r + 1, c);
      if (ship(r, c - 1) || ship(r - 1, c) || (across && down)) continue;  // not a run's start
      int dr = down ? 1 : 0, dc = down ? 0 : 1, L = 0;
      bool whole = closed(r - dr, c - dc);
      while (ship(r + dr * L, c + dc * L)) {
        int rr = r + dr * L, cc = c + dc * L;
        // its sides: water or the edge
        if (!closed(rr + dc, cc + dr) || !closed(rr - dc, cc - dr)) whole = false;
        L++;
      }
      if (!closed(r + dr * L, c + dc * L)) whole = false;
      if (whole && L >= 1 && L <= 4) found[L]++;
    }
}

// A square to mark next and its mark: the first square, in reading order, not yet marked as
// the answer has it (-1 when solved). For the serial port's `game right` / `game wrong`.
inline int nextSquare(const Game &g, uint8_t &mark) {
  for (int i = 0; i < cells(g); i++) {
    if (g.ship[i] && g.mark[i] != kShip) return mark = kShip, i;
    if (!g.ship[i] && g.mark[i] == kShip) return mark = kSea, i;  // blank water is fine as it is
  }
  return -1;
}

// The next step, for the Hint button: a mark that's wrong first; else the first square the rules
// above decide from the givens and the player's marks (the simplest: the rules go from the
// pieces and corners to the lines to the fleet), with the rule; else, when only a guess would
// go on, a ship's square not marked yet (kRuleTry). cell -1: nothing left (solved). s: the
// solver's room, as for start().
inline Hint hint(const Game &g, Solver &s) {
  Hint h;
  int n2 = cells(g);
  for (int i = 0; i < n2; i++)
    if (g.mark[i] != kUnknown && (g.mark[i] == kShip) != (g.ship[i] != 0)) {
      h.cell = i, h.mark = g.ship[i] ? kShip : kSea, h.rule = kRuleWrong;
      return h;
    }
  s.load(g);
  uint8_t *a = s.st[0];
  for (int i = 0; i < n2; i++) a[i] = g.mark[i] == kShip ? Solver::S : g.mark[i] == kSea ? Solver::W : Solver::U;
  s.note = &h;
  for (bool ch = true; ch && h.cell < 0;) {
    ch = false;
    if (!s.pass(a, ch)) break;  // can't be, with right marks: then a plain step below
  }
  s.note = nullptr;
  // With every mark right, the rules only decide what the answer has: checked all the same.
  if (h.cell >= 0 && (h.mark == kShip) == (g.ship[h.cell] != 0)) return h;
  h = Hint();
  for (int i = 0; i < n2; i++)
    if (g.ship[i] && g.mark[i] != kShip) {
      h.cell = i, h.mark = kShip, h.rule = kRuleTry;
      return h;
    }
  return h;
}

// The screenshots' game (demo mode), the same every time: half the ships and the water beside
// them marked.
static const uint32_t kDemoSeed = 0xB1A4A001;
inline void demo(Game &g, int level, Solver &s) {
  start(g, level, kMedium, kDemoSeed + level, s);
  int n2 = cells(g), half = 0;
  for (int i = 0; i < n2; i++) half += g.ship[i];
  half /= 2;
  for (int i = 0; i < n2 && half > 0; i++)
    if (g.ship[i] && g.given[i] == kNone) g.mark[i] = kShip, half--;
  for (int i = 0; i < n2; i++) {
    if (g.ship[i] || g.given[i] != kNone) continue;
    int r = i / g.n, c = i % g.n;
    for (int dr = -1; dr <= 1; dr++)
      for (int dc = -1; dc <= 1; dc++)
        if (inside(g, r + dr, c + dc) && g.mark[(r + dr) * g.n + c + dc] == kShip && g.given[(r + dr) * g.n + c + dc] == kNone) g.mark[i] = kSea;
  }
}

}  // namespace bimarugrid

#pragma GCC pop_options
