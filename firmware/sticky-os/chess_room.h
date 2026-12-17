// Remote two-Sticky chess room client over the user's own MQTT broker (runs on netTask).
//
// Zero cloud signup required: uses the MQTT broker configured in Sticky settings
// (mqtt.host, mqtt.port, mqtt.user, mqtt.password, mqtt.tls, mqtt.ca) with retained
// messages under `sticky/chess/<CODE>/m/<seq>-<boardId>` so two Stickies can play
// asynchronously even across sleep cycles. Stores active room state in its own NVS
// namespace ("chess_room").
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
  CR_CREATE,  // create a new local 6-char room code (creator plays White)
  CR_JOIN,    // a: 6-char room code (joiner plays Black)
  CR_POLL,    // fetch retained moves with seq > lastSeen from MQTT broker
  CR_SEND,    // a: text payload, b: cid (idempotency key)
  CR_LEAVE,   // leave room + clear NVS
};

struct ChessRoomResult {
  ChessRoomJob job = CR_NONE;
  int status = 0;
  String error;
  String room;
  std::vector<ChessRoomItem> items;
  bool resetReplay = false;  // true if freshly joined or replaying from 0
};

void chessRoomBegin(const String &boardId);
bool chessRoomAvailable();  // true when user has configured mqtt.host
bool chessRoomInRoom();
bool chessRoomAmCreator();
String chessRoomId();
String chessRoomBrokerHost();
bool chessRoomBusy();
bool chessRoomSending();
ChessRoomJob chessRoomDoing();
uint32_t chessRoomCountedGame();
void chessRoomMarkCounted(uint32_t gameId);

bool chessRoomAsk(ChessRoomJob job, const String &a = "", const String &b = "");
void chessRoomSend(const String &text, const String &cid);  // durable outbox, retried until published
void chessRoomLeave();                                      // queued leave, never dropped by poll
void chessRoomResetReplay();                                // rewind lastSeen to 0 for full replay
void chessRoomService(bool onScreen, bool waitingForOpponent);  // called on netTask
bool chessRoomFinish(ChessRoomResult &out);                     // called on loop
void chessRoomPollSoon();
void chessRoomForget();  // local NVS clear (used on factory reset)
