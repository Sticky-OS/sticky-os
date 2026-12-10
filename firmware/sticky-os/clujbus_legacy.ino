// ClujBus moved out of the firmware: it's an optional app now (apps/clujbus), on Home only once it's
// installed from Optional apps, like any app. What's left here: the favourites the built-in one kept
// in NVS (bc_area, bc_lines, bc_dir, bc_favonly) go into the app's own saved settings when it's
// installed, so a board that used the built-in one opens it on the same neighbourhood and lines.
//
// The app's "prefs" (apps/clujbus/app.cpp): 16 bytes, the favourite neighbourhood (255 none), the
// favourite lines (13 bytes, a bit each), the direction (0 all, 1 tur, 2 retur), favourite lines only.

static const int BC_OLD_LINE_BYTES = 13;
static bool bcOldRead, bcOldAny;
static uint8_t bcOldPrefs[16];

// The built-in ClujBus's favourites, read once: they no longer change.
static bool clujBusOldFavs() {
  if (bcOldRead) return bcOldAny;
  bcOldRead = true;
  memset(bcOldPrefs, 0, sizeof bcOldPrefs);
  bcOldPrefs[0] = prefs.getUChar("bc_area", 255);
  if (prefs.getBytesLength("bc_lines") == BC_OLD_LINE_BYTES) prefs.getBytes("bc_lines", bcOldPrefs + 1, BC_OLD_LINE_BYTES);
  bcOldPrefs[14] = min<uint8_t>(prefs.getUChar("bc_dir", 0), 2);
  bcOldPrefs[15] = prefs.getBool("bc_favonly", false);
  bcOldAny = bcOldPrefs[0] != 255;
  for (int i = 1; i <= BC_OLD_LINE_BYTES; i++) bcOldAny |= bcOldPrefs[i] != 0;
  return bcOldAny;
}

// An install of the clujbus app with no saved settings of its own: the old favourites become them.
static void clujBusSeedState(const char *id, const String &dir) {
  if (strcmp(id, "clujbus") || !clujBusOldFavs()) return;
  String st = dir + "/.state";
  mkdir(st.c_str(), 0777);
  FILE *f = fopen((st + "/prefs").c_str(), "wb");
  if (!f) return;
  bool ok = fwrite(bcOldPrefs, 1, sizeof bcOldPrefs, f) == sizeof bcOldPrefs;
  fclose(f);
  Serial.printf("clujbus: the built-in app's favourites %s the installed app\n", ok ? "went into" : "couldn't be written to");
}

// Serial: "clujbus": what's left of the built-in app; test builds: "clujbus oldfav <area 0-254|none>"
// sets the built-in app's favourite neighbourhood, as a board that used it would have it.
static void clujBusCommand(const String &arg) {
  if (arg.startsWith("oldfav ") && !strncmp(updVersion(), "dev-", 4)) {
    String v = arg.substring(7);
    v.trim();
    if (v == "none") prefs.remove("bc_area"), prefs.remove("bc_lines");
    else prefs.putUChar("bc_area", (uint8_t)v.toInt());
    bcOldRead = false;
  }
  clujBusOldFavs();
  Serial.printf("clujbus: built in: no (an optional app now); old favourites: %s (area %u); app installed: %s\n",
                bcOldAny ? "yes" : "no", bcOldPrefs[0], sdPkgInstalled("clujbus") ? "yes" : "no");
}
