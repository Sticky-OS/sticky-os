// Home Assistant's websocket API as the app speaks it, and its dashboards as view text: see ha.h.
// The rendering is render.py's (integrations/home-assistant), line for line where it can be.
#include "ha.h"

#include <stddef.h>

// The app has no C library but sdk/minilibc.c: these are the ones used here.
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
char *strstr(const char *h, const char *n);

// ---------------------------------------------------------------- strings

typedef struct {
  char *p;
  int n, cap;  // written, room (with the NUL)
} sb;
static void sb_init(sb *b, char *p, int cap) { b->p = p, b->n = 0, b->cap = cap, p[0] = 0; }
static void sb_add(sb *b, const char *s) {
  while (*s && b->n < b->cap - 1) b->p[b->n++] = *s++;
  b->p[b->n] = 0;
}
static void sb_ch(sb *b, char c) {
  if (b->n < b->cap - 1) b->p[b->n++] = c, b->p[b->n] = 0;
}
static void sb_int(sb *b, long v) {
  char t[24];
  int k = 0, neg = v < 0;
  unsigned long u = neg ? (unsigned long)(-(v + 1)) + 1 : (unsigned long)v;
  do t[k++] = (char)('0' + u % 10), u /= 10;
  while (u);
  if (neg) sb_ch(b, '-');
  while (k) sb_ch(b, t[--k]);
}
// s as a JSON string, quotes and all.
static void sb_json(sb *b, const char *s) {
  sb_ch(b, '"');
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') sb_ch(b, '\\'), sb_ch(b, (char)c);
    else if (c < 0x20) sb_ch(b, ' ');
    else sb_ch(b, (char)c);
  }
  sb_ch(b, '"');
}

static void copy(char *d, const char *s, int cap) {
  int k = 0;
  for (; s[k] && k < cap - 1; k++) d[k] = s[k];
  d[k] = 0;
}
// Cuts d (k bytes) back to a whole UTF-8 character.
static int whole(const char *d, int k) {
  int j = k;
  while (j > 0 && ((unsigned char)d[j - 1] & 0xC0) == 0x80) j--;
  if (j == 0) return 0;
  unsigned char c = (unsigned char)d[j - 1];
  int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
  return k - (j - 1) >= need ? k : j - 1;
}

// render.py's clean(): one line, no '|', no runs of spaces, at most cap bytes, cut with "…".
static void clean(const char *s, char *d, int cap) {
  char t[256];
  int k = 0, space = 1;  // 1: drop spaces at the start
  for (; *s && k < (int)sizeof t - 1; s++) {
    char c = *s;
    if (c == '\r' || c == '\n' || c == '\t' || c == '|') c = ' ';
    if (c == ' ') {
      if (!space) t[k++] = ' ';
      space = 1;
    } else t[k++] = c, space = 0;
  }
  if (*s) k = whole(t, k);
  while (k > 0 && t[k - 1] == ' ') k--;
  t[k] = 0;
  if (k <= cap) return copy(d, t, cap + 1);
  if (cap <= 3) return (void)(d[0] = 0);
  int c = whole(t, cap - 3);
  while (c > 0 && t[c - 1] == ' ') c--;
  memcpy(d, t, (size_t)c);
  d[c] = (char)0xE2, d[c + 1] = (char)0x80, d[c + 2] = (char)0xA6, d[c + 3] = 0;  // …
}

static int lower_ascii(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int upper_ascii(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int ieq(const char *a, const char *b) {
  while (*a && lower_ascii((unsigned char)*a) == lower_ascii((unsigned char)*b)) a++, b++;
  return !*a && !*b;
}
static int in(const char *s, const char *const *set) {
  for (; *set; set++)
    if (!strcmp(s, *set)) return 1;
  return 0;
}

// ---------------------------------------------------------------- numbers

// s, all of it (spaces around allowed), as a number, as Python's float() would take it (but nan, inf).
static int number(const char *s, double *out) {
  while (*s == ' ') s++;
  int neg = 0, digits = 0;
  if (*s == '+' || *s == '-') neg = *s++ == '-';
  double v = 0;
  for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0'), digits++;
  if (*s == '.') {
    double f = 0.1;
    for (s++; *s >= '0' && *s <= '9'; s++) v += (*s - '0') * f, f /= 10, digits++;
  }
  if (!digits) return 0;
  if (*s == 'e' || *s == 'E') {
    s++;
    int eneg = 0, e = 0, ed = 0;
    if (*s == '+' || *s == '-') eneg = *s++ == '-';
    for (; *s >= '0' && *s <= '9'; s++) e = e < 400 ? e * 10 + (*s - '0') : e, ed++;
    if (!ed) return 0;
    while (e--) v = eneg ? v / 10 : v * 10;
  }
  while (*s == ' ') s++;
  if (*s) return 0;
  *out = neg ? -v : v;
  return 1;
}
// k digits at s as a number, or -1.
static int digits(const char *s, int k) {
  int v = 0;
  for (; k; k--, s++) {
    if (*s < '0' || *s > '9') return -1;
    v = v * 10 + (*s - '0');
  }
  return v;
}
// s, all of it, as a moment ("2026-12-23T08:12:34.5+00:00", "...Z"): its UTC seconds, or 0. One without an
// offset is no moment (an input_datetime's), nor is one the board's 32-bit seconds can't hold.
static long moment(const char *s) {
  if (strlen(s) < 17 || s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != ' ') || s[13] != ':') return 0;
  int y = digits(s, 4), mo = digits(s + 5, 2), d = digits(s + 8, 2), hh = digits(s + 11, 2), mm = digits(s + 14, 2), ss = 0;
  if (y < 1970 || y > 2037 || mo < 1 || mo > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 || mm < 0 || mm > 59) return 0;
  s += 16;
  if (*s == ':') {
    ss = digits(s + 1, 2);
    if (ss < 0 || ss > 60) return 0;
    s += 3;
    if (*s == '.')
      for (s++; *s >= '0' && *s <= '9';) s++;
  }
  long off = 0;
  if (*s == 'Z') s++;
  else if (*s == '+' || *s == '-') {
    int oh = digits(s + 1, 2), om = oh < 0 ? -1 : digits(s + (s[3] == ':' ? 4 : 3), 2);
    if (oh > 23 || om < 0 || om > 59) return 0;
    off = (oh * 60L + om) * (*s == '-' ? -60 : 60);
    s += s[3] == ':' ? 6 : 5;
  } else return 0;
  if (*s) return 0;
  int m = mo > 2 ? mo - 3 : mo + 9, yy = mo > 2 ? y : y - 1;  // years from March: the leap day comes last
  long days = yy * 365L + yy / 4 - yy / 100 + yy / 400 + (153 * m + 2) / 5 + d - 1 - 719468L;
  long t = days * 86400L + hh * 3600L + mm * 60L + ss - off;
  return t > 0 ? t : 0;
}
static long round_half(double v) { return v < 0 ? -(long)(-v + 0.5) : (long)(v + 0.5); }
static void fixed(double f, int dec, char *o, int cap) {
  sb b;
  sb_init(&b, o, cap);
  int neg = f < 0;
  if (neg) f = -f;
  long v = (long)(f * (dec ? 10 : 1) + 0.5);
  if (neg && v) sb_ch(&b, '-');
  sb_int(&b, dec ? v / 10 : v);
  if (dec) sb_ch(&b, '.'), sb_int(&b, v % 10);
}
// render.py's pretty_number(): 21.53333 -> 21.5; whole numbers, one decimal and words as they are.
static void pretty(const char *s, char *o, int cap) {
  double f;
  const char *dot = 0;
  for (const char *p = s; *p; p++)
    if (*p == '.') dot = p;
  if (!number(s, &f) || !dot || strlen(dot + 1) <= 1 || f > 1e15 || f < -1e15) return copy(o, s, cap);
  fixed(f, (f < 0 ? -f : f) < 1000 ? 1 : 0, o, cap);
}

// ---------------------------------------------------------------- JSON, read where it lies

typedef struct {
  const char *p, *e;  // the value's first character (0: none); the document's end
} jv;
static int jsp(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
static const char *skipws(const char *p, const char *e) {
  while (p < e && jsp(*p)) p++;
  return p;
}
static jv jnone(void) {
  jv v = {0, 0};
  return v;
}
static jv jat(const char *p, const char *e) {
  jv v = {skipws(p, e), e};
  if (v.p >= e) v.p = 0;
  return v;
}
static char jt(jv v) { return v.p ? *v.p : 0; }
// Where the value at p ends; 0 if it's broken.
static const char *jend(const char *p, const char *e) {
  p = skipws(p, e);
  if (p >= e) return 0;
  if (*p == '"') {
    for (p++; p < e; p++) {
      if (*p == '\\') p++;
      else if (*p == '"') return p + 1;
    }
    return 0;
  }
  if (*p == '{' || *p == '[') {
    int depth = 0;
    for (; p < e; p++) {
      char c = *p;
      if (c == '"') {
        for (p++; p < e && *p != '"'; p++)
          if (*p == '\\') p++;
        if (p >= e) return 0;
      } else if (c == '{' || c == '[') depth++;
      else if ((c == '}' || c == ']') && --depth == 0) return p + 1;
    }
    return 0;
  }
  const char *s = p;
  while (p < e && !jsp(*p) && *p != ',' && *p != '}' && *p != ']' && *p != ':') p++;
  return p > s ? p : 0;
}
// The next member of object o (*it: 0 to start).
static int jmember(jv o, const char **it, jv *key, jv *val) {
  if (jt(o) != '{') return 0;
  const char *p = skipws(*it ? *it : o.p + 1, o.e);
  if (p < o.e && *p == ',') p = skipws(p + 1, o.e);
  if (p >= o.e || *p != '"') return 0;
  key->p = p, key->e = o.e;
  const char *q = jend(p, o.e);
  if (!q) return 0;
  q = skipws(q, o.e);
  if (q >= o.e || *q != ':') return 0;
  *val = jat(q + 1, o.e);
  const char *r = val->p ? jend(val->p, o.e) : 0;
  if (!r) return 0;
  *it = r;
  return 1;
}
// The next element of array a (*it: 0 to start).
static int jelem(jv a, const char **it, jv *val) {
  if (jt(a) != '[') return 0;
  const char *p = skipws(*it ? *it : a.p + 1, a.e);
  if (p < a.e && *p == ',') p = skipws(p + 1, a.e);
  if (p >= a.e || *p == ']') return 0;
  *val = jat(p, a.e);
  const char *r = val->p ? jend(val->p, a.e) : 0;
  if (!r) return 0;
  *it = r;
  return 1;
}
// A string that is s, as written (no escapes undone: keys and ids have none).
static int jis(jv v, const char *s) {
  if (jt(v) != '"') return 0;
  const char *p = v.p + 1;
  while (*s && p < v.e && *p == *s) p++, s++;
  return !*s && p < v.e && *p == '"';
}
static jv jget(jv o, const char *k) {
  const char *it = 0;
  jv key, val;
  while (jmember(o, &it, &key, &val))
    if (jis(key, k)) return val;
  return jnone();
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static long hex4(const char *p, const char *e) {
  if (e - p < 4) return -1;
  long v = 0;
  for (int i = 0; i < 4; i++) {
    int h = hexv(p[i]);
    if (h < 0) return -1;
    v = v * 16 + h;
  }
  return v;
}
// String v, escapes undone, into d (cut on a whole character). 0: not a string.
static int jstr(jv v, char *d, int cap) {
  d[0] = 0;
  if (jt(v) != '"' || cap < 1) return 0;
  int k = 0, cut = 0;
  for (const char *p = v.p + 1; p < v.e && *p != '"'; p++) {
    char u8[4];
    int n = 1;
    u8[0] = *p;
    if (*p == '\\' && p + 1 < v.e) {
      char c = *++p;
      u8[0] = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' || c == 'f' ? ' ' : c;
      if (c == 'u') {
        long u = hex4(p + 1, v.e);
        if (u < 0) u = '?';
        else p += 4;
        if (u >= 0xD800 && u < 0xDC00 && v.e - p > 6 && p[1] == '\\' && p[2] == 'u') {
          long lo = hex4(p + 3, v.e);
          if (lo >= 0xDC00 && lo < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00), p += 6;
        }
        if (u < 0x80) u8[0] = (char)u;
        else if (u < 0x800) u8[0] = (char)(0xC0 | u >> 6), u8[1] = (char)(0x80 | (u & 63)), n = 2;
        else if (u < 0x10000) u8[0] = (char)(0xE0 | u >> 12), u8[1] = (char)(0x80 | (u >> 6 & 63)), u8[2] = (char)(0x80 | (u & 63)), n = 3;
        else u8[0] = (char)(0xF0 | u >> 18), u8[1] = (char)(0x80 | (u >> 12 & 63)), u8[2] = (char)(0x80 | (u >> 6 & 63)), u8[3] = (char)(0x80 | (u & 63)), n = 4;
      }
    }
    if (k + n > cap - 1) {
      cut = 1;
      break;
    }
    for (int i = 0; i < n; i++) d[k++] = u8[i];
  }
  if (cut) k = whole(d, k);
  d[k] = 0;
  return 1;
}
// A scalar's text: a string's (unescaped), a number's or true / false as written; 0 for null, objects.
static int jtext(jv v, char *d, int cap) {
  d[0] = 0;
  char c = jt(v);
  if (c == '"') return jstr(v, d, cap);
  if (!c || c == '{' || c == '[' || c == 'n') return 0;
  const char *e = jend(v.p, v.e);
  int k = 0;
  for (const char *p = v.p; e && p < e && k < cap - 1; p++) d[k++] = *p;
  d[k] = 0;
  return 1;
}
// A number, or a string holding one (Python's float() of it).
static int jnum(jv v, double *out) {
  char t[40];
  return jtext(v, t, sizeof t) && (jt(v) != 't' && jt(v) != 'f') && number(t, out);
}

// ---------------------------------------------------------------- the entities

static ha_ent *ent_find(const ha *h, const char *id) {
  for (int i = 0; i < h->nent; i++)
    if (!strcmp(h->ent[i].id, id)) return &h->ent[i];
  return 0;
}
static const ha_ent *known(const ha *h, const char *id) {
  const ha_ent *e = id && *id ? ent_find(h, id) : 0;
  return e && e->has ? e : 0;
}
static void domain_of(const char *id, char *d, int cap) {
  int k = 0;
  while (id[k] && id[k] != '.' && k < cap - 1) d[k] = id[k], k++;
  d[k] = 0;
}
// The attribute besides the state that describes it best, by domain (describe()).
static const char *attr_key(const char *id, const char **unit_key) {
  char d[24];
  domain_of(id, d, sizeof d);
  *unit_key = 0;
  if (!strcmp(d, "climate")) return *unit_key = "temperature_unit", "current_temperature";
  if (!strcmp(d, "weather")) return *unit_key = "temperature_unit", "temperature";
  if (!strcmp(d, "light")) return "brightness";
  if (!strcmp(d, "cover")) return "current_position";
  return 0;
}
static int set(char *f, int cap, jv v) {  // a field from v (null: empty); 1 when it changed
  char t[64];
  if (!jtext(v, t, cap < (int)sizeof t ? cap : (int)sizeof t)) t[0] = 0;
  if (!strcmp(f, t)) return 0;
  copy(f, t, cap);
  return 1;
}
#define SET(f, v) set((f), (int)sizeof(f), (v))
// Attributes come whole (a) or as what changed (c "+"); null or gone clears one.
static int attrs(ha_ent *e, jv a) {
  const char *uk, *ak = attr_key(e->id, &uk);
  int ch = 0;
  const char *it = 0;
  jv k, v;
  while (jmember(a, &it, &k, &v)) {
    if (jis(k, "friendly_name")) ch |= SET(e->name, v);
    else if (jis(k, "unit_of_measurement")) ch |= SET(e->unit, v);
    else if (jis(k, "device_class")) ch |= SET(e->dc, v);
    else if (ak && jis(k, ak)) ch |= SET(e->attr, v);
    else if (uk && jis(k, uk)) ch |= SET(e->attr_unit, v);
  }
  return ch;
}
static int forget(ha_ent *e, jv keys) {  // c "-": attributes gone
  const char *uk, *ak = attr_key(e->id, &uk), *it = 0;
  jv k;
  int ch = 0;
  while (jelem(keys, &it, &k)) {
    char *f = jis(k, "friendly_name") ? e->name : jis(k, "unit_of_measurement") ? e->unit : jis(k, "device_class") ? e->dc
              : ak && jis(k, ak) ? e->attr : uk && jis(k, uk) ? e->attr_unit : 0;
    if (f && f[0]) f[0] = 0, ch = 1;
  }
  return ch;
}
static int ent_key(jv k, char *id) { return jstr(k, id, 64) && id[0]; }
// subscribe_entities' event: a (added: whole), c (changed: "+" what's new, "-" what's gone), r (removed).
static int apply_states(ha *h, jv ev) {
  int ch = 0;
  const char *it = 0;
  jv k, v;
  char id[64];
  jv a = jget(ev, "a"), c = jget(ev, "c"), r = jget(ev, "r");
  while (jmember(a, &it, &k, &v)) {
    ha_ent *e = ent_key(k, id) ? ent_find(h, id) : 0;
    if (!e) continue;
    if (!e->has) e->name[0] = e->unit[0] = e->dc[0] = e->attr[0] = e->attr_unit[0] = 0, ch = 1;
    e->has = 1;
    ch |= SET(e->state, jget(v, "s"));
    ch |= attrs(e, jget(v, "a"));
  }
  it = 0;
  while (jmember(c, &it, &k, &v)) {
    ha_ent *e = ent_key(k, id) ? ent_find(h, id) : 0;
    if (!e || !e->has) continue;
    jv plus = jget(v, "+"), minus = jget(v, "-");
    jv s = jget(plus, "s");
    if (s.p) ch |= SET(e->state, s);
    ch |= attrs(e, jget(plus, "a"));
    ch |= forget(e, jget(minus, "a"));
  }
  it = 0;
  while (jelem(r, &it, &v)) {
    ha_ent *e = ent_key(v, id) ? ent_find(h, id) : 0;
    if (e && e->has) e->has = 0, ch = 1;
  }
  return ch;
}

// The words Home Assistant has for a state, in the board's language.
static int word(const ha *h, const char *domain, const char *dc, const char *state, char *out, int cap) {
  out[0] = 0;
  if (!h->trans) return 0;
  jv res = jat(h->trans, h->trans + strlen(h->trans));
  char key[160];
  for (int pass = 0; pass < 2; pass++) {
    if (pass == 0 && !dc[0]) continue;
    sb b;
    sb_init(&b, key, sizeof key);
    sb_add(&b, "component."), sb_add(&b, domain), sb_add(&b, ".entity_component."), sb_add(&b, pass ? "_" : dc);
    sb_add(&b, ".state."), sb_add(&b, state);
    if (jstr(jget(res, key), out, cap) && out[0]) return 1;
  }
  return 0;
}

// ---------------------------------------------------------------- describe (render.py)

static const char *const ON_STATES[] = {"on", "open", "opening", "unlocked", "playing", "home", "heat", "cool", "heat_cool", "auto", "dry",
                                        "fan_only", "cleaning", "detected", "triggered", "active", "problem", 0};
static const char *const OFF_STATES[] = {"off", "closed", "locked", "idle", "not_home", "standby", "paused", 0};
static const char *const UNKNOWN[] = {"unavailable", "unknown", "none", "", 0};
static const char *const ALERT_ON[] = {"problem", "smoke", "gas", "moisture", "safety", "tamper", "carbon_monoxide", "battery", "heat", "cold",
                                       "door", "window", "opening", "garage_door", "lock", "vibration", "sound", 0};
static const char *const ALERT_OFF[] = {"connectivity", "plug", "power", "battery_charging", 0};
static const char *const BINARY[][3] = {  // device_class, on, off: when Home Assistant has no words
    {"door", "Open", "Closed"}, {"window", "Open", "Closed"}, {"opening", "Open", "Closed"}, {"garage_door", "Open", "Closed"},
    {"lock", "Unlocked", "Locked"}, {"motion", "Detected", "Clear"}, {"occupancy", "Detected", "Clear"}, {"presence", "Home", "Away"},
    {"moisture", "Wet", "Dry"}, {"smoke", "Smoke", "Clear"}, {"gas", "Gas", "Clear"}, {"problem", "Problem", "OK"},
    {"battery", "Low", "Normal"}, {"connectivity", "Connected", "Disconnected"}, {"plug", "Plugged in", "Unplugged"},
    {"light", "Light", "No light"}, {"running", "Running", "Not running"}, {0, 0, 0}};
#define LOW_BATTERY 20

static void capitalised(const char *s, char *o, int cap) {  // Python's str.capitalize() of "_" as " "
  int k = 0;
  for (; s[k] && k < cap - 1; k++) {
    int c = s[k] == '_' ? ' ' : (unsigned char)s[k];
    o[k] = (char)(k ? lower_ascii(c) : upper_ascii(c));
  }
  o[k] = 0;
}
static void first_up(char *s) { s[0] = (char)upper_ascii((unsigned char)s[0]); }

static const char *describe(const ha *h, const ha_ent *e, char *words, int wcap, char *unit, int ucap) {
  char d[24], w[48];
  domain_of(e->id, d, sizeof d);
  const char *s = e->state, *dc = e->dc;
  unit[0] = 0;
  if (in(s, UNKNOWN) || ieq(s, "nan") || ieq(s, "inf") || ieq(s, "-inf")) return copy(words, "\xe2\x80\x94", wcap), "text";
  int has_word = word(h, d, dc, s, w, sizeof w);
  if (!strcmp(d, "binary_sensor")) {
    const char *on = "On", *off = "Off";
    for (int i = 0; BINARY[i][0]; i++)
      if (!strcmp(dc, BINARY[i][0])) on = BINARY[i][1], off = BINARY[i][2];
    int is_on = !strcmp(s, "on");
    copy(words, has_word ? w : is_on ? on : off, wcap);
    if (is_on) return in(dc, ALERT_ON) ? "alert" : "on";
    return in(dc, ALERT_OFF) ? "alert" : "off";
  }
  if (!strcmp(d, "lock")) {
    if (has_word) copy(words, w, wcap);
    else capitalised(s, words, wcap);
    static const char *const OPEN[] = {"unlocked", "open", "jammed", "opening", "unlocking", 0};
    return in(s, OPEN) ? "alert" : "off";
  }
  if (!strcmp(d, "alarm_control_panel") && !strcmp(s, "triggered")) return copy(words, has_word ? w : "Triggered", wcap), "alert";
  if (!strcmp(d, "climate")) {
    if (e->attr[0]) {
      pretty(e->attr, words, wcap);
      copy(unit, e->unit[0] ? e->unit : e->attr_unit[0] ? e->attr_unit : "\xc2\xb0", ucap);
      return in(s, ON_STATES) && strcmp(s, "off") ? "on" : "num";
    }
    if (has_word) copy(words, w, wcap);
    else capitalised(s, words, wcap);
    return strcmp(s, "off") ? "on" : "off";
  }
  if (!strcmp(d, "weather")) {
    char cond[48];
    if (has_word) copy(cond, w, sizeof cond);
    else {
      const char *c = !strcmp(s, "partlycloudy") ? "partly cloudy" : s;
      int k = 0;
      for (; c[k] && k < (int)sizeof cond - 1; k++) cond[k] = c[k] == '-' || c[k] == '_' ? ' ' : c[k];
      cond[k] = 0;
      capitalised(cond, cond, sizeof cond);
    }
    sb b;
    sb_init(&b, words, wcap);
    if (e->attr[0]) {
      char t[24];
      pretty(e->attr, t, sizeof t);
      sb_add(&b, t);
      if (e->attr_unit[0]) sb_ch(&b, ' '), sb_add(&b, e->attr_unit);
      sb_add(&b, ", ");
    }
    sb_add(&b, cond);
    return "text";
  }
  double f;
  if (!strcmp(d, "light") && !strcmp(s, "on") && e->attr[0] && number(e->attr, &f)) {
    sb b;
    sb_init(&b, words, wcap);
    sb_int(&b, round_half(f * 100 / 255)), sb_ch(&b, '%');
    return "on";
  }
  if (!strcmp(d, "cover") && !strcmp(s, "open") && e->attr[0] && number(e->attr, &f)) {
    sb b;
    sb_init(&b, words, wcap);
    sb_add(&b, has_word ? w : "Open"), sb_ch(&b, ' '), sb_int(&b, round_half(f)), sb_ch(&b, '%');  // 40, not 40.0
    return "on";
  }
  if (number(s, &f)) {
    pretty(s, words, wcap);
    copy(unit, e->unit, ucap);
    return !strcmp(dc, "battery") && !strcmp(e->unit, "%") && f <= LOW_BATTERY ? "alert" : "num";
  }
  long at = moment(s);  // a timestamp sensor; a button, a scene, an event: when it last was
  if (at) {
    sb b;
    sb_init(&b, words, wcap);
    sb_int(&b, at);
    return "time";
  }
  if (has_word) copy(words, w, wcap);
  else {
    int k = 0;
    for (; s[k] && k < wcap - 1; k++) words[k] = s[k] == '_' ? ' ' : s[k];
    words[k] = 0;
  }
  first_up(words);
  if (!strcmp(d, "sensor")) copy(unit, e->unit, ucap);
  return in(s, ON_STATES) ? "on" : in(s, OFF_STATES) ? "off" : "text";
}

// ---------------------------------------------------------------- a view as text

typedef struct {
  char *b;
  int len, size, skipped, full;
} out_t;
static void add(out_t *o, const char *line) {
  if (o->full) return;
  int n = (int)strlen(line) + 1;
  if (o->size + n > HA_VIEW_BYTES - 16) return (void)(o->full = 1);  // room for the N line
  memcpy(o->b + o->len, line, (size_t)n - 1);
  o->b[o->len + n - 1] = '\n';
  o->len += n, o->size += n;
  o->b[o->len] = 0;
}
__attribute__((noinline)) static void add2(out_t *o, const char *tag, const char *text, int cap) {  // "H|<text>"
  char t[256], line[260];
  clean(text, t, cap);
  sb b;
  sb_init(&b, line, sizeof line);
  sb_add(&b, tag), sb_add(&b, t);
  add(o, line);
}
__attribute__((noinline)) static void heading(out_t *o, jv v) {  // a title, if v is a non-empty string
  char t[128];
  if (jstr(v, t, sizeof t) && t[0]) add2(o, "H|", t, 40);
}

__attribute__((noinline)) static void entity_line(const ha *h, out_t *o, const char *id, const char *name) {
  if (!id || !id[0]) return;
  const ha_ent *e = known(h, id);
  char n[48], line[200];
  sb b;
  sb_init(&b, line, sizeof line);
  if (!e) {
    clean(name && name[0] ? name : id, n, 40);
    sb_add(&b, "E|"), sb_add(&b, n), sb_add(&b, "|\xe2\x80\x94||text");
    return add(o, line);
  }
  char words[64], unit[24], w[40], u[16];
  const char *kind = describe(h, e, words, sizeof words, unit, sizeof unit);
  clean(name && name[0] ? name : e->name[0] ? e->name : id, n, 40);
  clean(words, w, 32), clean(unit, u, 12);
  sb_add(&b, "E|"), sb_add(&b, n), sb_ch(&b, '|'), sb_add(&b, w), sb_ch(&b, '|'), sb_add(&b, u), sb_ch(&b, '|'), sb_add(&b, kind);
  add(o, line);
}
static void str_of(jv v, char *d, int cap) {
  if (!jstr(v, d, cap)) d[0] = 0;
}

__attribute__((noinline)) static void gauge(const ha *h, out_t *o, jv card) {
  char id[64], name[64];
  str_of(jget(card, "entity"), id, sizeof id);
  str_of(jget(card, "name"), name, sizeof name);
  const ha_ent *e = known(h, id);
  if (!e) return (void)o->skipped++;
  double v, lo = 0, hi = 100;
  const char *st = e->state + (e->state[0] == '-' || e->state[0] == '+');
  if (ieq(st, "nan") || ieq(st, "inf") || ieq(st, "infinity")) return (void)o->skipped++;  // Python's round() of it fails
  if (!number(e->state, &v)) return entity_line(h, o, id, name);
  jv jmin = jget(card, "min"), jmax = jget(card, "max");
  if ((jmin.p && !jnum(jmin, &lo)) || (jmax.p && !jnum(jmax, &hi))) return (void)o->skipped++;  // min: null and the like
  long pct = hi <= lo ? 0 : round_half((v - lo) * 100 / (hi - lo));
  pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
  char n[48], val[40], vv[40], unit[24], u[16], line[200], cu[24];
  clean(name[0] ? name : e->name[0] ? e->name : id, n, 40);
  pretty(e->state, val, sizeof val), clean(val, vv, 32);
  str_of(jget(card, "unit"), cu, sizeof cu);
  copy(unit, cu[0] ? cu : e->unit, sizeof unit), clean(unit, u, 12);
  sb b;
  sb_init(&b, line, sizeof line);
  sb_add(&b, "G|"), sb_add(&b, n), sb_ch(&b, '|'), sb_add(&b, vv), sb_ch(&b, '|'), sb_add(&b, u), sb_ch(&b, '|'), sb_int(&b, pct);
  add(o, line);
}

__attribute__((noinline)) static void markdown(out_t *o, jv card) {
  static char content[2048];  // the app is one task: no one else is in here
  str_of(jget(card, "content"), content, sizeof content);
  if (strstr(content, "{{") || strstr(content, "{%")) return (void)o->skipped++;  // a template: rendered in the browser only
  heading(o, jget(card, "title"));
  int lines = 0;
  for (char *p = content; *p && lines < 6;) {
    char *eol = p;
    while (*eol && *eol != '\n') eol++;
    char t[256];
    int k = 0, table = *p == '|', rule = 1;
    for (char *q = p; q < eol; q++)
      if (*q != '|' && *q != '-' && *q != ':' && *q != '=' && *q != ' ' && *q != '\t' && *q != '\r') rule = 0;
    if (rule && eol > p) {  // a table's |---|---| line, or a --- rule: nothing to read
      p = *eol ? eol + 1 : eol;
      continue;
    }
    for (char *q = p; q < eol && k < (int)sizeof t - 4; q++) {
      if (*q == '#' || *q == '*' || *q == '_' || *q == '`' || *q == '>') continue;
      if (*q == '<') {  // <ha-icon ...>, <br>, <b>: markup, not text
        char *end = q;
        while (end < eol && *end != '>') end++;
        if (end < eol) {
          q = end;
          continue;
        }
      }
      if (table && *q == '|') {  // | a | b |  ->  a · b
        if (q == p || q + 1 >= eol || (q[1] == '\r' && q + 2 >= eol)) continue;
        while (k > 0 && t[k - 1] == ' ') k--;
        t[k++] = ' ', t[k++] = '\xc2', t[k++] = '\xb7', t[k++] = ' ';
        while (q + 1 < eol && q[1] == ' ') q++;
        continue;
      }
      if (*q == '[') {  // [text](url) as text
        char *close = q + 1;
        while (close < eol && *close != ']') close++;
        if (close + 1 < eol && close[1] == '(') {
          char *end = close + 2;
          while (end < eol && *end != ')') end++;
          if (end < eol) {
            for (char *c = q + 1; c < close && k < (int)sizeof t - 1; c++)
              if (*c != '#' && *c != '*' && *c != '_' && *c != '`' && *c != '>') t[k++] = *c;
            q = end;
            continue;
          }
        }
      }
      t[k++] = *q;
    }
    t[k] = 0;
    char *s = t;
    while (*s == ' ' || *s == '\r') s++;
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\r')) s[--n] = 0;
    if (*s) add2(o, "M|", s, 120);
    lines++;
    p = *eol ? eol + 1 : eol;
  }
}

__attribute__((noinline)) static int visible(const ha *h, jv conditions, int depth);
static int one_visible(const ha *h, jv c, int depth) {  // [c] visible
  if (jt(c) != '{') return 1;
  char kind[24], id[64], value[48];
  str_of(jget(c, "condition"), kind, sizeof kind);
  if (!kind[0] && jget(c, "entity").p) copy(kind, "state", sizeof kind);
  jv list = jget(c, "conditions");
  if (!strcmp(kind, "and")) return visible(h, list, depth + 1);
  if (!strcmp(kind, "or")) {
    const char *it = 0;
    jv x;
    int any = 0, some = 0;
    while (jelem(list, &it, &x)) some = 1, any |= one_visible(h, x, depth + 1);
    return !some || any;
  }
  if ((strcmp(kind, "state") && strcmp(kind, "numeric_state")) || !jstr(jget(c, "entity"), id, sizeof id)) return 1;
  const ha_ent *e = known(h, id);
  copy(value, e ? e->state : "unavailable", sizeof value);
  if (!strcmp(kind, "state")) {
    jv want = jget(c, "state"), nope = jget(c, "state_not");
    for (int pass = 0; pass < 2; pass++) {
      jv w = pass ? nope : want;
      if (!w.p || jt(w) == 'n') continue;
      int match = 0;
      char t[48];
      if (jt(w) == '[') {
        const char *it = 0;
        jv x;
        while (jelem(w, &it, &x))
          if (jtext(x, t, sizeof t) && !strcmp(t, value)) match = 1;
      } else match = jtext(w, t, sizeof t) && !strcmp(t, value);
      if (!pass && !match) return 0;
      if (pass && match) return 0;
    }
    return 1;
  }
  double v, bound;
  if (!number(value, &v)) return 0;
  jv above = jget(c, "above"), below = jget(c, "below");
  if (above.p && jt(above) != 'n' && jnum(above, &bound) && !(v > bound)) return 0;
  if (below.p && jt(below) != 'n' && jnum(below, &bound) && !(v < bound)) return 0;
  return 1;  // a bound that is an entity id: can't judge it here
}
static int visible(const ha *h, jv conditions, int depth) {
  if (jt(conditions) != '[' || depth > 8) return 1;
  const char *it = 0;
  jv c;
  while (jelem(conditions, &it, &c))
    if (!one_visible(h, c, depth)) return 0;
  return 1;
}

static const char *const STACKS[] = {"vertical-stack", "horizontal-stack", "grid", 0};
static const char *const SINGLE[] = {"tile", "button", "entity", "sensor", "light", "thermostat", "humidifier", "plant-status",
                                     "media-control", "alarm-panel", "weather-forecast", "picture-entity", 0};
static const char *const LISTS[] = {"entities", "glance", 0};
static const char *const DECOR_ROWS[] = {"divider", "weblink", "call-service", "perform-action", "cast", "text", 0};  // no state to show

// entity-filter's state_filter: plain states, or {value, operator} with ==, != and the number comparisons.
// 1 kept, 0 dropped, -1 a filter the board can't judge (regex, attributes, templates).
__attribute__((noinline)) static int filter_keeps(const ha *h, jv filters, const char *id) {
  const ha_ent *e = known(h, id);
  const char *st = e ? e->state : "unavailable";
  const char *it = 0;
  jv f;
  while (jelem(filters, &it, &f)) {
    char want[48], op[8] = "==";
    if (jt(f) == '{') {
      if (jget(f, "attribute").p) return -1;
      str_of(jget(f, "operator"), op, sizeof op);
      if (!jtext(jget(f, "value"), want, sizeof want)) return -1;
    } else if (!jtext(f, want, sizeof want)) return -1;
    double a, b;
    int num = number(st, &a) && number(want, &b);
    if (!strcmp(op, "==")) {
      if (!strcmp(st, want)) return 1;
    } else if (!strcmp(op, "!=")) {
      if (strcmp(st, want)) return 1;
    } else if (!strcmp(op, "<") || !strcmp(op, "<=") || !strcmp(op, ">") || !strcmp(op, ">=")) {
      if (num && (op[0] == '<' ? (op[1] ? a <= b : a < b) : (op[1] ? a >= b : a > b))) return 1;
    } else return -1;
  }
  return 0;
}

static void row_out(const ha *h, out_t *o, jv x, int depth);
static void rows_out(const ha *h, out_t *o, jv list, int depth) {
  const char *it = 0;
  jv x;
  while (jelem(list, &it, &x)) row_out(h, o, x, depth);
}
// One row of an entities card: an entity, or a section label, a row of buttons, a conditional row.
__attribute__((noinline)) static void row_out(const ha *h, out_t *o, jv x, int depth) {
  char id[64], name[64], rt[24];
  if (jt(x) != '{') {
    if (jstr(x, id, sizeof id)) entity_line(h, o, id, 0);
    return;
  }
  str_of(jget(x, "type"), rt, sizeof rt);
  if (in(rt, DECOR_ROWS)) return;
  if (!strcmp(rt, "section")) return heading(o, jget(x, "label"));
  if (!strcmp(rt, "buttons")) return depth < 2 ? rows_out(h, o, jget(x, "entities"), depth + 1) : (void)o->skipped++;
  if (!strcmp(rt, "conditional")) {
    if (depth < 2 && visible(h, jget(x, "conditions"), 0)) row_out(h, o, jget(x, "row"), depth + 1);
    return;
  }
  if (!strcmp(rt, "attribute") || jget(x, "attribute").p) return (void)o->skipped++;  // the board keeps no attributes to show
  if (rt[0] && strcmp(rt, "button")) return (void)o->skipped++;  // custom rows and the like
  str_of(jget(x, "entity"), id, sizeof id);
  str_of(jget(x, "name"), name, sizeof name);
  if (id[0]) entity_line(h, o, id, name);
}

__attribute__((noinline)) static void entity_filter(const ha *h, out_t *o, jv card) {
  char id[64];
  jv inner = jget(card, "card"), filters = jget(card, "state_filter");
  if (jt(filters) != '[' || jget(card, "conditions").p) return (void)o->skipped++;  // per-entity conditions: not here
  int start = o->len, size = o->size, shown = 0;
  heading(o, jget(inner, "title"));
  const char *it = 0;
  jv x;
  while (jelem(jget(card, "entities"), &it, &x)) {
    if (jt(x) == '{') str_of(jget(x, "entity"), id, sizeof id);
    else if (!jstr(x, id, sizeof id)) continue;
    int keep = filter_keeps(h, jt(x) == '{' && jget(x, "state_filter").p ? jget(x, "state_filter") : filters, id);
    if (keep < 0) {
      o->len = start, o->size = size, o->b[start] = 0;
      return (void)o->skipped++;
    }
    if (keep) shown++, row_out(h, o, x, 0);
  }
  // a title over nothing: only when asked for
  if (!shown && jt(jget(card, "show_empty")) != 't') o->len = start, o->size = size, o->b[start] = 0;
}

static void card_out(const ha *h, out_t *o, jv card, int depth) {
  if (jt(card) != '{') return;
  if (depth > 5) return (void)o->skipped++;  // the board's stack: each level is about 320 bytes of it
  if (!visible(h, jget(card, "visibility"), 0)) return;
  char t[32], id[64], name[64];
  str_of(jget(card, "type"), t, sizeof t);
  if (in(t, STACKS)) {
    heading(o, jget(card, "title"));
    const char *it = 0;
    jv c;
    jv cards = jget(card, "cards");
    while (jelem(cards, &it, &c)) card_out(h, o, c, depth + 1);
  } else if (!strcmp(t, "conditional")) {
    if (visible(h, jget(card, "conditions"), 0)) card_out(h, o, jget(card, "card"), depth + 1);
  } else if (!strcmp(t, "heading")) {
    heading(o, jget(card, "heading"));
  } else if (!strcmp(t, "entity-filter")) {
    entity_filter(h, o, card);
  } else if (in(t, LISTS)) {
    heading(o, jget(card, "title"));
    rows_out(h, o, jget(card, "entities"), 0);
    jv foot = jget(card, "footer");
    char ft[16];
    str_of(jget(foot, "type"), ft, sizeof ft);
    if (!strcmp(ft, "buttons")) rows_out(h, o, jget(foot, "entities"), 1);
    else if (!strcmp(ft, "graph")) o->skipped++;
  } else if (jget(card, "attribute").p && in(t, SINGLE)) {
    o->skipped++;  // an entity card for one attribute: the board keeps no attributes to show
  } else if (!strcmp(t, "gauge")) {
    gauge(h, o, card);
  } else if (!strcmp(t, "markdown")) {
    markdown(o, card);
  } else if (in(t, SINGLE)) {
    str_of(jget(card, "entity"), id, sizeof id);
    str_of(jget(card, "name"), name, sizeof name);
    entity_line(h, o, id, name);
  } else {
    o->skipped++;
  }
}

// ---------------------------------------------------------------- the dashboards' views

static jv config_of(const ha *h, int d) {
  const char *c = h->dash[d].config;
  return c ? jat(c, c + strlen(c)) : jnone();
}
static int shown_view(jv v) {  // not hidden, not a subview (reached from a card, not the tabs)
  if (jt(v) != '{') return 0;
  jv vis = jget(v, "visible"), sub = jget(v, "subview");
  return jt(vis) != 'f' && jt(sub) != 't';
}
// The i-th view the board shows: its dashboard, and its place among that dashboard's views.
static jv nth_view(const ha *h, int i, int *dash, int *place) {
  int n = 0;
  for (int d = 0; d < h->ndash; d++) {
    jv views = jget(config_of(h, d), "views");
    const char *it = 0;
    jv v;
    int k = 0;
    while (jelem(views, &it, &v)) {
      if (shown_view(v) && n++ == i) return *dash = d, *place = k, v;
      k++;
    }
  }
  return jnone();
}
int ha_views(const ha *h) {
  int n = 0, d, k;
  while (n < HA_MAX_VIEWS && nth_view(h, n, &d, &k).p) n++;
  return n;
}

int ha_render(const ha *h, int i, uint32_t epoch, const char *default_name, char *buf, int cap, char *chan, int chancap) {
  int d = 0, place = 0;
  buf[0] = 0, chan[0] = 0;
  jv v = nth_view(h, i, &d, &place);
  if (!v.p || cap < HA_VIEW_BYTES + 1 || !h->body) return 0;
  char *body = h->body;
  out_t o = {body, 0, 120, 0, 0};  // the V line comes first: room kept for it
  body[0] = 0;
  jv sections = jget(v, "sections"), cards = jget(v, "cards"), x;
  const char *it = 0;
  while (jelem(sections, &it, &x)) {
    if (jt(x) != '{' || !visible(h, jget(x, "visibility"), 0)) continue;
    heading(&o, jget(x, "title"));
    const char *jt2 = 0;
    jv c, list = jget(x, "cards");
    while (jelem(list, &jt2, &c)) card_out(h, &o, c, 0);
  }
  it = 0;
  while (jelem(cards, &it, &x)) card_out(h, &o, x, 0);
  if (o.full) o.skipped++;
  char title[128], t[48], dn[128], dd[48];
  if (!jstr(jget(v, "title"), title, sizeof title) || !title[0]) str_of(jget(v, "path"), title, sizeof title);
  if (!title[0]) {
    sb b;
    sb_init(&b, title, sizeof title);
    sb_add(&b, "View "), sb_int(&b, i + 1);
  }
  clean(title, t, 40);
  copy(dn, h->dash[d].title, sizeof dn);
  if (!dn[0]) str_of(jget(config_of(h, d), "title"), dn, sizeof dn);
  if (!dn[0]) copy(dn, default_name ? default_name : "", sizeof dn);
  clean(dn, dd, 40);
  sb b;
  sb_init(&b, buf, cap);
  sb_add(&b, "V|"), sb_add(&b, t), sb_ch(&b, '|'), sb_int(&b, i), sb_ch(&b, '|'), sb_int(&b, ha_views(h)), sb_ch(&b, '|');
  sb_int(&b, (long)epoch), sb_ch(&b, '|'), sb_add(&b, dd), sb_ch(&b, '|'), sb_int(&b, d), sb_ch(&b, '\n');
  sb_add(&b, body);
  if (o.skipped) sb_add(&b, "N|"), sb_int(&b, o.skipped), sb_ch(&b, '\n');
  sb c;
  sb_init(&c, chan, chancap);
  sb_add(&c, h->dash[d].url[0] ? h->dash[d].url : "-"), sb_ch(&c, '#'), sb_int(&c, place);
  return b.n;
}

// ---------------------------------------------------------------- talking to Home Assistant

static void say(ha *h, const char *type, const char *extra_key, const char *extra) {  // a plain request
  sb b;
  sb_init(&b, h->scratch, HA_SEND_MAX);
  sb_add(&b, "{\"id\":"), sb_int(&b, h->next_id++), sb_add(&b, ",\"type\":"), sb_json(&b, type);
  if (extra_key) sb_add(&b, ","), sb_json(&b, extra_key), sb_ch(&b, ':'), sb_add(&b, extra);
  sb_ch(&b, '}');
  h->send(h->ctx, h->scratch);
}
static void ask_config(ha *h, int d) {
  char v[64];
  sb b;
  sb_init(&b, v, sizeof v);
  if (h->dash[d].url[0]) sb_json(&b, h->dash[d].url);
  else sb_add(&b, "null");
  h->dash[d].ask = h->next_id;
  say(h, "lovelace/config", "url_path", v);
}

int ha_init(ha *h, ha_alloc_fn al, ha_free_fn fr, ha_send_fn send, void *ctx) {
  memset(h, 0, sizeof *h);
  h->alloc = al, h->free = fr, h->send = send, h->ctx = ctx, h->next_id = 1;
  h->ent = (ha_ent *)al(sizeof(ha_ent) * HA_MAX_ENT);
  h->scratch = (char *)al(HA_SEND_MAX);
  h->body = (char *)al(HA_VIEW_BYTES + 1);
  if (!h->ent || !h->scratch || !h->body) return 0;
  memset(h->ent, 0, sizeof(ha_ent) * HA_MAX_ENT);
  return 1;
}
void ha_free(ha *h) {
  for (int d = 0; d < h->ndash; d++)
    if (h->dash[d].config) h->free(h->dash[d].config);
  if (h->trans) h->free(h->trans);
  if (h->ent) h->free(h->ent);
  if (h->scratch) h->free(h->scratch);
  if (h->body) h->free(h->body);
  memset(h, 0, sizeof *h);
}

void ha_start(ha *h, const char *lang) {
  copy(h->lang, lang && *lang ? lang : "en", sizeof h->lang);
  h->next_id = 1, h->list_id = h->trans_id = h->sub_id = h->ev_id = h->unsub_id = 0;
  h->listed = 0, h->domains[0] = 0, h->have_states = 0;  // a new connection: nothing asked for in it yet
  for (int d = 0; d < h->ndash; d++) h->dash[d].ask = 0;
  h->list_id = h->next_id;
  say(h, "lovelace/dashboards/list", 0, 0);
  h->ev_id = h->next_id;
  say(h, "subscribe_events", "event_type", "\"lovelace_updated\"");
}

static char *keep(ha *h, jv v) {  // a copy of value v, for after the message is gone
  const char *e = v.p ? jend(v.p, v.e) : 0;
  if (!e) return 0;
  uint32_t n = (uint32_t)(e - v.p);
  char *p = (char *)h->alloc(n + 1);
  if (!p) return 0;
  memcpy(p, v.p, n);
  p[n] = 0;
  return p;
}

// The dashboards there are now, the default one first; those already known keep their layout.
static void listed(ha *h, jv list) {
  ha_dash was[HA_MAX_DASH];
  int nwas = h->ndash;
  memcpy(was, h->dash, sizeof was);
  h->ndash = 0;
  memset(h->dash, 0, sizeof h->dash);
  h->ndash = 1;  // the default: url_path null
  const char *it = 0;
  jv x;
  while (jelem(list, &it, &x) && h->ndash < HA_MAX_DASH) {
    ha_dash *d = &h->dash[h->ndash];
    if (!jstr(jget(x, "url_path"), d->url, sizeof d->url) || !d->url[0]) continue;
    str_of(jget(x, "title"), d->title, sizeof d->title);
    h->ndash++;
  }
  for (int i = 0; i < nwas; i++) {  // what was known of each
    int k = 0;
    while (k < h->ndash && strcmp(h->dash[k].url, was[i].url)) k++;
    if (k < h->ndash) h->dash[k].config = was[i].config, h->dash[k].auto_gen = was[i].auto_gen;
    else if (was[i].config) h->free(was[i].config);
  }
  for (int d = 0; d < h->ndash; d++) ask_config(h, d);
  h->listed = 1;
}

static int valid_id(const char *s) {
  int dot = 0, n = 0;
  for (; *s; s++, n++) {
    char c = *s;
    if (c == '.') dot++;
    else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return 0;
  }
  return dot == 1 && n > 2 && n < 64;
}
// Every entity a dashboard's views name (render.py's entities_of).
static void want_ids(ha *h, jv x, int depth, int *added) {
  if (depth > 24) return;
  const char *it = 0;
  jv k, v;
  char id[64];
  if (jt(x) == '[') {
    while (jelem(x, &it, &v)) want_ids(h, v, depth + 1, added);
    return;
  }
  while (jmember(x, &it, &k, &v)) {
    int one = jis(k, "entity") && jt(v) == '"', many = jis(k, "entities") && jt(v) == '[';
    if (one && jstr(v, id, sizeof id) && valid_id(id)) {
      ha_ent *e = ent_find(h, id);
      if (e) e->wanted = 1;
      else if (h->nent < HA_MAX_ENT) {
        e = &h->ent[h->nent++];
        memset(e, 0, sizeof *e);
        copy(e->id, id, sizeof e->id);
        e->wanted = 1, *added = 1;
      }
    } else if (many) {
      const char *jt3 = 0;
      jv item;
      while (jelem(v, &jt3, &item)) {
        if (jt(item) == '"' && jstr(item, id, sizeof id) && valid_id(id)) {
          ha_ent *e = ent_find(h, id);
          if (e) e->wanted = 1;
          else if (h->nent < HA_MAX_ENT) {
            e = &h->ent[h->nent++];
            memset(e, 0, sizeof *e);
            copy(e->id, id, sizeof e->id);
            e->wanted = 1, *added = 1;
          }
        } else want_ids(h, item, depth + 1, added);
      }
    } else if (jt(v) == '{' || jt(v) == '[') want_ids(h, v, depth + 1, added);
  }
}

// Every layout has come: subscribe to what they show, and ask for the words for it.
static void layouts_in(ha *h) {
  for (int i = 0; i < h->nent; i++) h->ent[i].wanted = 0;
  int added = 0, removed = 0;
  for (int d = 0; d < h->ndash; d++) want_ids(h, jget(config_of(h, d), "views"), 0, &added);
  int k = 0;
  for (int i = 0; i < h->nent; i++)
    if (h->ent[i].wanted) {
      if (k != i) h->ent[k] = h->ent[i];
      k++;
    } else removed = 1;
  h->nent = k;
  // The domains named, for their words.
  char doms[160], dm[24];
  sb b;
  sb_init(&b, doms, sizeof doms);
  for (int i = 0; i < h->nent; i++) {
    domain_of(h->ent[i].id, dm, sizeof dm);
    char probe[28];
    sb p;
    sb_init(&p, probe, sizeof probe);
    sb_ch(&p, ','), sb_add(&p, dm), sb_ch(&p, ',');
    char wrapped[164];
    sb w;
    sb_init(&w, wrapped, sizeof wrapped);
    sb_ch(&w, ','), sb_add(&w, doms), sb_ch(&w, ',');
    if (!strstr(wrapped, probe)) {
      if (b.n) sb_ch(&b, ',');
      sb_add(&b, dm);
    }
  }
  if (doms[0] && strcmp(doms, h->domains)) {
    copy(h->domains, doms, sizeof h->domains);
    sb_init(&b, h->scratch, HA_SEND_MAX);
    h->trans_id = h->next_id++;
    sb_add(&b, "{\"id\":"), sb_int(&b, h->trans_id), sb_add(&b, ",\"type\":\"frontend/get_translations\",\"language\":");
    sb_json(&b, h->lang), sb_add(&b, ",\"category\":\"entity_component\",\"integration\":[");
    const char *p = doms;
    while (*p) {
      char one[24];
      int k2 = 0;
      while (*p && *p != ',' && k2 < 23) one[k2++] = *p++;
      one[k2] = 0;
      if (*p == ',') p++;
      if (b.p[b.n - 1] != '[') sb_ch(&b, ',');
      sb_json(&b, one);
    }
    sb_add(&b, "]}");
    h->send(h->ctx, h->scratch);
  }
  if (h->nent && (added || removed || !h->sub_id)) {
    if (h->sub_id) {
      char n[16];
      sb b;
      sb_init(&b, n, sizeof n);
      sb_int(&b, h->sub_id);
      h->unsub_id = h->next_id;
      say(h, "unsubscribe_events", "subscription", n);
    }
    sb b;
    sb_init(&b, h->scratch, HA_SEND_MAX);
    h->sub_id = h->next_id++;
    sb_add(&b, "{\"id\":"), sb_int(&b, h->sub_id), sb_add(&b, ",\"type\":\"subscribe_entities\",\"entity_ids\":[");
    for (int i = 0; i < h->nent; i++) {
      if (i) sb_ch(&b, ',');
      sb_json(&b, h->ent[i].id);
    }
    sb_add(&b, "]}");
    h->send(h->ctx, h->scratch);
  }
  if (!h->nent) h->have_states = 1;  // nothing to wait for
  h->ready = 1;
}

static void failed(ha *h, jv msg, const char *what) {
  char m[64];
  h->errors++;
  str_of(jget(jget(msg, "error"), "message"), m, sizeof m);
  sb b;
  sb_init(&b, h->error, sizeof h->error);
  sb_add(&b, what), sb_add(&b, ": "), sb_add(&b, m[0] ? m : "failed");
}

static int one_message(ha *h, jv msg) {
  if (jt(msg) != '{') return h->errors++, HA_NOTHING;
  double idd = 0;
  jv jid = jget(msg, "id");
  if (!jnum(jid, &idd) || idd < 0 || idd > 1e9) return HA_NOTHING;
  int id = (int)idd;
  jv type = jget(msg, "type");
  if (jis(type, "event")) {
    jv ev = jget(msg, "event");
    if (id == h->sub_id && h->sub_id) {
      int ch = apply_states(h, ev) || !h->have_states;
      h->have_states = 1;
      return ch ? HA_STATES : HA_NOTHING;
    }
    if (id == h->ev_id && h->listed) {  // a dashboard was changed: its layout again (and the list: one may be new)
      h->list_id = h->next_id;
      say(h, "lovelace/dashboards/list", 0, 0);
    }
    return HA_NOTHING;
  }
  if (!jis(type, "result")) return HA_NOTHING;
  int ok = jt(jget(msg, "success")) == 't';
  jv result = jget(msg, "result");
  if (id == h->list_id) {
    h->list_id = 0;
    if (!ok) failed(h, msg, "dashboards");
    listed(h, ok ? result : jnone());  // without it, the default dashboard alone
    return HA_NOTHING;
  }
  if (id == h->trans_id) {
    h->trans_id = 0;
    if (!ok) return failed(h, msg, "translations"), HA_NOTHING;
    char *t = keep(h, jget(result, "resources"));
    if (t) {
      if (h->trans) h->free(h->trans);
      h->trans = t;
    }
    return HA_STATES;
  }
  if (id == h->sub_id || id == h->ev_id || id == h->unsub_id) {
    if (!ok) failed(h, msg, id == h->sub_id ? "states" : "updates");
    return HA_NOTHING;
  }
  for (int d = 0; d < h->ndash; d++) {
    if (id != h->dash[d].ask) continue;
    ha_dash *ds = &h->dash[d];
    ds->ask = 0;
    char code[32];
    str_of(jget(jget(msg, "error"), "code"), code, sizeof code);
    ds->auto_gen = !ok && !strcmp(code, "config_not_found");
    char *c = ok && jt(jget(result, "views")) == '[' ? keep(h, result) : 0;  // a strategy (made up by the browser): none
    if (!ok && !ds->auto_gen) failed(h, msg, ds->url[0] ? ds->url : "dashboard");
    if (ds->config) h->free(ds->config);
    ds->config = c;
    int waiting = 0;
    for (int k = 0; k < h->ndash; k++) waiting |= h->dash[k].ask != 0;
    if (!waiting) layouts_in(h);
    return HA_LAYOUT;
  }
  return HA_NOTHING;
}

int ha_message(ha *h, const char *json, uint32_t n) {
  jv m = jat(json, json + n);
  if (jt(m) != '[') return one_message(h, m);
  int r = 0;  // several, coalesced
  const char *it = 0;
  jv x;
  while (jelem(m, &it, &x)) r |= one_message(h, x);
  return r;
}

int ha_json_int(const char *json, uint32_t n, const char *key, int *out) {
  double v;
  if (!jnum(jget(jat(json, json + n), key), &v) || v < -1e9 || v > 1e9) return 0;
  *out = (int)v;
  return 1;
}
