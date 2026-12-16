// Host tests for two-Sticky remote chess room protocol (firmware/sticky-os/chess_room_proto.h).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "chess_room_proto.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                             \
  do {                                                                       \
    checks++;                                                                \
    if (!(c)) fails++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
  } while (0)

static void testParseAndFormat() {
  using namespace chessroom;
  char buf[40], cid[24];
  Event ev;

  formatMove(1, 0, "e2e4", buf);
  CHECK(!std::strcmp(buf, "chess1:m:1:0:e2e4"));
  CHECK(parseEvent(buf, ev) && ev.type == EV_MOVE && ev.gameId == 1 && ev.ply == 0 && !std::strcmp(ev.uci, "e2e4"));

  formatMove(3, 87, "e7e8q", buf);
  CHECK(parseEvent(buf, ev) && ev.type == EV_MOVE && ev.gameId == 3 && ev.ply == 87 && !std::strcmp(ev.uci, "e7e8q"));

  formatResign(2, buf);
  CHECK(!std::strcmp(buf, "chess1:r:2"));
  CHECK(parseEvent(buf, ev) && ev.type == EV_RESIGN && ev.gameId == 2);

  formatNewGame(4, false, buf);
  CHECK(!std::strcmp(buf, "chess1:n:4:0"));
  CHECK(parseEvent(buf, ev) && ev.type == EV_NEW && ev.gameId == 4 && !ev.creatorWhite);

  makeCid(2, 15, 'm', cid);
  CHECK(!std::strcmp(cid, "cg2_m15"));

  // Malformed / non-chess items must be rejected cleanly.
  CHECK(!parseEvent("hello world", ev));
  CHECK(!parseEvent("chess1:m:0:0:e2e4", ev));   // gameId 0 invalid
  CHECK(!parseEvent("chess1:m:1:0:e2e9", ev));   // invalid rank
  CHECK(!parseEvent("chess1:m:1:0:e7e8k", ev));  // invalid promotion piece
  CHECK(!parseEvent("chess1:n:2:2", ev));        // invalid creatorWhite flag
  CHECK(!parseEvent("chess1:x:1", ev));          // unknown kind
}

struct SimItem {
  bool fromCreator;
  std::string text;
};

static void testTwoBoardSyncAndSecurity() {
  using namespace chessroom;
  RoomGame boardA, boardB;
  boardA.reset(true);   // creator: White
  boardB.reset(false);  // joiner: Black
  chess::Position posA, posB;
  chess::setStartPosition(posA);
  chess::setStartPosition(posB);
  chess::MoveList scratch;

  CHECK(boardA.amWhite() && !boardB.amWhite());
  CHECK(boardA.isMyTurn(posA) && !boardB.isMyTurn(posB));

  auto isPosOver = [&](const chess::Position &p, const RoomGame &rg) {
    if (rg.resigned) return true;
    chess::generateLegalMoves(p, scratch);
    return scratch.count == 0;
  };

  std::vector<SimItem> roomLog;
  auto deliver = [&](const SimItem &it, ApplyResult expectA, ApplyResult expectB) {
    roomLog.push_back(it);
    chess::Move mA{}, mB{};
    bool overA = isPosOver(posA, boardA);
    bool overB = isPosOver(posB, boardB);
    ApplyResult rA = boardA.applyItem(it.text.c_str(), it.fromCreator, posA, scratch, &mA, overA);
    ApplyResult rB = boardB.applyItem(it.text.c_str(), !it.fromCreator, posB, scratch, &mB, overB);
    CHECK(rA == expectA && rB == expectB);
    if (rA == APPLY_MOVE) {
      chess::Undo u;
      chess::makeMove(posA, mA, u);
    }
    if (rB == APPLY_MOVE) {
      chess::Undo u;
      chess::makeMove(posB, mB, u);
    }
    CHECK(chess::positionKey(posA) == chess::positionKey(posB));
  };

  // Stray chat message ignored by both boards.
  deliver({true, "good luck!"}, APPLY_IGNORED, APPLY_IGNORED);

  // Spoofing attempt: joiner (Black) tries to play White's opening move at ply 0 -> rejected!
  deliver({false, "chess1:m:1:0:e2e4"}, APPLY_IGNORED, APPLY_IGNORED);

  // Illegal move attempt by White -> rejected!
  deliver({true, "chess1:m:1:0:e2e5"}, APPLY_IGNORED, APPLY_IGNORED);

  // Scholar's Mate played across the room:
  deliver({true, "chess1:m:1:0:e2e4"}, APPLY_MOVE, APPLY_MOVE);
  // Mid-game EV_NEW attempt (opponent trying to wipe a game in progress) -> rejected!
  deliver({false, "chess1:n:2:0"}, APPLY_IGNORED, APPLY_IGNORED);
  // Duplicate ply 0 -> ignored!
  deliver({true, "chess1:m:1:0:e2e4"}, APPLY_IGNORED, APPLY_IGNORED);
  deliver({false, "chess1:m:1:1:e7e5"}, APPLY_MOVE, APPLY_MOVE);
  deliver({true, "chess1:m:1:2:f1c4"}, APPLY_MOVE, APPLY_MOVE);
  deliver({false, "chess1:m:1:3:b8c6"}, APPLY_MOVE, APPLY_MOVE);
  deliver({true, "chess1:m:1:4:d1h5"}, APPLY_MOVE, APPLY_MOVE);
  deliver({false, "chess1:m:1:5:g8f6"}, APPLY_MOVE, APPLY_MOVE);
  deliver({true, "chess1:m:1:6:h5f7"}, APPLY_MOVE, APPLY_MOVE);

  // Both boards see checkmate.
  chess::generateLegalMoves(posA, scratch);
  CHECK(scratch.count == 0 && chess::isInCheck(posA));
  chess::generateLegalMoves(posB, scratch);
  CHECK(scratch.count == 0 && chess::isInCheck(posB));

  // Resign after checkmate -> ignored (prevents double counting)!
  deliver({false, "chess1:r:1"}, APPLY_IGNORED, APPLY_IGNORED);

  // Non-sequential gameId jump -> ignored!
  deliver({false, "chess1:n:5:0"}, APPLY_IGNORED, APPLY_IGNORED);

  // Rematch: gameId 2, colors swapped (creator is now Black, joiner is White!).
  deliver({false, "chess1:n:2:0"}, APPLY_NEW_GAME, APPLY_NEW_GAME);
  CHECK(!boardA.amWhite() && boardB.amWhite());
  CHECK(!boardA.isMyTurn(posA) && boardB.isMyTurn(posB));

  // Joiner (now White) plays 1. d4, creator (Black) resigns.
  deliver({false, "chess1:m:2:0:d2d4"}, APPLY_MOVE, APPLY_MOVE);
  deliver({true, "chess1:r:2"}, APPLY_RESIGN, APPLY_RESIGN);
  CHECK(boardA.resigned && !boardA.resignerWhite);
  CHECK(boardB.resigned && !boardB.resignerWhite);

  // Reconnect replay: a freshly rebooted Board B replays the entire roomLog from 0 and reaches identical state.
  RoomGame rebootB;
  rebootB.reset(false);
  chess::Position posReboot;
  chess::setStartPosition(posReboot);
  for (const SimItem &it : roomLog) {
    chess::Move mv{};
    ApplyResult r = rebootB.applyItem(it.text.c_str(), !it.fromCreator, posReboot, scratch, &mv, isPosOver(posReboot, rebootB));
    if (r == APPLY_MOVE) {
      chess::Undo u;
      chess::makeMove(posReboot, mv, u);
    }
  }
  CHECK(rebootB.gameId == 2 && rebootB.amWhite() && rebootB.resigned && !rebootB.resignerWhite);
  CHECK(chess::positionKey(posReboot) == chess::positionKey(posB));
}

int main() {
  testParseAndFormat();
  testTwoBoardSyncAndSecurity();
  std::printf("chess_room: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
