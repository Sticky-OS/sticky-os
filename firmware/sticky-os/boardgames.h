// Four in a Row and Chess (games_four.ino, games_chess.ino): the parts that
// are plain logic, kept out of the tabs so the host can test them
// (firmware/test/games/test_boardgames.cpp). The rules themselves are
// CrossPlay's (src/crossplay), used as they are: this only wraps them.
#pragma once

#include <cstdint>
#include <cstring>

#include "src/crossplay/connectfour/ConnectFourCore.h"
#include "src/crossplay/connectfour/ConnectFourBrain.h"
#include "src/crossplay/chess/ChessCore.h"
#include "src/crossplay/chess/ChessEngine.h"
#include "chess_ai.h"

namespace boards {

// ======================================================================== how hard the board plays
//
// The one place to tune. Levels 0 easy, 1 medium, 2 hard (GameProgress's fourLevel, chessLevel).
//
// Four in a Row: how many plies ConnectFourBrain looks ahead. CrossPlay plays 7
// (connectfour::kDepth). Host, Apple M3: the worst reply at 7 is ~29 ms (the
// empty board); the ESP32-S3 at 240 MHz is guessed 15-30x slower, so ~0.9 s
// worst. 2 sees your next move (blocks a three, misses a double threat).
constexpr int kFourDepth[3] = {2, 4, connectfour::kDepth};

// Chess: seven difficulty levels from Novice (~400) to Expert (~1850+).
// Levels 0..2 use light depth 1-2 search with controlled randomness/noise so
// kids and beginners have approachable opponents. Levels 3..6 use Sticky OS's
// upgraded chessai engine (tapered PeSTO eval, quiescence search, iterative
// deepening, PSRAM transposition table, NMP, LMR, killers & history).
constexpr int kChessLevels = 7;

struct ChessLevelConfig {
  int depth;
  uint32_t nodeBudget;
  uint8_t randomPct;  // 0..100: probability of picking a uniform random legal move
  int noiseCp;        // centipawns within best score eligible for random selection (0 = deterministic)
  bool useUpgraded;   // true: chessai::search(); false: light CrossPlay search/noise path
};

constexpr ChessLevelConfig kChessConfig[kChessLevels] = {
    {1, 18000, 55, 250, false},  // 0 Novice (~400): frequent blunders
    {1, 18000, 20, 120, false},  // 1 Beginner (~700): occasional blunders, 1-ply tactics
    {2, 18000, 0, 40, false},    // 2 Easy (~950): 2-ply search with slight variety
    {3, 8000, 0, 0, true},       // 3 Medium (~1200): upgraded 3-ply + qsearch
    {4, 16000, 0, 0, true},      // 4 Hard (~1450): upgraded 4-ply + qsearch + TT
    {5, 28000, 0, 0, true},      // 5 Club (~1650): upgraded 5-ply + NMP/LMR
    {6, 45000, 0, 0, true},      // 6 Expert (~1850+): upgraded 6-ply + NMP/LMR (~2s on S3)
};
constexpr int kChessDepth[kChessLevels] = {1, 1, 2, 3, 4, 5, 6};
constexpr uint32_t kChessBudget[kChessLevels] = {18000, 18000, 18000, 8000, 16000, 28000, 45000};

inline int clampLevel(int level) { return level < 0 ? 0 : level > 2 ? 2 : level; }
inline int clampChessLevel(int level) { return level < 0 ? 0 : level >= kChessLevels ? kChessLevels - 1 : level; }

// ======================================================================== Four in a Row

// ConnectFourBrain's chooseColumn() at any depth (it has kDepth built in): the
// same search, the same tie-breaks (the centre, then the lower column), so at
// kDepth it picks what chooseColumn() picks.
inline int fourColumn(const connectfour::Game &game, int depth) {
  using namespace connectfour;
  if (over(game)) return kNoColumn;
  if (depth < 1) depth = 1;
  const uint8_t side = game.turn;
  int bestColumn = kNoColumn, bestScore = 0;
  for (const int column : kSearchOrder) {
    if (!canDrop(game, column)) continue;
    Game next = game;
    drop(next, column);
    const int score = -negamax(next, other(side), depth - 1, -kWinScore * 2, kWinScore * 2);
    const bool better = bestColumn == kNoColumn || score > bestScore ||
                        (score == bestScore && kLinesThrough[column] > kLinesThrough[bestColumn]) ||
                        (score == bestScore && kLinesThrough[column] == kLinesThrough[bestColumn] && column < bestColumn);
    if (better) bestColumn = column, bestScore = score;
  }
  return bestColumn;
}

// ======================================================================== Chess

enum ChessEnd : uint8_t { END_NONE, END_MATE, END_STALEMATE, END_REPETITION, END_FIFTY, END_MATERIAL, END_RESIGNED };

// Neither side can ever mate: the kings alone, or a king and one bishop or knight against a bare king.
inline bool insufficientMaterial(const chess::Position &p) {
  int minors = 0;
  for (int sq = 0; sq < 64; sq++) {
    uint8_t t = chess::pieceType(p.squares[sq]);
    if (t == chess::Pawn || t == chess::Rook || t == chess::Queen) return false;
    if (t == chess::Knight || t == chess::Bishop) minors++;
  }
  return minors <= 1;
}

// Whether the game is over in `p`, the side to move's position. `legal` gets the
// side to move's legal moves (a scratch list, ~1 KB: the caller's, not the stack's);
// `keys` are the positions so far, the last being `p`'s (chess::positionKey).
inline ChessEnd chessEnd(const chess::Position &p, chess::MoveList &legal, const uint64_t *keys, int nKeys) {
  legal.clear();
  chess::generateLegalMoves(p, legal);
  if (legal.count == 0) return chess::isInCheck(p) ? END_MATE : END_STALEMATE;  // mate first: mate on move 50 is mate
  if (keys && chess::repetitionCount(keys, nKeys, p.halfmoveClock) >= 3) return END_REPETITION;
  if (p.halfmoveClock >= 100) return END_FIFTY;  // 100 plies: fifty moves each
  if (insufficientMaterial(p)) return END_MATERIAL;
  return END_NONE;
}

// How many of each piece type (chess::Pawn .. Queen) one side has lost: the
// starting set less what's on the board. A promoted pawn is neither: not lost, its piece not extra.
inline void chessCaptured(const chess::Position &p, bool white, uint8_t lost[7]) {
  static const uint8_t START[7] = {0, 8, 2, 2, 2, 1, 1};
  int have[7] = {};
  for (int sq = 0; sq < 64; sq++)
    if (chess::isColour(p.squares[sq], white)) have[chess::pieceType(p.squares[sq])]++;
  // Promotions: a piece beyond the starting count was a pawn.
  int promoted = 0;
  for (int t = chess::Knight; t <= chess::Queen; t++)
    if (have[t] > START[t]) promoted += have[t] - START[t];
  for (int t = 0; t < 7; t++) {
    int n = START[t] - have[t] - (t == chess::Pawn ? promoted : 0);
    lost[t] = n > 0 ? n : 0;
  }
  lost[chess::King] = 0;
}

// The id `game pick` takes for a whole move: 1000 + from * 64 + to (a promotion becomes a queen).
constexpr int kMoveIdBase = 1000;
constexpr int moveId(int from, int to) { return kMoveIdBase + from * 64 + to; }

// "e2" for square 12.
inline void squareName(int sq, char out[3]) {
  out[0] = (char)('a' + (sq & 7)), out[1] = (char)('1' + (sq >> 3)), out[2] = 0;
}

// Deterministic xorshift32 for host-testable randomness in chessChooseMove().
inline uint32_t chessNextRand(uint32_t &state) {
  if (state == 0) state = 0x6D2B79F5u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

// Chooses a move for `pos` at `level` (0..kChessLevels-1).
// Stronger levels (Medium..Expert) use chessai::search() with `aiState` (in PSRAM);
// lower levels (Novice..Easy) use `buf`/`rootMoves` and `rngState` for controlled randomness.
inline chess::SearchResult chessChooseMove(chess::Position &pos, int level, chess::SearchBuffers &buf,
                                           chess::MoveList &rootMoves, uint32_t &rngState,
                                           chessai::EngineState *aiState = nullptr,
                                           const uint64_t *gameKeys = nullptr, int nGameKeys = 0) {
  const ChessLevelConfig &cfg = kChessConfig[clampChessLevel(level)];
  if (cfg.useUpgraded && aiState != nullptr) {
    chessai::SearchResult r = chessai::search(pos, cfg.depth, *aiState, cfg.nodeBudget, gameKeys, nGameKeys);
    chess::SearchResult out{};
    out.best = r.best;
    out.score = r.score;
    out.nodes = r.nodes;
    out.budgetExhausted = r.budgetExhausted;
    out.hasMove = r.hasMove;
    return out;
  }
  if (cfg.randomPct == 0 && cfg.noiseCp == 0) {
    return chess::search(pos, cfg.depth > chess::kMaxSearchDepth ? chess::kMaxSearchDepth : cfg.depth, buf, cfg.nodeBudget);
  }

  chess::SearchResult result{};
  rootMoves.clear();
  chess::generateLegalMoves(pos, rootMoves);
  if (rootMoves.count == 0) return result;
  if (rootMoves.count == 1) {
    result.best = rootMoves.moves[0];
    result.nodes = 1;
    result.hasMove = true;
    return result;
  }

  if (cfg.randomPct > 0 && (chessNextRand(rngState) % 100u) < cfg.randomPct) {
    result.best = rootMoves.moves[chessNextRand(rngState) % static_cast<uint32_t>(rootMoves.count)];
    result.nodes = 1;
    result.hasMove = true;
    return result;
  }

  int16_t scores[chess::kMaxMoves];
  int bestScore = -chess::kMateScore * 2;
  uint32_t totalNodes = 0;
  bool budgetExhausted = false;
  const int count = rootMoves.count;

  for (int i = 0; i < count; ++i) {
    const chess::Move m = rootMoves.moves[i];
    chess::Undo undo;
    chess::makeMove(pos, m, undo);
    int sc = 0;
    if (cfg.depth <= 1) {
      buf.plies[0].clear();
      chess::generateLegalMoves(pos, buf.plies[0]);
      if (buf.plies[0].count == 0) sc = chess::isInCheck(pos) ? (chess::kMateScore - 1) : 0;
      else sc = -chess::evaluate(pos);
      ++totalNodes;
    } else {
      uint32_t rem = (cfg.nodeBudget > totalNodes) ? (cfg.nodeBudget - totalNodes) : 1u;
      uint32_t share = rem / static_cast<uint32_t>(count - i);
      if (share < 32u) share = 32u;
      chess::SearchResult sub = chess::search(pos, cfg.depth - 1, buf, share);
      totalNodes += sub.nodes + 1u;
      if (sub.budgetExhausted) budgetExhausted = true;
      if (!sub.hasMove) sc = chess::isInCheck(pos) ? (chess::kMateScore - 1) : 0;
      else sc = -sub.score;
    }
    chess::unmakeMove(pos, m, undo);

    if (sc > chess::kMateScore) sc = chess::kMateScore;
    if (sc < -chess::kMateScore) sc = -chess::kMateScore;
    scores[i] = static_cast<int16_t>(sc);
    if (sc > bestScore) bestScore = sc;
  }

  int threshold = bestScore - cfg.noiseCp;
  int eligible = 0;
  for (int i = 0; i < count; ++i)
    if (scores[i] >= threshold) ++eligible;

  uint32_t pick = chessNextRand(rngState) % static_cast<uint32_t>(eligible);
  for (int i = 0; i < count; ++i) {
    if (scores[i] >= threshold) {
      if (pick == 0) {
        result.best = rootMoves.moves[i];
        result.score = scores[i];
        result.nodes = totalNodes;
        result.budgetExhausted = budgetExhausted;
        result.hasMove = true;
        return result;
      }
      --pick;
    }
  }
  return result;
}

}  // namespace boards
