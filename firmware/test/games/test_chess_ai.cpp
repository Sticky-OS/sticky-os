// Host tests and head-to-head strength benchmark for Sticky OS's upgraded
// chess engine (firmware/sticky-os/chess_ai.h).
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "chess_ai.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                             \
  do {                                                                       \
    checks++;                                                                \
    if (!(c)) fails++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
  } while (0)

static chessai::EngineState aiState;
static chess::SearchBuffers cpBuf;

static bool playUci(chess::Position &p, const char *uci) {
  chess::MoveList list;
  chess::generateLegalMoves(p, list);
  for (int i = 0; i < list.count; ++i) {
    char s[8];
    chess::moveToString(list.moves[i], s);
    if (!std::strcmp(s, uci)) {
      chess::Undo u;
      chess::makeMove(p, list.moves[i], u);
      return true;
    }
  }
  return false;
}

static bool isLegalMove(const chess::Position &p, const chess::Move &m) {
  chess::MoveList list;
  chess::generateLegalMoves(p, list);
  for (int i = 0; i < list.count; ++i) {
    if (list.moves[i] == m) return true;
  }
  return false;
}

static void testTactics() {
  aiState.clear();

  // 1. Mate in 1 (Re8#)
  {
    chess::Position p;
    CHECK(chess::parseFen("6k1/5ppp/8/8/8/8/5PPP/4R1K1 w - - 0 1", p));
    chessai::SearchResult r = chessai::search(p, 4, aiState, 16000);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && !std::strcmp(uci, "e1e8"));
    CHECK(r.score >= chess::kMateThreshold);
  }

  // 2. Mate in 2: 1. Qxf7+ Kh8 2. Qf8# (or Qxg7#)
  {
    chess::Position p;
    CHECK(chess::parseFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4", p));
    chessai::SearchResult r = chessai::search(p, 4, aiState, 16000);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && !std::strcmp(uci, "h5f7"));
    CHECK(r.score >= chess::kMateThreshold);
  }

  // 3. Back-rank mate in 2: 1. Rxe8+ Rxe8 2. Rxe8#
  {
    chess::Position p;
    CHECK(chess::parseFen("3rr1k1/5ppp/8/8/8/8/4RPPP/4R1K1 w - - 0 1", p));
    aiState.clear();
    chessai::SearchResult r = chessai::search(p, 5, aiState, 28000);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && !std::strcmp(uci, "e2e8"));
    CHECK(r.score >= chess::kMateThreshold);
  }

  // 4. Horizon-effect / quiescence test:
  //    White queen on d1 can capture a pawn on d5 defended by Black's c6 pawn (Qxd5?? cxd5).
  //    At depth 1, a non-qsearch engine sees +100 for Qxd5; chessai with qsearch must NOT play d1d5!
  {
    chess::Position p;
    CHECK(chess::parseFen("rnbqkbnr/pp2pppp/2p5/3p4/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 3", p));
    aiState.clear();
    chessai::SearchResult r = chessai::search(p, 1, aiState, 8000);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && std::strcmp(uci, "d1d5") != 0);
  }

  // 5. Free queen capture: Black queen hanging on e5, White knight on f3 must capture Nxe5.
  {
    chess::Position p;
    CHECK(chess::parseFen("rnb1kbnr/pppp1ppp/8/4q3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 0 4", p));
    aiState.clear();
    chessai::SearchResult r = chessai::search(p, 3, aiState, 8000);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && !std::strcmp(uci, "f3e5"));
  }
}

static void testEndgameEvalAndRepetition() {
  // Tapered eval: passed pawn on 7th rank should be worth much more than a pawn on 2nd rank.
  {
    chess::Position p1, p2;
    CHECK(chess::parseFen("8/4k3/8/8/8/8/P3K3/8 w - - 0 40", p1));
    CHECK(chess::parseFen("8/P3k3/8/8/8/8/4K3/8 w - - 0 40", p2));
    CHECK(chessai::evaluate(p2) > chessai::evaluate(p1) + 120);
  }

  // Doubled enemy pawns: a White pawn on a4 is NOT passed if Black has pawns on b6 and b2,
  // but IS passed if the upper Black pawn is on c6 instead of b6 (same rank, off-file).
  {
    chess::Position blocked, free;
    CHECK(chess::parseFen("4k3/8/1p6/8/P7/8/1p2K3/8 w - - 0 40", blocked));
    CHECK(chess::parseFen("4k3/8/2p5/8/P7/8/1p2K3/8 w - - 0 40", free));
    CHECK(chessai::evaluate(free) > chessai::evaluate(blocked) + 10);
  }

  // Tight budget safety: must return a legal move and leave Position unmodified.
  {
    chess::Position p;
    CHECK(chess::parseFen("r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/3P1N2/PPP2PPP/RNBQK2R w KQkq - 1 5", p));
    const uint64_t before = chess::positionKey(p);
    chessai::SearchResult r = chessai::search(p, 6, aiState, 200);
    CHECK(r.hasMove && isLegalMove(p, r.best));
    CHECK(chess::positionKey(p) == before);
  }

  // Repetition avoidance: White is up a full queen and should NOT repeat into a draw.
  {
    chess::Position p;
    CHECK(chess::parseFen("6k1/8/6K1/8/8/8/8/5Q2 w - - 0 50", p));
    uint64_t keys[4];
    chess::Position tmp = p;
    keys[0] = chess::positionKey(tmp);
    // Simulate White having played Qf1-f2, Kf8, Qf2-f1, Kg8 already
    CHECK(playUci(tmp, "f1f2"));
    keys[1] = chess::positionKey(tmp);
    CHECK(playUci(tmp, "g8h8"));
    keys[2] = chess::positionKey(tmp);
    keys[3] = keys[0];
    aiState.clear();
    chessai::SearchResult r = chessai::search(p, 4, aiState, 16000, keys, 4);
    char uci[8];
    chess::moveToString(r.best, uci);
    CHECK(r.hasMove && std::strcmp(uci, "f1f2") != 0);
  }
}

// Plays a game between chessai (depth 4, 16k budget = Hard) and baseline CrossPlay (depth 4, 18k budget)
// from a given opening sequence. Returns +1 if chessai wins, -1 if CrossPlay wins, 0 for draw.
static int playMatchGame(bool aiIsWhite, std::initializer_list<const char *> opening, uint64_t &aiNodesSum, int &aiMoves) {
  chess::Position p;
  chess::setStartPosition(p);
  uint64_t keys[320];
  int nKeys = 0;
  keys[nKeys++] = chess::positionKey(p);
  for (const char *uci : opening) {
    if (!playUci(p, uci)) return 0;
    keys[nKeys++] = chess::positionKey(p);
  }
  aiState.clear();

  for (int ply = 0; ply < 180; ++ply) {
    chess::MoveList legal;
    chess::generateLegalMoves(p, legal);
    if (legal.count == 0) {
      if (!chess::isInCheck(p)) return 0;  // stalemate
      bool whiteWon = !p.whiteToMove;
      return (whiteWon == aiIsWhite) ? 1 : -1;
    }
    if (p.halfmoveClock >= 100 || chess::repetitionCount(keys, nKeys, p.halfmoveClock) >= 3) return 0;

    chess::Position copy = p;
    chess::Move best{};
    if (p.whiteToMove == aiIsWhite) {
      chessai::SearchResult r = chessai::search(copy, 5, aiState, 28000, keys, nKeys);
      CHECK(r.hasMove && isLegalMove(p, r.best));
      best = r.best;
      aiNodesSum += r.nodes;
      ++aiMoves;
    } else {
      chess::SearchResult r = chess::search(copy, 4, cpBuf, 18000);
      CHECK(r.hasMove && isLegalMove(p, r.best));
      best = r.best;
    }
    chess::Undo u;
    chess::makeMove(p, best, u);
    keys[nKeys++] = chess::positionKey(p);
  }
  return 0;
}

static void testStrengthVsBaseline() {
  const std::initializer_list<const char *> openings[4] = {
      {"e2e4", "e7e5", "g1f3", "b8c6"},
      {"d2d4", "d7d5", "c2c4", "e7e6"},
      {"e2e4", "c7c5", "g1f3", "d7d6"},
      {"c2c4", "e7e5", "b1c3", "g8f6"},
  };
  int aiWins = 0, cpWins = 0, draws = 0;
  uint64_t aiNodes = 0;
  int aiMoves = 0;
  auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 4; ++i) {
    for (int side = 0; side < 2; ++side) {
      int res = playMatchGame(side == 0, openings[i], aiNodes, aiMoves);
      if (res > 0) ++aiWins;
      else if (res < 0) ++cpWins;
      else ++draws;
    }
  }
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  std::printf("  chessai (Club) vs CrossPlay (depth 4): +%d -%d =%d (%d AI moves, avg %llu nodes/move, %lld ms total)\n",
              aiWins, cpWins, draws, aiMoves, aiMoves ? (unsigned long long)(aiNodes / aiMoves) : 0ULL, (long long)ms);
  CHECK(aiWins > cpWins);
  CHECK(aiWins >= 5 && cpWins <= 1);
}

int main() {
  testTactics();
  testEndgameEvalAndRepetition();
  testStrengthVsBaseline();
  std::printf("chess_ai: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
