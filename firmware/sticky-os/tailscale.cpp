// The tailnet (tailscale.h). MicroLink keeps its own tasks; this file starts
// it once WiFi is up and turns URLs into tunnel connections.
#include "tailscale.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include "config.h"
#include "esp_heap_caps.h"
#include "ml_arduino_config.h"  // MicroLink's CONFIG_ML_* values, before its header
#include "microlink.h"
#include "net.h"
#include "netclient.h"
#include "tlsmem.h"
#include "tsroute.h"
#include "esp_memory_utils.h"
#include "freertos/task.h"

String deviceName();  // sticky-os.ino: the name from the setup app, or "Sticky-<id>"

static microlink_t *tsMl = nullptr;
static volatile microlink_state_t tsState = ML_STATE_IDLE;
// tsWant: what the switch says. tsTask makes MicroLink follow it (tsApplied) and ends; MicroLink's
// handle is kept while off, so a connection being made on another task never loses it.
static volatile bool tsWant = false, tsApplied = false, tsTaskAlive = false;
static portMUX_TYPE tsMux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t tsStartedAt;
static bool tsBegun = false;
static String tsKey, tsName;  // read once: a new key or name comes with a restart
static volatile bool tsScreenChange = false;
// "ts log on" survives a restart (not a power cut), to see MicroLink from its start.
RTC_NOINIT_ATTR static uint32_t tsLogMagic;
static const uint32_t TS_LOG_ON = 0x75106a11;

static size_t tsHeapBeforeInt, tsHeapBeforePs;  // free just before microlink_init

static void tsOnState(microlink_t *ml, microlink_state_t st, void *) {
  bool wasLogin = tsState == ML_STATE_NEEDS_LOGIN;
  tsState = st;
  if (wasLogin != (st == ML_STATE_NEEDS_LOGIN)) tsScreenChange = true;
  if (st == ML_STATE_CONNECTED) {
    char ip[16];
    microlink_ip_to_str(microlink_get_vpn_ip(ml), ip);
    uint16_t rtt = 0, region = microlink_get_derp_region(ml, &rtt);
    Serial.printf("tailscale: on the tailnet as %s (%s), relay region %u", tsName.c_str(), ip, region);
    Serial.printf(rtt ? " (nearest, %u ms)\n" : "\n", rtt);
  } else if (st == ML_STATE_NEEDS_LOGIN) {
    Serial.println("tailscale: waiting for a login: the QR codes app shows the link");
  } else if (st == ML_STATE_AUTH_FAILED) {
    Serial.println("tailscale: the auth key was rejected or has expired");
  } else {
    Serial.printf("tailscale: state %d\n", (int)st);
  }
}

static void tsStart() {
  size_t before = tsHeapBeforeInt = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t beforePs = tsHeapBeforePs = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  if (!tsMl) {
    microlink_config_t c = {};
    c.auth_key = tsKey.length() ? tsKey.c_str() : nullptr;  // none: interactive login
    c.device_name = tsName.c_str();
    c.enable_derp = true;
    c.enable_stun = true;
    c.enable_disco = true;
    c.max_peers = CONFIG_ML_MAX_PEERS;
    c.derp_region = (uint16_t)cfg::num("tailscale.relay");  // 0: the nearest
    microlink_t *ml = microlink_init(&c);
    if (!ml) {
      Serial.println("tailscale: microlink_init failed");
      tsState = ML_STATE_ERROR;
      return;
    }
    microlink_set_state_callback(ml, tsOnState, nullptr);
    tsMl = ml;
  }
  tsState = ML_STATE_CONNECTING;
  if (microlink_start(tsMl) != ESP_OK) {
    Serial.println("tailscale: microlink_start failed");
    tsState = ML_STATE_ERROR;
    return;
  }
  for (int i = 0; i < 75 && tsWant; i++) vTaskDelay(pdMS_TO_TICKS(200));
  if (tsWant)
    Serial.printf("tailscale: started; it took %d KB internal RAM, %d KB PSRAM\n",
                  (int)((long)before - (long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) / 1024,
                  (int)((long)beforePs - (long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) / 1024);
}

// Off: the board leaves the tailnet but keeps its node key, so turning on again needs no login.
static void tsStop() {
  bool login = tsState == ML_STATE_NEEDS_LOGIN;
  esp_err_t e = ESP_OK;
  for (int i = 0; tsMl && i < 4 && (e = microlink_stop(tsMl)) == ESP_ERR_TIMEOUT; i++) {}
  tsState = ML_STATE_IDLE;
  if (login) tsScreenChange = true;  // the QR codes app's login card goes
  Serial.printf("tailscale: off%s\n", e == ESP_OK ? "" : " (some of it still stopping)");
}

static void tsTask(void *) {
  for (;;) {
    portENTER_CRITICAL(&tsMux);
    bool want = tsWant, done = want == tsApplied;
    if (done) tsTaskAlive = false;
    portEXIT_CRITICAL(&tsMux);
    if (done) break;
    if (want) {
      // MicroLink wants the network up before it starts; it handles drops itself after that.
      while (tsWant && WiFi.status() != WL_CONNECTED) vTaskDelay(pdMS_TO_TICKS(200));
      if (!tsWant) continue;
      tsStartedAt = millis();
      tsApplied = true;
      tsStart();
    } else {
      tsStop();
      tsApplied = false;
    }
  }
  vTaskDelete(nullptr);
}

void tsSet(bool on) {
  portENTER_CRITICAL(&tsMux);
  tsWant = on;
  bool start = !tsTaskAlive && on != tsApplied;
  if (start) tsTaskAlive = true;
  portEXIT_CRITICAL(&tsMux);
  if (start && xTaskCreatePinnedToCore(tsTask, "tailscale", 6144, nullptr, 1, nullptr, 0) != pdPASS) {
    tsTaskAlive = false;
    tsState = ML_STATE_ERROR;
    Serial.println("tailscale: no memory for its task");
  }
}

static const char *const TS_LOG_TAGS[] = {"microlink", "ml_at_sock", "ml_cell", "ml_config", "ml_coord", "ml_coord_tls", "ml_derp", "ml_filter", "ml_h2", "ml_net_io", "ml_net_sw", "ml_noise", "ml_ota", "ml_peer_nvs", "ml_stun", "ml_tcp", "ml_udp", "ml_wg_mgr", "ml_zc", "wg"};
static void tsLogLevel(bool info) {
  for (const char *t : TS_LOG_TAGS) esp_log_level_set(t, info ? ESP_LOG_INFO : ESP_LOG_WARN);
}

void tsBegin() {
  portENTER_CRITICAL(&tsMux);
  bool again = tsBegun;
  tsBegun = true;
  portEXIT_CRITICAL(&tsMux);
  if (again) return;  // a silent wake started it already (tsTunnelTo())
  if (tsLogMagic == TS_LOG_ON) {
    tsLogLevel(true);
    Serial.println("tailscale: MicroLink log on (ts log off to stop)");
  }
  tsKey = cfg::str("tailscale.auth_key");
  tsName = cfg::str("tailscale.name");
  if (!tsName.length()) {  // the board's own name: "Studio Mac" is studio-mac
    char n[64];
    tsNameFrom(deviceName().c_str(), n, sizeof n);
    tsName = n;
  }
  if (cfg::flag("tailscale.enabled")) tsSet(true);
}

bool tsEnabled() { return tsWant; }
bool tsConnected() { return tsWant && tsMl && microlink_is_connected(tsMl); }
bool tsUsed() { return tsWant || cfg::isSet("tailscale.enabled"); }

TsShown tsShown() {
  if (!tsWant) return TS_SHOWN_OFF;
  if (tsConnected()) return TS_SHOWN_UP;
  switch (tsState) {
    case ML_STATE_AUTH_FAILED: return TS_SHOWN_KEY_REFUSED;
    case ML_STATE_NEEDS_LOGIN: return TS_SHOWN_LOGIN;
    case ML_STATE_ERROR: return TS_SHOWN_FAILED;
    default: return WiFi.status() == WL_CONNECTED ? TS_SHOWN_CONNECTING : TS_SHOWN_NO_WIFI;
  }
}

String tsAddress() {
  if (!tsConnected()) return "";
  char ip[16];
  microlink_ip_to_str(microlink_get_vpn_ip(tsMl), ip);
  return ip;
}

String tsHostName() {
  const char *n = tsMl ? microlink_get_self_name(tsMl) : "";
  if (!n[0]) return tsName;
  return String(n).substring(0, strcspn(n, "."));
}

String tsStatus() {
  switch (tsShown()) {
    case TS_SHOWN_OFF: return "off";
    case TS_SHOWN_NO_WIFI: return "waiting for WiFi";
    case TS_SHOWN_LOGIN: return "needs a login";
    case TS_SHOWN_KEY_REFUSED: return "auth key rejected";
    case TS_SHOWN_FAILED: return "error";
    case TS_SHOWN_UP: return tsAddress();
    default: return "connecting";
  }
}

bool tsLoginUrl(char *out, size_t cap) {
  if (!tsWant || !tsMl || tsState != ML_STATE_NEEDS_LOGIN) return false;
  return microlink_get_auth_url(tsMl, out, cap) == ESP_OK && out[0];
}

bool tsTakeScreenChange() {
  if (!tsScreenChange) return false;
  tsScreenChange = false;
  return true;
}

// ---- which way

static char tsNames[256];  // tsroute.h's list of short names, kept in NVS "ts_names"
static volatile bool tsNamesNew = false;
static SemaphoreHandle_t tsNamesLock = xSemaphoreCreateMutex();

void tsNamesLoad() {
  Preferences p;
  if (!p.begin("ts_names", true)) return;  // none yet
  if (p.isKey("list")) p.getString("list", tsNames, sizeof tsNames);
  p.end();
}

void tsNamesSave() {
  if (!tsNamesNew) return;
  char copy[sizeof tsNames];
  xSemaphoreTake(tsNamesLock, portMAX_DELAY);
  tsNamesNew = false;
  strlcpy(copy, tsNames, sizeof copy);
  xSemaphoreGive(tsNamesLock);
  Preferences p;
  if (!p.begin("ts_names", false)) return;
  p.putString("list", copy);
  p.end();
}

static TsKnown tsNameKnown(const char *name) {
  xSemaphoreTake(tsNamesLock, portMAX_DELAY);
  TsKnown k = tsKnown(tsNames, name);
  xSemaphoreGive(tsNamesLock);
  return k;
}

static void tsNameNote(const char *name, bool tailnet) {
  xSemaphoreTake(tsNamesLock, portMAX_DELAY);
  if (tsRemember(tsNames, sizeof tsNames, name, tailnet)) tsNamesNew = true;
  xSemaphoreGive(tsNamesLock);
}

bool tsPlainMayGoDirect(const char *host) {
  String h = host;
  if (h.endsWith(".")) h.remove(h.length() - 1);
  if (!tsMayGoDirect(false, h.c_str(), 0)) return false;
  // On a silent wake Tailscale may not be started yet: then the setting says.
  return !tsIsShortName(h.c_str()) || tsShortMayGoDirect(tsNameKnown(h.c_str()), tsBegun ? tsWant : cfg::flag("tailscale.enabled"));
}

// Host byte order; 0: not a tailnet machine.
static uint32_t tsResolve(const String &host) {
  if (!tsMl) return 0;
  uint32_t ip = microlink_parse_ip(host.c_str());
  if (!ip) ip = microlink_resolve(tsMl, host.c_str());  // its short name, or the whole MagicDNS name
  return tsIsTailnetIp(ip) ? ip : 0;
}

// Joining takes a few seconds after a start; a first packet to a machine up to a few more.
static const uint32_t TS_JOIN_MS = 8000, TS_WAKE_MS = 6000, TS_YOUNG_MS = 30000;

uint32_t tsTunnelTo(const char *host) {
  String h = host;
  if (h.endsWith(".")) h.remove(h.length() - 1);
  uint32_t literal = microlink_parse_ip(h.c_str());
  bool certain = tsIsTailnetIp(literal) || tsIsTailnetName(h.c_str());
  bool isShort = !certain && tsIsShortName(h.c_str());
  if (!certain && !isShort) return 0;
  if (isShort && tsNameKnown(h.c_str()) == TS_NAME_TAILNET) certain = true;
  // A silent wake doesn't start Tailscale unless what it fetches is on the tailnet.
  if (certain && !tsBegun) tsBegin();
  if (!tsWant) return 0;
  // A short name may as well be on this network: waited for only just after a start.
  uint32_t t0 = millis(), wait = certain || millis() - tsStartedAt < TS_YOUNG_MS ? TS_JOIN_MS : 0;
  uint32_t ip = 0;
  for (;;) {
    TsShown st = tsShown();
    if (st == TS_SHOWN_UP) ip = tsResolve(h);
    if (ip || (st != TS_SHOWN_UP && st != TS_SHOWN_CONNECTING)) break;
    // On the tailnet, but not in its list: the list may still be coming.
    if (millis() - t0 >= (st == TS_SHOWN_UP && millis() - tsStartedAt > TS_YOUNG_MS ? 0 : wait)) break;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  // Not in the list half a minute after the start: not on the tailnet.
  if (isShort && (ip || (tsConnected() && millis() - tsStartedAt > TS_YOUNG_MS && microlink_get_peer_count(tsMl) > 0)))
    tsNameNote(h.c_str(), ip != 0);
  if (!ip || ip == microlink_get_vpn_ip(tsMl)) return 0;
  return microlink_peer_wake(tsMl, ip, TS_WAKE_MS) ? ip : 0;
}

// Off, and the login forgotten: the caller restarts the board (MicroLink's keys are in memory too).
void tsLogout() {
  tsSet(false);
  for (int i = 0; i < 400 && tsTaskAlive; i++) delay(50);
  microlink_factory_reset();
  xSemaphoreTake(tsNamesLock, portMAX_DELAY);
  tsNames[0] = 0, tsNamesNew = true;
  xSemaphoreGive(tsNamesLock);
  tsNamesSave();
  Serial.println("tailscale: logged out, its keys erased");
}

time_t tsLoginEnds() { return tsConnected() ? (time_t)microlink_get_key_expiry(tsMl) : 0; }
bool tsHasKey() { return tsKey.length() > 0; }

// "ts get <url>": a page through the connections the apps use (netclient.h).
static void tsGet(const String &url) {
  NetPlain plain;
  NetSecure tls;
  netTrust(tls, false);  // the public CAs, as *.ts.net certificates are
  HTTPClient http;
  http.setConnectTimeout(NET_CONNECT_MS);
  http.setTimeout(10000);
  uint32_t t0 = millis();
  if (!http.begin(url.startsWith("https://") ? (WiFiClient &)tls : plain, url)) return (void)Serial.println("ts: failed: bad address");
  int code = http.GET();
  uint32_t ms = millis() - t0;
  String body;
  bool ok = code > 0 && netReadBody(http, body, 16384);
  IPAddress from = url.startsWith("https://") ? tls.localIP() : plain.localIP();
  if (code > 0)
    Serial.printf("ts: HTTP %d, %s%u bytes in %lu ms, from %s: %.200s\n", code, ok ? "" : "body not read, ", body.length(),
                  (unsigned long)ms, from.toString().c_str(), body.c_str());
  else
    Serial.printf("ts: failed after %lu ms: %s\n", (unsigned long)ms, HTTPClient::errorToString(code).c_str());
  http.end();
}

void tsDevCommand(const String &args) {
  if (args == "status") {
    Serial.printf("ts: %s, %d peers, heap internal %u KB, PSRAM %u KB free\n", tsStatus().c_str(),
                  tsMl ? microlink_get_peer_count(tsMl) : 0,
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    for (int i = 0; tsMl && i < microlink_get_peer_count(tsMl); i++) {
      microlink_peer_info_t p;
      if (microlink_get_peer_info(tsMl, i, &p) != ESP_OK) continue;
      char ip[16];
      microlink_ip_to_str(p.vpn_ip, ip);
      Serial.printf("ts:   %-24s %-15s %s%s\n", p.hostname, ip, p.online ? "online" : "offline",
                    p.direct_path ? ", direct" : "");
    }
  } else if (args == "mem") {
    auto kb = [](long b) { return (double)b / 1024.0; };
    size_t fi = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), fp = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    Serial.printf("ts mem: internal free %.1f KB (min ever %.1f, largest block %.1f) of %.1f KB; PSRAM free %.1f of %.1f KB\n",
                  kb(fi), kb(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
                  kb(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)), kb(heap_caps_get_total_size(MALLOC_CAP_INTERNAL)),
                  kb(fp), kb(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)));
    if (tsHeapBeforeInt)
      Serial.printf("ts mem: since MicroLink started: internal %.1f KB, PSRAM %.1f KB\n",
                    kb((long)tsHeapBeforeInt - (long)fi), kb((long)tsHeapBeforePs - (long)fp));
    int32_t li, pi, lp, pp;
    tlsMemStats(li, pi, lp, pp);
    Serial.printf("ts mem: TLS (all mbedTLS) live: internal %.1f KB (peak %.1f), PSRAM %.1f KB (peak %.1f)\n",
                  kb(li), kb(pi), kb(lp), kb(pp));
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = (TaskStatus_t *)heap_caps_malloc(n * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM);
    if (st) {
      n = uxTaskGetSystemState(st, n, nullptr);
      for (UBaseType_t i = 0; i < n; i++) {
        const char *nm = st[i].pcTaskName;
        Serial.printf("ts mem: task %-16s stack %s, %5u B never used\n", nm,
                      esp_ptr_external_ram(st[i].pxStackBase) ? "PSRAM   " : "internal",
                      (unsigned)st[i].usStackHighWaterMark);  // bytes on ESP-IDF
      }
      free(st);
    }
  } else if (args == "on" || args == "off") {  // as the switch in Settings, but not kept
    tsSet(args == "on");
    Serial.printf("ts: turning %s, until a restart\n", args.c_str());
  } else if (args == "restart") {
    Serial.println("ts: restarting the board");
    Serial.flush();
    ESP.restart();
  } else if (args == "log on" || args == "log off") {
    // MicroLink's own messages (warnings and up; "on": info too), until a restart.
    tsLogMagic = args == "log on" ? TS_LOG_ON : 0;
    tsLogLevel(args == "log on");
    Serial.printf("ts: MicroLink log %s, also after a restart\n", args == "log on" ? "on (info)" : "warnings only");
  } else if (args.startsWith("get ")) {
    tsGet(args.substring(4));
  } else {
    Serial.println("ts: status | on | off | mem | log on|off | restart | get <url>");
  }
}
