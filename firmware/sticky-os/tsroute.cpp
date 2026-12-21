// See tsroute.h.
#include "tsroute.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

bool tsIsTailnetIp(uint32_t ip) { return (ip & 0xFFC00000u) == 0x64400000u; }

bool tsIsTailnetName(const char *host) {
  static const char END[] = ".ts.net";
  if (!host) return false;
  size_t n = strlen(host), e = sizeof END - 1;
  if (n && host[n - 1] == '.') n--;  // "x.ts.net.": the same name
  return n > e && strncasecmp(host + n - e, END, e) == 0;
}

bool tsIsShortName(const char *host) { return host && *host && !strpbrk(host, ".:"); }

bool tsMayGoDirect(bool tls, const char *host, uint32_t ip) {
  return tls || !(tsIsTailnetName(host) || tsIsTailnetIp(ip));
}

// The name's entry in the list, from its sign; nullptr: not there.
static const char *entryOf(const char *list, const char *name) {
  size_t n = name ? strlen(name) : 0;
  if (!n) return nullptr;
  for (const char *p = list; *p;) {
    size_t w = strcspn(p, " ");
    if (w == n + 1 && strncasecmp(p + 1, name, n) == 0) return p;
    p += w + (p[w] == ' ');
  }
  return nullptr;
}

TsKnown tsKnown(const char *list, const char *name) {
  const char *p = entryOf(list, name);
  return !p ? TS_NAME_UNKNOWN : *p == '+' ? TS_NAME_TAILNET : TS_NAME_LOCAL;
}

bool tsRemember(char *list, size_t cap, const char *name, bool tailnet) {
  size_t n = strlen(name), used = strlen(list);
  if (!n || n > 63 || n + 3 > cap || strchr(name, ' ')) return false;
  if (const char *p = entryOf(list, name)) {
    if (*p == '+' || !tailnet) return false;
    list[p - list] = '+';
    return true;
  }
  while (used + n + 3 > cap) {  // sign, name, space, end
    size_t w = strcspn(list, " ") + 1;
    memmove(list, list + w, used - w + 1);
    used -= w;
  }
  snprintf(list + used, cap - used, "%c%s ", tailnet ? '+' : '-', name);
  return true;
}

bool tsShortMayGoDirect(TsKnown known, bool on) {
  return known == TS_NAME_LOCAL || (known == TS_NAME_UNKNOWN && !on);
}

void tsNameFrom(const char *name, char *out, size_t cap) {
  size_t n = 0, most = cap - 1 < 63 ? cap - 1 : 63;
  for (const char *p = name; *p && n < most; p++) {
    char c = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
    else if (n && out[n - 1] != '-') out[n++] = '-';
  }
  while (n && out[n - 1] == '-') n--;
  out[n] = 0;
  if (!n) strncpy(out, "sticky", cap - 1), out[cap - 1] = 0;
}
