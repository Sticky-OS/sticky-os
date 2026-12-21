// The tailnet (tailscale.h). MicroLink keeps its own tasks; this file starts
// it once WiFi is up and turns URLs into tunnel connections.
#include "tailscale.h"

#include <WiFi.h>
#include "config.h"
#include "esp_heap_caps.h"
#include "ml_arduino_config.h"  // MicroLink's CONFIG_ML_* values, before its header
#include "microlink.h"
#include "mbedtls/platform.h"
#include "esp_memory_utils.h"
#include "freertos/task.h"

static microlink_t *tsMl = nullptr;
static volatile microlink_state_t tsState = ML_STATE_IDLE;
static bool tsOn = false;
static String tsKey, tsName;  // copied in tsBegin(): cfg is read on the main task only
static volatile bool tsScreenChange = false;
// "ts log on" survives a restart (not a power cut), to see MicroLink from its start.
RTC_NOINIT_ATTR static uint32_t tsLogMagic;
static const uint32_t TS_LOG_ON = 0x75106a11;

// ---- memory accounting (ts mem)
// Every mbedTLS allocation in the firmware goes through these: live and peak
// bytes, internal and PSRAM, to see what the TLS sessions cost.
static volatile int32_t tlsLiveInt = 0, tlsLivePs = 0, tlsPeakInt = 0;
// What the core's esp_mbedtls_mem_calloc does (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC).
static uint32_t tlsCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
// MicroLink's own TLS (its control and DERP relay connections, on its ml_*
// tasks) goes to PSRAM; everything else stays where the core puts it.
static bool tsTlsCaller() {
  const char *t = pcTaskGetName(nullptr);
  return t && t[0] == 'm' && t[1] == 'l' && t[2] == '_';
}
static void *tsTlsCalloc(size_t n, size_t size) {
  void *p = tsTlsCaller() ? heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  if (!p) p = heap_caps_calloc(n, size, tlsCaps);
  if (p) {
    int32_t sz = (int32_t)heap_caps_get_allocated_size(p);
    if (esp_ptr_external_ram(p)) tlsLivePs += sz;
    else if ((tlsLiveInt += sz) > tlsPeakInt) tlsPeakInt = tlsLiveInt;
  }
  return p;
}
static void tsTlsFree(void *p) {
  if (p) {
    int32_t sz = (int32_t)heap_caps_get_allocated_size(p);
    if (esp_ptr_external_ram(p)) tlsLivePs -= sz;
    else tlsLiveInt -= sz;
  }
  heap_caps_free(p);
}
static size_t tsHeapBeforeInt, tsHeapBeforePs;  // free just before microlink_init

static void tsOnState(microlink_t *ml, microlink_state_t st, void *) {
  bool wasLogin = tsState == ML_STATE_NEEDS_LOGIN;
  tsState = st;
  if (wasLogin != (st == ML_STATE_NEEDS_LOGIN)) tsScreenChange = true;
  if (st == ML_STATE_CONNECTED) {
    char ip[16];
    microlink_ip_to_str(microlink_get_vpn_ip(ml), ip);
    Serial.printf("tailscale: on the tailnet as %s (%s)\n", tsName.c_str(), ip);
  } else if (st == ML_STATE_NEEDS_LOGIN) {
    Serial.println("tailscale: waiting for a login: the QR codes app shows the link");
  } else if (st == ML_STATE_AUTH_FAILED) {
    Serial.println("tailscale: the auth key was rejected or has expired");
  } else {
    Serial.printf("tailscale: state %d\n", (int)st);
  }
}

static void tsTask(void *) {
  // MicroLink wants the network up before it starts; it handles drops itself after that.
  while (WiFi.status() != WL_CONNECTED) vTaskDelay(pdMS_TO_TICKS(1000));
  size_t before = tsHeapBeforeInt = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t beforePs = tsHeapBeforePs = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  microlink_config_t c = {};
  c.auth_key = tsKey.length() ? tsKey.c_str() : nullptr;  // none: interactive login
  c.device_name = tsName.c_str();
  c.enable_derp = true;
  c.enable_stun = true;
  c.enable_disco = true;
  c.max_peers = CONFIG_ML_MAX_PEERS;
  tsMl = microlink_init(&c);
  if (!tsMl) {
    Serial.println("tailscale: microlink_init failed");
    tsState = ML_STATE_ERROR;
    vTaskDelete(nullptr);
    return;
  }
  microlink_set_state_callback(tsMl, tsOnState, nullptr);
  if (microlink_start(tsMl) != ESP_OK) {
    Serial.println("tailscale: microlink_start failed");
    tsState = ML_STATE_ERROR;
  } else {
    tsState = ML_STATE_CONNECTING;
  }
  vTaskDelay(pdMS_TO_TICKS(15000));
  Serial.printf("tailscale: started; it took %d KB internal RAM, %d KB PSRAM\n",
                (int)((long)before - (long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) / 1024,
                (int)((long)beforePs - (long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) / 1024);
  vTaskDelete(nullptr);
}

static const char *const TS_LOG_TAGS[] = {"microlink", "ml_at_sock", "ml_cell", "ml_config", "ml_coord", "ml_coord_tls", "ml_derp", "ml_filter", "ml_h2", "ml_net_io", "ml_net_sw", "ml_noise", "ml_ota", "ml_peer_nvs", "ml_stun", "ml_tcp", "ml_udp", "ml_wg_mgr", "ml_zc", "wg"};
static void tsLogLevel(bool info) {
  for (const char *t : TS_LOG_TAGS) esp_log_level_set(t, info ? ESP_LOG_INFO : ESP_LOG_WARN);
}

void tsBegin() {
  if (tsLogMagic == TS_LOG_ON) {
    tsLogLevel(true);
    Serial.println("tailscale: MicroLink log on (ts log off to stop)");
  }
  tsKey = cfg::str("tailscale.auth_key");
  tsName = cfg::str("tailscale.name");
  tsOn = cfg::flag("tailscale.enabled");
  if (!tsOn) return;
  mbedtls_platform_set_calloc_free(tsTlsCalloc, tsTlsFree);
  xTaskCreatePinnedToCore(tsTask, "tailscale", 6144, nullptr, 1, nullptr, 0);
}

bool tsEnabled() { return tsOn; }
bool tsConnected() { return tsMl && microlink_is_connected(tsMl); }

String tsStatus() {
  if (!tsOn) return "off";
  if (!tsMl) return WiFi.status() == WL_CONNECTED ? "connecting" : "waiting for WiFi";
  switch (tsState) {
    case ML_STATE_CONNECTED: {
      char ip[16];
      microlink_ip_to_str(microlink_get_vpn_ip(tsMl), ip);
      return String(ip);
    }
    case ML_STATE_AUTH_FAILED: return "auth key rejected";
    case ML_STATE_NEEDS_LOGIN: return "needs a login";
    case ML_STATE_ERROR: return "error";
    case ML_STATE_RECONNECTING: return "reconnecting";
    default: return "connecting";
  }
}

bool tsLoginUrl(char *out, size_t cap) {
  if (!tsMl || tsState != ML_STATE_NEEDS_LOGIN) return false;
  return microlink_get_auth_url(tsMl, out, cap) == ESP_OK && out[0];
}

bool tsTakeScreenChange() {
  if (!tsScreenChange) return false;
  tsScreenChange = false;
  return true;
}

// ---- URLs

struct TsUrl {
  String host, path;
  uint16_t port = 80;
};

static bool tsParse(const char *url, TsUrl &u) {
  if (strncmp(url, "http://", 7) != 0) return false;
  const char *h = url + 7;
  const char *end = h + strcspn(h, ":/?");
  if (end == h || end - h > 127) return false;
  u.host = String(h).substring(0, end - h);
  if (u.host.endsWith(".")) u.host.remove(u.host.length() - 1);
  if (*end == ':') {
    char *pe;
    long p = strtol(end + 1, &pe, 10);
    if (p <= 0 || p > 65535) return false;
    u.port = (uint16_t)p;
    end = pe;
  }
  u.path = (*end == '/' || *end == '?') ? String(end) : String("/");
  return true;
}

// Host byte order; 0: not a tailnet machine.
static uint32_t tsResolve(const String &host) {
  if (!tsMl) return 0;
  uint32_t ip = microlink_parse_ip(host.c_str());
  if (!ip) ip = microlink_resolve(tsMl, host.c_str());
  if (!ip && host.indexOf(".ts.net") > 0) ip = microlink_resolve(tsMl, host.substring(0, host.indexOf('.')).c_str());
  return (ip & 0xFFC00000u) == 0x64400000u ? ip : 0;  // 100.64.0.0/10 only
}

bool tsIsTailnetUrl(const char *url) {
  TsUrl u;
  return tsParse(url, u) && tsResolve(u.host) != 0;
}

bool tsHttpGet(const char *url, int &status, String &body, String &error, size_t maxBody, uint32_t timeoutMs) {
  status = 0;
  body = "";
  TsUrl u;
  if (!tsParse(url, u)) { error = "not an http:// link"; return false; }
  if (!tsConnected()) { error = "not on the tailnet"; return false; }
  uint32_t ip = tsResolve(u.host);
  if (!ip) { error = u.host + " is not on the tailnet"; return false; }

  microlink_tcp_socket_t *s = microlink_tcp_connect(tsMl, ip, u.port, timeoutMs);
  if (!s) { error = "no connection to " + u.host; return false; }
  // HTTP/1.0 and Connection: close: no chunks, and the end is the server closing.
  String req = "GET " + u.path + " HTTP/1.0\r\nHost: " + u.host +
               "\r\nUser-Agent: sticky-os\r\nAccept: */*\r\nConnection: close\r\n\r\n";
  if (microlink_tcp_send(s, req.c_str(), req.length()) != ESP_OK) {
    microlink_tcp_close(s);
    error = "send failed";
    return false;
  }
  const size_t cap = maxBody + 2048;  // room for the headers
  char *buf = (char *)heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
  if (!buf) { microlink_tcp_close(s); error = "out of memory"; return false; }
  size_t got = 0;
  uint32_t t0 = millis();
  while (got < cap && millis() - t0 < timeoutMs) {
    int r = microlink_tcp_recv(s, buf + got, cap - got, 1000);
    if (r < 0) break;
    got += (size_t)r;
  }
  microlink_tcp_close(s);
  buf[got] = '\0';
  if (sscanf(buf, "HTTP/%*d.%*d %d", &status) != 1) {
    free(buf);
    error = "no answer from " + u.host;
    return false;
  }
  char *b = strstr(buf, "\r\n\r\n");
  body = b ? String(b + 4) : String();
  free(buf);
  return true;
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
    Serial.printf("ts mem: TLS (all mbedTLS) live: internal %.1f KB (peak %.1f), PSRAM %.1f KB\n",
                  kb(tlsLiveInt), kb(tlsPeakInt), kb(tlsLivePs));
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
    int status;
    String body, err;
    uint32_t t0 = millis();
    if (tsHttpGet(args.substring(4).c_str(), status, body, err)) {
      Serial.printf("ts: HTTP %d, %u bytes in %lu ms: %.200s\n", status, body.length(),
                    (unsigned long)(millis() - t0), body.c_str());
    } else {
      Serial.printf("ts: failed: %s\n", err.c_str());
    }
  } else {
    Serial.println("ts: status | mem | log on|off | restart | get <http://host[:port]/path>");
  }
}
