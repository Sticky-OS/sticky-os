#include "chess_room.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

#include "json.h"
#include "net.h"
#include "settings.h"

#ifndef CHESS_ROOM_URL
#define CHESS_ROOM_URL "https://rooms.stickyos.org"
#endif

static const char *CR_NVS = "chess_room";
static const uint32_t CR_POLL_WAIT_MS = 3000;   // waiting for opponent's move on screen
static const uint32_t CR_POLL_TURN_MS = 12000;  // our turn on screen (still catch resign/rematch)
static const uint32_t CR_POLL_MAX_MS = 60000;
static const uint32_t CR_RETRY_MIN_MS = 2000;
static const uint32_t CR_RETRY_MAX_MS = 15000;

static String crBoard;
static String crRoom, crToken, crPw, crInvite;
static bool crCreator = true;
static uint32_t crLastSeen = 0, crEpoch = 0, crCountedGame = 0;

// Durable one-slot outbox for outbound chess events (moves, resigns, new games).
// Kept separate from CR_POLL so an in-flight poll can never drop a player action,
// and persisted to NVS so transient network errors or reboots retry with the same cid.
static String crOutboxText, crOutboxCid;
static uint32_t crOutboxRetryAt = 0, crOutboxGap = CR_RETRY_MIN_MS;
static volatile bool crLeavePending = false;

static SemaphoreHandle_t crLock = nullptr;
static struct {
  ChessRoomJob job = CR_NONE;
  String a, b;
} crAsked;
static volatile bool crAskedSet = false;
static volatile uint8_t crRunning = CR_NONE;
static volatile bool crResultSet = false;
static ChessRoomResult crResult;
static volatile bool crPollNow = false;
static uint32_t crPollAt = 0, crPollGap = CR_POLL_WAIT_MS;

struct CrGuard {
  CrGuard() {
    if (crLock) xSemaphoreTake(crLock, portMAX_DELAY);
  }
  ~CrGuard() {
    if (crLock) xSemaphoreGive(crLock);
  }
};

static String baseUrl() {
  String u = CHESS_ROOM_URL;
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u;
}

static bool urlAllowed(const String &u) {
  if (u.startsWith("https://")) return true;
#ifdef STICKY_CHAT_ALLOW_HTTP
  if (u.startsWith("http://")) return true;
#endif
  return false;
}

static void saveNvs() {
  Preferences p;
  if (!p.begin(CR_NVS, false)) return;
  p.putString("room", crRoom);
  p.putString("token", crToken);
  p.putString("pw", crPw);
  p.putString("inv", crInvite);
  p.putBool("creator", crCreator);
  p.putUInt("cg", crCountedGame);
  p.putString("ob_txt", crOutboxText);
  p.putString("ob_cid", crOutboxCid);
  p.end();
}

static void clearNvs() {
  Preferences p;
  if (!p.begin(CR_NVS, false)) return;
  p.clear();
  p.end();
}

void chessRoomBegin(const String &boardId) {
  if (!crLock) crLock = xSemaphoreCreateMutex();
  crBoard = "";
  for (size_t i = 0; i < boardId.length() && crBoard.length() < 16; ++i) {
    char c = boardId[i];
    if (isxdigit((unsigned char)c)) crBoard += (char)tolower(c);
  }
  if (crBoard.length() < 4) crBoard = "0000";

  Preferences p;
  if (p.begin(CR_NVS, true)) {
    CrGuard g;
    crRoom = p.getString("room", "");
    crToken = p.getString("token", "");
    crPw = p.getString("pw", "");
    crInvite = p.getString("inv", "");
    crCreator = p.getBool("creator", true);
    crCountedGame = p.getUInt("cg", 0);
    crOutboxText = p.getString("ob_txt", "");
    crOutboxCid = p.getString("ob_cid", "");
    crOutboxRetryAt = 0;
    crOutboxGap = CR_RETRY_MIN_MS;
    crLeavePending = false;
    crLastSeen = 0;  // replay full game from item 0 on boot so position stays exact
    crEpoch = 0;
    p.end();
  }
}

bool chessRoomInRoom() {
  CrGuard g;
  return crRoom.length() > 0 && crToken.length() > 0;
}
bool chessRoomAmCreator() {
  CrGuard g;
  return crCreator;
}
String chessRoomId() {
  CrGuard g;
  return crRoom;
}
String chessRoomPassword() {
  CrGuard g;
  return crPw;
}
String chessRoomInviteUrl() {
  CrGuard g;
  return crInvite;
}
bool chessRoomBusy() { return crAskedSet || crRunning != CR_NONE; }
bool chessRoomSending() {
  CrGuard g;
  return crOutboxText.length() > 0 || crRunning == CR_SEND || crLeavePending;
}
ChessRoomJob chessRoomDoing() { return (ChessRoomJob)(crRunning ? crRunning : (crAskedSet ? crAsked.job : CR_NONE)); }
uint32_t chessRoomCountedGame() {
  CrGuard g;
  return crCountedGame;
}
void chessRoomMarkCounted(uint32_t gameId) {
  CrGuard g;
  if (gameId > crCountedGame) {
    crCountedGame = gameId;
    saveNvs();
  }
}

bool chessRoomAsk(ChessRoomJob job, const String &a, const String &b) {
  CrGuard g;
  if (crAskedSet || crRunning != CR_NONE) return false;
  crAsked.job = job;
  crAsked.a = a;
  crAsked.b = b;
  crAskedSet = true;
  return true;
}

void chessRoomSend(const String &text, const String &cid) {
  CrGuard g;
  crOutboxText = text;
  crOutboxCid = cid;
  crOutboxRetryAt = 0;
  crOutboxGap = CR_RETRY_MIN_MS;
  saveNvs();
}

void chessRoomLeave() {
  CrGuard g;
  crOutboxText = crOutboxCid = "";
  crLeavePending = true;
  saveNvs();
}

void chessRoomResetReplay() {
  CrGuard g;
  crLastSeen = 0;
  crPollNow = true;
}

void chessRoomPollSoon() { crPollNow = true; }

void chessRoomForget() {
  CrGuard g;
  crRoom = crToken = crPw = crInvite = "";
  crOutboxText = crOutboxCid = "";
  crCreator = true;
  crLastSeen = crEpoch = crCountedGame = 0;
  crLeavePending = false;
  clearNvs();
}

bool chessRoomFinish(ChessRoomResult &out) {
  if (!crResultSet) return false;
  CrGuard g;
  if (!crResultSet) return false;
  out = std::move(crResult);
  crResult = ChessRoomResult{};
  crResultSet = false;
  return true;
}

// One short-lived HTTPS (or dev HTTP) request to the rooms service.
static int httpCall(const char *method, const String &path, const String &bearer, const String &body, String &resp) {
  String url = baseUrl() + path;
  if (!urlAllowed(url)) return -2;

  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(8000);
  http.setTimeout(10000);

  WiFiClient plain;
  WiFiClientSecure tls;
  bool began = false;
  if (url.startsWith("https://")) {
    netTrust(tls, false);
    began = http.begin(tls, url);
  } else {
    began = http.begin(plain, url);
  }
  if (!began) return -1;

  if (bearer.length()) http.addHeader("Authorization", "Bearer " + bearer);
  if (body.length()) http.addHeader("Content-Type", "application/json");

  int code = -1;
  if (strcmp(method, "GET") == 0) code = http.GET();
  else if (strcmp(method, "POST") == 0) code = http.POST(body);
  else if (strcmp(method, "DELETE") == 0) code = http.sendRequest("DELETE");

  if (code > 0) resp = http.getString();
  http.end();
  return code;
}

// Parses `"items":[{...}, ...]` from a rooms service response.
// Respects JSON string literals so a `]` or `}` inside a name/text never truncates parsing.
static void parseItems(const String &body, std::vector<ChessRoomItem> &out, uint32_t &maxN) {
  int pos = body.indexOf("\"items\"");
  if (pos < 0) return;
  pos = body.indexOf('[', pos);
  if (pos < 0) return;
  ++pos;
  const int len = body.length();

  while (pos < len) {
    while (pos < len && (body[pos] == ' ' || body[pos] == '\t' || body[pos] == '\r' || body[pos] == '\n' || body[pos] == ','))
      ++pos;
    if (pos >= len || body[pos] == ']') break;
    if (body[pos] != '{') break;
    int obj = pos;
    int close = obj + 1;
    int depth = 1;
    bool inStr = false, esc = false;
    while (close < len && depth > 0) {
      char c = body[close];
      if (esc) esc = false;
      else if (c == '\\' && inStr) esc = true;
      else if (c == '"') inStr = !inStr;
      else if (!inStr) {
        if (c == '{') ++depth;
        else if (c == '}') --depth;
      }
      if (depth > 0) ++close;
    }
    if (depth != 0) break;
    String slice = body.substring(obj, close + 1);
    ChessRoomItem item;
    item.n = (uint32_t)jsonInt(slice, "n");
    item.mine = jsonTrue(slice, "mine");
    item.name = jsonString(slice, "name");
    item.text = jsonString(slice, "text");
    if (item.n > 0) {
      if (item.n > maxN) maxN = item.n;
      out.push_back(std::move(item));
    }
    pos = close + 1;
  }
}

static String boardName() { return "Sticky-" + crBoard.substring(crBoard.length() > 4 ? crBoard.length() - 4 : 0); }

void chessRoomService(bool onScreen, bool waitingForOpponent) {
  if (!crLock || !netUp()) return;

  ChessRoomJob job = CR_NONE;
  String a, b, room, tok;
  uint32_t lastSeen = 0, epoch = 0;

  {
    CrGuard g;
    if (crResultSet) return;  // wait until loop collects the previous result
    uint32_t now = millis();
    if (crLeavePending) {
      crLeavePending = false;
      job = CR_LEAVE;
    } else if (crAskedSet) {
      job = crAsked.job;
      a = crAsked.a;
      b = crAsked.b;
      crAskedSet = false;
    } else if (crOutboxText.length() && crRoom.length() && crToken.length() &&
               (crOutboxRetryAt == 0 || (int32_t)(now - crOutboxRetryAt) >= 0)) {
      job = CR_SEND;
      a = crOutboxText;
      b = crOutboxCid;
    } else if (onScreen && crRoom.length() && crToken.length()) {
      if (crPollNow || (int32_t)(now - crPollAt) >= 0) {
        crPollNow = false;
        job = CR_POLL;
      }
    }
    if (job == CR_NONE) return;
    room = crRoom;
    tok = crToken;
    lastSeen = crLastSeen;
    epoch = crEpoch;
    crRunning = job;
  }

  ChessRoomResult res;
  res.job = job;
  String body;

  if (job == CR_CREATE) {
    String req = "{\"board\":\"" + jsonEscape(crBoard) + "\",\"name\":\"" + jsonEscape(boardName()) +
                 "\",\"room_name\":\"Chess\",\"max_members\":2,\"keep_items\":1000}";
    res.status = httpCall("POST", "/v1/rooms", "", req, body);
    if (res.status == 201 || res.status == 200) {
      String nr = jsonString(body, "room");
      String nt = jsonString(body, "token");
      String np = jsonString(body, "password");
      if (nr.length() && nt.length()) {
        String invBody;
        int ic = httpCall("POST", "/v1/rooms/" + nr + "/invites", nt, "{}", invBody);
        String invUrl = (ic == 201 || ic == 200) ? jsonString(invBody, "url") : "";
        {
          CrGuard g;
          crRoom = nr;
          crToken = nt;
          crPw = np;
          crInvite = invUrl;
          crCreator = true;
          crLastSeen = 0;
          crEpoch = 0;
          crCountedGame = 0;
          crOutboxText = crOutboxCid = "";
          saveNvs();
        }
        res.room = nr;
        res.text = invUrl;
        res.resetReplay = true;
      } else {
        res.error = "Bad server reply";
      }
    } else {
      res.error = jsonString(body, "error");
      if (!res.error.length()) res.error = "Could not create room";
    }
  } else if (job == CR_JOIN) {
    String r = a;
    r.trim();
    r.toLowerCase();
    String pw = b;
    pw.trim();
    pw.toLowerCase();
    String req = "{\"board\":\"" + jsonEscape(crBoard) + "\",\"name\":\"" + jsonEscape(boardName()) +
                 "\",\"password\":\"" + jsonEscape(pw) + "\"}";
    res.status = httpCall("POST", "/v1/rooms/" + r + "/join", "", req, body);
    if (res.status == 200) {
      String nt = jsonString(body, "token");
      if (nt.length()) {
        {
          CrGuard g;
          crRoom = r;
          crToken = nt;
          crPw = "";
          crInvite = "";
          crCreator = false;
          crLastSeen = 0;
          crEpoch = 0;
          crCountedGame = 0;
          crOutboxText = crOutboxCid = "";
          saveNvs();
        }
        res.room = r;
        res.resetReplay = true;
        crPollNow = true;
      } else {
        res.error = "Bad server reply";
      }
    } else {
      res.error = jsonString(body, "error");
      if (!res.error.length()) res.error = "Could not join room";
    }
  } else if (job == CR_CODE) {
    String req = "{\"board\":\"" + jsonEscape(crBoard) + "\",\"name\":\"" + jsonEscape(boardName()) + "\"}";
    res.status = httpCall("POST", "/v1/joincodes", "", req, body);
    if (res.status == 201 || res.status == 200) {
      res.text = jsonString(body, "code");
      res.more = jsonString(body, "poll_secret");
      if (!res.text.length() || !res.more.length()) res.error = "Bad server reply";
    } else {
      res.error = "Could not get join code";
    }
  } else if (job == CR_WAIT) {
    res.status = httpCall("GET", "/v1/joincodes/" + a, b, "", body);
    if (res.status == 200) {
      res.room = jsonString(body, "room");
      res.more = jsonString(body, "inviter");
    } else if (res.status != 202) {
      res.error = "Join code expired";
    }
  } else if (job == CR_ACCEPT) {
    res.status = httpCall("POST", "/v1/joincodes/" + a + "/accept", b, "{}", body);
    if (res.status == 200) {
      String nr = jsonString(body, "room");
      String nt = jsonString(body, "token");
      if (nr.length() && nt.length()) {
        {
          CrGuard g;
          crRoom = nr;
          crToken = nt;
          crPw = "";
          crInvite = "";
          crCreator = false;
          crLastSeen = 0;
          crEpoch = 0;
          crCountedGame = 0;
          crOutboxText = crOutboxCid = "";
          saveNvs();
        }
        res.room = nr;
        res.resetReplay = true;
        crPollNow = true;
      } else {
        res.error = "Bad server reply";
      }
    } else {
      res.error = "Could not accept invite";
    }
  } else if (job == CR_INVITE && room.length() && tok.length()) {
    res.status = httpCall("POST", "/v1/rooms/" + room + "/invites", tok, "{}", body);
    if (res.status == 201 || res.status == 200) {
      res.text = jsonString(body, "url");
      CrGuard g;
      crInvite = res.text;
      saveNvs();
    } else {
      res.error = "Could not create invite";
    }
  } else if ((job == CR_POLL || job == CR_SEND) && room.length() && tok.length()) {
    String path = "/v1/rooms/" + room + "/items?after=" + String(lastSeen);
    if (job == CR_SEND) {
      String req = "{\"cid\":\"" + jsonEscape(b) + "\",\"kind\":\"text\",\"text\":\"" + jsonEscape(a) + "\"}";
      res.status = httpCall("POST", path, tok, req, body);
    } else {
      res.status = httpCall("GET", path, tok, "", body);
    }
    if (res.status == 200 || res.status == 201) {
      if (job == CR_SEND) {
        CrGuard g;
        if (crOutboxCid == b) {
          crOutboxText = crOutboxCid = "";
          crOutboxRetryAt = 0;
          crOutboxGap = CR_RETRY_MIN_MS;
          saveNvs();
        }
      }
      uint32_t newEpoch = (uint32_t)jsonInt(body, "epoch");
      if (epoch != 0 && newEpoch != 0 && newEpoch != epoch) {
        // Room epoch changed: discard this partial page and refetch from 0.
        res.resetReplay = true;
        CrGuard g;
        crLastSeen = 0;
        crEpoch = newEpoch;
        crPollNow = true;
      } else {
        uint32_t maxN = lastSeen;
        parseItems(body, res.items, maxN);
        bool more = jsonTrue(body, "more");
        {
          CrGuard g;
          crLastSeen = maxN;
          if (newEpoch) crEpoch = newEpoch;
        }
        crPollGap = waitingForOpponent ? CR_POLL_WAIT_MS : CR_POLL_TURN_MS;
        crPollAt = millis() + (more ? 200u : crPollGap);
      }
    } else if (res.status == 401) {
      res.error = "Room closed";
      chessRoomForget();
    } else {
      if (job == CR_SEND) {
        CrGuard g;
        if (crOutboxCid == b) {
          crOutboxRetryAt = millis() + crOutboxGap;
          crOutboxGap = min<uint32_t>(crOutboxGap * 2u, CR_RETRY_MAX_MS);
        }
        res.error = "Send failed";
      } else {
        crPollGap = min<uint32_t>(crPollGap * 2u, CR_POLL_MAX_MS);
        crPollAt = millis() + crPollGap;
      }
    }
  } else if (job == CR_LEAVE) {
    if (room.length() && tok.length()) {
      res.status = httpCall("DELETE", "/v1/rooms/" + room + "/members/me", tok, "", body);
    }
    chessRoomForget();
  }

  {
    CrGuard g;
    crResult = std::move(res);
    crResultSet = true;
    crRunning = CR_NONE;
  }
}
