// Host-side unit tests for refresh_schedule.cpp.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "refresh_schedule.h"

static int passed = 0, failed = 0;

#define CHECK(expr)                                                                         \
  do {                                                                                      \
    if (expr) {                                                                             \
      passed++;                                                                             \
    } else {                                                                                \
      failed++;                                                                             \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                       \
    }                                                                                       \
  } while (0)

#define CHECK_EQ(got, want)                                                                 \
  do {                                                                                      \
    auto _g = (got);                                                                        \
    auto _w = (want);                                                                       \
    if (_g == _w) {                                                                         \
      passed++;                                                                             \
    } else {                                                                                \
      failed++;                                                                             \
      fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #got,  \
              (long long)_g, (long long)_w);                                                \
    }                                                                                       \
  } while (0)

static void setTz(const char *tz) {
  setenv("TZ", tz, 1);
  tzset();
}

static time_t makeLocal(int y, int mo, int d, int h, int mi, int s) {
  struct tm tm = {};
  tm.tm_year = y - 1900;
  tm.tm_mon = mo - 1;
  tm.tm_mday = d;
  tm.tm_hour = h;
  tm.tm_min = mi;
  tm.tm_sec = s;
  tm.tm_isdst = -1;
  return mktime(&tm);
}

static RefreshContext ctxAt(time_t t, int bat = 80, bool usb = false, uint8_t fails = 0) {
  RefreshContext c;
  c.timeValid = true;
  c.nowUtc = t;
  c.onUsb = usb;
  c.batteryKnown = true;
  c.batteryPct = bat;
  c.failCount = fails;
  return c;
}

static void testParsing() {
  CHECK_EQ(refreshParseInterval("off"), REFRESH_OFF);
  CHECK_EQ(refreshParseInterval("30m"), REFRESH_30M);
  CHECK_EQ(refreshParseInterval("1h"), REFRESH_1H);
  CHECK_EQ(refreshParseInterval("2h"), REFRESH_2H);
  CHECK_EQ(refreshParseInterval("3h"), REFRESH_3H);
  CHECK_EQ(refreshParseInterval("6h"), REFRESH_6H);
  CHECK_EQ(refreshParseInterval("daily"), REFRESH_DAILY);
  CHECK_EQ(refreshParseInterval("bogus"), REFRESH_OFF);
  CHECK_EQ(refreshParseInterval(nullptr), REFRESH_OFF);

  CHECK(!strcmp(refreshIntervalCode(REFRESH_OFF), "off"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_30M), "30m"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_1H), "1h"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_2H), "2h"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_3H), "3h"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_6H), "6h"));
  CHECK(!strcmp(refreshIntervalCode(REFRESH_DAILY), "daily"));

  CHECK_EQ(refreshParseTarget("weather"), REFRESH_WEATHER);
  CHECK_EQ(refreshParseTarget("weather_calendar"), REFRESH_WEATHER_CALENDAR);
  CHECK_EQ(refreshParseTarget("other"), REFRESH_WEATHER);
  CHECK_EQ(refreshParseTarget(nullptr), REFRESH_WEATHER);
  CHECK(!strcmp(refreshTargetCode(REFRESH_WEATHER), "weather"));
  CHECK(!strcmp(refreshTargetCode(REFRESH_WEATHER_CALENDAR), "weather_calendar"));
}

static void testDisabledAndIntervals() {
  setTz("UTC0");
  time_t noon = makeLocal(2026, 6, 15, 12, 0, 0);
  RefreshConfig cfg;
  cfg.startHour = 7;
  cfg.endHour = 22;

  cfg.interval = REFRESH_OFF;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 100, true, 0)), 0u);

  cfg.interval = REFRESH_30M;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon)), 1800u);

  cfg.interval = REFRESH_1H;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon)), 3600u);

  cfg.interval = REFRESH_2H;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon)), 7200u);

  cfg.interval = REFRESH_3H;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon)), 10800u);

  cfg.interval = REFRESH_6H;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon)), 21600u);
}

static void testDailyMode() {
  setTz("UTC0");
  RefreshConfig cfg;
  cfg.interval = REFRESH_DAILY;
  cfg.startHour = 7;
  cfg.endHour = 22;

  // Before start_hour: wakes today at 07:00
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 6, 15, 0))), 45u * 60);
  // Exactly at start_hour: wakes tomorrow at 07:00 (24 h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 7, 0, 0))), 24u * 3600);
  // Just after start_hour: wakes tomorrow at 07:00
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 7, 5, 0))), 24u * 3600 - 300);
  // Late evening: wakes tomorrow at 07:00
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 23, 30, 0))), 7u * 3600 + 1800);
  // Very close to target (< 60 s): clamped to minimum wake floor (60 s)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 6, 59, 45))), REFRESH_MIN_WAKE_S);

  // Midnight daily target (start_hour = 0)
  cfg.startHour = 0;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 23, 0, 0))), 3600u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 0, 0, 0))), 24u * 3600);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 0, 10, 0))), 24u * 3600 - 600);
}

static void testQuietHoursDaytime() {
  setTz("UTC0");
  RefreshConfig cfg;
  cfg.interval = REFRESH_1H;
  cfg.startHour = 7;
  cfg.endHour = 22;

  // Boundary checks for [7, 22)
  CHECK(!refreshInActiveWindow(6, 7, 22));
  CHECK(refreshInActiveWindow(7, 7, 22));
  CHECK(refreshInActiveWindow(21, 7, 22));
  CHECK(!refreshInActiveWindow(22, 7, 22));
  CHECK(!refreshInActiveWindow(0, 7, 22));

  // 21:30 + 1h -> 22:30 (quiet) -> next day 07:00 (9h 30m)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 21, 30, 0))), 9u * 3600 + 1800);
  // 23:30 + 1h -> 00:30 next day (quiet) -> same morning 07:00 (7h 30m)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 23, 30, 0))), 7u * 3600 + 1800);
  // 02:00 + 1h -> 03:00 (quiet) -> today 07:00 (5h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 2, 0, 0))), 5u * 3600);
  // 06:30 + 1h -> 07:30 (active) -> 1h
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 6, 30, 0))), 3600u);
  // 20:30 + 1h -> 21:30 (active) -> 1h
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 20, 30, 0))), 3600u);

  // 30m crossing exact end boundary 22:00
  cfg.interval = REFRESH_30M;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 21, 30, 0))), 9u * 3600 + 1800);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 21, 29, 0))), 1800u);
}

static void testQuietHoursOvernightAndAlwaysOn() {
  setTz("UTC0");
  // Overnight active window: 22:00..05:59 active, 06:00..21:59 quiet
  CHECK(refreshInActiveWindow(22, 22, 6));
  CHECK(refreshInActiveWindow(23, 22, 6));
  CHECK(refreshInActiveWindow(0, 22, 6));
  CHECK(refreshInActiveWindow(5, 22, 6));
  CHECK(!refreshInActiveWindow(6, 22, 6));
  CHECK(!refreshInActiveWindow(12, 22, 6));
  CHECK(!refreshInActiveWindow(21, 22, 6));

  RefreshConfig cfg;
  cfg.interval = REFRESH_1H;
  cfg.startHour = 22;
  cfg.endHour = 6;

  // 23:30 + 1h -> 00:30 (active across midnight) -> 1h
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 23, 30, 0))), 3600u);
  // 21:30 + 1h -> 22:30 (active) -> 1h
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 21, 30, 0))), 3600u);
  // 05:30 + 1h -> 06:30 (quiet) -> today 22:00 (16h 30m)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 5, 30, 0))), 16u * 3600 + 1800);
  // 14:00 + 1h -> 15:00 (quiet) -> today 22:00 (8h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 14, 0, 0))), 8u * 3600);

  // 24/7 when startHour == endHour
  cfg.startHour = 7;
  cfg.endHour = 7;
  for (int h = 0; h < 24; h++) {
    CHECK(refreshInActiveWindow(h, 7, 7));
    CHECK(refreshInActiveWindow(h, 0, 0));
    CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, h, 15, 0))), 3600u);
  }
}

static void testDstTransitions() {
  // Central European Time: spring forward last Sun of March at 02:00 -> 03:00,
  // fall back last Sun of October at 03:00 -> 02:00.
  setTz("CET-1CEST,M3.5.0,M10.5.0/3");
  RefreshConfig cfg;
  cfg.interval = REFRESH_1H;
  cfg.startHour = 7;
  cfg.endHour = 22;

  // 2026-03-28 23:00 CET -> 2026-03-29 07:00 CEST is 7 hours (spring forward loses 1h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 3, 28, 23, 0, 0))), 7u * 3600);

  // 2026-10-24 23:00 CEST -> 2026-10-25 07:00 CET is 9 hours (fall back gains 1h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 10, 24, 23, 0, 0))), 9u * 3600);

  // Daily mode across spring forward: 2026-03-28 08:00 CET -> 2026-03-29 07:00 CEST is 22 hours
  cfg.interval = REFRESH_DAILY;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 3, 28, 8, 0, 0))), 22u * 3600);
}

static void testExponentialBackoff() {
  setTz("UTC0");
  // Direct backoff ladder checks
  CHECK_EQ(refreshBackoffSeconds(1800, 0), 1800u);
  CHECK_EQ(refreshBackoffSeconds(1800, 1), 3600u);
  CHECK_EQ(refreshBackoffSeconds(1800, 2), 7200u);
  CHECK_EQ(refreshBackoffSeconds(1800, 3), 14400u);
  CHECK_EQ(refreshBackoffSeconds(1800, 4), 21600u);  // capped at 6h
  CHECK_EQ(refreshBackoffSeconds(1800, 5), 21600u);
  CHECK_EQ(refreshBackoffSeconds(1800, 255), 21600u);

  CHECK_EQ(refreshBackoffSeconds(3600, 0), 3600u);
  CHECK_EQ(refreshBackoffSeconds(3600, 1), 7200u);
  CHECK_EQ(refreshBackoffSeconds(3600, 2), 14400u);
  CHECK_EQ(refreshBackoffSeconds(3600, 3), 21600u);

  CHECK_EQ(refreshBackoffSeconds(7200, 1), 14400u);
  CHECK_EQ(refreshBackoffSeconds(7200, 2), 21600u);
  CHECK_EQ(refreshBackoffSeconds(10800, 1), 21600u);
  CHECK_EQ(refreshBackoffSeconds(21600, 3), 21600u);

  // Minimum wake floor on tiny base
  CHECK_EQ(refreshBackoffSeconds(10, 0), REFRESH_MIN_WAKE_S);
  CHECK_EQ(refreshBackoffSeconds(0, 3), 0u);

  // Through refreshNextWakeSeconds: backoff doubles, caps at 6h, resets on failCount == 0
  RefreshConfig cfg;
  cfg.interval = REFRESH_30M;
  cfg.startHour = 0;
  cfg.endHour = 0;  // 24/7
  time_t t = makeLocal(2026, 6, 15, 10, 0, 0);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 0)), 1800u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 1)), 3600u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 2)), 7200u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 3)), 14400u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 4)), 21600u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 8)), 21600u);
  // Reset on success
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(t, 80, false, 0)), 1800u);

  // Backoff landing in quiet hours skips to startHour
  cfg.interval = REFRESH_1H;
  cfg.startHour = 7;
  cfg.endHour = 22;
  // 19:00 + 4h (2 fails) -> 23:00 (quiet) -> next day 07:00 (12h)
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(makeLocal(2026, 6, 15, 19, 0, 0), 80, false, 2)), 12u * 3600);
}

static void testBatteryFloor() {
  setTz("UTC0");
  RefreshConfig cfg;
  cfg.interval = REFRESH_1H;
  cfg.startHour = 7;
  cfg.endHour = 22;
  cfg.minBattery = 15;
  time_t noon = makeLocal(2026, 6, 15, 12, 0, 0);

  // Below floor on battery -> no timer wake
  CHECK(!refreshBatteryAllowed(cfg, ctxAt(noon, 14, false)));
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 14, false)), 0u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 5, false)), 0u);

  // At or above floor -> allowed
  CHECK(refreshBatteryAllowed(cfg, ctxAt(noon, 15, false)));
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 15, false)), 3600u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 50, false)), 3600u);

  // On USB power -> allowed even at 2% battery
  CHECK(refreshBatteryAllowed(cfg, ctxAt(noon, 2, true)));
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 2, true)), 3600u);

  // Gauge missing -> allowed
  RefreshContext noGauge = ctxAt(noon, 0, false);
  noGauge.batteryKnown = false;
  CHECK(refreshBatteryAllowed(cfg, noGauge));
  CHECK_EQ(refreshNextWakeSeconds(cfg, noGauge), 3600u);

  // Floor clamping (5..50)
  cfg.minBattery = 1;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 4, false)), 0u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 5, false)), 3600u);
  cfg.minBattery = 90;
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 49, false)), 0u);
  CHECK_EQ(refreshNextWakeSeconds(cfg, ctxAt(noon, 50, false)), 3600u);
}

static void testUnsetClockFallback() {
  setTz("UTC0");
  RefreshConfig cfg;
  cfg.interval = REFRESH_1H;
  cfg.startHour = 7;
  cfg.endHour = 22;

  RefreshContext c;
  c.timeValid = false;
  c.nowUtc = 120;  // 1970-01-01 00:02:00 (not synced)
  c.batteryKnown = true;
  c.batteryPct = 80;
  c.failCount = 0;

  // Uses raw interval fallback (ignores quiet hours since wall clock is unknown)
  CHECK_EQ(refreshNextWakeSeconds(cfg, c), 3600u);
  // Backoff still applies
  c.failCount = 2;
  CHECK_EQ(refreshNextWakeSeconds(cfg, c), 14400u);
  // Daily falls back to 24 h
  cfg.interval = REFRESH_DAILY;
  CHECK_EQ(refreshNextWakeSeconds(cfg, c), 86400u);
  // Battery floor still applies when clock is unset
  c.batteryPct = 10;
  CHECK_EQ(refreshNextWakeSeconds(cfg, c), 0u);
}

static void testScreenEligibility() {
  CHECK(refreshScreenEligible(REFRESH_WEATHER, REFRESH_SCREEN_HOME));
  CHECK(refreshScreenEligible(REFRESH_WEATHER, REFRESH_SCREEN_WEATHER));
  CHECK(!refreshScreenEligible(REFRESH_WEATHER, REFRESH_SCREEN_CALENDAR));
  CHECK(!refreshScreenEligible(REFRESH_WEATHER, REFRESH_SCREEN_OTHER));

  CHECK(refreshScreenEligible(REFRESH_WEATHER_CALENDAR, REFRESH_SCREEN_HOME));
  CHECK(refreshScreenEligible(REFRESH_WEATHER_CALENDAR, REFRESH_SCREEN_WEATHER));
  CHECK(refreshScreenEligible(REFRESH_WEATHER_CALENDAR, REFRESH_SCREEN_CALENDAR));
  CHECK(!refreshScreenEligible(REFRESH_WEATHER_CALENDAR, REFRESH_SCREEN_OTHER));
}

int main() {
  testParsing();
  testDisabledAndIntervals();
  testDailyMode();
  testQuietHoursDaytime();
  testQuietHoursOvernightAndAlwaysOn();
  testDstTransitions();
  testExponentialBackoff();
  testBatteryFloor();
  testUnsetClockFallback();
  testScreenEligibility();
  printf("refresh_test: %d passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
