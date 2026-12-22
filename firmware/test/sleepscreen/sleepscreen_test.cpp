// The choices of sleep.screen, when a picture may show, and the order of My photos.
#include <stdio.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "sleepscreen.h"

static int passed, failed;
#define CHECK(x) ((x) ? (void)passed++ : (void)(failed++, fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x)))

// One sleep of My photos, as drawSleepPicture() does it: the photo shown (-1: none), and the place kept.
static int sleepOnce(int &place, const std::vector<bool> &good) {
  int total = (int)good.size();
  for (int i = 0; i < sleepPhotoTries(total); i++) {
    int at = sleepPhotoAt(place, total, i);
    if (at < 0 || at >= total) return -2;
    if (good[at]) return place = sleepPhotoAfter(at, total), at;
  }
  return -1;
}

int main(int argc, char **argv) {
  // sleep.screen
  CHECK(sizeof(SLEEP_SCREENS) / sizeof(SLEEP_SCREENS[0]) == SLEEP_SCREEN_COUNT);
  for (int i = 0; i < SLEEP_SCREEN_COUNT; i++) CHECK(sleepScreenValid(SLEEP_SCREENS[i]) && sleepScreenOf(SLEEP_SCREENS[i]) == i);
  for (const char *bad : {"", "Photos", "photo", "logo", "photos "}) CHECK(!sleepScreenValid(bad) && sleepScreenOf(bad) == SLEEP_AS_IT_WAS);

  // sleep.photo
  CHECK(sleepPhotoValid("0123abef"));
  for (const char *bad : {"", "0123abe", "0123abeff", "0123ABEF", "0123abeg", "../../ab"}) CHECK(!sleepPhotoValid(bad));

  // when a picture may show
  for (SleepScreen s : {SLEEP_PICTURE, SLEEP_PHOTOS}) {
    CHECK(sleepMayShowPicture(s, false, false));
    CHECK(!sleepMayShowPicture(s, true, false));  // turned off: its own screen
    CHECK(!sleepMayShowPicture(s, false, true));  // an app that a timer wake refreshes stays
  }
  CHECK(!sleepMayShowPicture(SLEEP_AS_IT_WAS, false, false));

  // My photos: each in turn, then round again
  int place = 0;
  for (int want : {0, 1, 2, 0, 1}) CHECK(sleepOnce(place, {true, true, true}) == want);
  // one that can't be read is passed over, and doesn't hold the rest up
  place = 0;
  for (int want : {1, 2, 1}) CHECK(sleepOnce(place, {false, true, true}) == want);
  // one photo: it, every time; none: nothing
  place = 0;
  CHECK(sleepOnce(place, {true}) == 0 && sleepOnce(place, {true}) == 0);
  CHECK(sleepOnce(place, {}) == -1);
  // photos deleted since (the card taken out): the place still lands on one
  place = 40;
  CHECK(sleepOnce(place, {true, true, true}) == 1);
  place = -3;  // damaged
  CHECK(sleepOnce(place, {true, true}) == 0);
  // all unreadable: gives up after SLEEP_TRIES, the place kept
  place = 2;
  CHECK(sleepOnce(place, std::vector<bool>(20, false)) == -1 && place == 2);
  CHECK(sleepPhotoTries(20) == SLEEP_TRIES && sleepPhotoTries(2) == 2);

  // config.cpp has both keys, with a valid default
  std::ifstream f(argc > 1 ? argv[1] : "");
  std::stringstream ss;
  ss << f.rdbuf();
  std::string src = ss.str();
  auto row = [&](const char *key) {
    size_t at = src.find(std::string("{\"") + key + "\",");
    return at == std::string::npos ? std::string() : src.substr(at, src.find('\n', at) - at);
  };
  CHECK(row("sleep.screen").find("CHK_SLEEP_SCREEN") != std::string::npos);
  CHECK(row("sleep.screen").find("\"" + std::string(SLEEP_SCREENS[0]) + "\"") != std::string::npos);
  CHECK(row("sleep.photo").find("CHK_PHOTO_ID") != std::string::npos);

  printf("sleepscreen: %d passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
