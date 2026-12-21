// TLS memory in PSRAM (tlsmem.h).
#include "tlsmem.h"

#include <WiFiClientSecure.h>
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "mbedtls/platform.h"
#include "net.h"

static volatile bool tlsPsram = true;
static volatile int32_t liveInt, livePs, peakInt, peakPs;

static void *tlsCalloc(size_t n, size_t size) {
  void *p = tlsPsram ? heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);  // the core's own choice
  if (p) {
    int32_t sz = (int32_t)heap_caps_get_allocated_size(p);
    if (esp_ptr_external_ram(p)) {
      if ((livePs += sz) > peakPs) peakPs = livePs;
    } else if ((liveInt += sz) > peakInt) {
      peakInt = liveInt;
    }
  }
  return p;
}

static void tlsFree(void *p) {
  if (!p) return;
  int32_t sz = (int32_t)heap_caps_get_allocated_size(p);
  if (esp_ptr_external_ram(p)) livePs -= sz;
  else liveInt -= sz;
  heap_caps_free(p);
}

void tlsMemBegin() { mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree); }

void tlsMemStats(int32_t &li, int32_t &pi, int32_t &lp, int32_t &pp) {
  li = liveInt, pi = peakInt, lp = livePs, pp = peakPs;
}

void tlsDevCommand(const String &args) {
  if (args == "mem") {
    Serial.printf("tls: %s; live internal %.1f KB (peak %.1f), PSRAM %.1f KB (peak %.1f); internal free %u KB\n",
                  tlsPsram ? "PSRAM" : "internal", liveInt / 1024.0, peakInt / 1024.0, livePs / 1024.0,
                  peakPs / 1024.0, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
  } else if (args == "mode psram" || args == "mode internal") {
    tlsPsram = args == "mode psram";
    Serial.printf("tls: new connections use %s, until a restart\n", tlsPsram ? "PSRAM" : "internal RAM");
  } else if (args.startsWith("test ")) {
    String host = args.substring(5);
    host.trim();
    WiFiClientSecure tls;
    netTrust(tls, false);  // the public CAs, as the apps use
    size_t freeBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    uint32_t t0 = millis();
    bool ok = tls.connect(host.c_str(), 443);
    uint32_t ms = millis() - t0;
    Serial.printf("tls: %s %s:443 in %lu ms with %s; internal RAM during it: %d KB less\n", ok ? "connected to" : "FAILED",
                  host.c_str(), (unsigned long)ms, tlsPsram ? "PSRAM" : "internal RAM",
                  (int)((long)freeBefore - (long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) / 1024);
    tls.stop();
  } else {
    Serial.println("tls: mem | mode psram|internal | test <host>");
  }
}
