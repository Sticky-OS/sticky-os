// Screen lock: the PIN pad's steps, when the board locks, and the wait after
// wrong tries. Plain C++, so firmware/test/lock builds it on a computer; the
// screen and the settings are in lockscreen.ino.
//
// The lock is for a board left on a desk or a wall: the screen keeps showing
// what it shows, and touches and buttons do nothing until the PIN is entered.
// It keeps fingers off, not thieves out: anyone with a cable can reset the
// board (which is also what a forgotten PIN needs).
#pragma once
#include <stdint.h>
#include <string.h>

static const int LOCK_PIN_LEN = 4;
static const int LOCK_AFTER_MIN[] = {5, 15, 30, 60};  // minutes without a touch or a button
static const int LOCK_AFTER_COUNT = sizeof(LOCK_AFTER_MIN) / sizeof(LOCK_AFTER_MIN[0]);
static const int LOCK_AFTER_DEFAULT = 1;  // 15 minutes
static const int LOCK_FREE_TRIES = 4;     // wrong tries before a wait

// Why the pad is up, and where in it.
enum LockPurpose : uint8_t { LOCK_UNLOCK, LOCK_TURN_ON, LOCK_TURN_OFF, LOCK_CHANGE };
enum LockStep : uint8_t { LOCK_STEP_CURRENT, LOCK_STEP_NEW, LOCK_STEP_REPEAT };
enum LockNote : uint8_t { LOCK_NOTE_NONE, LOCK_NOTE_WRONG, LOCK_NOTE_MISMATCH };
// What a digit did. LOCK_DONE: the purpose is met (and for LOCK_TURN_ON and
// LOCK_CHANGE, `chosen` is the new PIN).
enum LockResult : uint8_t { LOCK_MORE, LOCK_NEXT, LOCK_WRONG, LOCK_MISMATCH, LOCK_DONE };

struct LockPad {
  uint8_t purpose = LOCK_UNLOCK, step = LOCK_STEP_CURRENT, note = LOCK_NOTE_NONE, n = 0;
  char entry[LOCK_PIN_LEN + 1] = "", chosen[LOCK_PIN_LEN + 1] = "";
};

inline void lockPadClear(LockPad &p) {
  p.n = 0;
  memset(p.entry, 0, sizeof p.entry);
}

inline void lockPadBegin(LockPad &p, uint8_t purpose) {
  p = LockPad();
  p.purpose = purpose;
  p.step = purpose == LOCK_TURN_ON ? LOCK_STEP_NEW : LOCK_STEP_CURRENT;
}

inline void lockPadBack(LockPad &p) {  // the delete key
  if (p.n) p.entry[--p.n] = 0;
}

// A digit typed. The fourth one is the answer: `matches(pin)` says whether
// it's the board's PIN. A wrong or unmatched entry empties the pad, with a note.
template <class Matches>
LockResult lockPadDigit(LockPad &p, int digit, Matches matches) {
  if (digit < 0 || digit > 9 || p.n >= LOCK_PIN_LEN) return LOCK_MORE;
  if (!p.n) p.note = LOCK_NOTE_NONE;  // a new try: the last one's note goes
  p.entry[p.n++] = (char)('0' + digit);
  p.entry[p.n] = 0;
  if (p.n < LOCK_PIN_LEN) return LOCK_MORE;
  switch (p.step) {
    case LOCK_STEP_CURRENT:
      if (!matches((const char *)p.entry)) {
        lockPadClear(p);
        p.note = LOCK_NOTE_WRONG;
        return LOCK_WRONG;
      }
      lockPadClear(p);
      if (p.purpose != LOCK_CHANGE) return LOCK_DONE;
      p.step = LOCK_STEP_NEW;
      return LOCK_NEXT;
    case LOCK_STEP_NEW:
      memcpy(p.chosen, p.entry, sizeof p.chosen);
      lockPadClear(p);
      p.step = LOCK_STEP_REPEAT;
      return LOCK_NEXT;
    default:  // LOCK_STEP_REPEAT
      if (strcmp(p.chosen, p.entry) != 0) {
        lockPadClear(p);
        memset(p.chosen, 0, sizeof p.chosen);
        p.step = LOCK_STEP_NEW;
        p.note = LOCK_NOTE_MISMATCH;
        return LOCK_MISMATCH;
      }
      lockPadClear(p);
      return LOCK_DONE;
  }
}

// Minutes to wait after the `wrong`-th wrong try in a row: none for the first
// four, then 1, 2, 4, 8 and 15 from there on.
inline int lockWaitMinutes(int wrong) {
  if (wrong <= LOCK_FREE_TRIES) return 0;
  int over = wrong - LOCK_FREE_TRIES - 1;
  return over >= 4 ? 15 : 1 << over;
}

// Time to lock: the lock is on, the board isn't locked yet, and nothing has
// touched it for the chosen time.
inline bool lockDue(bool enabled, bool locked, uint32_t idleMs, int afterChoice) {
  if (!enabled || locked) return false;
  if (afterChoice < 0 || afterChoice >= LOCK_AFTER_COUNT) afterChoice = LOCK_AFTER_DEFAULT;
  return idleMs >= (uint32_t)LOCK_AFTER_MIN[afterChoice] * 60000u;
}
