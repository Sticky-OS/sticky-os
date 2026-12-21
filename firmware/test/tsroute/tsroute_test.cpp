// tsroute: which hosts are the tailnet's, and what may leave outside the tunnel.
#include "tsroute.h"

#include <stdio.h>
#include <string.h>

static int bad;
#define CHECK(x) do { if (!(x)) printf("line %d: %s\n", __LINE__, #x), bad++; } while (0)
static uint32_t ip(int a, int b, int c, int d) { return (uint32_t)a << 24 | b << 16 | c << 8 | d; }

int main() {
  CHECK(tsIsTailnetIp(ip(100, 64, 0, 0)));
  CHECK(tsIsTailnetIp(ip(100, 127, 255, 255)));
  CHECK(!tsIsTailnetIp(ip(100, 63, 255, 255)));
  CHECK(!tsIsTailnetIp(ip(100, 128, 0, 0)));
  CHECK(!tsIsTailnetIp(ip(192, 168, 0, 100)));
  CHECK(!tsIsTailnetIp(0));

  CHECK(tsIsTailnetName("box.tail1234.ts.net"));
  CHECK(tsIsTailnetName("box.tail1234.ts.net."));
  CHECK(tsIsTailnetName("BOX.Tail1234.TS.NET"));
  CHECK(!tsIsTailnetName("ts.net"));
  CHECK(!tsIsTailnetName(".ts.net"));
  CHECK(!tsIsTailnetName("box.ts.net.example.com"));
  CHECK(!tsIsTailnetName("boxts.net"));
  CHECK(!tsIsTailnetName(""));
  CHECK(!tsIsTailnetName(nullptr));

  CHECK(tsIsShortName("homeserver"));
  CHECK(!tsIsShortName("homeassistant.local"));
  CHECK(!tsIsShortName("192.168.0.100"));
  CHECK(!tsIsShortName("fd7a::1"));
  CHECK(!tsIsShortName(""));

  // Without TLS a tailnet name or address never goes outside the tunnel; with it, it may.
  CHECK(!tsMayGoDirect(false, "box.tail1234.ts.net", 0));
  CHECK(!tsMayGoDirect(false, "box.tail1234.ts.net", ip(185, 40, 234, 1)));  // the public relays
  CHECK(!tsMayGoDirect(false, "100.100.1.2", ip(100, 100, 1, 2)));
  CHECK(!tsMayGoDirect(false, "ha.example.com", ip(100, 100, 1, 2)));
  CHECK(tsMayGoDirect(true, "box.tail1234.ts.net", ip(185, 40, 234, 1)));
  CHECK(tsMayGoDirect(false, "192.168.0.100", ip(192, 168, 0, 100)));
  CHECK(tsMayGoDirect(false, "homeassistant.local", ip(192, 168, 0, 100)));

  // Short names: remembered, and without TLS only outside the tunnel when known not to be the tailnet's.
  char list[32] = "";
  CHECK(tsKnown(list, "homeserver") == TS_NAME_UNKNOWN);
  CHECK(tsRemember(list, sizeof list, "homeserver", true));
  CHECK(tsRemember(list, sizeof list, "nas", false));
  CHECK(!strcmp(list, "+homeserver -nas "));
  CHECK(tsKnown(list, "HomeServer") == TS_NAME_TAILNET);
  CHECK(tsKnown(list, "nas") == TS_NAME_LOCAL);
  CHECK(tsKnown(list, "home") == TS_NAME_UNKNOWN);
  CHECK(tsKnown(list, "server") == TS_NAME_UNKNOWN);
  CHECK(tsKnown(list, "") == TS_NAME_UNKNOWN);
  CHECK(!tsRemember(list, sizeof list, "homeserver", false));  // stays the tailnet's
  CHECK(tsKnown(list, "homeserver") == TS_NAME_TAILNET);
  CHECK(tsRemember(list, sizeof list, "nas", true));  // joined it later
  CHECK(!tsRemember(list, sizeof list, "nas", true));
  CHECK(tsRemember(list, sizeof list, "livingroom-pi", false));  // full: the oldest goes
  CHECK(!strcmp(list, "+nas -livingroom-pi "));
  CHECK(!tsRemember(list, sizeof list, "", true));
  CHECK(!tsRemember(list, sizeof list, "a name far too long for this list", true));
  CHECK(!tsShortMayGoDirect(TS_NAME_TAILNET, true));
  CHECK(!tsShortMayGoDirect(TS_NAME_TAILNET, false));
  CHECK(tsShortMayGoDirect(TS_NAME_LOCAL, true));
  CHECK(!tsShortMayGoDirect(TS_NAME_UNKNOWN, true));  // not looked up yet: wait for the tailnet
  CHECK(tsShortMayGoDirect(TS_NAME_UNKNOWN, false));

  auto named = [](const char *from, const char *want) {
    char n[64];
    tsNameFrom(from, n, sizeof n);
    if (strcmp(n, want)) printf("name \"%s\": %s, not %s\n", from, n, want), bad++;
  };
  named("Studio Mac", "studio-mac");
  named("Sticky-8BC8", "sticky-8bc8");
  named("  Ovi _ Desk- ", "ovi-desk");
  named("Kitchen", "kitchen");
  named("- _", "sticky");
  named("", "sticky");
  char small[5];
  tsNameFrom("abc def", small, sizeof small);
  CHECK(!strcmp(small, "abc"));
  printf(bad ? "%d failed\n" : "tsroute: all passed\n", bad);
  return bad != 0;
}
