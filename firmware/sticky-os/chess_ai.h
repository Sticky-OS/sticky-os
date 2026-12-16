// Upgraded freestanding chess search engine for Sticky OS.
//
// Built on top of CrossPlay's ChessCore (src/crossplay/chess/ChessCore.h) without
// modifying any vendored CrossPlay files. Designed for ESP32-S3 (240 MHz, PSRAM)
// and host testing: zero heap allocation inside search (caller owns EngineState
// in PSRAM or static storage), deterministic node-budgeted iterative deepening.
//
// Features over CrossPlay's baseline ChessEngine:
//   - Tapered PeSTO evaluation (midgame + endgame PSTs, game phase, bishop pair, passed pawns)
//   - Quiescence search (eliminates horizon-effect tactical blunders)
//   - Iterative deepening (safe budget cutoff: always keeps the last completed depth)
//   - Transposition table (16K entries = 256 KB in PSRAM)
//   - Move ordering: TT move > MVV-LVA captures > promotions > 2 killers > history heuristic
//   - Null-move pruning, late move reductions (LMR), check extensions, repetition detection
#pragma once

#include <cstdint>
#include <cstring>

#include "src/crossplay/chess/ChessCore.h"
#include "src/crossplay/chess/ChessEngine.h"

namespace chessai {

constexpr int kMaxDepth = 10;
constexpr int kMaxQDepth = 6;
constexpr int kMaxPly = kMaxDepth + kMaxQDepth + 2;
constexpr int kInf = chess::kMateScore + 100;  // fits in int16_t (-32768..32767)
constexpr int kTTSize = 16384;  // power of 2; 16384 * 16 B = 256 KB
constexpr uint32_t kTTMask = kTTSize - 1;

enum TTFlag : uint8_t { TT_NONE = 0, TT_EXACT = 1, TT_LOWER = 2, TT_UPPER = 3 };

struct TTEntry {
  uint64_t key = 0;
  int16_t score = 0;
  uint16_t move = 0;  // packed: from | (to << 6) | (promo << 12)
  int8_t depth = 0;
  uint8_t flag = TT_NONE;
  uint8_t age = 0;
  uint8_t pad = 0;
};
static_assert(sizeof(TTEntry) == 16, "TTEntry should stay compact (16 bytes)");

// Caller-owned search state (~290 KB): lives in PSRAM on ESP32-S3, static on host.
struct EngineState {
  TTEntry tt[kTTSize];
  chess::MoveList plies[kMaxPly];
  chess::Move killers[kMaxPly][2];
  int16_t history[2][64][64];
  uint64_t pathKeys[kMaxPly];
  uint8_t age = 0;

  void clear() {
    for (int i = 0; i < kTTSize; ++i) tt[i] = TTEntry{};
    for (int p = 0; p < kMaxPly; ++p) killers[p][0] = chess::Move{}, killers[p][1] = chess::Move{};
    std::memset(history, 0, sizeof(history));
    age = 0;
  }
};

struct SearchResult {
  chess::Move best{};
  int score = 0;
  int depthReached = 0;
  uint32_t nodes = 0;
  bool budgetExhausted = false;
  bool hasMove = false;
};

namespace detail {

constexpr uint16_t packMove(const chess::Move &m) {
  return static_cast<uint16_t>((m.from & 63) | ((m.to & 63) << 6) | ((m.promotion & 7) << 12));
}

constexpr bool moveMatchesPacked(const chess::Move &m, uint16_t packed) {
  return packed != 0 && (m.from == (packed & 63)) && (m.to == ((packed >> 6) & 63)) &&
         (m.promotion == ((packed >> 12) & 7));
}

// PeSTO tapered evaluation tables (rank 1 = index 0..7, White's POV).
constexpr int kMgValue[7] = {0, 82, 337, 365, 477, 1025, 20000};
constexpr int kEgValue[7] = {0, 94, 281, 297, 512, 936, 20000};
constexpr int kPhaseWeight[7] = {0, 0, 1, 1, 2, 4, 0};

// clang-format off
constexpr int16_t kMgPawn[64] = {
    0,   0,   0,   0,   0,   0,   0,   0,
  -35,  -1, -20, -23, -15,  24,  38, -22,
  -26,  -4,  -4, -10,   3,   3,  33, -12,
  -27,  -2,  -5,  12,  17,   6,  10, -25,
  -14,  13,   6,  21,  23,  12,  17, -23,
   -6,   7,  26,  31,  65,  56,  25, -20,
   98, 134,  61,  95,  68, 126,  34, -11,
    0,   0,   0,   0,   0,   0,   0,   0,
};
constexpr int16_t kEgPawn[64] = {
    0,   0,   0,   0,   0,   0,   0,   0,
   13,   8,   8,  10,  13,   0,   2,  -7,
    4,   7,  -6,   1,   0,  -5,  -1,  -8,
   13,   9,  -3,  -7,  -7,  -8,   3,  -1,
   32,  24,  13,   5,  -2,   4,  17,  17,
   94, 100,  85,  67,  56,  53,  82,  84,
  178, 173, 158, 134, 147, 132, 165, 187,
    0,   0,   0,   0,   0,   0,   0,   0,
};
constexpr int16_t kMgKnight[64] = {
 -105, -21, -58, -33, -17, -28, -19, -23,
  -29, -53, -12,  -3,  -1,  18, -14, -19,
  -23,  -9,  12,  10,  19,  17,  25, -16,
  -13,   4,  16,  13,  28,  19,  21,  -8,
   -9,  17,  19,  53,  37,  69,  18,  22,
  -47,  60,  37,  65,  84, 129,  73,  44,
  -73, -41,  72,  36,  23,  62,   7, -17,
 -167, -89, -34, -49,  61, -97, -15,-107,
};
constexpr int16_t kEgKnight[64] = {
  -29, -51, -23, -15, -22, -18, -50, -64,
  -42, -20, -10,  -5,  -2, -20, -23, -44,
  -23,  -3,  -1,  15,  10,  -3, -20, -22,
  -18,  -6,  16,  25,  16,  17,   4, -18,
  -17,   3,  22,  22,  22,  11,   8, -18,
  -24, -20,  10,   9,  -1,  -9, -19, -41,
  -25,  -8, -25,  -2,  -9, -25, -24, -52,
  -58, -38, -13, -28, -31, -27, -63, -99,
};
constexpr int16_t kMgBishop[64] = {
  -33,  -3, -14, -21, -13, -12, -39, -21,
    4,  15,  16,   0,   7,  21,  33,   1,
    0,  15,  15,  15,  14,  27,  18,  10,
   -6,  13,  13,  26,  34,  12,  10,   4,
   -4,   5,  19,  50,  37,  37,   7,  -2,
  -16,  37,  43,  40,  35,  50,  37,  -2,
  -26,  16, -18, -13,  30,  59,  18, -47,
  -29,   4, -82, -37, -25, -42,   7,  -8,
};
constexpr int16_t kEgBishop[64] = {
  -23,  -9, -23,  -5,  -9, -16,  -5, -17,
  -14, -18,  -7,  -1,   4,  -9, -15, -27,
  -12,  -3,   8,  10,  13,   3,  -7, -15,
   -6,   3,  13,  19,   7,  10,  -3,  -9,
   -3,   9,  12,   9,  14,  10,   3,   2,
    2,  -8,   0,  -1,  -2,   6,   0,   4,
   -8,  -4,   7, -12,  -3, -13,  -4, -14,
  -14, -21, -11,  -8,  -7,  -9, -17, -24,
};
constexpr int16_t kMgRook[64] = {
  -19, -13,   1,  17,  16,   7, -37, -26,
  -44, -16, -20,  -9,  -1,  11,  -6, -71,
  -45, -25, -16, -17,   3,   0,  -5, -33,
  -36, -26, -12,  -1,   9,  -7,   6, -23,
  -24, -11,   7,  26,  24,  35,  -8, -20,
   -5,  19,  26,  36,  17,  45,  61,  16,
   27,  32,  58,  62,  80,  67,  26,  44,
   32,  42,  32,  51,  63,   9,  31,  43,
};
constexpr int16_t kEgRook[64] = {
   -9,   2,   3,  -1,  -5, -13,   4, -20,
   -6,  -6,   0,   2,  -9,  -9, -11,  -3,
   -4,   0,  -5,  -1,  -7, -12,  -8, -16,
    3,   5,   8,   4,  -5,  -6,  -8, -11,
    4,   3,  13,   1,   2,   1,  -1,   2,
    7,   7,   7,   5,   4,  -3,  -5,  -3,
   11,  13,  13,  11,  -3,   3,   8,   3,
   13,  10,  18,  15,  12,  12,   8,   5,
};
constexpr int16_t kMgQueen[64] = {
   -1, -18,  -9,  10, -15, -25, -31, -50,
  -35,  -8,  11,   2,   8,  15,  -3,   1,
  -14,   2, -11,  -2,  -5,   2,  14,   5,
   -9, -26,  -9, -10,  -2,  -4,   3,  -3,
  -27, -27, -16, -16,  -1,  17,  -2,   1,
  -13, -17,   7,   8,  29,  56,  47,  57,
  -24, -39,  -5,   1, -16,  57,  28,  54,
  -28,   0,  29,  12,  59,  44,  43,  45,
};
constexpr int16_t kEgQueen[64] = {
  -33, -28, -22, -43,  -5, -32, -20, -41,
  -22, -23, -30, -16, -16, -23, -36, -32,
  -16, -27,  15,   6,   9,  17,  10,   5,
  -18,  28,  19,  47,  31,  34,  39,  23,
    3,  22,  24,  45,  57,  40,  57,  36,
  -20,   6,   9,  49,  47,  35,  19,   9,
  -17,  20,  32,  41,  58,  25,  30,   0,
   -9,  22,  22,  27,  27,  19,  10,  20,
};
constexpr int16_t kMgKing[64] = {
  -15,  36,  12, -54,   8, -28,  24,  14,
    1,   7,  -8, -64, -43, -16,   9,   8,
  -14, -14, -22, -46, -44, -30, -15, -27,
  -49,  -1, -27, -39, -46, -44, -33, -51,
  -17, -20, -12, -27, -30, -25, -14, -36,
   -9,  24,   2, -16, -20,   6,  22, -22,
   29,  -1, -20,  -7,  -8,  -4, -38, -29,
  -65,  23,  16, -15, -56, -34,   2,  13,
};
constexpr int16_t kEgKing[64] = {
  -53, -34, -21, -11, -28, -14, -24, -43,
  -27, -11,   4,  13,  14,   4,  -5, -17,
  -19,  -3,  11,  21,  23,  16,   7,  -9,
  -18,  -4,  21,  24,  27,  23,   9, -11,
   -8,  22,  24,  27,  26,  33,  26,   3,
   10,  17,  23,  15,  20,  45,  44,  13,
  -12,  17,  14,  17,  17,  38,  23,  11,
  -74, -35, -18, -18, -11,  15,   4, -17,
};
// clang-format on

constexpr const int16_t *kMgTables[7] = {nullptr, kMgPawn, kMgKnight, kMgBishop, kMgRook, kMgQueen, kMgKing};
constexpr const int16_t *kEgTables[7] = {nullptr, kEgPawn, kEgKnight, kEgBishop, kEgRook, kEgQueen, kEgKing};
constexpr int kPassedBonus[8] = {0, 5, 10, 20, 40, 70, 120, 0};

inline int scoreToTT(int score, int ply) {
  if (score >= chess::kMateThreshold) return score + ply;
  if (score <= -chess::kMateThreshold) return score - ply;
  return score;
}

inline int scoreFromTT(int score, int ply) {
  if (score >= chess::kMateThreshold) return score - ply;
  if (score <= -chess::kMateThreshold) return score + ply;
  return score;
}

inline bool hasNonPawnMaterial(const chess::Position &pos) {
  const bool white = pos.whiteToMove;
  for (int sq = 0; sq < 64; ++sq) {
    uint8_t p = pos.squares[sq];
    if (p == chess::Empty || chess::isBlack(p) == white) continue;
    uint8_t t = chess::pieceType(p);
    if (t >= chess::Knight && t <= chess::Queen) return true;
  }
  return false;
}

inline int evalPosition(const chess::Position &pos) {
  int mg = 0, eg = 0, phase = 0;
  int wBishops = 0, bBishops = 0;
  uint8_t wPawnMinRank[8] = {7, 7, 7, 7, 7, 7, 7, 7};
  uint8_t bPawnMaxRank[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  uint8_t wPawnMask = 0, bPawnMask = 0;

  for (int sq = 0; sq < 64; ++sq) {
    uint8_t p = pos.squares[sq];
    if (p == chess::Empty) continue;
    uint8_t t = chess::pieceType(p);
    bool white = !chess::isBlack(p);
    int idx = white ? sq : ((7 - (sq >> 3)) * 8 + (sq & 7));
    int mv = kMgValue[t] + kMgTables[t][idx];
    int ev = kEgValue[t] + kEgTables[t][idx];
    if (white) {
      mg += mv;
      eg += ev;
      if (t == chess::Bishop) ++wBishops;
      if (t == chess::Pawn) {
        int f = sq & 7, r = sq >> 3;
        wPawnMask |= static_cast<uint8_t>(1u << f);
        if (r < wPawnMinRank[f]) wPawnMinRank[f] = static_cast<uint8_t>(r);
      }
    } else {
      mg -= mv;
      eg -= ev;
      if (t == chess::Bishop) ++bBishops;
      if (t == chess::Pawn) {
        int f = sq & 7, r = sq >> 3;
        bPawnMask |= static_cast<uint8_t>(1u << f);
        if (r > bPawnMaxRank[f]) bPawnMaxRank[f] = static_cast<uint8_t>(r);
      }
    }
    phase += kPhaseWeight[t];
  }

  if (wBishops >= 2) mg += 30, eg += 45;
  if (bBishops >= 2) mg -= 30, eg -= 45;

  // Passed pawn bonus (stronger in endgame).
  for (int sq = 0; sq < 64; ++sq) {
    uint8_t p = pos.squares[sq];
    if (chess::pieceType(p) != chess::Pawn) continue;
    int f = sq & 7, r = sq >> 3;
    if (!chess::isBlack(p)) {
      bool passed = true;
      for (int df = -1; df <= 1; ++df) {
        int nf = f + df;
        if (nf >= 0 && nf < 8 && (bPawnMask & (1u << nf)) && bPawnMaxRank[nf] > r) {
          passed = false;
          break;
        }
      }
      if (passed) {
        mg += kPassedBonus[r] / 2;
        eg += kPassedBonus[r];
      }
    } else {
      bool passed = true;
      for (int df = -1; df <= 1; ++df) {
        int nf = f + df;
        if (nf >= 0 && nf < 8 && (wPawnMask & (1u << nf)) && wPawnMinRank[nf] < r) {
          passed = false;
          break;
        }
      }
      if (passed) {
        int rel = 7 - r;
        mg -= kPassedBonus[rel] / 2;
        eg -= kPassedBonus[rel];
      }
    }
  }

  if (phase > 24) phase = 24;
  int score = (mg * phase + eg * (24 - phase)) / 24;
  return (pos.whiteToMove ? score : -score) + 10;  // small tempo bonus
}

struct Context {
  EngineState *st;
  const uint64_t *gameKeys;
  int nGameKeys;
  uint32_t nodes;
  uint32_t budget;
  bool stop;
};

inline bool isRepetition(const Context &ctx, uint64_t key, int ply, int halfmoveClock) {
  int limit = halfmoveClock < ply ? halfmoveClock : ply;
  for (int d = 2; d <= limit; d += 2) {
    if (ctx.st->pathKeys[ply - d] == key) return true;
  }
  if (halfmoveClock >= ply && ctx.gameKeys && ctx.nGameKeys > 1) {
    // gameKeys[nGameKeys - 1] is the root position (ply 0); step back by 2 within halfmoveClock.
    int maxBack = halfmoveClock - ply;
    int startIdx = ctx.nGameKeys - 1 - (ply & 1 ? 1 : 2);
    int minIdx = ctx.nGameKeys - 1 - maxBack;
    if (minIdx < 0) minIdx = 0;
    for (int i = startIdx; i >= minIdx; i -= 2) {
      if (ctx.gameKeys[i] == key) return true;
    }
  }
  return false;
}

inline int scoreMove(const chess::Position &pos, const chess::Move &m, uint16_t ttMove, int ply, const EngineState &st) {
  if (moveMatchesPacked(m, ttMove)) return 30000;
  if ((m.flags & chess::FlagCapture) != 0) {
    static constexpr int kAttackerRank[7] = {0, 1, 2, 3, 4, 5, 6};
    uint8_t victim = (m.flags & chess::FlagEnPassant) != 0 ? static_cast<uint8_t>(chess::Pawn)
                                                           : chess::pieceType(pos.squares[m.to]);
    uint8_t attacker = chess::pieceType(pos.squares[m.from]);
    return 20000 + kMgValue[victim] * 10 - kAttackerRank[attacker];
  }
  if ((m.flags & chess::FlagPromotion) != 0) return 19000 + kMgValue[m.promotion];
  if (ply < kMaxPly) {
    if (m == st.killers[ply][0]) return 15000;
    if (m == st.killers[ply][1]) return 14000;
  }
  return st.history[pos.whiteToMove ? 0 : 1][m.from][m.to];
}

inline void pickBestMove(const chess::Position &pos, chess::MoveList &list, int idx, uint16_t ttMove, int ply,
                         const EngineState &st) {
  int bestIdx = idx;
  int bestSc = scoreMove(pos, list.moves[idx], ttMove, ply, st);
  for (int i = idx + 1; i < list.count; ++i) {
    int sc = scoreMove(pos, list.moves[i], ttMove, ply, st);
    if (sc > bestSc) {
      bestSc = sc;
      bestIdx = i;
    }
  }
  if (bestIdx != idx) {
    chess::Move tmp = list.moves[idx];
    list.moves[idx] = list.moves[bestIdx];
    list.moves[bestIdx] = tmp;
  }
}

inline int qsearch(chess::Position &pos, int alpha, int beta, int ply, int qply, Context &ctx) {
  if (ctx.budget != 0 && ctx.nodes >= ctx.budget) {
    ctx.stop = true;
    return evalPosition(pos);
  }
  ++ctx.nodes;

  const bool inCheck = chess::isInCheck(pos);
  int standPat = -kInf;
  if (!inCheck) {
    standPat = evalPosition(pos);
    if (standPat >= beta) return beta;
    if (standPat > alpha) alpha = standPat;
    if (qply >= kMaxQDepth || ply >= kMaxPly - 1) return standPat;
  } else if (ply >= kMaxPly - 1) {
    return evalPosition(pos);
  }

  chess::MoveList &list = ctx.st->plies[ply];
  chess::generateLegalMoves(pos, list);
  if (list.count == 0) {
    return inCheck ? (-chess::kMateScore + ply) : 0;
  }

  // Filter to captures and queen promotions unless in check (must try all evasions).
  int n = 0;
  if (inCheck) {
    n = list.count;
  } else {
    for (int i = 0; i < list.count; ++i) {
      const chess::Move &m = list.moves[i];
      if ((m.flags & chess::FlagCapture) != 0 || ((m.flags & chess::FlagPromotion) != 0 && m.promotion == chess::Queen)) {
        list.moves[n++] = m;
      }
    }
    list.count = n;
  }

  for (int i = 0; i < n; ++i) {
    pickBestMove(pos, list, i, 0, ply, *ctx.st);
    const chess::Move m = list.moves[i];

    // Delta pruning: skip hopeless captures when far below alpha.
    if (!inCheck && (m.flags & chess::FlagPromotion) == 0) {
      uint8_t victim = (m.flags & chess::FlagEnPassant) != 0 ? static_cast<uint8_t>(chess::Pawn)
                                                             : chess::pieceType(pos.squares[m.to]);
      if (standPat + kMgValue[victim] + 180 < alpha) continue;
    }

    chess::Undo undo;
    chess::makeMove(pos, m, undo);
    int score = -qsearch(pos, -beta, -alpha, ply + 1, qply + 1, ctx);
    chess::unmakeMove(pos, m, undo);

    if (ctx.stop) return alpha;
    if (score >= beta) return beta;
    if (score > alpha) alpha = score;
  }
  return alpha;
}

inline int negamax(chess::Position &pos, int depth, int alpha, int beta, int ply, bool allowNull, Context &ctx) {
  if (ctx.budget != 0 && ctx.nodes >= ctx.budget) {
    ctx.stop = true;
    return evalPosition(pos);
  }

  if (ply > 0 && pos.halfmoveClock >= 100) return 0;

  const uint64_t key = chess::positionKey(pos);
  if (ply > 0 && isRepetition(ctx, key, ply, pos.halfmoveClock)) return 0;
  ctx.st->pathKeys[ply] = key;

  const bool isPv = (beta - alpha) > 1;
  const bool inCheck = chess::isInCheck(pos);
  if (inCheck && ply < kMaxPly - kMaxQDepth - 2) ++depth;

  if (depth <= 0 || ply >= kMaxPly - 1) return qsearch(pos, alpha, beta, ply, 0, ctx);

  ++ctx.nodes;

  // Transposition table probe.
  const int origAlpha = alpha;
  TTEntry &tte = ctx.st->tt[key & kTTMask];
  uint16_t ttMove = 0;
  if (tte.key == key && tte.flag != TT_NONE) {
    ttMove = tte.move;
    if (!isPv && tte.depth >= depth) {
      int ttScore = scoreFromTT(tte.score, ply);
      if (tte.flag == TT_EXACT) return ttScore;
      if (tte.flag == TT_LOWER && ttScore >= beta) return ttScore;
      if (tte.flag == TT_UPPER && ttScore <= alpha) return ttScore;
    }
  }

  // Null-move pruning (skip in PV, in check, or pawn-only endgames).
  if (allowNull && !isPv && !inCheck && depth >= 3 && hasNonPawnMaterial(pos)) {
    chess::Square savedEp = pos.epSquare;
    pos.whiteToMove = !pos.whiteToMove;
    pos.epSquare = chess::kNoSquare;
    int nullScore = -negamax(pos, depth - 3, -beta, -beta + 1, ply + 1, false, ctx);
    pos.whiteToMove = !pos.whiteToMove;
    pos.epSquare = savedEp;
    if (ctx.stop) return alpha;
    if (nullScore >= beta && nullScore < chess::kMateThreshold) return beta;
  }

  chess::MoveList &list = ctx.st->plies[ply];
  chess::generateLegalMoves(pos, list);
  if (list.count == 0) {
    return inCheck ? (-chess::kMateScore + ply) : 0;
  }

  int bestScore = -kInf;
  chess::Move bestMove = list.moves[0];
  const int count = list.count;

  for (int i = 0; i < count; ++i) {
    pickBestMove(pos, list, i, ttMove, ply, *ctx.st);
    const chess::Move m = list.moves[i];
    const bool isQuiet = (m.flags & (chess::FlagCapture | chess::FlagPromotion)) == 0;

    chess::Undo undo;
    chess::makeMove(pos, m, undo);

    int score;
    bool wasLmr = false, wasPvs = false;
    // Late move reductions for quiet non-killer moves late in the list.
    if (depth >= 3 && i >= 4 && !inCheck && isQuiet && !(m == ctx.st->killers[ply][0]) &&
        !(m == ctx.st->killers[ply][1])) {
      score = -negamax(pos, depth - 2, -alpha - 1, -alpha, ply + 1, true, ctx);
      wasLmr = true;
    } else if (i > 0 && isPv) {
      // Principal variation search (zero-window probe first).
      score = -negamax(pos, depth - 1, -alpha - 1, -alpha, ply + 1, true, ctx);
      wasPvs = true;
    } else {
      score = -negamax(pos, depth - 1, -beta, -alpha, ply + 1, true, ctx);
    }

    // Re-search at full depth and full window if LMR beat alpha, or PVS fell inside (alpha, beta).
    if (!ctx.stop && ((wasLmr && score > alpha) || (wasPvs && score > alpha && score < beta))) {
      score = -negamax(pos, depth - 1, -beta, -alpha, ply + 1, true, ctx);
    }

    chess::unmakeMove(pos, m, undo);

    if (ctx.stop) return bestScore > -chess::kMateScore ? bestScore : alpha;

    if (score > bestScore) {
      bestScore = score;
      bestMove = m;
    }
    if (score > alpha) {
      alpha = score;
      if (alpha >= beta) {
        if (isQuiet && ply < kMaxPly) {
          if (!(ctx.st->killers[ply][0] == m)) {
            ctx.st->killers[ply][1] = ctx.st->killers[ply][0];
            ctx.st->killers[ply][0] = m;
          }
          int16_t &h = ctx.st->history[pos.whiteToMove ? 0 : 1][m.from][m.to];
          int bonus = depth * depth;
          h = static_cast<int16_t>(h + bonus > 12000 ? 12000 : h + bonus);
        }
        break;
      }
    }
  }

  // Store in transposition table (replace if empty, older generation, or deeper).
  if (!ctx.stop && (tte.flag == TT_NONE || tte.age != ctx.st->age || depth >= tte.depth)) {
    tte.key = key;
    tte.score = static_cast<int16_t>(scoreToTT(bestScore, ply));
    tte.move = packMove(bestMove);
    tte.depth = static_cast<int8_t>(depth);
    tte.flag = (bestScore <= origAlpha) ? TT_UPPER : (bestScore >= beta ? TT_LOWER : TT_EXACT);
    tte.age = ctx.st->age;
  }

  return bestScore;
}

}  // namespace detail

inline int evaluate(const chess::Position &pos) { return detail::evalPosition(pos); }

// Iterative-deepening alpha-beta search up to `maxDepth`, bounded by `nodeBudget` (0 = unlimited).
// `gameKeys`/`nGameKeys` are optional prior position keys for repetition avoidance.
inline SearchResult search(chess::Position &pos, int maxDepth, EngineState &st, uint32_t nodeBudget = 0,
                           const uint64_t *gameKeys = nullptr, int nGameKeys = 0) {
  SearchResult result{};
  if (maxDepth < 1) maxDepth = 1;
  if (maxDepth > kMaxDepth) maxDepth = kMaxDepth;

  chess::MoveList &root = st.plies[0];
  chess::generateLegalMoves(pos, root);
  if (root.count == 0) return result;
  if (root.count == 1) {
    result.best = root.moves[0];
    result.nodes = 1;
    result.depthReached = 1;
    result.hasMove = true;
    return result;
  }

  // Age TT and decay history table so recent moves dominate without clearing TT knowledge.
  ++st.age;
  for (int c = 0; c < 2; ++c)
    for (int f = 0; f < 64; ++f)
      for (int t = 0; t < 64; ++t) st.history[c][f][t] >>= 2;
  for (int p = 0; p < kMaxPly; ++p) st.killers[p][0] = chess::Move{}, st.killers[p][1] = chess::Move{};

  detail::Context ctx{&st, gameKeys, nGameKeys, 0, nodeBudget, false};
  const uint64_t rootKey = chess::positionKey(pos);
  st.pathKeys[0] = rootKey;

  uint16_t pvMove = 0;
  const TTEntry &rootTT = st.tt[rootKey & kTTMask];
  if (rootTT.key == rootKey && rootTT.flag != TT_NONE) pvMove = rootTT.move;

  for (int d = 1; d <= maxDepth; ++d) {
    int alpha = -kInf;
    const int beta = kInf;
    chess::Move iterBest = root.moves[0];
    int iterScore = -kInf;
    bool iterHasMove = false;

    for (int i = 0; i < root.count; ++i) {
      detail::pickBestMove(pos, root, i, pvMove, 0, st);
      const chess::Move m = root.moves[i];
      chess::Undo undo;
      chess::makeMove(pos, m, undo);
      int score;
      if (i == 0) {
        score = -detail::negamax(pos, d - 1, -beta, -alpha, 1, true, ctx);
      } else {
        score = -detail::negamax(pos, d - 1, -alpha - 1, -alpha, 1, true, ctx);
        if (!ctx.stop && score > alpha) {
          score = -detail::negamax(pos, d - 1, -beta, -alpha, 1, true, ctx);
        }
      }
      chess::unmakeMove(pos, m, undo);

      if (ctx.stop) break;
      if (!iterHasMove || score > iterScore) {
        iterBest = m;
        iterScore = score;
        iterHasMove = true;
        if (score > alpha) alpha = score;
      }
    }

    if (!ctx.stop && iterHasMove) {
      result.best = iterBest;
      result.score = iterScore;
      result.depthReached = d;
      result.hasMove = true;
      pvMove = detail::packMove(iterBest);

      TTEntry &tte = st.tt[rootKey & kTTMask];
      tte.key = rootKey;
      tte.score = static_cast<int16_t>(detail::scoreToTT(iterScore, 0));
      tte.move = pvMove;
      tte.depth = static_cast<int8_t>(d);
      tte.flag = TT_EXACT;
      tte.age = st.age;

      // Stop early if we found a forced mate.
      if (iterScore >= chess::kMateThreshold || iterScore <= -chess::kMateThreshold) break;
    } else {
      // Budget exhausted mid-iteration: keep the last completed depth (or root[0] if d==1).
      if (!result.hasMove && iterHasMove) {
        result.best = iterBest;
        result.score = iterScore;
        result.depthReached = d;
        result.hasMove = true;
      } else if (!result.hasMove) {
        result.best = root.moves[0];
        result.hasMove = true;
      }
      break;
    }
  }

  result.nodes = ctx.nodes;
  result.budgetExhausted = ctx.stop;
  return result;
}

}  // namespace chessai
