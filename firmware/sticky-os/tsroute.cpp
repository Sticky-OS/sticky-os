// See tsroute.h.
#include "tsroute.h"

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
