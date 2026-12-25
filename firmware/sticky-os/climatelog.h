// The Climate app's records and its arithmetic (climateapp.ino has the board's
// side): plain C++, tested on a computer, firmware/test/climate/run.sh.
#pragma once
#include <stdint.h>

// One reading, as it lies in /climate/<start>.bin.
struct ClimateRec {
  uint32_t at;  // UTC
  int16_t temp;  // hundredths of a degree C; CLIMATE_NONE: the sensor didn't answer
  uint16_t hum;  // hundredths of a percent
  uint16_t mv;   // the battery's millivolts, with the flags below on top
  uint16_t cap;  // what's left in it, tenths of a mAh
};
static_assert(sizeof(ClimateRec) == 12, "the file's layout");
static const int16_t CLIMATE_NONE = INT16_MIN;
static const uint16_t CLIMATE_USB = 0x8000, CLIMATE_AWAKE = 0x4000, CLIMATE_MV = 0x1FFF;  // awake or charging, the board warms its own sensor

// Readings fall on round times: slot n is n * every seconds. Deep sleep's
// timer is a rough one and may wake the board a little before the time:
// `early` seconds before a slot already count as it.
inline uint32_t climateSlot(uint32_t t, uint32_t every, uint32_t early) { return (t + early) / every; }
// Not read yet. A slot far behind the last one: the clock was put back.
inline bool climateDue(uint32_t slot, uint32_t last) { return slot > last || slot + 1 < last; }
// Seconds from t to the slot after `last`, 1 at least.
inline uint32_t climateWait(uint32_t t, uint32_t every, uint32_t last) {
  uint32_t next = (last + 1) * every;
  if (next <= t) return 1;
  return next - t > 2 * every ? every : next - t;
}
inline uint32_t climateEarly(uint32_t every) { return every / 4 < 30 ? every / 4 : 30; }

// Days from 1970-01-01 (Howard Hinnant's days_from_civil), and back.
inline int32_t climateDays(int y, int m, int d) {
  y -= m <= 2;
  int era = (y >= 0 ? y : y - 399) / 400;
  int yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + (yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}
inline uint32_t climateUtc(int y, int m, int d, int hh, int mm, int ss) {
  return (uint32_t)climateDays(y, m, d) * 86400u + hh * 3600 + mm * 60 + ss;
}

// The PCF8563's registers 0x02 to 0x08: seconds, minutes, hours, day, weekday, month, year, in BCD.
inline uint8_t climateBcd(int v) { return v / 10 << 4 | v % 10; }
inline int climateUnbcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }
inline void climateToChip(uint32_t t, uint8_t out[7]) {
  int32_t days = t / 86400, rest = t % 86400;
  int y = 1970 + days / 366;
  while (climateDays(y + 1, 1, 1) <= days) y++;
  int m = 1;
  while (m < 12 && climateDays(y, m + 1, 1) <= days) m++;
  out[0] = climateBcd(rest % 60), out[1] = climateBcd(rest / 60 % 60), out[2] = climateBcd(rest / 3600);
  out[3] = climateBcd(days - climateDays(y, m, 1) + 1), out[4] = (days + 4) % 7, out[5] = climateBcd(m), out[6] = climateBcd(y % 100);
}
// 0: the chip lost its power since it was set (bit 7 of the seconds), or makes no sense.
inline uint32_t climateFromChip(const uint8_t in[7]) {
  if (in[0] & 0x80) return 0;
  int s = climateUnbcd(in[0] & 0x7F), mi = climateUnbcd(in[1] & 0x7F), h = climateUnbcd(in[2] & 0x3F);
  int d = climateUnbcd(in[3] & 0x3F), m = climateUnbcd(in[5] & 0x1F), y = 2000 + climateUnbcd(in[6]);
  if (s > 59 || mi > 59 || h > 23 || d < 1 || d > 31 || m < 1 || m > 12 || y < 2024) return 0;
  return climateUtc(y, m, d, h, mi, s);
}

// A scale for the chart: whole steps around what was measured (both in hundredths), `least` apart or more.
inline void climateScale(int lo, int hi, int step, int least, int &from, int &to) {
  from = (lo >= 0 ? lo / step : -((-lo + step - 1) / step)) * step;
  to = (hi >= 0 ? (hi + step - 1) / step : -(-hi / step)) * step;
  while (to - from < least) {
    to += step;
    if (to - from < least) from -= step;
  }
}
// Seconds between the lines under the chart, so that `most` steps or fewer fill the span: the
// lines are then at least the chart's width / `most` apart (4.9 days at 4: two days, not one).
inline uint32_t climateTick(uint32_t span, int most) {
  static const uint32_t STEPS[] = {60, 300, 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400, 172800, 604800, 1209600, 2592000};
  for (uint32_t s : STEPS)
    if ((uint64_t)s * most >= span) return s;
  return 7776000;
}
