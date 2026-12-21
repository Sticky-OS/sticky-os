// The connection to Home Assistant's websocket API: see hass.h, and hass_core.cpp for the parts
// tested on a computer (firmware/test/hass).
#include "hass.h"

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "netclient.h"
#include <deque>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/base64.h>

#include "config.h"
#include "hass_core.h"
#include "net.h"
#include "src/sdapp/sticky_app.h"


static const size_t OUT_MAX = 16 * 1024;             // one message from the app
static const size_t IN_MAX = 256 * 1024;             // one message from Home Assistant
static const size_t IN_QUEUED_MAX = 1024 * 1024;     // all those the app hasn't taken yet
static const uint32_t PING_EVERY_MS = 30000, SILENT_MS = 75000;

struct InMsg {
  char *text;
  size_t len;
};

static SemaphoreHandle_t lock;
static TaskHandle_t task;
static volatile bool stopAsk, running;
static int state = STICKY_HASS_OFF;
static char why[120];
static volatile bool changed;
static std::deque<std::string> *outq;
static std::deque<InMsg> *inq;
static size_t inBytes;
static uint32_t lastTakeAt, taken;  // when the loop last took a message, and how many since hassBegin

static void setState(int s, const char *w = "") {
  xSemaphoreTake(lock, portMAX_DELAY);
  bool news = s != state || strcmp(why, w);
  state = s;
  strlcpy(why, w, sizeof why);
  if (s != STICKY_HASS_READY) outq->clear();  // a new session: the app asks again once it's ready
  if (news) changed = true;
  xSemaphoreGive(lock);
  if (news) Serial.printf("hass: %s%s%s\n", s == STICKY_HASS_READY ? "logged in" : s == STICKY_HASS_CONNECTING ? "connecting" : s == STICKY_HASS_FAILED ? "failed" : "off", *w ? ": " : "", w);
}

bool hassConfigured() { return cfg::str("hass.url").length() && cfg::str("hass.token").length(); }

// Waits up to ms, a little at a time, so a close is heard at once. false: asked to stop.
static bool pause(uint32_t ms) {
  for (uint32_t t = 0; t < ms && !stopAsk; t += 100) vTaskDelay(pdMS_TO_TICKS(100));
  return !stopAsk;
}

static bool sendFrame(Client &c, int op, const char *data, size_t n) {
  uint32_t r = esp_random();
  uint8_t mask[4] = {(uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16), (uint8_t)(r >> 24)};
  std::string f;
  wsFrame(op, data, n, mask, f);
  size_t done = 0;
  uint32_t t0 = millis();
  while (done < f.size() && c.connected() && millis() - t0 < 10000) {
    size_t w = c.write((const uint8_t *)f.data() + done, f.size() - done);
    if (w) done += w;
    else vTaskDelay(1);
  }
  return done == f.size();
}

static void deliver(std::string &msg) {
  char *p = (char *)heap_caps_malloc(msg.size() + 1, MALLOC_CAP_SPIRAM);
  if (!p) return (void)Serial.println("hass: no memory for a message: dropped");
  memcpy(p, msg.data(), msg.size());
  p[msg.size()] = 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  if (inBytes + msg.size() > IN_QUEUED_MAX) {
    xSemaphoreGive(lock);
    heap_caps_free(p);
    return (void)Serial.println("hass: the app isn't keeping up: a message dropped");
  }
  inq->push_back({p, msg.size()});
  inBytes += msg.size();
  xSemaphoreGive(lock);
}

// One session: connect, log in, pass messages, until it drops or a stop is asked. Returns how long
// to wait before the next (0: at once; the token refused: until the settings change).
static uint32_t session(int fails) {
  String url = cfg::str("hass.url"), token = cfg::str("hass.token");
  if (!url.length() || !token.length()) return setState(STICKY_HASS_OFF), 5000;
  HassUrl u;
  std::string bad;
  if (!hassParseUrl(url.c_str(), u, bad)) return setState(STICKY_HASS_FAILED, bad.c_str()), 30000;
  if (!netUp()) return setState(STICKY_HASS_CONNECTING, "No WiFi"), 3000;
  setState(STICKY_HASS_CONNECTING);
  NetPlain plain;
  NetSecure tls;
  Client *c = &plain;
  if (u.tls) netTrust(tls, true), c = &tls;  // your own CA (mqtt.ca) when set, else the public ones
  char w[120];
  bool up = u.tls ? tls.connect(u.host.c_str(), u.port, 8000) : plain.connect(u.host.c_str(), u.port, 8000);
  char e[80] = "";
  int code = u.tls && !up ? tls.lastError(e, sizeof e) : 0;
  // Not signed by your own CA: perhaps by a public one (Nabu Casa, Let's Encrypt) while mqtt.ca is for the broker.
  if ((code == -0x2700 || code == -0x3000) && cfg::str("mqtt.ca").length()) {
    tls.stop();
    Serial.printf("hass: TLS %d with your own CA: trying the public ones\n", code);
    tls.setCACert(nullptr);  // else the core keeps using it: a CA set comes before the bundle
    netTrust(tls, false);
    up = tls.connect(u.host.c_str(), u.port, 8000);
    code = up ? 0 : tls.lastError(e, sizeof e);
  }
  if (!up) {
    // MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, or X509_FATAL_ERROR from the public CAs' check: it answered,
    // with a certificate the board doesn't trust
    if (code == -0x2700 || code == -0x3000) snprintf(w, sizeof w, "Home Assistant's certificate isn't trusted");
    else if (plain.refused) snprintf(w, sizeof w, "Waiting for Tailscale to reach %s", u.host.c_str());
    else snprintf(w, sizeof w, "Can't reach %s:%u", u.host.c_str(), u.port);
    if (code) Serial.printf("hass: TLS %d %s\n", code, e);
    setState(STICKY_HASS_FAILED, w);
    return fails < 2 ? 5000 : fails < 5 ? 20000 : 60000;
  }
  uint8_t raw[16];
  esp_fill_random(raw, sizeof raw);
  unsigned char key[32];
  size_t klen = 0;
  mbedtls_base64_encode(key, sizeof key, &klen, raw, sizeof raw);
  key[klen] = 0;
  std::string hs = wsHandshake(u, (const char *)key);
  c->write((const uint8_t *)hs.data(), hs.size());
  // The answer's head, up to the blank line.
  std::string head;
  uint32_t t0 = millis();
  while (head.find("\r\n\r\n") == std::string::npos && millis() - t0 < 8000 && head.size() < 4096 && !stopAsk) {
    int ch = c->available() ? c->read() : -1;
    if (ch >= 0) head.push_back((char)ch);
    else if (!c->connected()) break;
    else vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (!wsHandshakeOk(head, bad)) return c->stop(), setState(STICKY_HASS_FAILED, bad.c_str()), 30000;
  WsReader reader(IN_MAX);
  uint8_t buf[2048];
  std::string msg;
  bool authed = false;
  uint32_t heard = millis(), pinged = millis();
  uint32_t wait = 3000;
  while (!stopAsk) {
    if (!c->connected()) {
      setState(STICKY_HASS_CONNECTING, "Home Assistant closed the connection");
      break;
    }
    int n = c->available();
    if (n > 0) {
      n = c->read(buf, min<int>(n, sizeof buf));
      if (n > 0) reader.push(buf, n), heard = millis();
    }
    bool over = false;
    for (WsReader::Kind k; !over && (k = reader.next(msg)) != WsReader::NONE;) {
      if (k == WsReader::PING) sendFrame(*c, WS_PONG, msg.data(), msg.size());
      else if (k == WsReader::CLOSE) setState(STICKY_HASS_CONNECTING, "Home Assistant closed the connection"), over = true;
      else if (k == WsReader::ERROR) {
        snprintf(w, sizeof w, "Home Assistant sent %s", msg.c_str());
        setState(STICKY_HASS_FAILED, w), over = true, wait = 30000;
      } else if (!authed) {
        std::string t = hassType(msg);
        if (t == "auth_required") {
          std::string a = hassAuthMessage(token.c_str());
          sendFrame(*c, WS_TEXT, a.data(), a.size());
        } else if (t == "auth_ok") {
          authed = true;
          setState(STICKY_HASS_READY);
        } else if (t == "auth_invalid") {
          std::string m = hassField(msg, "message");
          // A user kept to the local network, and over Tailscale the board isn't on it.
          if (m.find("remotely") != std::string::npos)
            strlcpy(w, "This user can only log in at home. Turn that off in Home Assistant, Settings > People", sizeof w);
          else snprintf(w, sizeof w, "Home Assistant refused the token%s%s", m.size() ? ": " : "", m.c_str());
          setState(STICKY_HASS_FAILED, w), over = true, wait = UINT32_MAX;
        }
      } else {
        deliver(msg);
      }
    }
    if (over) break;
    // What the app sent, in order.
    for (;;) {
      std::string out;
      xSemaphoreTake(lock, portMAX_DELAY);
      if (!outq->empty()) out.swap(outq->front()), outq->pop_front();
      xSemaphoreGive(lock);
      if (out.empty()) break;
      if (!sendFrame(*c, WS_TEXT, out.data(), out.size())) break;
    }
    if (millis() - pinged > PING_EVERY_MS) sendFrame(*c, WS_PING, "k", 1), pinged = millis();
    if (millis() - heard > SILENT_MS) {
      setState(STICKY_HASS_CONNECTING, "Home Assistant stopped answering");
      break;
    }
    if (n <= 0) vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (c->connected()) sendFrame(*c, WS_CLOSE, "\x03\xe8", 2);
  c->stop();
  return wait;
}

static void taskFn(void *) {
  int fails = 0;
  String token = cfg::str("hass.token"), url = cfg::str("hass.url");
again:
  while (!stopAsk) {
    uint32_t wait = session(fails);
    fails = state == STICKY_HASS_READY ? 0 : fails + 1;
    if (wait == UINT32_MAX) {  // the token was refused: until it (or the address) changes
      while (!stopAsk && cfg::str("hass.token") == token && cfg::str("hass.url") == url) pause(2000);
      token = cfg::str("hass.token"), url = cfg::str("hass.url");
      continue;
    }
    if (!pause(wait)) break;
  }
  setState(STICKY_HASS_OFF);
  xSemaphoreTake(lock, portMAX_DELAY);
  if (!stopAsk) {  // the app opened again while this one was letting go: carry on
    xSemaphoreGive(lock);
    fails = 0;
    goto again;
  }
  running = false;
  task = nullptr;
  xSemaphoreGive(lock);
  vTaskDelete(nullptr);
}

void hassBegin() {
  if (!lock) {
    lock = xSemaphoreCreateMutex();
    outq = new std::deque<std::string>();
    inq = new std::deque<InMsg>();
  }
  if (!hassConfigured()) return setState(STICKY_HASS_OFF);
  xSemaphoreTake(lock, portMAX_DELAY);
  stopAsk = false;
  lastTakeAt = 0, taken = 0;
  bool alive = running;  // the last one, still letting go: it carries on (taskFn)
  running = true;
  xSemaphoreGive(lock);
  if (alive) return;
  if (xTaskCreatePinnedToCore(taskFn, "hass", 12288, nullptr, 1, &task, 0) != pdPASS) {
    running = false, task = nullptr;
    setState(STICKY_HASS_FAILED, "The connection couldn't start (memory)");
  }
}

void hassEnd() {
  if (!lock) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  stopAsk = true;
  outq->clear();
  for (InMsg &m : *inq) heap_caps_free(m.text);
  inq->clear(), inBytes = 0;
  xSemaphoreGive(lock);
}

int hassSend(const char *json) {
  if (!lock || !json) return -1;
  size_t n = strlen(json);
  if (n > OUT_MAX) return -2;
  xSemaphoreTake(lock, portMAX_DELAY);
  int r = state == STICKY_HASS_READY ? 0 : -1;
  if (!r) outq->emplace_back(json, n);
  xSemaphoreGive(lock);
  return r;
}

int hassState(char *w, uint32_t n) {
  if (!lock) {
    if (w && n) w[0] = 0;
    return hassConfigured() ? STICKY_HASS_CONNECTING : STICKY_HASS_OFF;
  }
  xSemaphoreTake(lock, portMAX_DELAY);
  int s = state;
  if (w && n) strlcpy(w, why, n);
  xSemaphoreGive(lock);
  if (s == STICKY_HASS_OFF && hassConfigured() && running) s = STICKY_HASS_CONNECTING;
  return s;
}

bool hassStateChanged() {
  if (!lock || !changed) return false;
  changed = false;
  return true;
}

char *hassTake(size_t *len) {
  if (!lock) return nullptr;
  xSemaphoreTake(lock, portMAX_DELAY);
  char *p = nullptr;
  if (!inq->empty()) {
    p = inq->front().text;
    if (len) *len = inq->front().len;
    inBytes -= inq->front().len;
    inq->pop_front();
    lastTakeAt = millis(), taken++;
  }
  xSemaphoreGive(lock);
  return p;
}

void hassFree(char *msg) { heap_caps_free(msg); }

bool hassSettled(uint32_t quietMs) {
  if (!lock) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  bool idle = inq->empty() && state == STICKY_HASS_READY;
  xSemaphoreGive(lock);
  return idle && taken > 0 && millis() - lastTakeAt >= quietMs;
}
