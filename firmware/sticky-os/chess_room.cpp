// Remote two-Sticky chess transport over the user's own MQTT broker.
// Zero cloud servers: uses retained messages on `sticky/chess/<CODE>/m/<seq>-<senderId>`
// over the broker configured in Settings (mqtt.host / mqtt.port / mqtt.tls / mqtt.ca).
#include "chess_room.h"
#include "config.h"
#include "net.h"

#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include "netclient.h"
#include <algorithm>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <vector>

static const char *CR_NVS = "chess_room";
static const char *CR_TOPIC_PREFIX = "sticky/chess/";
static const uint32_t CR_POLL_WAIT_MS = 3500;   // waiting for opponent's move on screen
static const uint32_t CR_POLL_TURN_MS = 12000;  // our turn on screen (catch resign/rematch)
static const uint32_t CR_POLL_MAX_MS = 60000;
static const uint16_t CR_MQTT_BUF = 512;

static SemaphoreHandle_t crLock = nullptr;

// Persisted state (NVS "chess_room").
static String crBoardId;
static String crRoom;
static bool crAmCreator = false;
static uint32_t crLastSeen = 0;
static uint32_t crCountedGame = 0;

// Cross-task mailbox (protected by crLock).
static ChessRoomJob crPendingJob = CR_NONE;
static String crPendingA, crPendingB;
static bool crPendingLeave = false;
static bool crHasOutbox = false;
static String crOutboxText, crOutboxCid;
static uint32_t crOutboxRetryAt = 0;
static uint8_t crOutboxFails = 0;

static ChessRoomJob crRunningJob = CR_NONE;
static bool crResultReady = false;
static ChessRoomResult crResult;
static uint32_t crNextPollAt = 0;
static uint32_t crPollGap = CR_POLL_WAIT_MS;
static bool crNeedResetReplay = false;

static void crEnsureLock() {
  if (!crLock) crLock = xSemaphoreCreateMutex();
}

static void crSaveNvs() {
  Preferences p;
  if (!p.begin(CR_NVS, false)) return;
  p.putString("room", crRoom);
  p.putBool("creator", crAmCreator);
  p.putUInt("last", crLastSeen);
  p.putUInt("counted", crCountedGame);
  p.end();
}

static void crClearNvs() {
  Preferences p;
  if (!p.begin(CR_NVS, false)) return;
  p.clear();
  p.end();
}

static void crLoadNvs() {
  Preferences p;
  if (!p.begin(CR_NVS, true)) return;
  crRoom = p.getString("room", "");
  crAmCreator = p.getBool("creator", false);
  crLastSeen = p.getUInt("last", 0);
  crCountedGame = p.getUInt("counted", 0);
  p.end();
}

static String crNormalizeCode(const String &raw) {
  String out;
  for (size_t i = 0; i < raw.length() && out.length() < 12; i++) {
    char c = raw[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) out += c;
  }
  return out;
}

static String crGenerateCode() {
  static const char ALPH[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";  // unambiguous (no 0/O/1/I)
  String code;
  code.reserve(6);
  for (int i = 0; i < 6; i++) code += ALPH[esp_random() % (sizeof(ALPH) - 1)];
  return code;
}

void chessRoomBegin(const String &boardId) {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crBoardId = boardId;
  crBoardId.replace("/", "");
  crBoardId.replace("#", "");
  crBoardId.replace("+", "");
  crBoardId.replace("-", "");
  if (!crBoardId.length()) crBoardId = "sticky";
  crLoadNvs();
  crNextPollAt = millis() + 500;
  crPollGap = CR_POLL_WAIT_MS;
  xSemaphoreGive(crLock);
}

bool chessRoomAvailable() { return appBrokerConfigured(); }

bool chessRoomInRoom() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  bool ok = crRoom.length() > 0;
  xSemaphoreGive(crLock);
  return ok;
}

bool chessRoomAmCreator() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  bool v = crAmCreator;
  xSemaphoreGive(crLock);
  return v;
}

String chessRoomId() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  String v = crRoom;
  xSemaphoreGive(crLock);
  return v;
}

String chessRoomBrokerHost() { return cfg::str("mqtt.host"); }

bool chessRoomBusy() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  bool v = crPendingJob != CR_NONE || crRunningJob != CR_NONE;
  xSemaphoreGive(crLock);
  return v;
}

bool chessRoomSending() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  bool v = crHasOutbox || crRunningJob == CR_SEND;
  xSemaphoreGive(crLock);
  return v;
}

ChessRoomJob chessRoomDoing() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  ChessRoomJob j = crRunningJob != CR_NONE ? crRunningJob : crPendingJob;
  xSemaphoreGive(crLock);
  return j;
}

uint32_t chessRoomCountedGame() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  uint32_t v = crCountedGame;
  xSemaphoreGive(crLock);
  return v;
}

void chessRoomMarkCounted(uint32_t gameId) {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  if (gameId > crCountedGame) {
    crCountedGame = gameId;
    crSaveNvs();
  }
  xSemaphoreGive(crLock);
}

bool chessRoomAsk(ChessRoomJob job, const String &a, const String &b) {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  if (crPendingJob != CR_NONE || crRunningJob != CR_NONE) {
    xSemaphoreGive(crLock);
    return false;
  }
  crPendingJob = job;
  crPendingA = a;
  crPendingB = b;
  xSemaphoreGive(crLock);
  return true;
}

void chessRoomSend(const String &text, const String &cid) {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crOutboxText = text;
  crOutboxCid = cid;
  crHasOutbox = true;
  crOutboxRetryAt = 0;
  crOutboxFails = 0;
  xSemaphoreGive(crLock);
}

void chessRoomLeave() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crPendingLeave = true;
  crHasOutbox = false;
  crOutboxText = crOutboxCid = "";
  xSemaphoreGive(crLock);
}

void chessRoomResetReplay() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crLastSeen = 0;
  crNeedResetReplay = true;
  crNextPollAt = 0;
  xSemaphoreGive(crLock);
}

void chessRoomPollSoon() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crNextPollAt = 0;
  crPollGap = CR_POLL_WAIT_MS;
  xSemaphoreGive(crLock);
}

void chessRoomForget() {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  crRoom = "";
  crAmCreator = false;
  crLastSeen = 0;
  crCountedGame = 0;
  crHasOutbox = false;
  crOutboxText = crOutboxCid = "";
  crPendingLeave = false;
  crPendingJob = CR_NONE;
  crClearNvs();
  xSemaphoreGive(crLock);
}

bool chessRoomFinish(ChessRoomResult &out) {
  crEnsureLock();
  xSemaphoreTake(crLock, portMAX_DELAY);
  if (!crResultReady) {
    xSemaphoreGive(crLock);
    return false;
  }
  out = std::move(crResult);
  crResult = ChessRoomResult{};
  crResultReady = false;
  xSemaphoreGive(crLock);
  return true;
}

// ---------------------------------------------------------------- MQTT transport (netTask only)

struct CrBroker {
  NetSecure tls;
  NetPlain plain;
  PubSubClient mqtt;
  String host;
  String why;
  NetTls *use = nullptr;
  ~CrBroker() { delete use; }
  bool open(const String &clientId) {
    host = cfg::str("mqtt.host");
    String user = cfg::str("mqtt.user"), pass = cfg::str("mqtt.password");
    uint16_t port = cfg::num("mqtt.port");
    if (!host.length()) return why = "MQTT broker not configured", false;
    Client *c = &plain;
    if (cfg::flag("mqtt.tls")) {
      netTrust(tls, true);
      use = new NetTls;
      c = &tls;
    }
    mqtt.setClient(*c);
    mqtt.setServer(host.c_str(), port);
    if (!mqtt.setBufferSize(CR_MQTT_BUF)) return why = "no memory", false;
    mqtt.setSocketTimeout(5);
    bool tcp = c == &tls ? tls.connect(host.c_str(), port, 4000) : plain.connect(host.c_str(), port, 4000);
    if (!tcp) {
      why = "MQTT broker unreachable";
      return false;
    }
    if (mqtt.connect(clientId.c_str(), user.length() ? user.c_str() : nullptr, user.length() ? pass.c_str() : nullptr))
      return true;
    why = "MQTT connect failed (" + String(mqtt.state()) + ")";
    return false;
  }
};

struct CrCollected {
  uint32_t seq;
  String sender;
  String text;
};

static std::vector<CrCollected> *crCollectVec = nullptr;
static String crCollectPrefix;

static void crOnMqtt(char *topic, uint8_t *payload, unsigned int length) {
  if (!crCollectVec || !length) return;
  String t(topic);
  if (!t.startsWith(crCollectPrefix)) return;
  String suffix = t.substring(crCollectPrefix.length());
  int dash = suffix.indexOf('-');
  if (dash <= 0) return;
  uint32_t seq = (uint32_t)strtoul(suffix.substring(0, dash).c_str(), nullptr, 10);
  if (seq == 0) return;
  String sender = suffix.substring(dash + 1);
  String body;
  body.reserve(length + 1);
  for (unsigned int i = 0; i < length; i++) body += (char)payload[i];
  crCollectVec->push_back({seq, sender, body});
}

static bool crMqttPoll(const String &room, const String &myId, uint32_t afterSeq, std::vector<ChessRoomItem> &outItems,
                       uint32_t &maxSeqOut, String &errOut) {
  outItems.clear();
  maxSeqOut = afterSeq;
  CrBroker b;
  b.mqtt.setCallback(crOnMqtt);
  if (!b.open("sticky-ch-" + deviceId())) {
    errOut = b.why;
    return false;
  }
  std::vector<CrCollected> raw;
  crCollectVec = &raw;
  crCollectPrefix = String(CR_TOPIC_PREFIX) + room + "/m/";
  String subTopic = crCollectPrefix + "+";
  if (!b.mqtt.subscribe(subTopic.c_str())) {
    crCollectVec = nullptr;
    b.mqtt.disconnect();
    errOut = "MQTT subscribe failed";
    return false;
  }
  // Retained messages arrive right after SUBACK; stop early once quiet after receiving or at 700 ms.
  uint32_t start = millis(), lastRx = start;
  size_t prevN = 0;
  while (millis() - start < 700) {
    b.mqtt.loop();
    if (raw.size() != prevN) {
      prevN = raw.size();
      lastRx = millis();
    } else if (prevN > 0 && millis() - lastRx > 150) {
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  crCollectVec = nullptr;
  b.mqtt.disconnect();

  std::sort(raw.begin(), raw.end(), [](const CrCollected &a, const CrCollected &b) {
    if (a.seq != b.seq) return a.seq < b.seq;
    return a.sender < b.sender;
  });

  for (const auto &c : raw) {
    if (c.seq > maxSeqOut) maxSeqOut = c.seq;
    if (c.seq <= afterSeq) continue;
    ChessRoomItem it;
    it.n = c.seq;
    it.mine = (c.sender == myId);
    it.name = c.sender;
    it.text = c.text;
    outItems.push_back(std::move(it));
  }
  return true;
}

static bool crMqttPublish(const String &room, const String &myId, uint32_t seq, const String &text, String &errOut) {
  CrBroker b;
  if (!b.open("sticky-ch-" + deviceId())) {
    errOut = b.why;
    return false;
  }
  String topic = String(CR_TOPIC_PREFIX) + room + "/m/" + String(seq) + "-" + myId;
  bool ok = b.mqtt.publish(topic.c_str(), (const uint8_t *)text.c_str(), text.length(), true);
  b.mqtt.loop();
  vTaskDelay(pdMS_TO_TICKS(30));
  b.mqtt.disconnect();
  if (!ok) errOut = "MQTT publish failed";
  return ok;
}

static void crDeliver(ChessRoomResult &&r) {
  xSemaphoreTake(crLock, portMAX_DELAY);
  crResult = std::move(r);
  crResultReady = true;
  crRunningJob = CR_NONE;
  xSemaphoreGive(crLock);
}

void chessRoomService(bool onScreen, bool waitingForOpponent) {
  crEnsureLock();
  if (!appBrokerConfigured()) return;

  ChessRoomJob job = CR_NONE;
  String a, b, room, boardId;
  uint32_t lastSeen = 0;
  bool resetReplay = false;

  xSemaphoreTake(crLock, portMAX_DELAY);
  room = crRoom;
  boardId = crBoardId;
  lastSeen = crLastSeen;

  if (crPendingLeave) {
    crPendingLeave = false;
    job = CR_LEAVE;
    crRunningJob = CR_LEAVE;
  } else if (crPendingJob != CR_NONE) {
    job = crPendingJob;
    a = crPendingA;
    b = crPendingB;
    crPendingJob = CR_NONE;
    crPendingA = crPendingB = "";
    crRunningJob = job;
  } else if (crHasOutbox && room.length() && netUp() && (int32_t)(millis() - crOutboxRetryAt) >= 0) {
    job = CR_SEND;
    a = crOutboxText;
    b = crOutboxCid;
    crRunningJob = CR_SEND;
  } else if (onScreen && room.length() && netUp() && !crResultReady && (int32_t)(millis() - crNextPollAt) >= 0) {
    job = CR_POLL;
    resetReplay = crNeedResetReplay;
    crNeedResetReplay = false;
    crRunningJob = CR_POLL;
  }
  xSemaphoreGive(crLock);

  if (job == CR_NONE) return;

  ChessRoomResult res;
  res.job = job;

  if (job == CR_LEAVE) {
    xSemaphoreTake(crLock, portMAX_DELAY);
    crRoom = "";
    crAmCreator = false;
    crLastSeen = 0;
    crCountedGame = 0;
    crHasOutbox = false;
    crOutboxText = crOutboxCid = "";
    crClearNvs();
    crRunningJob = CR_NONE;
    xSemaphoreGive(crLock);
    Serial.println("chess_room: left MQTT room");
    return;
  }

  if (job == CR_CREATE) {
    if (!netUp()) {
      res.error = "No WiFi";
      return crDeliver(std::move(res));
    }
    // Verify MQTT broker is reachable before creating the room so errors surface right away.
    CrBroker probe;
    if (!probe.open("sticky-ch-" + deviceId())) {
      res.error = probe.why;
      return crDeliver(std::move(res));
    }
    probe.mqtt.disconnect();

    String code = crGenerateCode();
    xSemaphoreTake(crLock, portMAX_DELAY);
    crRoom = code;
    crAmCreator = true;
    crLastSeen = 0;
    crCountedGame = 0;
    crHasOutbox = false;
    crNextPollAt = millis() + CR_POLL_WAIT_MS;
    crPollGap = CR_POLL_WAIT_MS;
    crSaveNvs();
    xSemaphoreGive(crLock);

    res.status = 200;
    res.room = code;
    Serial.printf("chess_room: created MQTT room %s on %s\n", code.c_str(), cfg::str("mqtt.host").c_str());
    return crDeliver(std::move(res));
  }

  if (job == CR_JOIN) {
    if (!netUp()) {
      res.error = "No WiFi";
      return crDeliver(std::move(res));
    }
    String code = crNormalizeCode(a);
    if (code.length() < 4) {
      res.error = "Enter a room code (e.g. K7M2P9)";
      return crDeliver(std::move(res));
    }
    std::vector<ChessRoomItem> items;
    uint32_t maxSeq = 0;
    String err;
    if (!crMqttPoll(code, boardId, 0, items, maxSeq, err)) {
      res.error = err;
      return crDeliver(std::move(res));
    }
    xSemaphoreTake(crLock, portMAX_DELAY);
    crRoom = code;
    crAmCreator = false;
    crLastSeen = maxSeq;
    crCountedGame = 0;
    crHasOutbox = false;
    crNeedResetReplay = false;
    crNextPollAt = millis() + CR_POLL_WAIT_MS;
    crPollGap = CR_POLL_WAIT_MS;
    crSaveNvs();
    xSemaphoreGive(crLock);

    res.status = 200;
    res.room = code;
    res.items = std::move(items);
    res.resetReplay = true;
    Serial.printf("chess_room: joined MQTT room %s (%u existing items)\n", code.c_str(), (unsigned)res.items.size());
    return crDeliver(std::move(res));
  }

  if (job == CR_SEND) {
    uint32_t nextSeq = lastSeen + 1;
    String err;
    if (crMqttPublish(room, boardId, nextSeq, a, err)) {
      xSemaphoreTake(crLock, portMAX_DELAY);
      if (crOutboxCid == b) {
        crHasOutbox = false;
        crOutboxText = crOutboxCid = "";
        crOutboxFails = 0;
      }
      if (nextSeq > crLastSeen) crLastSeen = nextSeq;
      crSaveNvs();
      crNextPollAt = millis() + CR_POLL_WAIT_MS;
      crPollGap = CR_POLL_WAIT_MS;
      xSemaphoreGive(crLock);
      res.status = 200;
      Serial.printf("chess_room: published seq %u to %s\n", (unsigned)nextSeq, room.c_str());
      return crDeliver(std::move(res));
    } else {
      xSemaphoreTake(crLock, portMAX_DELAY);
      crOutboxFails = min<uint8_t>(crOutboxFails + 1, 6);
      uint32_t backoff = min<uint32_t>(30000u, 1500u << min<uint8_t>(crOutboxFails - 1, 4));
      crOutboxRetryAt = millis() + backoff;
      crRunningJob = CR_NONE;
      xSemaphoreGive(crLock);
      Serial.printf("chess_room: publish failed (%s), retry in %u ms\n", err.c_str(), (unsigned)backoff);
      return;
    }
  }

  if (job == CR_POLL) {
    std::vector<ChessRoomItem> items;
    uint32_t maxSeq = lastSeen;
    String err;
    if (crMqttPoll(room, boardId, lastSeen, items, maxSeq, err)) {
      xSemaphoreTake(crLock, portMAX_DELAY);
      if (maxSeq > crLastSeen) {
        crLastSeen = maxSeq;
        crSaveNvs();
      }
      uint32_t baseGap = waitingForOpponent ? CR_POLL_WAIT_MS : CR_POLL_TURN_MS;
      crPollGap = baseGap;
      crNextPollAt = millis() + crPollGap;
      xSemaphoreGive(crLock);
      res.status = 200;
      res.items = std::move(items);
      res.resetReplay = resetReplay;
      if (!res.items.empty() || resetReplay) return crDeliver(std::move(res));
      // Nothing new: silently finish without triggering a redraw
      xSemaphoreTake(crLock, portMAX_DELAY);
      crRunningJob = CR_NONE;
      xSemaphoreGive(crLock);
      return;
    } else {
      xSemaphoreTake(crLock, portMAX_DELAY);
      crPollGap = min<uint32_t>(CR_POLL_MAX_MS, crPollGap * 2);
      crNextPollAt = millis() + crPollGap;
      crRunningJob = CR_NONE;
      xSemaphoreGive(crLock);
      Serial.printf("chess_room: poll failed (%s), next in %u ms\n", err.c_str(), (unsigned)crPollGap);
      return;
    }
  }
}
