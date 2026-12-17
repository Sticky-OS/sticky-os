// Freestanding wire protocol and state machine for two-Sticky remote chess rooms.
//
// Rides over the user's configured MQTT broker (retained messages on sticky/chess/<CODE>/m/<seq>-<boardId>)
// using compact versioned ASCII items ("chess1:...") so it works with zero server
// changes and ignores any non-chess messages in the room.
//
// Wire items:
//   chess1:m:<gameId>:<ply>:<uci>     a move at 0-based ply (e.g. "chess1:m:1:0:e2e4")
//   chess1:r:<gameId>                 sender resigns gameId
//   chess1:n:<gameId>:<creatorWhite>  start new gameId (creatorWhite: 1 or 0)
//
// Turn spoofing prevention: the server attributes `mine` from the per-board Bearer
// token, so applyItem() rejects any move whose `mine` flag does not match whose turn
// it is on the board. Every move is also validated against ChessCore's legal moves.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "src/crossplay/chess/ChessCore.h"

namespace chessroom {

enum EventType : uint8_t { EV_NONE = 0, EV_MOVE = 1, EV_RESIGN = 2, EV_NEW = 3 };

struct Event {
  EventType type = EV_NONE;
  uint32_t gameId = 0;
  int ply = 0;
  char uci[8] = "";
  bool creatorWhite = true;
};

inline bool parseUint(const char *&p, uint32_t &out) {
  if (!p || *p < '0' || *p > '9') return false;
  uint64_t v = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10u + static_cast<uint64_t>(*p - '0');
    if (v > 0xFFFFFFFFull) return false;
    ++p;
  }
  out = static_cast<uint32_t>(v);
  return true;
}

inline bool validUci(const char *s) {
  size_t len = std::strlen(s);
  if (len != 4 && len != 5) return false;
  if (s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return false;
  if (s[2] < 'a' || s[2] > 'h' || s[3] < '1' || s[3] > '8') return false;
  if (len == 5 && s[4] != 'q' && s[4] != 'r' && s[4] != 'b' && s[4] != 'n') return false;
  return true;
}

inline bool parseEvent(const char *text, Event &out) {
  out = Event{};
  if (!text || std::strncmp(text, "chess1:", 7) != 0) return false;
  const char *p = text + 7;
  char kind = *p++;
  if (*p++ != ':') return false;

  uint32_t gid = 0;
  if (!parseUint(p, gid) || gid == 0) return false;

  if (kind == 'r') {
    if (*p != '\0') return false;
    out.type = EV_RESIGN;
    out.gameId = gid;
    return true;
  }
  if (*p++ != ':') return false;

  if (kind == 'n') {
    if ((*p != '0' && *p != '1') || p[1] != '\0') return false;
    out.type = EV_NEW;
    out.gameId = gid;
    out.creatorWhite = (*p == '1');
    return true;
  }
  if (kind == 'm') {
    uint32_t ply = 0;
    if (!parseUint(p, ply) || ply > 4096u || *p++ != ':') return false;
    if (!validUci(p)) return false;
    out.type = EV_MOVE;
    out.gameId = gid;
    out.ply = static_cast<int>(ply);
    std::strncpy(out.uci, p, sizeof(out.uci) - 1);
    out.uci[sizeof(out.uci) - 1] = '\0';
    return true;
  }
  return false;
}

inline void formatMove(uint32_t gameId, int ply, const char *uci, char out[40]) {
  std::snprintf(out, 40, "chess1:m:%u:%d:%s", static_cast<unsigned>(gameId), ply, uci);
}

inline void formatResign(uint32_t gameId, char out[24]) {
  std::snprintf(out, 24, "chess1:r:%u", static_cast<unsigned>(gameId));
}

inline void formatNewGame(uint32_t gameId, bool creatorWhite, char out[32]) {
  std::snprintf(out, 32, "chess1:n:%u:%d", static_cast<unsigned>(gameId), creatorWhite ? 1 : 0);
}

// Deterministic client idempotency key (^[A-Za-z0-9_-]{4,32}$) for POST /v1/rooms/<r>/items.
inline void makeCid(uint32_t gameId, int ply, char kind, char out[24]) {
  std::snprintf(out, 24, "cg%u_%c%d", static_cast<unsigned>(gameId), kind, ply);
}

enum ApplyResult : uint8_t {
  APPLY_IGNORED = 0,
  APPLY_MOVE = 1,
  APPLY_RESIGN = 2,
  APPLY_NEW_GAME = 3,
};

// Tracks one remote room's game synchronization state.
struct RoomGame {
  bool amCreator = true;
  uint32_t gameId = 1;
  bool creatorWhite = true;
  int appliedPlies = 0;
  bool resigned = false;
  bool resignerWhite = false;

  void reset(bool creator) {
    amCreator = creator;
    gameId = 1;
    creatorWhite = true;
    appliedPlies = 0;
    resigned = false;
    resignerWhite = false;
  }

  bool amWhite() const { return amCreator ? creatorWhite : !creatorWhite; }
  bool isMyTurn(const chess::Position &pos) const { return !resigned && pos.whiteToMove == amWhite(); }

  // Processes one room item in order. Validates turn ownership (via `mine`) and
  // move legality (via ChessCore). Does NOT mutate `pos` when returning APPLY_IGNORED.
  // `currentOver` is true when the current game has already ended on the board
  // (mate/stalemate/draw/resign), preventing mid-game resets or post-mate resigns.
  ApplyResult applyItem(const char *text, bool mine, chess::Position &pos, chess::MoveList &legal,
                        chess::Move *outMove = nullptr, bool currentOver = false) {
    Event ev;
    if (!parseEvent(text, ev)) return APPLY_IGNORED;

    if (ev.type == EV_NEW) {
      if (gameId == 0xFFFFFFFFu || ev.gameId != gameId + 1u) return APPLY_IGNORED;
      if (!currentOver && !resigned && appliedPlies > 0) return APPLY_IGNORED;
      gameId = ev.gameId;
      creatorWhite = ev.creatorWhite;
      appliedPlies = 0;
      resigned = false;
      resignerWhite = false;
      chess::setStartPosition(pos);
      return APPLY_NEW_GAME;
    }

    if (ev.gameId != gameId) return APPLY_IGNORED;

    if (ev.type == EV_RESIGN) {
      if (resigned || currentOver) return APPLY_IGNORED;
      resigned = true;
      resignerWhite = mine ? amWhite() : !amWhite();
      return APPLY_RESIGN;
    }

    if (ev.type == EV_MOVE) {
      if (resigned || currentOver || ev.ply != appliedPlies) return APPLY_IGNORED;
      const bool expectedMine = (pos.whiteToMove == amWhite());
      if (mine != expectedMine) return APPLY_IGNORED;  // reject spoofed opponent/self moves

      legal.clear();
      chess::generateLegalMoves(pos, legal);
      for (int i = 0; i < legal.count; ++i) {
        char u[8];
        chess::moveToString(legal.moves[i], u);
        if (std::strcmp(u, ev.uci) == 0) {
          if (outMove) *outMove = legal.moves[i];
          ++appliedPlies;
          return APPLY_MOVE;
        }
      }
      return APPLY_IGNORED;
    }
    return APPLY_IGNORED;
  }
};

}  // namespace chessroom
