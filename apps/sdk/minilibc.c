// The few C library routines an app (or the compiler, for struct copies) may
// call, linked into every app by sdk/build.sh: apps get no firmware symbols, so
// not the firmware's libc either. Hidden, so they are the app's own.
#include <stddef.h>
#define HIDDEN __attribute__((visibility("hidden")))

HIDDEN void *memcpy(void *d, const void *s, size_t n) {
  unsigned char *a = d;
  const unsigned char *b = s;
  while (n--) *a++ = *b++;
  return d;
}
HIDDEN void *memmove(void *d, const void *s, size_t n) {
  unsigned char *a = d;
  const unsigned char *b = s;
  if (a < b) while (n--) *a++ = *b++;
  else for (a += n, b += n; n--;) *--a = *--b;
  return d;
}
HIDDEN void *memset(void *d, int c, size_t n) {
  unsigned char *a = d;
  while (n--) *a++ = (unsigned char)c;
  return d;
}
HIDDEN int memcmp(const void *x, const void *y, size_t n) {
  const unsigned char *a = x, *b = y;
  for (; n--; a++, b++)
    if (*a != *b) return *a - *b;
  return 0;
}
HIDDEN size_t strlen(const char *s) {
  size_t n = 0;
  while (s[n]) n++;
  return n;
}
HIDDEN int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (unsigned char)*a - (unsigned char)*b;
}
HIDDEN int strncmp(const char *a, const char *b, size_t n) {
  for (; n && *a && *a == *b; n--) a++, b++;
  return n ? (unsigned char)*a - (unsigned char)*b : 0;
}
HIDDEN char *strchr(const char *s, int c) {
  for (;; s++) {
    if (*s == (char)c) return (char *)s;
    if (!*s) return NULL;
  }
}
HIDDEN char *strstr(const char *h, const char *n) {
  if (!*n) return (char *)h;
  for (; *h; h++) {
    const char *a = h, *b = n;
    while (*a && *b && *a == *b) a++, b++;
    if (!*b) return (char *)h;
  }
  return NULL;
}
