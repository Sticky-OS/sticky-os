// ClujBus (clujbus.ino): Cluj-Napoca's buses, trams and trolleybuses from the
// timetables in flash (clujbus_data.*, made by apps/clujbus/tools/gen_data.py).
// This is the logic, plain C++ with no Arduino includes, tested on a computer
// (firmware/test/clujbus/run.sh): Romania's time zone, which departures fall in
// the next 20 minutes, and the lists' order.
#pragma once
#include <stdint.h>

namespace clujbus {

static const uint16_t NO_TIME = 0xFFFF;  // a cell that is not a time
static const int WINDOW_MIN = 20;        // the next 20 minutes, both ends included
static const uint8_t DIR_ALL = 255;      // no direction filter (else 0 tur, 1 retur)
enum DayType { DAY_LV, DAY_S, DAY_D };   // Monday to Friday, Saturday, Sunday
enum Mode { MODE_BUS, MODE_MINIBUS, MODE_TRAM, MODE_TROLLEYBUS };

// One day type of one line: the departures from its two ends, `a` from `from`, `b` from `to`.
struct Day {
  uint32_t validFrom;      // YYYYMMDD, as the operator gave it
  uint16_t aOff, aN, bOff, bN;  // into Db::times
  uint8_t from, to;        // indexes into Db::termini
  uint8_t present;         // the line has this day type
};
struct Line {
  const char *label, *name;
  uint8_t mode, metro, swap;  // swap: the timetable lists the termini the other way round, so Tur and Retur swap
  uint32_t areas;             // bit i: the neighbourhood AREAS[i]
  Day day[3];
};
struct Area {
  const char *slug, *en, *ro;  // ro: null when it is the English name
};
struct Db {
  const Line *lines;
  int nLines;
  const char *const *termini;
  int nTermini;
  const uint16_t *times;
};

// Europe/Bucharest from UTC (EET, UTC+2; EEST, UTC+3 from the last Sunday of March 01:00 UTC to the last Sunday of October 01:00 UTC).
struct Local {
  int year, month, day, hour, minute, weekday;  // weekday 0 Sunday
};
bool summerTime(int64_t utc);
Local bucharest(int64_t utc);
int dayTypeOf(int weekday);  // 0 Sunday .. 6 Saturday

// "HH:MM" (24:15 allowed) as minutes, or NO_TIME. formatHm wraps at 24 h; out holds 6.
uint16_t parseHm(const char *s);
void formatHm(int minutes, char *out);

// One departure: abs is in minutes from midnight of today (Bucharest); negative is yesterday, 1440+ later days.
struct Dep {
  int32_t abs;
  uint16_t line;
  uint8_t from, to;  // termini it leaves and heads for
  uint8_t dir;       // 0 tur, 1 retur (swap applied)
};
struct Window {
  int asOf;       // minute of the day it was asked for
  int dayType;
  int n;          // departures returned
  bool truncated; // more than fit
  bool hasNext;   // none in the window: the next one within 3 days is in `next`
  Dep next;
};

// The departures of `lines` (indexes) from `utc` to `utc` + windowMin minutes, sorted by time, line, terminus.
void departures(const Db &db, int64_t utc, const uint16_t *lines, int nLines, uint8_t dir, int windowMin, Dep *out, int cap, Window *w);

// The urban lines tagged with neighbourhood `area`; returns how many (up to cap).
int linesOfArea(const Db &db, int area, uint16_t *out, int cap);
// A line's two ends as listed for direction `dir` (0 tur, 1 retur), from the first day type that has them; false if none.
bool termini(const Db &db, int line, int dir, int dayTypeFirst, int *from, int *to);

// Full-day hour-grid helpers for one (line, dir, dayType):
// activeHours fills `hours` (sorted ascending, 0..25) with hours that have >= 1 departure; returns count.
int activeHours(const Db &db, int line, int dir, int dayType, uint8_t *hours, int cap);
// hourDepartures fills `mins` (sorted ascending, 0..59, deduped) for `hour`; returns count.
int hourDepartures(const Db &db, int line, int dir, int dayType, int hour, uint8_t *mins, int cap);
// Next `cap` upcoming departures (in minutes from today's midnight) for one (line, dir) starting at `utc`.
// Also sets *outNowMin (current minute of day) and *outDayType (today's DAY_LV/S/D).
int upcomingForLine(const Db &db, int64_t utc, int line, int dir, int32_t *outAbs, int cap, int *outNowMin, int *outDayType);

// One live vehicle parsed from https://clujbus.live/api/vehicles:
// row format: [id, label, lat, lon, ts_ms, speed_kmh, route_id, trip_id, type, wheelchair]
struct LiveBus {
  char label[12];  // fleet number, e.g. "428"
  int16_t speed;   // km/h
  int8_t dir;      // 0 outbound (_0), 1 return (_1), -1 unknown
};
// Parses vehicles matching `routeId` from `json`. Fills up to `cap` matching entries in `out`
// (preferring `wantDir` when >= 0) and reports counts for the whole route.
int parseLiveVehicles(const char *json, uint16_t routeId, int wantDir, LiveBus *out, int cap,
                      int *outTotal, int *outDir0, int *outDir1);

// Parsed result from POST https://clujbus.live/mcp tool `line_info` (structuredContent):
struct McpLineInfo {
  int vehiclesNow;           // live active vehicles on route (-1 if missing)
  char next[2][5][8];        // up to 5 next "HH:MM" departures per direction (0..1)
  int nextCount[2];
};
bool parseMcpLineInfo(const char *json, McpLineInfo *out);

// Parsed arrival from POST https://clujbus.live/mcp tool `live_arrivals` (structuredContent):
struct McpArrival {
  char line[12];
  char towards[40];
  char vehicle[12];
  int minutes;
  int stopsAway;
};
int parseMcpLiveArrivals(const char *json, McpArrival *out, int cap, char *stopOut, int stopCap, int *ageS);

// Layout decisions, apart from the fonts (the screen measures the text, these decide): a "from -> to" pair
// fits one row when both names and the arrow (ARROW_W wide, ARROW_GAP either side) fit `room` pixels.
static const int ARROW_W = 26, ARROW_GAP = 8;
inline bool fitsOneRow(int wFrom, int wTo, int room) { return wFrom + ARROW_GAP + ARROW_W + ARROW_GAP + wTo <= room; }
// The first of n widths (a list from the biggest font down) that fits `room`; else the last, the smallest.
int firstFitting(const int *widths, int n, int room);
// Rows of the given heights onto pages of `avail` pixels, in order, none split (a row taller than a page has one);
// starts[k] is the first row of page k (room for n entries); returns the number of pages (1 for no rows).
int paginate(const int *heights, int n, int avail, int *starts);

// Names in alphabetical order the Romanian way: ă â î ș ț (and ş ţ) sort with a i s t, case ignored.
int nameCmp(const char *a, const char *b);

// Search: the text as lower case ASCII, accents folded the way the firmware folds text it can't draw (glyphs.cpp's
// foldCodePoint: Latin-1 and Latin Extended-A letters to their plain letter, ă â î ș ț ş ţ among them; ß ss, æ ae, œ oe;
// anything else unknown is dropped). Returns the length written (cap includes the final 0).
int foldKey(const char *s, char *out, int cap);
// `query`, already folded, is a substring of `text` (folded here). An empty query matches everything.
bool textMatches(const char *foldedQuery, const char *text);
// The tables foldKey shares with glyphs.cpp (the host test checks they are the same text).
extern const char FOLD_LATIN[], FOLD_EXT[];

// Favourite lines are a bit set (13 bytes hold 104 lines).
static const int FAV_BYTES = 13;
inline bool favHas(const uint8_t *bits, int i) { return i >= 0 && i < FAV_BYTES * 8 && (bits[i >> 3] >> (i & 7)) & 1; }
inline void favSet(uint8_t *bits, int i, bool on) {
  if (i < 0 || i >= FAV_BYTES * 8) return;
  if (on) bits[i >> 3] |= 1 << (i & 7);
  else bits[i >> 3] &= ~(1 << (i & 7));
}

}  // namespace clujbus
