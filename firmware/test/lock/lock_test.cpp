// Host-side unit tests for lock.h: the PIN pad's steps, the wait after wrong tries, when the board locks.
#include <cstdio>
#include <cstring>
#include "lock.h"

static int passed = 0, failed = 0;

#define CHECK(expr)                                                       \
  do {                                                                    \
    if (expr) passed++;                                                   \
    else {                                                                \
      failed++;                                                           \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);     \
    }                                                                     \
  } while (0)

static const char *PIN = "2580";
static int asked;  // how often the pad asked whether an entry is the PIN
static bool matches(const char *pin) {
  asked++;
  return strcmp(pin, PIN) == 0;
}

// Types the digits; the result of the last one.
static LockResult type(LockPad &p, const char *digits) {
  LockResult r = LOCK_MORE;
  for (; *digits; digits++) r = lockPadDigit(p, *digits - '0', matches);
  return r;
}

static void unlocking() {
  LockPad p;
  lockPadBegin(p, LOCK_UNLOCK);
  CHECK(p.step == LOCK_STEP_CURRENT);
  asked = 0;
  CHECK(type(p, "258") == LOCK_MORE);
  CHECK(p.n == 3 && asked == 0);  // nothing is checked before the last digit
  CHECK(type(p, "0") == LOCK_DONE);
  CHECK(asked == 1 && p.n == 0 && p.entry[0] == 0);  // the entry doesn't stay in memory

  lockPadBegin(p, LOCK_UNLOCK);
  CHECK(type(p, "1234") == LOCK_WRONG);
  CHECK(p.note == LOCK_NOTE_WRONG && p.n == 0 && p.step == LOCK_STEP_CURRENT);
  CHECK(type(p, "2") == LOCK_MORE);
  CHECK(p.note == LOCK_NOTE_NONE);  // the note goes with the next try
  CHECK(type(p, "580") == LOCK_DONE);
}

static void deleting() {
  LockPad p;
  lockPadBegin(p, LOCK_UNLOCK);
  lockPadBack(p);  // nothing to delete
  CHECK(p.n == 0);
  type(p, "259");
  lockPadBack(p);
  CHECK(p.n == 2 && strcmp(p.entry, "25") == 0);
  CHECK(type(p, "80") == LOCK_DONE);
  // Not a digit: ignored.
  lockPadBegin(p, LOCK_UNLOCK);
  CHECK(lockPadDigit(p, 10, matches) == LOCK_MORE && p.n == 0);
  CHECK(lockPadDigit(p, -1, matches) == LOCK_MORE && p.n == 0);
}

static void turningOn() {
  LockPad p;
  lockPadBegin(p, LOCK_TURN_ON);
  CHECK(p.step == LOCK_STEP_NEW);  // no PIN yet: none to ask for
  asked = 0;
  CHECK(type(p, "1379") == LOCK_NEXT);
  CHECK(p.step == LOCK_STEP_REPEAT && p.n == 0);
  CHECK(type(p, "1379") == LOCK_DONE);
  CHECK(strcmp(p.chosen, "1379") == 0 && asked == 0);

  // The second entry differs: back to choosing, and the first is forgotten.
  lockPadBegin(p, LOCK_TURN_ON);
  type(p, "1379");
  CHECK(type(p, "1378") == LOCK_MISMATCH);
  CHECK(p.step == LOCK_STEP_NEW && p.note == LOCK_NOTE_MISMATCH && p.chosen[0] == 0);
  CHECK(type(p, "4444") == LOCK_NEXT);
  CHECK(type(p, "4444") == LOCK_DONE);
  CHECK(strcmp(p.chosen, "4444") == 0);
}

static void turningOffAndChanging() {
  LockPad p;
  lockPadBegin(p, LOCK_TURN_OFF);
  CHECK(type(p, "0000") == LOCK_WRONG);  // the PIN is asked for, to turn it off too
  CHECK(type(p, "2580") == LOCK_DONE);

  lockPadBegin(p, LOCK_CHANGE);
  CHECK(type(p, "9999") == LOCK_WRONG);
  CHECK(p.step == LOCK_STEP_CURRENT);
  CHECK(type(p, "2580") == LOCK_NEXT);
  CHECK(p.step == LOCK_STEP_NEW);
  CHECK(type(p, "6060") == LOCK_NEXT);
  CHECK(type(p, "6060") == LOCK_DONE);
  CHECK(strcmp(p.chosen, "6060") == 0);
}

static void waiting() {
  for (int wrong = 0; wrong <= LOCK_FREE_TRIES; wrong++) CHECK(lockWaitMinutes(wrong) == 0);
  CHECK(lockWaitMinutes(5) == 1);
  CHECK(lockWaitMinutes(6) == 2);
  CHECK(lockWaitMinutes(7) == 4);
  CHECK(lockWaitMinutes(8) == 8);
  CHECK(lockWaitMinutes(9) == 15);
  CHECK(lockWaitMinutes(200) == 15);
  // All 10 000 PINs, the slow way: more than four days.
  long minutes = 0;
  for (int wrong = 1; wrong <= 10000; wrong++) minutes += lockWaitMinutes(wrong);
  CHECK(minutes > 4 * 24 * 60);
}

static void locking() {
  const uint32_t MIN = 60000;
  CHECK(!lockDue(false, false, 100 * MIN, 1));  // the lock is off
  CHECK(!lockDue(true, true, 100 * MIN, 1));    // locked already
  CHECK(!lockDue(true, false, 15 * MIN - 1, 1));
  CHECK(lockDue(true, false, 15 * MIN, 1));
  CHECK(!lockDue(true, false, 5 * MIN - 1, 0));
  CHECK(lockDue(true, false, 5 * MIN, 0));
  CHECK(!lockDue(true, false, 59 * MIN, 3));
  CHECK(lockDue(true, false, 60 * MIN, 3));
  CHECK(lockDue(true, false, 15 * MIN, 99) && !lockDue(true, false, 14 * MIN, -1));  // a choice out of range: the default
  CHECK(LOCK_AFTER_MIN[LOCK_AFTER_DEFAULT] == 15);
}

int main() {
  unlocking();
  deleting();
  turningOn();
  turningOffAndChanging();
  waiting();
  locking();
  printf("lock: %d passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
