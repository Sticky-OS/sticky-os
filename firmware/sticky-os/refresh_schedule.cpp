#include "refresh_schedule.h"
#include <string.h>

static int clampHour(int h) {
  if (h < 0) return 0;
  if (h > 23) return 23;
  return h;
}

static int clampBattery(int pct) {
  if (pct < REFRESH_MIN_BATTERY_LO) return REFRESH_MIN_BATTERY_LO;
  if (pct > REFRESH_MIN_BATTERY_HI) return REFRESH_MIN_BATTERY_HI;
  return pct;
}

RefreshInterval refreshParseInterval(const char *s) {
  if (!s) return REFRESH_OFF;
  if (!strcmp(s, "30m")) return REFRESH_30M;
  if (!strcmp(s, "1h")) return REFRESH_1H;
  if (!strcmp(s, "2h")) return REFRESH_2H;
  if (!strcmp(s, "3h")) return REFRESH_3H;
  if (!strcmp(s, "6h")) return REFRESH_6H;
  if (!strcmp(s, "daily")) return REFRESH_DAILY;
  return REFRESH_OFF;
}

const char *refreshIntervalCode(RefreshInterval iv) {
  switch (iv) {
    case REFRESH_30M: return "30m";
    case REFRESH_1H: return "1h";
    case REFRESH_2H: return "2h";
    case REFRESH_3H: return "3h";
    case REFRESH_6H: return "6h";
    case REFRESH_DAILY: return "daily";
    case REFRESH_OFF:
    default: return "off";
  }
}

RefreshTarget refreshParseTarget(const char *s) {
  if (s && !strcmp(s, "weather_calendar")) return REFRESH_WEATHER_CALENDAR;
  return REFRESH_WEATHER;
}

const char *refreshTargetCode(RefreshTarget t) {
  return t == REFRESH_WEATHER_CALENDAR ? "weather_calendar" : "weather";
}

uint32_t refreshBaseIntervalSeconds(RefreshInterval iv) {
  switch (iv) {
    case REFRESH_30M: return 30 * 60;
    case REFRESH_1H: return 60 * 60;
    case REFRESH_2H: return 2 * 3600;
    case REFRESH_3H: return 3 * 3600;
    case REFRESH_6H: return 6 * 3600;
    case REFRESH_DAILY: return 24 * 3600;
    case REFRESH_OFF:
    default: return 0;
  }
}

uint32_t refreshBackoffSeconds(uint32_t baseS, uint8_t failCount) {
  if (baseS == 0) return 0;
  uint32_t s = baseS;
  uint8_t n = failCount > 8 ? 8 : failCount;
  if (s < REFRESH_MAX_BACKOFF_S) {
    for (uint8_t i = 0; i < n; i++) {
      if (s >= REFRESH_MAX_BACKOFF_S / 2) {
        s = REFRESH_MAX_BACKOFF_S;
        break;
      }
      s *= 2;
    }
  }
  return s < REFRESH_MIN_WAKE_S ? REFRESH_MIN_WAKE_S : s;
}

bool refreshInActiveWindow(int hour, int startHour, int endHour) {
  if (hour < 0 || hour > 23) return false;
  int s = clampHour(startHour);
  int e = clampHour(endHour);
  if (s == e) return true;  // 24/7: no quiet hours
  if (s < e) return hour >= s && hour < e;
  return hour >= s || hour < e;  // overnight wrap, e.g. 22..6
}

bool refreshBatteryAllowed(const RefreshConfig &cfg, const RefreshContext &ctx) {
  if (ctx.onUsb) return true;
  if (!ctx.batteryKnown) return true;
  return ctx.batteryPct >= clampBattery(cfg.minBattery);
}

bool refreshScreenEligible(RefreshTarget target, RefreshScreenKind screen) {
  if (screen == REFRESH_SCREEN_HOME || screen == REFRESH_SCREEN_WEATHER || screen == REFRESH_SCREEN_HASS) return true;
  if (screen == REFRESH_SCREEN_CALENDAR && target == REFRESH_WEATHER_CALENDAR) return true;
  return false;
}

// Local timestamp for `baseTm`'s calendar date + `addDays` at `targetHour`:00:00.
// Uses tm_isdst = -1 so mktime picks the right DST offset across transitions.
static time_t localHourTime(const struct tm &baseTm, int addDays, int targetHour) {
  struct tm t = baseTm;
  t.tm_mday += addDays;
  t.tm_hour = targetHour;
  t.tm_min = 0;
  t.tm_sec = 0;
  t.tm_isdst = -1;
  return mktime(&t);
}

// Earliest occurrence of `targetHour`:00:00 strictly after `afterUtc`.
static bool nextOccurrenceOfHour(time_t afterUtc, int targetHour, time_t &outUtc) {
  struct tm baseTm;
  if (!localtime_r(&afterUtc, &baseTm)) return false;
  for (int addDays = 0; addDays <= 2; addDays++) {
    time_t cand = localHourTime(baseTm, addDays, targetHour);
    if (cand != (time_t)-1 && cand > afterUtc) {
      outUtc = cand;
      return true;
    }
  }
  return false;
}

uint32_t refreshNextWakeSeconds(const RefreshConfig &cfg, const RefreshContext &ctx) {
  if (cfg.interval == REFRESH_OFF) return 0;
  if (!refreshBatteryAllowed(cfg, ctx)) return 0;

  uint32_t baseS = refreshBaseIntervalSeconds(cfg.interval);
  if (baseS == 0) return 0;

  int startHour = clampHour(cfg.startHour);
  int endHour = clampHour(cfg.endHour);

  if (cfg.interval == REFRESH_DAILY) {
    if (!ctx.timeValid) return baseS;
    time_t targetUtc = 0;
    if (!nextOccurrenceOfHour(ctx.nowUtc, startHour, targetUtc)) return baseS;
    int64_t diff = (int64_t)targetUtc - (int64_t)ctx.nowUtc;
    if (diff < (int64_t)REFRESH_MIN_WAKE_S) return REFRESH_MIN_WAKE_S;
    return (uint32_t)diff;
  }

  uint32_t stepS = refreshBackoffSeconds(baseS, ctx.failCount);
  if (!ctx.timeValid) return stepS;

  time_t candUtc = ctx.nowUtc + (time_t)stepS;
  struct tm candTm;
  if (!localtime_r(&candUtc, &candTm)) return stepS;

  if (refreshInActiveWindow(candTm.tm_hour, startHour, endHour)) {
    return stepS < REFRESH_MIN_WAKE_S ? REFRESH_MIN_WAKE_S : stepS;
  }

  // Candidate falls in quiet hours: jump to the next startHour:00:00 after candidate.
  time_t nextStartUtc = 0;
  if (!nextOccurrenceOfHour(candUtc, startHour, nextStartUtc)) return stepS;
  int64_t diff = (int64_t)nextStartUtc - (int64_t)ctx.nowUtc;
  if (diff < (int64_t)REFRESH_MIN_WAKE_S) return REFRESH_MIN_WAKE_S;
  return (uint32_t)diff;
}
