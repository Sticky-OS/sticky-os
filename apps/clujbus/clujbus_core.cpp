#include "clujbus_core.h"

#include <string.h>

#include <algorithm>

namespace clujbus {

// Days since 1970-01-01 of a civil date (Howard Hinnant's algorithm).
static int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int yoe = (int)(y - era * 400);
  int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static void civilFromDays(int64_t z, int *y, int *m, int *d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int doe = (int)(z - era * 146097);
  int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t yy = yoe + era * 400;
  int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = (int)(yy + (*m <= 2));
}

static int weekdayOfDays(int64_t days) { return (int)(((days % 7) + 7 + 4) % 7); }  // 1970-01-01 was a Thursday

// The last Sunday of a month at 01:00 UTC, as seconds.
static int64_t lastSundayUtc(int year, int month) {
  int nm = month == 12 ? 1 : month + 1, ny = month == 12 ? year + 1 : year;
  int64_t last = daysFromCivil(ny, nm, 1) - 1;
  last -= weekdayOfDays(last);  // back to Sunday
  return last * 86400 + 3600;
}

bool summerTime(int64_t utc) {
  int y, m, d;
  civilFromDays(utc >= 0 ? utc / 86400 : (utc - 86399) / 86400, &y, &m, &d);
  return utc >= lastSundayUtc(y, 3) && utc < lastSundayUtc(y, 10);
}

Local bucharest(int64_t utc) {
  int64_t t = utc + (summerTime(utc) ? 3 : 2) * 3600;
  int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
  int secs = (int)(t - days * 86400);
  Local l;
  civilFromDays(days, &l.year, &l.month, &l.day);
  l.hour = secs / 3600;
  l.minute = secs % 3600 / 60;
  l.weekday = weekdayOfDays(days);
  return l;
}

int dayTypeOf(int weekday) {
  weekday = ((weekday % 7) + 7) % 7;
  return weekday == 0 ? DAY_D : weekday == 6 ? DAY_S : DAY_LV;
}

uint16_t parseHm(const char *s) {
  if (!s) return NO_TIME;
  while (*s == ' ') s++;
  int h = 0, n = 0;
  while (s[n] >= '0' && s[n] <= '9' && n < 3) h = h * 10 + (s[n++] - '0');
  if (n < 1 || n > 2 || s[n] != ':') return NO_TIME;
  const char *p = s + n + 1;
  if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') return NO_TIME;
  int m = (p[0] - '0') * 10 + (p[1] - '0');
  p += 2;
  while (*p == ' ') p++;
  if (*p || m > 59) return NO_TIME;
  return (uint16_t)(h * 60 + m);
}

void formatHm(int minutes, char *out) {
  minutes = ((minutes % 1440) + 1440) % 1440;
  out[0] = '0' + minutes / 600;
  out[1] = '0' + minutes / 60 % 10;
  out[2] = ':';
  out[3] = '0' + minutes % 60 / 10;
  out[4] = '0' + minutes % 10;
  out[5] = 0;
}

// Every departure of the lines from `from` to `to` minutes (today's midnight = 0): yesterday's file (24:xx tails),
// today's, tomorrow's and the day after's. Unsorted, with doubles; returns how many were added.
static int collect(const Db &db, const uint16_t *lines, int nLines, int weekday, int from, int to, uint8_t dir, Dep *out, int cap, int n0,
                   bool *truncated) {
  int n = n0;
  for (int li = 0; li < nLines; li++) {
    if (lines[li] >= db.nLines) continue;
    const Line &line = db.lines[lines[li]];
    for (int d = -1; d <= 2; d++) {
      const Day &day = line.day[dayTypeOf(weekday + d)];
      if (!day.present) continue;
      for (int idx = 0; idx < 2; idx++) {
        uint8_t thisDir = (uint8_t)(idx ^ (line.swap ? 1 : 0));
        if (dir != DIR_ALL && thisDir != dir) continue;
        const uint16_t *t = db.times + (idx ? day.bOff : day.aOff);
        int count = idx ? day.bN : day.aN;
        for (int k = 0; k < count; k++) {
          if (t[k] == NO_TIME) continue;
          int abs = d * 1440 + t[k];
          if (abs < from || abs > to) continue;
          if (n >= cap) {
            *truncated = true;
            return n - n0;
          }
          out[n++] = {abs, lines[li], idx ? day.to : day.from, idx ? day.from : day.to, thisDir};
        }
      }
    }
  }
  return n - n0;
}

// Sorted by time, line, then the terminus's name; and one of each (24:05 today is 00:05 tomorrow).
static int sortUnique(const Db &db, Dep *a, int n) {
  std::sort(a, a + n, [&](const Dep &x, const Dep &y) {
    if (x.abs != y.abs) return x.abs < y.abs;
    if (x.line != y.line) return x.line < y.line;
    if (x.from != y.from) {
      int c = strcmp(db.termini[x.from], db.termini[y.from]);
      return c ? c < 0 : x.from < y.from;
    }
    return x.to < y.to;
  });
  int m = 0;
  for (int i = 0; i < n; i++)
    if (!m || a[i].abs != a[m - 1].abs || a[i].line != a[m - 1].line || a[i].from != a[m - 1].from) a[m++] = a[i];
  return m;
}

void departures(const Db &db, int64_t utc, const uint16_t *lines, int nLines, uint8_t dir, int windowMin, Dep *out, int cap, Window *w) {
  Local l = bucharest(utc);
  int t = l.hour * 60 + l.minute;
  *w = {};
  w->asOf = t;
  w->dayType = dayTypeOf(l.weekday);
  w->n = collect(db, lines, nLines, l.weekday, t, t + windowMin, dir, out, cap, 0, &w->truncated);
  w->n = sortUnique(db, out, w->n);
  if (w->n || cap < 1) return;
  // Nothing in the window: the next one, within 3 days. One slot of `out` is borrowed to find it.
  bool trunc = false;
  Dep best = {};
  bool have = false;
  // Search day by day so the buffer stays small: the earliest of each day-sized slice wins.
  for (int from = t + windowMin + 1; from <= t + 3 * 1440 && !have; from += 1440) {
    int to = from + 1439 < t + 3 * 1440 ? from + 1439 : t + 3 * 1440;
    int n = collect(db, lines, nLines, l.weekday, from, to, dir, out, cap, 0, &trunc);
    n = sortUnique(db, out, n);
    if (n) best = out[0], have = true;
  }
  w->hasNext = have;
  w->next = best;
}

int linesOfArea(const Db &db, int area, uint16_t *out, int cap) {
  int n = 0;
  for (int i = 0; i < db.nLines && n < cap; i++)
    if (!db.lines[i].metro && (db.lines[i].areas >> area & 1)) out[n++] = (uint16_t)i;
  return n;
}

bool termini(const Db &db, int line, int dir, int dayTypeFirst, int *from, int *to) {
  if (line < 0 || line >= db.nLines) return false;
  const Line &l = db.lines[line];
  for (int k = 0; k < 3; k++) {
    const Day &d = l.day[(dayTypeFirst + k) % 3];
    if (!d.present) continue;
    int idx = dir ^ (l.swap ? 1 : 0);
    *from = idx ? d.to : d.from;
    *to = idx ? d.from : d.to;
    return true;
  }
  return false;
}

static void lineDayTimes(const Db &db, int line, int dir, int dayType, const uint16_t **times, int *count) {
  *times = nullptr;
  *count = 0;
  if (line < 0 || line >= db.nLines || dayType < 0 || dayType > 2) return;
  const Line &l = db.lines[line];
  const Day &day = l.day[dayType];
  if (!day.present) return;
  int idx = (dir & 1) ^ (l.swap ? 1 : 0);
  *times = db.times + (idx ? day.bOff : day.aOff);
  *count = idx ? day.bN : day.aN;
}

int activeHours(const Db &db, int line, int dir, int dayType, uint8_t *hours, int cap) {
  const uint16_t *t = nullptr;
  int count = 0;
  lineDayTimes(db, line, dir, dayType, &t, &count);
  uint32_t mask = 0;
  for (int i = 0; i < count; i++) {
    if (t[i] == NO_TIME) continue;
    int h = t[i] / 60;
    if (h >= 0 && h < 30) mask |= 1u << h;
  }
  int n = 0;
  for (int h = 0; h < 30 && n < cap; h++)
    if (mask & (1u << h)) hours[n++] = (uint8_t)h;
  return n;
}

int hourDepartures(const Db &db, int line, int dir, int dayType, int hour, uint8_t *mins, int cap) {
  const uint16_t *t = nullptr;
  int count = 0;
  lineDayTimes(db, line, dir, dayType, &t, &count);
  uint64_t mask = 0;
  for (int i = 0; i < count; i++) {
    if (t[i] == NO_TIME) continue;
    if ((int)(t[i] / 60) == hour) mask |= 1ull << (t[i] % 60);
  }
  int n = 0;
  for (int m = 0; m < 60 && n < cap; m++)
    if (mask & (1ull << m)) mins[n++] = (uint8_t)m;
  return n;
}

int upcomingForLine(const Db &db, int64_t utc, int line, int dir, int32_t *outAbs, int cap, int *outNowMin, int *outDayType) {
  Local l = bucharest(utc);
  int now = l.hour * 60 + l.minute;
  if (outNowMin) *outNowMin = now;
  if (outDayType) *outDayType = dayTypeOf(l.weekday);
  if (line < 0 || line >= db.nLines || cap <= 0) return 0;
  uint16_t one[1] = {(uint16_t)line};
  Dep buf[64];
  bool trunc = false;
  int n = collect(db, one, 1, l.weekday, now, now + 3 * 1440, (uint8_t)(dir & 1), buf, 64, 0, &trunc);
  if (n <= 0) return 0;
  std::sort(buf, buf + n, [](const Dep &a, const Dep &b) { return a.abs < b.abs; });
  int m = 0;
  for (int i = 0; i < n && m < cap; i++)
    if (m == 0 || buf[i].abs != outAbs[m - 1]) outAbs[m++] = buf[i].abs;
  return m;
}

static const char *skipWs(const char *p) {
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  return p;
}

static const char *skipVal(const char *p) {
  p = skipWs(p);
  if (*p == '"') {
    p++;
    while (*p && *p != '"') {
      if (*p == '\\' && p[1]) p += 2;
      else p++;
    }
    if (*p == '"') p++;
    return p;
  }
  while (*p && *p != ',' && *p != ']' && *p != '}') p++;
  return p;
}

static const char *readStr(const char *p, char *out, int cap) {
  p = skipWs(p);
  if (out && cap > 0) out[0] = 0;
  if (*p != '"') return skipVal(p);
  p++;
  int n = 0;
  while (*p && *p != '"') {
    if (*p == '\\' && p[1]) p++;
    if (out && n < cap - 1) out[n++] = *p;
    p++;
  }
  if (out && cap > 0) out[n] = 0;
  if (*p == '"') p++;
  return p;
}

static const char *readInt(const char *p, int *out, bool *ok) {
  p = skipWs(p);
  *ok = false;
  int sign = 1;
  if (*p == '-') sign = -1, p++;
  if (*p < '0' || *p > '9') return skipVal(p);
  int v = 0;
  while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
  *out = sign * v;
  *ok = true;
  return skipVal(p);
}

int parseLiveVehicles(const char *json, uint16_t routeId, int wantDir, LiveBus *out, int cap,
                      int *outTotal, int *outDir0, int *outDir1) {
  if (outTotal) *outTotal = 0;
  if (outDir0) *outDir0 = 0;
  if (outDir1) *outDir1 = 0;
  if (!json || routeId == 0) return 0;
  const char *p = strstr(json, "\"v\"");
  if (!p) return 0;
  p = strchr(p, '[');
  if (!p) return 0;
  p++;
  int total = 0, d0 = 0, d1 = 0, n = 0;
  while (*p) {
    p = skipWs(p);
    if (*p == ']' || !*p) break;
    if (*p == ',') { p++; continue; }
    if (*p != '[') break;
    p++;
    // Fields: 0:id, 1:label, 2:lat, 3:lon, 4:ts, 5:speed, 6:route_id, 7:trip_id
    char label[12] = "", trip[24] = "";
    int speed = 0, rid = 0;
    bool spOk = false, ridOk = false;
    for (int f = 0; f < 8 && *p && *p != ']'; f++) {
      if (f == 1) p = readStr(p, label, sizeof label);
      else if (f == 5) p = readInt(p, &speed, &spOk);
      else if (f == 6) p = readInt(p, &rid, &ridOk);
      else if (f == 7) p = readStr(p, trip, sizeof trip);
      else p = skipVal(p);
      p = skipWs(p);
      if (*p == ',') p++;
    }
    while (*p && *p != ']') p = skipVal(p), p = skipWs(p), p += (*p == ',' ? 1 : 0);
    if (*p == ']') p++;

    if (ridOk && rid == (int)routeId) {
      int8_t dir = -1;
      const char *us = nullptr;
      for (const char *q = trip; *q; q++)
        if (*q == '_') us = q;
      if (us && us[1] == '0' && !us[2]) dir = 0, d0++;
      else if (us && us[1] == '1' && !us[2]) dir = 1, d1++;
      total++;
      if (out && n < cap && (wantDir < 0 || dir == wantDir || dir < 0)) {
        LiveBus b{};
        int i = 0;
        for (; label[i] && i < (int)sizeof(b.label) - 1; i++) b.label[i] = label[i];
        b.label[i] = 0;
        b.speed = (int16_t)(spOk ? speed : 0);
        b.dir = dir;
        out[n++] = b;
      }
    }
  }
  if (outTotal) *outTotal = total;
  if (outDir0) *outDir0 = d0;
  if (outDir1) *outDir1 = d1;
  return n;
}

static const char *findKeyVal(const char *from, const char *end, const char *key) {
  char pat[40];
  int kl = (int)strlen(key);
  if (kl + 3 >= (int)sizeof pat) return nullptr;
  pat[0] = '"';
  memcpy(pat + 1, key, kl);
  pat[kl + 1] = '"';
  pat[kl + 2] = 0;
  const char *p = from;
  while (p && (!end || p < end)) {
    const char *hit = strstr(p, pat);
    if (!hit || (end && hit >= end)) return nullptr;
    const char *q = skipWs(hit + kl + 2);
    if (*q == ':') return skipWs(q + 1);
    p = hit + kl + 2;
  }
  return nullptr;
}

bool parseMcpLineInfo(const char *json, McpLineInfo *out) {
  if (!json || !out) return false;
  memset(out, 0, sizeof *out);
  out->vehiclesNow = -1;
  const char *sc = strstr(json, "\"structuredContent\"");
  const char *root = sc ? sc : json;
  const char *vn = findKeyVal(root, nullptr, "vehicles_now");
  if (vn) {
    bool ok = false;
    int v = 0;
    readInt(vn, &v, &ok);
    if (ok) out->vehiclesNow = v;
  }
  const char *deps = findKeyVal(root, nullptr, "departures");
  if (deps && *deps == '[') {
    const char *p = deps + 1;
    for (int d = 0; d < 2 && *p; d++) {
      const char *nx = findKeyVal(p, nullptr, "next");
      if (!nx || *nx != '[') break;
      const char *q = nx + 1;
      int cnt = 0;
      while (*q && *q != ']' && cnt < 5) {
        q = skipWs(q);
        if (*q == '"') {
          q = readStr(q, out->next[d][cnt], sizeof out->next[d][cnt]);
          if (out->next[d][cnt][0]) cnt++;
        } else if (*q == ',') {
          q++;
        } else {
          break;
        }
      }
      out->nextCount[d] = cnt;
      p = q;
    }
  }
  return out->vehiclesNow >= 0 || out->nextCount[0] > 0 || out->nextCount[1] > 0;
}

int parseMcpLiveArrivals(const char *json, McpArrival *out, int cap, char *stopOut, int stopCap, int *ageS) {
  if (stopOut && stopCap > 0) stopOut[0] = 0;
  if (ageS) *ageS = -1;
  if (!json || !out || cap <= 0) return 0;
  const char *sc = strstr(json, "\"structuredContent\"");
  const char *root = sc ? sc : json;
  const char *sp = findKeyVal(root, nullptr, "stop");
  if (sp && *sp == '"' && stopOut) readStr(sp, stopOut, stopCap);
  const char *ap = findKeyVal(root, nullptr, "data_age_s");
  if (ap && ageS) {
    bool ok = false;
    int v = 0;
    readInt(ap, &v, &ok);
    if (ok) *ageS = v;
  }
  const char *arr = findKeyVal(root, nullptr, "arrivals");
  if (!arr || *arr != '[') return 0;
  const char *p = arr + 1;
  int n = 0;
  while (*p && n < cap) {
    p = skipWs(p);
    if (*p == ']' || !*p) break;
    if (*p == ',') { p++; continue; }
    if (*p != '{') break;
    const char *objEnd = p + 1;
    int depth = 1;
    bool inStr = false;
    while (*objEnd && depth > 0) {
      if (*objEnd == '"' && objEnd[-1] != '\\') inStr = !inStr;
      else if (!inStr) {
        if (*objEnd == '{') depth++;
        else if (*objEnd == '}') depth--;
      }
      objEnd++;
    }
    McpArrival a{};
    a.minutes = -1;
    a.stopsAway = -1;
    const char *v;
    if ((v = findKeyVal(p, objEnd, "line")) && *v == '"') readStr(v, a.line, sizeof a.line);
    if ((v = findKeyVal(p, objEnd, "towards")) && *v == '"') readStr(v, a.towards, sizeof a.towards);
    if ((v = findKeyVal(p, objEnd, "vehicle")) && *v == '"') readStr(v, a.vehicle, sizeof a.vehicle);
    bool ok = false;
    if ((v = findKeyVal(p, objEnd, "minutes"))) readInt(v, &a.minutes, &ok);
    if ((v = findKeyVal(p, objEnd, "stops_away"))) readInt(v, &a.stopsAway, &ok);
    if (a.line[0] && a.minutes >= 0) out[n++] = a;
    p = objEnd;
  }
  return n;
}

// The next letter of a UTF-8 string folded to a lower case ASCII letter where it has a Romanian base letter.
static int foldNext(const char *&s) {
  unsigned char c = (unsigned char)*s++;
  if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
  unsigned char d = (unsigned char)*s;
  if (c == 0xC4 && d) {  // Ă ă, Ĺ..: U+0102 / U+0103
    s++;
    if (d == 0x82 || d == 0x83) return 'a';
    return 0x100 + d;
  }
  if (c == 0xC3 && d) {  // Â â Î î
    s++;
    if (d == 0x82 || d == 0xA2) return 'a';
    if (d == 0x8E || d == 0xAE) return 'i';
    return 0x200 + d;
  }
  if (c == 0xC8 && d) {  // Ș ș Ț ț (U+0218..021B)
    s++;
    if (d == 0x98 || d == 0x99) return 's';
    if (d == 0x9A || d == 0x9B) return 't';
    return 0x300 + d;
  }
  if (c == 0xC5 && d) {  // Ş ş Ţ ţ (cedilla, U+015E..0163)
    s++;
    if (d == 0x9E || d == 0x9F) return 's';
    if (d == 0xA2 || d == 0xA3) return 't';
    return 0x400 + d;
  }
  return 0x500 + c;
}

// Copies of glyphs.cpp's tables: Latin-1 0xC0..0xFF and Latin Extended-A 0x100..0x17F.
const char FOLD_LATIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
const char FOLD_EXT[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

static uint32_t nextCp(const char *&p) {
  unsigned char c = (unsigned char)*p++;
  if (c < 0x80) return c;
  int len = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  uint32_t cp = len == 1 ? c & 0x1F : len == 2 ? c & 0x0F : c & 0x07;
  if (!len) return 0xFFFD;  // a stray continuation byte
  for (int k = 0; k < len; k++) {
    if (((unsigned char)*p & 0xC0) != 0x80) return 0xFFFD;  // cut short
    cp = cp << 6 | ((unsigned char)*p++ & 0x3F);
  }
  return cp;
}

int foldKey(const char *s, char *out, int cap) {
  int n = 0;
  auto put = [&](const char *t) {
    for (; *t && n < cap - 1; t++) out[n++] = (*t >= 'A' && *t <= 'Z') ? *t + 32 : *t;
  };
  while (*s) {
    uint32_t cp = nextCp(s);
    char one[2] = {0, 0};
    if (cp >= 0x20 && cp < 0x7F) one[0] = (char)cp, put(one);
    else if (cp == '\t' || cp == '\n' || cp == '\r' || cp == 0xA0) put(" ");
    else if (cp == 0xDF) put("ss");
    else if (cp == 0xC6 || cp == 0xE6) put("ae");
    else if (cp == 0x152 || cp == 0x153) put("oe");
    else if (cp >= 0xC0 && cp <= 0xFF) one[0] = FOLD_LATIN[cp - 0xC0], put(one);
    else if (cp >= 0x100 && cp <= 0x17F) one[0] = FOLD_EXT[cp - 0x100], put(one);
    else if (cp == 0x218 || cp == 0x219) put("s");
    else if (cp == 0x21A || cp == 0x21B) put("t");
  }
  out[n] = 0;
  return n;
}

bool textMatches(const char *foldedQuery, const char *text) {
  if (!*foldedQuery) return true;
  char buf[160];
  foldKey(text, buf, sizeof buf);
  return strstr(buf, foldedQuery) != nullptr;
}

int firstFitting(const int *widths, int n, int room) {
  for (int i = 0; i < n; i++)
    if (widths[i] <= room) return i;
  return n > 0 ? n - 1 : 0;
}

int paginate(const int *heights, int n, int avail, int *starts) {
  int pages = 1, used = 0;
  starts[0] = 0;
  for (int i = 0; i < n; i++) {
    if (used > 0 && used + heights[i] > avail) starts[pages++] = i, used = 0;
    used += heights[i];
  }
  return pages;
}

int nameCmp(const char *a, const char *b) {
  while (*a || *b) {
    int x = *a ? foldNext(a) : 0, y = *b ? foldNext(b) : 0;
    if (x != y) return x < y ? -1 : 1;
  }
  return 0;
}

}  // namespace clujbus
