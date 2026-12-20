// Pure C++ schedule and backoff engine for silent background refreshes while
// the board is in deep sleep. Zero Arduino or ESP32 dependencies so it compiles
// and tests cleanly on the host (firmware/test/refresh/run.sh).
#pragma once
#include <stdint.h>
#include <time.h>

enum RefreshInterval : uint8_t {
  REFRESH_OFF = 0,
  REFRESH_30M,
  REFRESH_1H,
  REFRESH_2H,
  REFRESH_3H,
  REFRESH_6H,
  REFRESH_DAILY,
};

enum RefreshTarget : uint8_t {
  REFRESH_WEATHER = 0,
  REFRESH_WEATHER_CALENDAR,
};

enum RefreshScreenKind : uint8_t {
  REFRESH_SCREEN_OTHER = 0,
  REFRESH_SCREEN_HOME,
  REFRESH_SCREEN_WEATHER,
  REFRESH_SCREEN_CALENDAR,
  REFRESH_SCREEN_HASS,  // an installed app showing Home Assistant (needs.hass): it updates itself on a wake
};

struct RefreshConfig {
  RefreshInterval interval = REFRESH_OFF;
  int startHour = 7;                   // 0..23: active window start, or daily wake hour
  int endHour = 22;                    // 0..23: active window end (exclusive); == startHour means 24/7
  RefreshTarget target = REFRESH_WEATHER;
  int minBattery = 15;                 // 5..50 (%): skip timer wakes below this on battery
};

struct RefreshContext {
  bool timeValid = false;              // wall clock synced (e.g. > 1700000000)
  time_t nowUtc = 0;                   // current unix time (converted with localtime_r)
  bool onUsb = false;                  // USB power bypasses battery floor
  bool batteryKnown = false;           // battery gauge present
  int batteryPct = 100;                // 0..100
  uint8_t failCount = 0;               // consecutive failed wakes (0 = healthy)
};

static const uint32_t REFRESH_MIN_WAKE_S = 60;           // never schedule < 60 s
static const uint32_t REFRESH_MAX_BACKOFF_S = 6 * 3600;  // exponential failure backoff caps at 6 h
static const int REFRESH_MIN_BATTERY_LO = 5;
static const int REFRESH_MIN_BATTERY_HI = 50;

// String <-> enum helpers matching config.h's protocol values.
RefreshInterval refreshParseInterval(const char *s);
const char *refreshIntervalCode(RefreshInterval iv);
RefreshTarget refreshParseTarget(const char *s);
const char *refreshTargetCode(RefreshTarget t);

// Base interval in seconds (0 for REFRESH_OFF, 86400 for REFRESH_DAILY).
uint32_t refreshBaseIntervalSeconds(RefreshInterval iv);

// Exponential failure backoff: doubles baseS for each failure, capped at 6 h
// (never shorter than REFRESH_MIN_WAKE_S when baseS > 0).
uint32_t refreshBackoffSeconds(uint32_t baseS, uint8_t failCount);

// True when `hour` (0..23) falls in [startHour, endHour).
// startHour == endHour means 24/7 (always active).
// startHour > endHour wraps across midnight (e.g. 22..6 => 22..23 and 0..5).
bool refreshInActiveWindow(int hour, int startHour, int endHour);

// True when the battery level (or USB power) allows a timer wake.
bool refreshBatteryAllowed(const RefreshConfig &cfg, const RefreshContext &ctx);

// True when the current screen should arm a timer wake for `target`.
bool refreshScreenEligible(RefreshTarget target, RefreshScreenKind screen);

// Seconds until the next silent wake, or 0 if no timer wake should be armed
// (disabled or battery below floor). Never returns a value in (0, 60).
uint32_t refreshNextWakeSeconds(const RefreshConfig &cfg, const RefreshContext &ctx);
