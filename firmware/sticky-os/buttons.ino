// ---------------------------------------------------------------- what the buttons do (buttons.*)
// buttons_core.cpp reads and checks the values. Here: whether an action can run on
// this board now, its name, running it, and Settings > Buttons.

// Why an action can't run here: a lock needs the screen lock on; a voice note an
// OpenAI key and Notes on Home; an app being on Home.
static bool btnCanRun(const BtnRef &r, StrId *why = nullptr) {
  bool ok = true;
  StrId w = S_BTN_WHY_HIDDEN;
  if (r.kind == BTN_LOCK) ok = lockEnabled, w = S_BTN_WHY_LOCK;
  else if (r.kind == BTN_VOICE) ok = notesAiConfigured() && appShown(APP_NOTES), w = S_BTN_WHY_VOICE;
  else if (r.kind == BTN_APP) {
    int a = appById(r.app);
    ok = a >= 0 && appShown(a);
  }
  if (!ok && why) *why = w;
  return ok;
}

static bool btnAvail(const BtnRef &r, void *) { return btnCanRun(r); }

static String btnName(const BtnRef &r) {
  static const StrId NAMES[] = {S_OKM_TITLE, S_OKM_OFF, S_OKM_SLEEP, S_OKM_VOICE, S_OK_REFRESH,
                                S_Q_CLEAN,   S_OKM_HOME, S_BAR_QUICK, S_Q_LOCK};
  if (r.kind != BTN_APP) return T(NAMES[r.kind]);
  int a = appById(r.app);
  return a >= 0 ? String(appName(a)) : String(r.app);  // not on this board: its id
}

static const char *btnHint(const BtnRef &r) {
  static const StrId HINTS[] = {S_BTN_MENU_HINT, S_OKM_OFF_HINT, S_OKM_SLEEP_HINT, S_OKM_VOICE_HINT, S_BTN_REFRESH_HINT,
                                S_Q_FULL_REFRESH, S_OKM_HOME_HINT, S_BTN_QUICK_HINT, S_Q_LOCK_HINT, S_BTN_APP_HINT};
  return T(HINTS[r.kind]);
}

// buttons.hold_ok as stored, or, never set, what boards did before it: record with an AI key.
static String btnHoldOkValue() {
  return cfg::isSet("buttons.hold_ok") ? cfg::str("buttons.hold_ok") : String(btnHoldOkUnset(notesAiConfigured()));
}

// An action key's value as it runs here: one that can't, its default (said in the log when `log`).
static BtnRef btnAction(const char *key, const String &v, const char *def, bool log) {
  BtnRef r;
  if (!btnResolveAction(v.c_str(), def, btnAvail, nullptr, r) && log)
    Serial.printf("buttons: %s \"%s\" can't run here, %s instead\n", key, v.c_str(), def);
  return r;
}
static BtnRef btnHoldOk(bool log) { return btnAction("buttons.hold_ok", btnHoldOkValue(), BTN_DEF_HOLD_OK, log); }
static BtnRef btnHoldUpDown(bool log) {
  return btnAction("buttons.hold_updown", cfg::str("buttons.hold_updown"), BTN_DEF_HOLD_UPDOWN, log);
}

// The OK menu's tiles as they run here (buttons_core.h: Turn off always, a voice note that can't is Clean screen).
static int btnMenu(BtnRef out[BTN_MENU_MAX], bool log) {
  String v = cfg::str("buttons.menu");
  int dropped = 0, n = btnMenuResolve(v.c_str(), btnAvail, nullptr, out, &dropped);
  if (dropped && log) Serial.printf("buttons: menu \"%s\": %d left out or changed here\n", v.c_str(), dropped);
  return n;
}

// Settings > Hold OK was for a while the board's own preference ("hold_ok"): once, it
// becomes buttons.hold_ok, unless the setup app has set that already.
static void btnMigrate(int pref) {
  if (cfg::isSet("buttons.hold_ok")) return;
  btnSet("buttons.hold_ok", btnMigrateHoldOk(pref));
}

static void btnSet(const char *key, const String &value) {
  String err, json = pj::esc(value);
  pj::Val val;
  bool ok = pj::parse(json.c_str(), json.length(), val) && cfg::setInPlace(key, val, err);
  Serial.printf("buttons: %s %s%s%s\n", key, value.c_str(), ok ? "" : ": ", err.c_str());
}

// A note still on the network: no sleep or turning off until it's back (it would be lost).
static bool btnNotNow() {
  if (!aiOnNetwork()) return false;
  Serial.println("buttons: not now, a note is still on the network");
  beep(1300, 60);
  app = APP_NOTES;
  screen = SCREEN_APP;
  notesSay = T(notesPending() ? S_NOTE_STILL_WORKING : S_NOTE_STILL_FINISHING);
  render(false);
  return true;
}

// Refresh: what OK does in an app with data from the network (Weather, Calendar,
// Claude, Bus): fetch now and a full redraw. On Home, the weather and calendar it
// shows. Anywhere else, only the full redraw.
static void btnRefresh() {
  readSensors();
  if (screen == SCREEN_HOME) {
    fetchFor(APP_WEATHER, true);
    fetchFor(APP_CALENDAR, true);
  } else if (screen == SCREEN_APP && (app == APP_WEATHER || app == APP_CALENDAR || app == APP_CLAUDE || app == APP_BUS)) {
    if (app == APP_BUS) busPage = 0;
    fetchFor(app, true);
  }
  render(true);
}

static void btnRun(const BtnRef &r, BtnFrom from) {
  if (setupMode) return;  // setup mode: OK is its own
  char id[48];
  Serial.printf("buttons: %s, from %s\n", btnId(r, id, sizeof id),
                from == BTN_FROM_HOLD_OK ? "holding OK" : from == BTN_FROM_UPDOWN ? "holding UP + DOWN" : "the OK menu");
  okMenuOpen = false;
  if (screen == SCREEN_QUICK && r.kind != BTN_QUICK) screen = quickFrom;
  switch (r.kind) {
    case BTN_MENU: return okMenuShow();
    case BTN_OFF:
      if (btnNotNow()) return;
      return turnOff();
    case BTN_SLEEP:
      if (btnNotNow() || timerKeepsAwake()) return;
      return deepSleep();
    case BTN_VOICE: return from == BTN_FROM_HOLD_OK ? voiceNote() : voiceNote(true, true);  // held: until it's let go
    case BTN_REFRESH: return btnRefresh();
    case BTN_CLEAN: return render(true);
    case BTN_HOME: return goHome();
    case BTN_QUICK: return openQuick();
    case BTN_LOCK:
      lockNow();
      return render(false);
    case BTN_APP: {
      int a = appById(r.app);
      if (a >= 0) return openApp(a);
      return render(false);
    }
    default: return render(false);
  }
}

// ---- Settings > Buttons

// What a picker lists: the actions, then the apps that can be on Home (Settings too), then the installed ones.
static std::vector<BtnRef> btnChoices(bool withMenu) {
  std::vector<BtnRef> out;
  for (int k = withMenu ? BTN_MENU : BTN_OFF; k < BTN_APP; k++) {
    BtnRef r;
    r.kind = (BtnKind)k;
    out.push_back(r);
  }
  auto addApp = [&](int a) {
    BtnRef r;
    r.kind = BTN_APP;
    snprintf(r.app, sizeof r.app, "%s", appIdOf(a));
    if (r.app[0]) out.push_back(r);
  };
  for (int a : APP_ORDER)
    if (a != APP_SDAPPS && a != APP_CLUJBUS) addApp(a);
  for (int k = 0; k < sdPkgTotal(); k++) addApp(APP_PKG + k);
  return out;
}

// The menu as chosen (no check of what can run): Turn off first if missing, at most four.
static int btnMenuChosen(BtnRef out[BTN_MENU_MAX]) { return btnMenuResolve(cfg::str("buttons.menu").c_str(), nullptr, nullptr, out); }

static String btnMenuSummary() {
  BtnRef m[BTN_MENU_MAX];
  int n = btnMenu(m);
  String s;
  for (int i = 0; i < n; i++) s += (i ? ", " : "") + btnName(m[i]);
  return s;
}

static void btnSettingsRows(std::vector<ListRow> &rows) {
  auto add = [&](int kind, int id, int icon, String title, String summary, bool on = false, bool dim = false) {
    rows.push_back({kind, id, icon, title, summary, on, dim});
  };
  bool keep = cfg::str("buttons.off_screen") == "screen";
  switch (settingsPage) {
    case SP_BUTTONS:
      add(ROW_BACK, -1, -1, T(S_SET_BUTTONS), "");
      add(ROW_LINK, SP_BTN_HOLD_OK, -1, T(S_SET_HOLD_OK), btnName(btnHoldOk()));
      add(ROW_LINK, SP_BTN_MENU, -1, T(S_OKM_TITLE), btnMenuSummary());
      add(ROW_LINK, SP_BTN_UPDOWN, -1, T(S_BTN_UPDOWN), btnName(btnHoldUpDown()));
      add(ROW_LINK, SP_BTN_OFF_SCREEN, -1, T(S_BTN_OFF_SCREEN), T(keep ? S_BTN_OFF_KEEP : S_BTN_OFF_LOGO));
      add(ROW_INFO, -1, -1, "", T(S_HOLD_OK_NOTE));
      return;
    case SP_BTN_HOLD_OK:
    case SP_BTN_UPDOWN: {
      bool ok = settingsPage == SP_BTN_HOLD_OK;
      add(ROW_BACK, -1, -1, T(ok ? S_SET_HOLD_OK : S_BTN_UPDOWN), "");
      BtnRef now;  // as stored (one that can't run here is still the one chosen), or the default
      String v = ok ? btnHoldOkValue() : cfg::str("buttons.hold_updown");
      if (!btnParse(v.c_str(), now)) btnParse(ok ? BTN_DEF_HOLD_OK : BTN_DEF_HOLD_UPDOWN, now);
      std::vector<BtnRef> all = btnChoices(true);
      for (size_t i = 0; i < all.size(); i++) {
        StrId why;
        bool can = btnCanRun(all[i], &why);
        add(ROW_RADIO, i, -1, btnName(all[i]), can ? btnHint(all[i]) : T(why), all[i] == now, !can);
      }
      if (ok) add(ROW_INFO, -1, -1, "", T(S_HOLD_OK_NOTE));
      return;
    }
    case SP_BTN_MENU: {
      add(ROW_BACK, -1, -1, T(S_OKM_TITLE), "");
      add(ROW_INFO, -1, -1, "", T(S_BTN_MENU_NOTE));
      BtnRef m[BTN_MENU_MAX];
      int n = btnMenuChosen(m);
      std::vector<BtnRef> all = btnChoices(false);
      for (size_t i = 0; i < all.size(); i++) {
        bool on = false;
        for (int j = 0; j < n; j++) on |= m[j] == all[i];
        StrId why;
        bool can = btnCanRun(all[i], &why);
        String sum = all[i].kind == BTN_OFF ? T(S_BTN_MENU_FIXED) : can ? btnHint(all[i]) : T(why);
        add(ROW_SWITCH, i, -1, btnName(all[i]), sum, on, !can);
      }
      return;
    }
    case SP_BTN_OFF_SCREEN:
      add(ROW_BACK, -1, -1, T(S_BTN_OFF_SCREEN), "");
      add(ROW_RADIO, 0, -1, T(S_BTN_OFF_LOGO), T(S_BTN_OFF_LOGO_HINT), !keep);
      add(ROW_RADIO, 1, -1, T(S_BTN_OFF_KEEP), T(S_BTN_OFF_KEEP_HINT), keep);
      return;
    default: return;
  }
}

static bool btnSettingsPage(int page) {
  return page == SP_BUTTONS || page == SP_BTN_HOLD_OK || page == SP_BTN_MENU || page == SP_BTN_UPDOWN || page == SP_BTN_OFF_SCREEN;
}

// A radio or a switch on one of the pickers. One that can't run here can't be chosen (it can be switched off).
static void btnSettingsTap(const ListRow &r) {
  char id[48];
  if (settingsPage == SP_BTN_OFF_SCREEN) {
    btnSet("buttons.off_screen", BTN_OFF_SCREENS[r.id == 1]);
    return settingsOpenPage(SP_BUTTONS);
  }
  if (settingsPage == SP_BTN_HOLD_OK || settingsPage == SP_BTN_UPDOWN) {
    std::vector<BtnRef> all = btnChoices(true);
    if (r.id < 0 || r.id >= (int)all.size()) return render(false);
    if (!btnCanRun(all[r.id])) return beep(1300, 60);
    btnSet(settingsPage == SP_BTN_HOLD_OK ? "buttons.hold_ok" : "buttons.hold_updown", btnId(all[r.id], id, sizeof id));
    return settingsOpenPage(SP_BUTTONS);
  }
  if (settingsPage != SP_BTN_MENU) return;
  std::vector<BtnRef> all = btnChoices(false);
  if (r.id < 0 || r.id >= (int)all.size()) return render(false);
  const BtnRef &c = all[r.id];
  if (c.kind == BTN_OFF) return beep(1300, 60);  // always there
  BtnRef m[BTN_MENU_MAX];
  int n = btnMenuChosen(m), at = -1;
  for (int j = 0; j < n; j++)
    if (m[j] == c) at = j;
  if (at >= 0) {
    for (int j = at; j + 1 < n; j++) m[j] = m[j + 1];
    n--;
  } else {
    if (!btnCanRun(c) || n >= BTN_MENU_MAX) return beep(1300, 60);  // full: one off first (the note says so)
    m[n++] = c;
  }
  String v;
  for (int j = 0; j < n; j++) v += String(j ? "," : "") + btnId(m[j], id, sizeof id);
  btnSet("buttons.menu", v);
  render(false);
}
