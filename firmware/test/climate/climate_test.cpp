// The Climate app's arithmetic (climatelog.h): ./run.sh
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include "climatelog.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) failed++, printf("line %d: %s\n", __LINE__, #x); } while (0)

// A recording with a sleep timer that's wrong by `drift` (0.05: 5% late; -0.05: early) and
// `busy` seconds awake each time: how many of the slots in `hours` got exactly one reading.
static void run(double drift, int busy, uint32_t every, int hours, bool perfect) {
  const uint32_t t0 = 1797760000 / every * every + 7;
  double t = t0;
  uint32_t last = climateSlot(t0, every, 0), first = last, reads = 0, skipped = 0, wakes = 0;
  int worst = 0;
  while (t < t0 + hours * 3600.0) {
    uint32_t wait = climateWait((uint32_t)t, every, last);
    CHECK(wait >= 1 && wait <= 2 * every);
    t += wait * (1 + drift);
    wakes++;
    uint32_t slot = climateSlot((uint32_t)t, every, climateEarly(every));
    if (climateDue(slot, last)) {
      skipped += slot - last - 1, reads++;
      worst = std::max(worst, abs((int)((long)(uint32_t)t - (long)(slot * every))));
      last = slot;
    }
    t += busy;
  }
  CHECK(reads + skipped == last - first);
  CHECK(!perfect || (skipped == 0 && worst <= 30 && wakes <= reads * 2));
}

int main() {
  // Days and the clock chip, against the computer's own calendar, over 2024 to 2099.
  for (uint32_t t = 1704067200; t < 4099680000u; t += 86400 * 3 + 12345) {
    time_t tt = t;
    struct tm g = *gmtime(&tt);
    uint8_t raw[7];
    climateToChip(t, raw);
    CHECK(climateUnbcd(raw[3]) == g.tm_mday && climateUnbcd(raw[5]) == g.tm_mon + 1 && raw[4] == g.tm_wday);
    CHECK(climateUnbcd(raw[6]) == g.tm_year % 100 && climateUnbcd(raw[2]) == g.tm_hour);
    CHECK(climateFromChip(raw) == t);
  }
  for (uint32_t t : {1709164800u, 1709251199u, 1735689599u, 1735689600u, 1798761599u}) {  // 29 February, New Year's
    uint8_t raw[7];
    climateToChip(t, raw);
    CHECK(climateFromChip(raw) == t);
    raw[0] |= 0x80;  // the chip lost its power
    CHECK(climateFromChip(raw) == 0);
  }
  const uint8_t empty[7] = {0, 0, 0, 1, 0, 1, 0}, bad[7] = {0x59, 0x59, 0x23, 0x05, 0, 0x13, 0x26};
  CHECK(climateFromChip(empty) == 0);  // 2000: never set
  CHECK(climateFromChip(bad) == 0);    // month 13

  // Every slot gets its reading, once, whatever the sleep timer's error.
  for (double drift : {0.0, 0.01, -0.01, 0.05, -0.05, 0.08, -0.08}) run(drift, 1, 300, 24 * 7, true);
  run(0.02, 1, 20, 2, true);
  run(-0.3, 3, 300, 48, false);
  CHECK(climateDue(10, 9) && !climateDue(9, 9));
  CHECK(!climateDue(8, 9));  // read a little early: not again when the time comes
  CHECK(climateDue(5, 9));   // the clock was put back an hour
  CHECK(climateWait(1000, 300, 50) == 300);  // and the wait stays a normal one
  CHECK(climateWait(1200, 300, 3) == 1);

  // The chart's scale, in hundredths.
  auto scale = [](int lo, int hi, int step, int least, int from, int to) {
    int a, b;
    climateScale(lo, hi, step, least, a, b);
    if (a != from || b != to) printf("scale %d..%d: %d..%d, not %d..%d\n", lo, hi, a, b, from, to);
    CHECK(a == from && b == to);
  };
  scale(1812, 2134, 100, 200, 1800, 2200);
  scale(1810, 1820, 100, 200, 1800, 2000);
  scale(1800, 1800, 100, 200, 1700, 1900);
  scale(-310, -120, 100, 200, -400, -100);
  scale(-50, 40, 100, 200, -100, 100);
  scale(5210, 5890, 500, 1000, 5000, 6000);
  for (uint32_t span : {60u, 3600u, 86400u, 5 * 86400u, 30 * 86400u, 365 * 86400u}) CHECK(span / climateTick(span, 8) <= 8);
  CHECK(climateTick(5 * 86400, 8) == 86400);
  // The lines never closer than the chart's width / most: 5 days less a reading, held upright (4), was a day apart.
  CHECK(climateTick(5 * 86400 - 300, 4) == 172800);
  CHECK(climateTick(4 * 86400, 4) == 86400);
  for (int most = 2; most <= 9; most++)
    for (uint32_t span = 60; span < 60 * 86400u; span = span * 21 / 20 + 7) CHECK((uint64_t)climateTick(span, most) * most >= span);

  printf("climate: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
