// ClujBus's logic: Romania's time zone, the 20 minute window, the lists' order, and the generated data.
// A port of the web prototype's tests (tests/logic.test.js) plus the boundaries of summer time.
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <string>
#include <vector>

#include "../clujbus_core.h"
#include "../clujbus_data.h"

using namespace clujbus;

static int passed, failed;
static void chk(bool ok, const char *file, int line, const char *expr) {
  if (ok) passed++;
  else failed++, printf("FAIL %s:%d: %s\n", file, line, expr);
}
static void chkEq(long long x, long long y, const char *file, int line, const char *expr) {
  if (x == y) passed++;
  else failed++, printf("FAIL %s:%d: %s = %lld, expected %lld\n", file, line, expr, x, y);
}
#define CHECK(cond) chk((cond), __FILE__, __LINE__, #cond)
#define CHECK_EQ(a, b) chkEq((long long)(a), (long long)(b), __FILE__, __LINE__, #a)

static int64_t utc(int y, int mo, int d, int h, int mi, int s = 0) {
  struct tm t = {};
  t.tm_year = y - 1900, t.tm_mon = mo - 1, t.tm_mday = d, t.tm_hour = h, t.tm_min = mi, t.tm_sec = s;
  return (int64_t)timegm(&t);
}

// A made-up database: one Day per type, times as "HH:MM" text (garbage allowed).
struct Synth {
  std::vector<std::string> names{"A", "B"};
  std::vector<const char *> termini{"A", "B"};
  std::vector<uint16_t> times;
  std::vector<Line> lines;
  Db db() const { return {lines.data(), (int)lines.size(), termini.data(), (int)termini.size(), times.data()}; }
  void add(const char *label, std::vector<const char *> lv, std::vector<const char *> lvB, std::vector<const char *> s = {},
           std::vector<const char *> sB = {}, bool swap = false) {
    Line l = {};
    l.label = label, l.name = label, l.swap = swap;
    auto put = [&](Day &d, std::vector<const char *> a, std::vector<const char *> b) {
      d.present = 1, d.from = 0, d.to = 1;
      d.aOff = (uint16_t)times.size(), d.aN = (uint16_t)a.size();
      for (auto t : a) times.push_back(parseHm(t));
      d.bOff = (uint16_t)times.size(), d.bN = (uint16_t)b.size();
      for (auto t : b) times.push_back(parseHm(t));
    };
    put(l.day[DAY_LV], lv, lvB);
    if (!s.empty() || !sB.empty()) put(l.day[DAY_S], s, sB);
    lines.push_back(l);
  }
};
static std::vector<uint16_t> all(const Db &db) {
  std::vector<uint16_t> v;
  for (int i = 0; i < db.nLines; i++) v.push_back((uint16_t)i);
  return v;
}
struct Res {
  Window w;
  std::vector<Dep> items;
  std::string times(const Db &db) const {
    std::string s;
    for (auto &d : items) {
      char b[8];
      formatHm(d.abs, b);
      s += (s.empty() ? "" : " ") + std::string(b);
    }
    return s;
  }
};
static Res run(const Db &db, int64_t t, std::vector<uint16_t> lines, uint8_t dir = DIR_ALL) {
  Res r;
  r.items.resize(2000);
  departures(db, t, lines.data(), (int)lines.size(), dir, WINDOW_MIN, r.items.data(), 2000, &r.w);
  r.items.resize(r.w.n);
  return r;
}
static std::string hm(int abs) {
  char b[8];
  formatHm(abs, b);
  return b;
}
static int lineIdx(const char *label) {
  for (int i = 0; i < DB.nLines; i++)
    if (!strcmp(DB.lines[i].label, label)) return i;
  return -1;
}

static void testTimeZone() {
  // 2026: summer time starts Sunday 29 March 01:00 UTC, ends Sunday 25 October 01:00 UTC.
  Local l = bucharest(utc(2026, 3, 29, 0, 59, 59));
  CHECK_EQ(l.hour, 2), CHECK_EQ(l.minute, 59), CHECK_EQ(l.day, 29), CHECK_EQ(l.weekday, 0);
  CHECK(!summerTime(utc(2026, 3, 29, 0, 59, 59)));
  CHECK(summerTime(utc(2026, 3, 29, 1, 0, 0)));
  l = bucharest(utc(2026, 3, 29, 1, 0, 0));
  CHECK_EQ(l.hour, 4), CHECK_EQ(l.minute, 0);
  CHECK(summerTime(utc(2026, 10, 25, 0, 59, 59)));
  CHECK(!summerTime(utc(2026, 10, 25, 1, 0, 0)));
  l = bucharest(utc(2026, 10, 25, 0, 59, 59));
  CHECK_EQ(l.hour, 3), CHECK_EQ(l.minute, 59);
  l = bucharest(utc(2026, 10, 25, 1, 0, 0));
  CHECK_EQ(l.hour, 3), CHECK_EQ(l.minute, 0);
  // Other years' last Sundays: 2027 March 28 / October 31, 2028 March 26 / October 29, 2025 March 30 / October 26.
  CHECK(!summerTime(utc(2027, 3, 28, 0, 59, 59))), CHECK(summerTime(utc(2027, 3, 28, 1, 0, 0)));
  CHECK(summerTime(utc(2027, 10, 31, 0, 59, 59))), CHECK(!summerTime(utc(2027, 10, 31, 1, 0, 0)));
  CHECK(!summerTime(utc(2028, 3, 26, 0, 59, 59))), CHECK(summerTime(utc(2028, 3, 26, 1, 0, 0)));
  CHECK(summerTime(utc(2028, 10, 29, 0, 59, 59))), CHECK(!summerTime(utc(2028, 10, 29, 1, 0, 0)));
  CHECK(!summerTime(utc(2025, 3, 30, 0, 59, 59))), CHECK(summerTime(utc(2025, 3, 30, 1, 0, 0)));
  CHECK(summerTime(utc(2025, 10, 26, 0, 59, 59))), CHECK(!summerTime(utc(2025, 10, 26, 1, 0, 0)));
  // A month that starts on a Sunday-ending: March 2026 ends on a Tuesday, so the last Sunday is the 29th, not the 31st-7.
  CHECK(!summerTime(utc(2026, 1, 15, 12, 0))), CHECK(summerTime(utc(2026, 7, 15, 12, 0))), CHECK(!summerTime(utc(2026, 12, 2, 12, 0)));
  // Winter: Wednesday 2 December 2026 06:50Z is 08:50; the epoch of the demo.
  CHECK_EQ(utc(2026, 12, 2, 6, 50), 1796194200);
  l = bucharest(1796194200);
  CHECK_EQ(l.year, 2026), CHECK_EQ(l.month, 12), CHECK_EQ(l.day, 2), CHECK_EQ(l.hour, 8), CHECK_EQ(l.minute, 50), CHECK_EQ(l.weekday, 3);
  // Not UTC: 22:30Z on Friday is already Saturday 00:30 (winter) or 01:30 (summer).
  l = bucharest(utc(2026, 12, 4, 22, 30));
  CHECK_EQ(l.weekday, 6), CHECK_EQ(l.hour, 0), CHECK_EQ(l.minute, 30);
  l = bucharest(utc(2026, 7, 3, 22, 30));
  CHECK_EQ(l.weekday, 6), CHECK_EQ(l.hour, 1), CHECK_EQ(l.minute, 30);
  // New year and a leap day.
  l = bucharest(utc(2026, 12, 31, 22, 0));
  CHECK_EQ(l.year, 2027), CHECK_EQ(l.month, 1), CHECK_EQ(l.day, 1), CHECK_EQ(l.hour, 0);
  l = bucharest(utc(2028, 2, 29, 12, 0));
  CHECK_EQ(l.month, 2), CHECK_EQ(l.day, 29), CHECK_EQ(l.weekday, 2);
}

static void testDayType() {
  CHECK_EQ(dayTypeOf(0), DAY_D), CHECK_EQ(dayTypeOf(6), DAY_S);
  for (int w = 1; w <= 5; w++) CHECK_EQ(dayTypeOf(w), DAY_LV);
  CHECK_EQ(dayTypeOf(7), DAY_D), CHECK_EQ(dayTypeOf(-1), DAY_S);
}

static void testParse() {
  CHECK_EQ(parseHm("08:50"), 530), CHECK_EQ(parseHm("8:05"), 485), CHECK_EQ(parseHm("24:10"), 1450), CHECK_EQ(parseHm("00:00"), 0);
  CHECK_EQ(parseHm(""), NO_TIME), CHECK_EQ(parseHm("abc"), NO_TIME), CHECK_EQ(parseHm("  "), NO_TIME), CHECK_EQ(parseHm("09:7"), NO_TIME);
  CHECK_EQ(parseHm("09:60"), NO_TIME), CHECK_EQ(parseHm("0900"), NO_TIME), CHECK_EQ(parseHm("09:00x"), NO_TIME), CHECK_EQ(parseHm(nullptr), NO_TIME);
  CHECK(hm(530) == "08:50"), CHECK(hm(1450) == "00:10"), CHECK(hm(1440 + 5) == "00:05"), CHECK(hm(-10) == "23:50");
}

static void testWindow() {
  const int64_t wed850 = utc(2026, 12, 2, 6, 50);
  {  // [now, now + 20] inclusive
    Synth s;
    s.add("X", {"09:10", "09:11", "08:49", "08:50", "08:30"}, {});
    Res r = run(s.db(), wed850, all(s.db()));
    CHECK_EQ(r.w.asOf, 530), CHECK_EQ(r.w.dayType, DAY_LV);
    CHECK(r.times(s.db()) == "08:50 09:10");
    r = run(s.db(), wed850 + 30, all(s.db()));  // 08:50:30: floored to the minute
    CHECK(r.times(s.db()) == "08:50 09:10");
  }
  {  // blank and garbage cells are ignored
    Synth s;
    s.add("X", {"", "09:00", "abc", "  "}, {"", "09:05"});
    CHECK(run(s.db(), wed850, all(s.db())).times(s.db()) == "09:00 09:05");
  }
  {  // sorted by time, then line, both directions, from / to swapped for the second
    Synth s;
    s.add("1", {"09:00"}, {});  // lines are in number order in the data, so the index orders them
    s.add("2", {"09:05", "08:55"}, {"09:00"});
    Res r = run(s.db(), wed850, all(s.db()));
    CHECK(r.times(s.db()) == "08:55 09:00 09:00 09:05");
    CHECK_EQ(r.items[1].line, 0), CHECK_EQ(r.items[2].line, 1);
    CHECK_EQ(r.items[2].from, 1), CHECK_EQ(r.items[2].to, 0), CHECK_EQ(r.items[2].dir, 1);
    CHECK_EQ(r.items[0].from, 0), CHECK_EQ(r.items[0].dir, 0);
  }
  {  // day types
    Synth s;
    s.lines.clear();
    Line l = {};
    l.label = l.name = "X";
    auto day = [&](Day &d, const char *t) {
      d.present = 1, d.from = 0, d.to = 1, d.aOff = (uint16_t)s.times.size(), d.aN = 1, d.bOff = d.aOff + 1, d.bN = 0;
      s.times.push_back(parseHm(t));
    };
    day(l.day[DAY_LV], "10:05"), day(l.day[DAY_S], "10:06"), day(l.day[DAY_D], "10:07");
    s.lines.push_back(l);
    auto at = [&](int d, int h) { return run(s.db(), utc(2026, 12, d, h, 0), {0}); };
    CHECK(at(2, 8).times(s.db()) == "10:05");   // Wednesday
    CHECK_EQ(at(4, 8).w.dayType, DAY_LV);       // Friday
    CHECK(at(5, 8).times(s.db()) == "10:06");   // Saturday
    CHECK(at(6, 8).times(s.db()) == "10:07");   // Sunday
    CHECK_EQ(at(7, 8).w.dayType, DAY_LV);       // Monday
  }
  {  // midnight crossing: Friday 23:50 sees Saturday's 00:xx
    Synth s;
    s.add("X", {"23:55"}, {}, {"00:05", "00:15", "00:40"}, {});
    Res r = run(s.db(), utc(2026, 12, 4, 21, 50), {0});
    CHECK(r.times(s.db()) == "23:55 00:05");
    CHECK_EQ(r.items[0].abs / 1440, 0), CHECK_EQ(r.items[1].abs / 1440, 1);
  }
  {  // a 24:10 tail of Friday and Saturday's 00:10 are one departure
    Synth s;
    s.add("X", {"24:10"}, {}, {"00:10"}, {});
    Res r = run(s.db(), utc(2026, 12, 4, 22, 5), {0});  // Saturday 00:05
    CHECK(r.times(s.db()) == "00:10"), CHECK_EQ(r.items.size(), 1);
    r = run(s.db(), utc(2026, 12, 4, 21, 55), {0});  // Friday 23:55
    CHECK_EQ(r.items.size(), 1);
  }
  {  // yesterday's tail alone shows after midnight
    Synth s;
    s.add("X", {"24:10"}, {});
    Res r = run(s.db(), utc(2026, 12, 2, 22, 5), {0});  // Thursday 00:05; Wednesday's file has the tail
    CHECK(r.times(s.db()) == "00:10"), CHECK_EQ(r.items[0].abs, 10);
  }
  {  // an empty window: the next one, maybe tomorrow
    Synth s;
    s.add("X", {"06:00", "12:00"}, {});
    Res r = run(s.db(), wed850, {0});
    CHECK_EQ(r.items.size(), 0), CHECK(r.w.hasNext), CHECK(hm(r.w.next.abs) == "12:00"), CHECK_EQ(r.w.next.abs / 1440, 0);
    r = run(s.db(), utc(2026, 12, 2, 20, 0), {0});  // 22:00
    CHECK(r.w.hasNext), CHECK(hm(r.w.next.abs) == "06:00"), CHECK_EQ(r.w.next.abs / 1440, 1);
    Synth e;
    e.add("X", {}, {});
    CHECK(!run(e.db(), wed850, {0}).w.hasNext);
    // Friday evening with a weekday-only line: Monday is 3 days away at 06:00, found (within the 3 days only when it fits).
    Synth f;
    f.add("X", {"06:00"}, {});
    r = run(f.db(), utc(2026, 12, 4, 20, 0), {0});  // Friday 22:00: the next is Monday 06:00, 80 hours on
    CHECK(!r.w.hasNext);
    r = run(f.db(), utc(2026, 12, 5, 20, 0), {0});  // Saturday 22:00: Monday 06:00 is 32 h on
    CHECK(r.w.hasNext), CHECK_EQ(r.w.next.abs / 1440, 2);
  }
  {  // direction filter: 0 tur (first terminus), 1 retur; the next is from that direction only
    Synth s;
    s.add("X", {"09:00"}, {"09:10"});
    CHECK(run(s.db(), wed850, {0}, 0).times(s.db()) == "09:00");
    CHECK(run(s.db(), wed850, {0}, 1).times(s.db()) == "09:10");
    Synth t;
    t.add("X", {"23:00"}, {"12:00", "23:30"});
    Res r = run(t.db(), wed850, {0}, 0);
    CHECK_EQ(r.items.size(), 0), CHECK(r.w.hasNext), CHECK(hm(r.w.next.abs) == "23:00");
  }
  {  // swap: Tur and Retur change places for that line, and only when a direction is asked for
    Synth p, q;
    p.add("21", {"09:00"}, {"09:10"});
    q.add("21", {"09:00"}, {"09:10"}, {}, {}, true);
    Res t0 = run(p.db(), wed850, {0}, 0), t1 = run(p.db(), wed850, {0}, 1);
    Res s0 = run(q.db(), wed850, {0}, 0), s1 = run(q.db(), wed850, {0}, 1);
    CHECK_EQ(t0.items[0].from, 0), CHECK_EQ(s0.items[0].from, 1);
    CHECK_EQ(s0.items[0].abs, t1.items[0].abs), CHECK_EQ(s1.items[0].abs, t0.items[0].abs);
    CHECK_EQ(run(q.db(), wed850, {0}).items.size(), 2);
    int f, t;
    CHECK(termini(q.db(), 0, 0, DAY_LV, &f, &t)), CHECK_EQ(f, 1), CHECK_EQ(t, 0);
    CHECK(termini(p.db(), 0, 0, DAY_LV, &f, &t)), CHECK_EQ(f, 0), CHECK_EQ(t, 1);
  }
  {  // a small buffer says it was cut
    Synth s;
    s.add("X", {"09:00", "09:01", "09:02", "09:03"}, {});
    Dep d[2];
    Window w;
    std::vector<uint16_t> ls{0};
    departures(s.db(), wed850, ls.data(), 1, DIR_ALL, WINDOW_MIN, d, 2, &w);
    CHECK(w.truncated), CHECK_EQ(w.n, 2);
  }
}

static void testData() {
  CHECK_EQ(DB.nLines, 102), CHECK_EQ(AREA_COUNT, 23);
  CHECK(FETCHED == 20261202);
  // Andrei Muresanu: exactly 18, 20, 21, 32, 32B, 49.
  int am = -1;
  for (int i = 0; i < AREA_COUNT; i++)
    if (!strcmp(AREAS[i].slug, "andrei-muresanu")) am = i;
  CHECK(am >= 0);
  uint16_t ls[120];
  int n = linesOfArea(DB, am, ls, 120);
  std::string got;
  for (int i = 0; i < n; i++) got += (i ? " " : "") + std::string(DB.lines[ls[i]].label);
  CHECK(got == "18 20 21 32 32B 49");
  // Metropolitan lines are in no neighbourhood.
  int metro = 0;
  for (int a = 0; a < AREA_COUNT; a++) {
    n = linesOfArea(DB, a, ls, 120);
    for (int i = 0; i < n; i++) CHECK(!DB.lines[ls[i]].metro);
  }
  for (int i = 0; i < DB.nLines; i++) metro += DB.lines[i].metro;
  CHECK_EQ(metro, 34);
  // The list: urban first, in number order, then metropolitan.
  CHECK(!strcmp(DB.lines[0].label, "1")), CHECK(!strcmp(DB.lines[1].label, "2"));
  bool seenMetro = false, order = true;
  for (int i = 0; i < DB.nLines; i++) {
    if (DB.lines[i].metro) seenMetro = true;
    else if (seenMetro) order = false;
  }
  CHECK(order);
  CHECK_EQ(lineIdx("21") >= 0, 1), CHECK_EQ(DB.lines[lineIdx("21")].swap, 1);
  int swaps = 0;
  for (int i = 0; i < DB.nLines; i++) swaps += DB.lines[i].swap;
  CHECK_EQ(swaps, 1);
  // Every offset, terminus and time is in range.
  int total = 0;
  for (int i = 0; i < DB.nLines; i++)
    for (int d = 0; d < 3; d++) {
      const Day &day = DB.lines[i].day[d];
      if (!day.present) continue;
      CHECK(day.from < DB.nTermini && day.to < DB.nTermini);
      total += day.aN + day.bN;
      for (int k = 0; k < day.aN; k++) CHECK(DB.times[day.aOff + k] == NO_TIME || DB.times[day.aOff + k] < 30 * 60);
      for (int k = 0; k < day.bN; k++) CHECK(DB.times[day.bOff + k] == NO_TIME || DB.times[day.bOff + k] < 30 * 60);
    }
  CHECK_EQ(total, 15969);
  // The example: Wednesday 08:50 in Bucharest, line 32: 08:52 from Disp. Alverna to P-ta M. Viteazul Vest, no 08:42, 09:10 in.
  int l32 = lineIdx("32");
  CHECK(l32 >= 0);
  Res r = run(DB, 1796194200, {(uint16_t)l32});
  CHECK(r.times(DB) == "08:52 08:56 09:02 09:05");
  bool hit = false;
  for (auto &d : r.items)
    if (hm(d.abs) == "08:52") {
      hit = !strcmp(DB.termini[d.from], "Disp. Alverna") && !strcmp(DB.termini[d.to], "P-ta M. Viteazul Vest");
    }
  CHECK(hit);
  CHECK(r.times(DB).find("08:42") == std::string::npos);
  Res a = run(DB, 1796194200, {(uint16_t)l32}, 0), b = run(DB, 1796194200, {(uint16_t)l32}, 1);
  CHECK(a.times(DB) == "08:52 09:02"), CHECK(b.times(DB) == "08:56 09:05");
  CHECK_EQ(a.items.size() + b.items.size(), r.items.size());
  CHECK(!strcmp(DB.termini[a.items[0].from], "Disp. Alverna")), CHECK(!strcmp(DB.termini[b.items[0].from], "P-ta M. Viteazul Vest"));
  // Line 21 swapped: tur is from Dacia Service, retur from P-ta M. Viteazul Vest.
  int l21 = lineIdx("21");
  Res t0 = run(DB, 1796194200, {(uint16_t)l21}, 0), t1 = run(DB, 1796194200, {(uint16_t)l21}, 1);
  CHECK(t0.items.size() && !strcmp(DB.termini[t0.items[0].from], "Dacia Service"));
  CHECK(t1.items.size() && !strcmp(DB.termini[t1.items[0].from], "P-ta M. Viteazul Vest"));
  // The neighbourhood's table: every line of it, both termini.
  n = linesOfArea(DB, am, ls, 120);
  Res all6 = run(DB, 1796194200, std::vector<uint16_t>(ls, ls + n));
  CHECK(all6.items.size() > 6);
  for (size_t i = 1; i < all6.items.size(); i++) CHECK(all6.items[i - 1].abs <= all6.items[i].abs);
  // Summer time moves the same instant: 06:50Z in July is 09:50, a different set of departures than in winter.
  CHECK_EQ(run(DB, utc(2026, 7, 1, 6, 50), {(uint16_t)l32}).w.asOf, 9 * 60 + 50);
  // Not a weekday, everything: a Sunday at noon has some departures on the busiest neighbourhood.
  int center = -1;
  for (int i = 0; i < AREA_COUNT; i++)
    if (!strcmp(AREAS[i].slug, "center")) center = i;
  n = linesOfArea(DB, center, ls, 120);
  CHECK(n > 40);
  Res c = run(DB, utc(2026, 12, 6, 10, 0), std::vector<uint16_t>(ls, ls + n));
  CHECK(c.items.size() > 0 && !c.w.truncated);
  // The data's names are drawn by the fonts: ASCII only.
  for (int i = 0; i < DB.nTermini; i++)
    for (const char *p = DB.termini[i]; *p; p++) CHECK((unsigned char)*p >= 32 && (unsigned char)*p < 127);
}

static void testNames() {
  CHECK(nameCmp("Andrei Mure\xC8\x99" "anu", "Borhanci") < 0);
  CHECK(nameCmp("\xC4\x82" "a", "Ab") < 0);                          // Ăa before Ab
  CHECK(nameCmp("\xC5\x9F" "a", "\xC8\x99" "a") == 0);              // ş (cedilla) = ș
  CHECK(nameCmp("D\xC3\xA2" "mbul", "Dambul") == 0);
  CHECK(nameCmp("\xC3\x8E" "ntre Lacuri", "Iris") < 0);             // Între before Iris: "int" < "iri"
  CHECK(nameCmp("gheorgheni", "Gheorgheni") == 0), CHECK(nameCmp("a", "") > 0), CHECK(nameCmp("", "") == 0);
  CHECK(nameCmp("M\xC4\x83" "n\xC4\x83\xC8\x99" "tur", "M\xC4\x83r\xC4\x83\xC8\x99ti") < 0);  // Mănăștur before Mărăști
  // All the display names sorted: the first is Aeroport (Romanian), Airport (English) comes with A too.
  for (int i = 0; i < AREA_COUNT; i++) CHECK(AREAS[i].en && *AREAS[i].en);
  // favourites bit set
  uint8_t f[FAV_BYTES] = {};
  favSet(f, 0, true), favSet(f, 101, true), favSet(f, 103, true), favSet(f, 104, true), favSet(f, -1, true);
  CHECK(favHas(f, 0) && favHas(f, 101) && favHas(f, 103) && !favHas(f, 104) && !favHas(f, 1) && !favHas(f, -1));
  favSet(f, 101, false);
  CHECK(!favHas(f, 101));
}

static std::string folded(const char *s) {
  char b[160];
  foldKey(s, b, sizeof b);
  return b;
}
static bool hit(const char *query, const char *text) { return textMatches(folded(query).c_str(), text); }

static void testSearch() {
  CHECK(folded("M\xC4\x82N\xC4\x82\xC8\x98TUR") == "manastur");           // MĂNĂȘTUR
  CHECK(folded("\xC8\x99 \xC8\x9B \xC5\x9F \xC5\xA3 \xC3\xA2 \xC3\xAE \xC4\x83") == "s t s t a i a");
  CHECK(folded("\xC3\x89" "cole \xC3\x9F \xC5\x93") == "ecole ss oe");
  CHECK(folded("") == "" && folded("A-b 12") == "a-b 12");
  CHECK(folded("\xE2\x86\x92x") == "x");  // an arrow is dropped
  CHECK(hit("mure", "Andrei Mure\xC8\x99" "anu")), CHECK(hit("MURE\xC8\x98", "Andrei Mure\xC8\x99" "anu"));
  CHECK(hit("mura", "Andrei Mure\xC8\x99" "anu") == false);
  CHECK(hit("M\xC4\x82N\xC4\x82", "M\xC4\x83n\xC4\x83\xC8\x99tur"));
  CHECK(hit("", "anything")), CHECK(hit("", ""));
  CHECK(!hit("zzz", "Center"));
  // Lines: "32" matches 32, 32B and M32 by label; by name and by the kind of line
  int n32 = 0;
  for (int i = 0; i < DB.nLines; i++) n32 += hit("32", DB.lines[i].label);
  CHECK_EQ(n32, 3);
  CHECK(hit("32", DB.lines[lineIdx("32B")].label)), CHECK(hit("32", DB.lines[lineIdx("M32")].label));
  int flo = 0;
  for (int i = 0; i < DB.nLines; i++) flo += hit("floresti", DB.lines[i].name) && DB.lines[i].metro;
  CHECK(flo >= 4);  // the metropolitan lines to Floresti
  int all = 0;
  for (int i = 0; i < DB.nLines; i++) all += hit("", DB.lines[i].name);
  CHECK_EQ(all, DB.nLines);
  // Neighbourhoods by their Romanian and English names
  int ro = 0;
  for (int a = 0; a < AREA_COUNT; a++) ro += hit("gar", AREAS[a].ro ? AREAS[a].ro : AREAS[a].en);
  CHECK(ro >= 1);
  // The fold tables are glyphs.cpp's: the firmware folds what it can't draw the same way.
  FILE *f = fopen("../../../firmware/sticky-os/glyphs.cpp", "r");  // run from apps/clujbus/test
  CHECK(f != nullptr);
  if (f) {
    std::string src;
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) src.append(buf, got);
    fclose(f);
    CHECK(src.find(std::string("LATIN[] = \"") + FOLD_LATIN + "\";") != std::string::npos);
    CHECK(src.find(std::string("EXT[] = \"") + FOLD_EXT + "\";") != std::string::npos);
  }
}

static void testLayout() {
  CHECK(fitsOneRow(100, 100, 100 + 8 + 26 + 8 + 100)), CHECK(!fitsOneRow(100, 100, 100 + 8 + 26 + 8 + 100 - 1));
  CHECK(!fitsOneRow(230, 230, 270)), CHECK(fitsOneRow(100, 90, 270));
  int w[3] = {300, 200, 90};
  CHECK_EQ(firstFitting(w, 3, 400), 0), CHECK_EQ(firstFitting(w, 3, 300), 0), CHECK_EQ(firstFitting(w, 3, 299), 1);
  CHECK_EQ(firstFitting(w, 3, 100), 2), CHECK_EQ(firstFitting(w, 3, 10), 2), CHECK_EQ(firstFitting(w, 0, 10), 0);
  int h[] = {44, 64, 44, 44, 64, 64, 44};
  int starts[8];
  CHECK_EQ(paginate(h, 7, 1000, starts), 1), CHECK_EQ(starts[0], 0);
  CHECK_EQ(paginate(h, 7, 108, starts), 4);  // 44+64 | 44+44 | 64 | 64+44
  CHECK_EQ(starts[1], 2), CHECK_EQ(starts[2], 4), CHECK_EQ(starts[3], 5);
  CHECK_EQ(paginate(h, 7, 50, starts), 7);   // a row taller than the page has one to itself
  CHECK_EQ(paginate(h, 0, 50, starts), 1);
  // The longest names in the timetables still fit a row alone, at the sizes the screen uses (checked on the board).
  size_t longest = 0;
  for (int i = 0; i < DB.nTermini; i++) longest = strlen(DB.termini[i]) > longest ? strlen(DB.termini[i]) : longest;
  CHECK(longest <= 25);
}

static void testHourGrid() {
  int l32 = -1;
  for (int i = 0; i < DB.nLines; i++)
    if (!strcmp(DB.lines[i].label, "32")) { l32 = i; break; }
  CHECK(l32 >= 0);
  uint8_t hrs[30];
  int nh = activeHours(DB, l32, 0, DAY_LV, hrs, 30);
  CHECK(nh >= 15);
  for (int i = 1; i < nh; i++) CHECK(hrs[i] > hrs[i - 1]);
  uint8_t mins[60];
  int nm = hourDepartures(DB, l32, 0, DAY_LV, hrs[nh / 2], mins, 60);
  CHECK(nm >= 1);
  for (int i = 1; i < nm; i++) CHECK(mins[i] > mins[i - 1]);
  // Check upcomingForLine returns strictly increasing upcoming times on a weekday morning.
  int32_t up[4];
  int nowMin = 0, dt = 0;
  int n = upcomingForLine(DB, 1796280000LL, l32, 0, up, 4, &nowMin, &dt);  // Thu Dec 3 2026 08:40 Bucharest
  CHECK(n == 4);
  for (int i = 0; i < n; i++) CHECK(up[i] >= nowMin);
  for (int i = 1; i < n; i++) CHECK(up[i] > up[i - 1]);

  // Live vehicles JSON parser (clujbus.live/api/vehicles format).
  const char *sample =
      "{\"now\":1797488398773,\"v\":["
      "[\"6\",\"850\",46.78,23.62,1797488354000,0,null,null,3,1],"
      "[\"10\",\"428\",46.76,23.60,1797488379000,24,25,\"25_0\",3,1],"
      "[\"11\",\"415\",46.75,23.59,1797488380000,0,25,\"25_1\",3,1],"
      "[\"12\",\"312\",46.77,23.61,1797488381000,18,8,\"8_0\",3,1]"
      "]}";
  LiveBus buses[4];
  int total = 0, d0 = 0, d1 = 0;
  int matched = parseLiveVehicles(sample, 25, 0, buses, 4, &total, &d0, &d1);
  CHECK_EQ(total, 2);
  CHECK_EQ(d0, 1);
  CHECK_EQ(d1, 1);
  CHECK_EQ(matched, 1);
  CHECK(strcmp(buses[0].label, "428") == 0);
  CHECK_EQ(buses[0].speed, 24);
  CHECK_EQ(buses[0].dir, 0);

  // MCP line_info parser (https://clujbus.live/mcp).
  const char *mcpLine =
      "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"structuredContent\":{"
      "\"line\":\"32\",\"vehicles_now\":4,\"timetable\":{\"departures\":["
      "{\"from\":\"Disp. Alverna\",\"next\":[\"08:52\",\"09:02\",\"09:12\"]},"
      "{\"from\":\"P-ta M. Viteazul Vest\",\"next\":[\"08:56\",\"09:05\"]}]}}}}";
  McpLineInfo info{};
  CHECK(parseMcpLineInfo(mcpLine, &info));
  CHECK_EQ(info.vehiclesNow, 4);
  CHECK_EQ(info.nextCount[0], 3);
  CHECK(strcmp(info.next[0][0], "08:52") == 0);
  CHECK_EQ(info.nextCount[1], 2);
  CHECK(strcmp(info.next[1][1], "09:05") == 0);

  // MCP live_arrivals parser.
  const char *mcpStop =
      "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"structuredContent\":{"
      "\"stop\":\"P-ta Cipariu\",\"data_age_s\":2,\"arrivals\":["
      "{\"line\":\"32\",\"towards\":\"Disp. Alverna\",\"minutes\":4,\"stops_away\":1,\"vehicle\":\"687\"},"
      "{\"line\":\"21\",\"towards\":\"Dacia Service\",\"minutes\":6,\"stops_away\":2,\"vehicle\":\"233\"}]}}}";
  McpArrival arr[4];
  char stopName[40] = "";
  int ageS = -1;
  int an = parseMcpLiveArrivals(mcpStop, arr, 4, stopName, sizeof stopName, &ageS);
  CHECK_EQ(an, 2);
  CHECK(strcmp(stopName, "P-ta Cipariu") == 0);
  CHECK_EQ(ageS, 2);
  CHECK(strcmp(arr[0].line, "32") == 0 && arr[0].minutes == 4 && arr[0].stopsAway == 1 && strcmp(arr[0].vehicle, "687") == 0);
  CHECK(strcmp(arr[1].line, "21") == 0 && arr[1].minutes == 6 && arr[1].stopsAway == 2);
}

int main() {
  testTimeZone();
  testDayType();
  testParse();
  testWindow();
  testData();
  testNames();
  testLayout();
  testSearch();
  testHourGrid();
  printf("clujbus: %d checks passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
