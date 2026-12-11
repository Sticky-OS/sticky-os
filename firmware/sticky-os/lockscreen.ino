// The screen lock (Settings -> Screen lock): for a board left showing
// something on a desk or a wall. Locked, the screen goes on as before (the
// clock ticks, the network fills things in) and every touch and button only
// brings up the PIN pad. It locks after a while without a touch, from the
// quick settings' Lock now, and at every start and wake.
//
// The pad's steps, the wait after wrong tries and the timing are in lock.h
// (firmware/test/lock). Here: the settings, the pad on screen and its taps.
//
// The settings are in the UI's own preferences ("sticky"), which a factory
// reset erases: that is how a forgotten PIN is cleared. The PIN isn't kept,
// only a salted SHA-256 of it. Four digits can't be hidden from whoever has
// the flash, so this only keeps the digits themselves out of a dump.
//
//   serial: lock            what it is now
//           lock now        as the quick settings' tile
//           lock off        turns it off and forgets the PIN (a cable is the way past it)
//           settings lock   Settings, its Screen lock page

static String lockHash(const char *pin, const String &salt) {
  String in = salt + ":" + pin;
  unsigned char sum[32];
  mbedtls_sha256((const unsigned char *)in.c_str(), in.length(), sum, 0);
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", sum[i]);
  return hex;
}

static bool lockMatches(const char *pin) {
  String want = prefs.getString("lock_pin", "");
  return want.length() == 64 && lockHash(pin, prefs.getString("lock_salt", "")) == want;
}

static void lockSetPin(const char *pin) {
  char salt[17];
  snprintf(salt, sizeof salt, "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
  prefs.putString("lock_salt", salt);
  prefs.putString("lock_pin", lockHash(pin, salt));
}

// At start, after the settings: on, it starts locked (not in Bluetooth setup
// mode, which only Settings starts and which ends in a restart).
static void lockLoad() {
  lockEnabled = prefs.getBool("lock_on", false) && prefs.getString("lock_pin", "").length() == 64;
  lockAfter = constrain(prefs.getInt("lock_after", LOCK_AFTER_DEFAULT), 0, LOCK_AFTER_COUNT - 1);
  lockedNow = lockEnabled && !setupMode;
  if (lockEnabled) Serial.printf("lock: on, after %d min%s\n", LOCK_AFTER_MIN[lockAfter], lockedNow ? ", locked" : "");
}

static void lockSetAfter(int choice) {
  lockAfter = constrain(choice, 0, LOCK_AFTER_COUNT - 1);
  prefs.putInt("lock_after", lockAfter);
  Serial.printf("settings: screen lock after %d min\n", LOCK_AFTER_MIN[lockAfter]);
}

static void lockTurnOff() {
  lockEnabled = lockedNow = false;
  lockWrong = 0;
  lockWaiting = false;
  prefs.putBool("lock_on", false);
  prefs.remove("lock_pin");
  prefs.remove("lock_salt");
}

static void lockPadClose() {
  lockPadUp = false;
  lockPad = LockPad();  // what was typed doesn't stay
}

static void lockNow() {
  if (!lockEnabled || setupMode || lockedNow) return;
  lockPadClose();
  lockedNow = true;
  Serial.println("lock: locked");
}

static void lockPadOpen(int purpose) {
  lockPadBegin(lockPad, purpose);
  lockPadUp = true;
  lockPadAt = millis();
  render(false);
}

// A touch or a button, before it reaches the app: true when the lock takes
// it. Locked, the first one brings up the pad.
static bool lockStops() {
  if (lockPadUp) return true;
  if (!lockedNow) return false;
  Serial.println("lock: locked, the PIN pad");
  lockPadOpen(LOCK_UNLOCK);
  return true;
}

// Minutes left of the wait after too many wrong tries, 0: none.
static int lockWaitLeft() {
  if (!lockWaiting) return 0;
  long left = (long)(lockWaitUntil - millis());
  return left <= 0 ? 0 : (int)((left + 59999) / 60000);
}

// ---- the pad on screen: the title and the dots, and twelve keys

enum { LOCK_KEY_CANCEL = 10, LOCK_KEY_BACK = 11 };

// Key i of 12, by rows: 1 2 3, 4 5 6, 7 8 9, cancel 0 delete. Beside the
// title in landscape, under it in portrait.
static void lockKeyBox(int i, int &x, int &y, int &w, int &h) {
  int gap = TALL ? 12 : 10;
  w = TALL ? 132 : 120, h = TALL ? 96 : 92;
  int left = TALL ? (W - 3 * w - 2 * gap) / 2 : W - 3 * w - 2 * gap - 36;
  int top = TALL ? H - 4 * h - 3 * gap - 28 : BODY_Y + (H - BODY_Y - 4 * h - 3 * gap) / 2;
  x = left + (i % 3) * (w + gap), y = top + (i / 3) * (h + gap);
}

static int lockKeyCode(int i) { return i < 9 ? i + 1 : i == 9 ? LOCK_KEY_CANCEL : i == 10 ? 0 : LOCK_KEY_BACK; }

static void drawLockPad() {
  keyboardShown = true;  // taps may come quickly, as on the keyboard
  int cx = TALL ? W / 2 : (W - 3 * 120 - 2 * 10 - 36) / 2, width = TALL ? W - 60 : 330;
  int y = BODY_Y + (TALL ? 62 : 84);
  padlockIcon(cx, y, 44, INK);
  y += TALL ? 74 : 86;
  StrId title = lockPad.step == LOCK_STEP_NEW ? S_LOCK_NEW : lockPad.step == LOCK_STEP_REPEAT ? S_LOCK_REPEAT : S_LOCK_ENTER;
  for (const String &t : wrapped(&FreeSansBold18pt7b, T(title), width)) {
    textCentre(cx, y, &FreeSansBold18pt7b, t.c_str());
    y += 40;
  }
  y += TALL ? 6 : 14;
  for (int i = 0; i < LOCK_PIN_LEN; i++) {  // a dot for each digit, filled once typed
    int dx = cx + (2 * i - (LOCK_PIN_LEN - 1)) * 23;
    if (i < lockPad.n) canvas->fillCircle(dx, y, 12, INK);
    else ring(dx, y, 12, 3);
  }
  y += TALL ? 50 : 58;
  String note;
  int wait = lockPad.step == LOCK_STEP_CURRENT ? lockWaitLeft() : 0;
  if (wait) note = TF(S_LOCK_WAIT, wait);
  else if (lockPad.note == LOCK_NOTE_WRONG) note = T(S_LOCK_WRONG);
  else if (lockPad.note == LOCK_NOTE_MISMATCH) note = T(S_LOCK_MISMATCH);
  for (const String &t : wrapped(&FreeSansBold12pt7b, note, width)) {
    textCentre(cx, y, &FreeSansBold12pt7b, t.c_str());
    y += 30;
  }

  for (int i = 0; i < 12; i++) {
    int x, ky, w, h, code = lockKeyCode(i);
    lockKeyBox(i, x, ky, w, h);
    canvas->drawRoundRect(x, ky, w, h, 10, INK);
    canvas->drawRoundRect(x + 1, ky + 1, w - 2, h - 2, 9, INK);
    canvas->drawFastHLine(x + 8, ky + h, w - 16, INK);  // a key's shadow
    canvas->drawFastHLine(x + 10, ky + h + 1, w - 20, INK);
    int kx = x + w / 2, kc = ky + h / 2;
    if (code == LOCK_KEY_CANCEL) {  // a cross: put the pad away
      thickLine(kx - 11, kc - 11, kx + 11, kc + 11, 4);
      thickLine(kx - 11, kc + 11, kx + 11, kc - 11, 4);
    } else if (code == LOCK_KEY_BACK) {
      backspaceGlyph(kx, kc, INK);
    } else {
      char digit[2] = {(char)('0' + code), 0};
      textCentre(kx, kc + 16, &FreeSansBold24pt7b, digit);
    }
  }
}

static void lockPadKey(int code) {
  lockPadAt = millis();
  if (code == LOCK_KEY_CANCEL) {
    lockPadClose();
    return render(false);
  }
  if (lockPad.step == LOCK_STEP_CURRENT && lockWaitLeft()) return;  // too many wrong tries: the keys wait
  if (code == LOCK_KEY_BACK) {
    lockPadBack(lockPad);
    return redrawSoon();
  }
  switch (lockPadDigit(lockPad, code, lockMatches)) {
    case LOCK_MORE: return redrawSoon();  // drawn once the taps pause, as typing is
    case LOCK_NEXT:
      if (lockPad.step == LOCK_STEP_NEW) lockWrong = 0;  // Change the PIN: the old one was right
      return render(false);
    case LOCK_MISMATCH: return render(false);
    case LOCK_WRONG: {
      if (lockWrong < 200) lockWrong++;
      int wait = lockWaitMinutes(lockWrong);
      if (wait) lockWaitUntil = millis() + (uint32_t)wait * 60000u, lockWaiting = true;
      Serial.printf("lock: wrong PIN (%d in a row)%s\n", (int)lockWrong, wait ? ", waiting" : "");
      beep(400, 120);
      return render(false);
    }
    case LOCK_DONE:
      switch (lockPad.purpose) {
        case LOCK_UNLOCK:
          lockedNow = false;
          Serial.println("lock: unlocked");
          break;
        case LOCK_TURN_ON:
          lockSetPin(lockPad.chosen);
          prefs.putBool("lock_on", true);
          lockEnabled = true;
          Serial.printf("settings: screen lock on, after %d min\n", LOCK_AFTER_MIN[lockAfter]);
          break;
        case LOCK_TURN_OFF:
          lockTurnOff();
          Serial.println("settings: screen lock off");
          break;
        case LOCK_CHANGE:
          lockSetPin(lockPad.chosen);
          Serial.println("settings: screen lock PIN changed");
          break;
      }
      lockWrong = 0;
      lockWaiting = false;
      lockPadClose();
      lastActivity = millis();
      return render(false);
  }
}

static void lockPadTap(int x, int y) {
  for (int i = 0; i < 12; i++) {
    int kx, ky, w, h;
    lockKeyBox(i, kx, ky, w, h);
    if (x >= kx - 5 && x < kx + w + 5 && y >= ky - 5 && y < ky + h + 5) return lockPadKey(lockKeyCode(i));
  }
}

// On the loop: the pad goes away by itself, the wait ends, and the board
// locks after its time without a touch or a button.
static void lockTick() {
  if (lockPadUp) {
    if (millis() - lockPadAt > (lockPad.purpose == LOCK_UNLOCK ? 20000u : 60000u)) {
      lockPadClose();
      return render(false);
    }
    if (lockWaiting && !lockWaitLeft()) {
      lockWaiting = false;
      return render(false);  // the keys work again
    }
    return;
  }
  if (lockWaiting && !lockWaitLeft()) lockWaiting = false;
  if (!setupMode && lockDue(lockEnabled, lockedNow, millis() - lastActivity, lockAfter)) {
    lockNow();
    if (!fullScreenOn()) render(false);  // the padlock in the status bar
  }
}

// Settings' summary of it.
static String lockSummary() {
  if (!lockEnabled) return T(S_OFF);
  return TF(S_SLEEP_AFTER, LOCK_AFTER_MIN[lockAfter]);
}

static void lockCommand(const String &line) {
  if (line == "lock now") {
    lockNow();
    render(false);
  } else if (line == "lock off") {
    lockPadClose();
    lockTurnOff();
    render(false);
  }
  Serial.printf("lock: %s%s, after %d min, %d wrong, wait %d min%s\n", lockEnabled ? "on" : "off", lockedNow ? ", locked" : "",
                LOCK_AFTER_MIN[lockAfter], (int)lockWrong, lockWaitLeft(), lockPadUp ? ", pad up" : "");
}
