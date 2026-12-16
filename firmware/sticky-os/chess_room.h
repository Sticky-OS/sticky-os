// Remote two-Sticky chess room network client (runs on netTask).
//
// Talks to the Sticky OS rooms service (https://rooms.stickyos.org by default)
// using its own NVS namespace ("chess_room") so joining a chess game never
// touches any other room credentials.
#pragma once

#include <Arduino.h>
#include <vector>

struct ChessRoomItem {
  uint32_t n = 0;
  bool mine = false;
  String name;
  String text;
};

enum ChessRoomJob : uint8_t {
  CR_NONE = 0,
  CR_CREATE,  // create a new room (creator plays White) + fetch invite URL
  CR_JOIN,    // a: room id, b: 3-word password (joiner plays Black)
  CR_CODE,    // request a 6-digit phone-assisted join code -> text: code, more: poll_secret
  CR_WAIT,    // a: code, b: poll_secret -> status 202 (waiting) or 200 (room / more: inviter)
  CR_ACCEPT,  // a: code, b: poll_secret -> join the offered room
  CR_INVITE,  // refresh invite QR URL -> text: url
  CR_POLL,    // fetch items after lastSeen
  CR_SEND,    // a: text payload, b: cid (idempotency key)
  CR_LEAVE,   // leave room on server + clear NVS
};

struct ChessRoomResult {
  ChessRoomJob job = CR_NONE;
  int status = 0;
  String error;
  String room;
  String text;  // invite URL or 6-digit code
  String more;  // poll_secret or inviter name
  std::vector<ChessRoomItem> items;
  bool resetReplay = false;  // true if room epoch changed or freshly joined (replay from 0)
};

void chessRoomBegin(const String &boardId);
bool chessRoomInRoom();
bool chessRoomAmCreator();
String chessRoomId();
String chessRoomPassword();
String chessRoomInviteUrl();
bool chessRoomBusy();
bool chessRoomSending();
ChessRoomJob chessRoomDoing();
uint32_t chessRoomCountedGame();
void chessRoomMarkCounted(uint32_t gameId);

bool chessRoomAsk(ChessRoomJob job, const String &a = "", const String &b = "");
void chessRoomSend(const String &text, const String &cid);  // durable outbox, retried until 200
void chessRoomLeave();                                      // queued leave, never dropped by poll
void chessRoomResetReplay();                                // rewind lastSeen to 0 for full replay
void chessRoomService(bool onScreen, bool waitingForOpponent);  // called on netTask
bool chessRoomFinish(ChessRoomResult &out);                     // called on loop
void chessRoomPollSoon();
void chessRoomForget();  // local NVS clear (used on factory reset)
