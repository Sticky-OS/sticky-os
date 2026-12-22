// What the screen shows while the board sleeps (sleep.screen, sleep.photo): the choices and
// which photo comes next. No Arduino in it: tested on a computer (firmware/test/sleepscreen/run.sh).
#pragma once
#include <stdint.h>
#include <string.h>

enum SleepScreen : uint8_t {
  SLEEP_AS_IT_WAS,  // the screen as it was, with the moon
  SLEEP_PICTURE,    // one picture: sleep.photo, or the card's /sleep.jpg
  SLEEP_PHOTOS,     // the next of the board's and the card's photos each time
};
static const char *const SLEEP_SCREENS[] = {"screen", "picture", "photos"};  // sleep.screen, in the enum's order
static const int SLEEP_SCREEN_COUNT = 3;

inline bool sleepScreenValid(const char *v) {
  for (const char *s : SLEEP_SCREENS)
    if (!strcmp(v, s)) return true;
  return false;
}

inline SleepScreen sleepScreenOf(const char *v) {  // anything else: as it was
  for (int i = 0; i < SLEEP_SCREEN_COUNT; i++)
    if (!strcmp(v, SLEEP_SCREENS[i])) return (SleepScreen)i;
  return SLEEP_AS_IT_WAS;
}

// sleep.photo: a photo's id on the board (photostore.h), 8 hex digits as the board writes them.
inline bool sleepPhotoValid(const char *v) {
  int n = 0;
  for (; v[n]; n++)
    if (n >= 8 || !((v[n] >= '0' && v[n] <= '9') || (v[n] >= 'a' && v[n] <= 'f'))) return false;
  return n == 8;
}

// Whether this sleep may show a picture. Not when it turns off (that has its own screen), nor when
// an app a timer wake will refresh is on (liveApp: Weather, Calendar, Home Assistant): that one
// stays and keeps updating. Home is not one: the picture shows, and no timer wake is set.
inline bool sleepMayShowPicture(SleepScreen choice, bool off, bool liveApp) {
  return choice != SLEEP_AS_IT_WAS && !off && !liveApp;
}

// My photos: `place` is the photo due now, kept across sleeps. One that can't be read is passed
// over: photo sleepPhotoAt(place, n, i) for i = 0.. until one draws, at most SLEEP_TRIES of them.
static const int SLEEP_TRIES = 5;
inline int sleepPhotoTries(int total) { return total < SLEEP_TRIES ? total : SLEEP_TRIES; }
inline int sleepPhotoAt(int place, int total, int i) {  // total > 0; photos may have come or gone since
  if (place < 0) place = 0;
  return (place % total + i) % total;
}
inline int sleepPhotoAfter(int shown, int total) { return (shown + 1) % total; }
