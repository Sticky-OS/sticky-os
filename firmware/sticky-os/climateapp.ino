// The Climate app: a log of the board's own thermometer (SHT40), a reading
// every five minutes, for days, in a place with no WiFi.
//
// Opened from the home screen it starts by itself, and goes on until Stop:
// in other apps, asleep and turned off too. Asleep, the timer wakes the board
// for each reading, and climateWake() does only that: no screen, no WiFi, back
// to sleep in under a second or so. Meanwhile there's no background refresh,
// and on battery the board goes to sleep after 2 minutes, whatever Settings say.
//
// Each recording is a file of its own, /climate/<start>.bin in the board's
// flash, 12 bytes a reading (climatelog.h); none is ever deleted here. The
// readings' times come from the PCF8563 clock, set from the board's at the
// start: the timer that runs in deep sleep would drift by minutes in a few days.
//
// firmware/tools/climate.py gets the readings as a CSV file, over the cable.
// With climate.mqtt on and a broker set, each reading also goes to the broker,
// climate/<id>/reading, while the board is awake and on WiFi: the ones taken
// asleep go the next time it is (climateMqttTick(), from the net task).

static const uint32_t CLIMATE_EVERY_S = 300;
static const int CLIMATE_FLAT_MV = 3300;        // on battery, no more waking: the cell is empty
static const uint32_t CLIMATE_KEEP = 30000;     // the newest readings a chart is made of: 100 days
static const char *const CLIMATE_DIR = "/climate";

RTC_DATA_ATTR static bool clOn;                 // recording
RTC_DATA_ATTR static uint32_t clEvery, clStart; // seconds between readings; the start, which names the file
RTC_DATA_ATTR static uint32_t clLast;           // the slot of the last reading (climatelog.h)
RTC_DATA_ATTR static uint32_t clWakes, clWakeMs, clFails;  // since the start or a restart, for `climate`
RTC_DATA_ATTR static uint32_t clNap;            // `climate nap`: wakes left until the board starts in full
static i2c_master_dev_handle_t clChip;          // the PCF8563
static ClimateRec *clData;                      // the recording on screen, in PSRAM
static uint32_t clN, clTotal, clDataOf;
static bool clNoTime, clCantSave, clDemo;
static uint32_t clSent;                         // the readings of clStart's file already on the broker
static uint32_t clMqttAt, clMqttGap;            // the last try, and the wait before the next
static uint8_t clMqttFails;
static int clBtnX, clBtnY, clBtnW, clBtnH;

static bool climateOn() { return clOn; }

static String climatePath(uint32_t start) { return String(CLIMATE_DIR) + "/" + String(start) + ".bin"; }

// ---------------------------------------------------------------- the clock

static i2c_master_dev_handle_t climateChip() {
  if (!clChip && sensorBus) clChip = i2cDevice(sensorBus, ADDR_PCF8563);
  return clChip;
}

static bool climateSetChip() {
  uint8_t run[] = {0x00, 0, 0}, set[8] = {0x02};
  climateToChip(time(nullptr), set + 1);
  return climateChip() && i2c_master_transmit(clChip, run, 3, 100) == ESP_OK && i2c_master_transmit(clChip, set, 8, 100) == ESP_OK;
}

static uint32_t climateChipTime() {  // 0: it has none
  uint8_t reg = 0x02, raw[7];
  if (!climateChip() || i2c_master_transmit_receive(clChip, &reg, 1, raw, 7, 100) != ESP_OK) return 0;
  return climateFromChip(raw);
}

// The board's own time set right from the chip's, which the start of the recording set.
static bool climateClock() {
  uint32_t t = climateChipTime();
  if (!t) return false;
  if (labs((long)(t - (uint32_t)time(nullptr))) > 1) {
    timeval tv = {(time_t)t, 0};
    settimeofday(&tv, nullptr);
  }
  return true;
}

// ---------------------------------------------------------------- readings

// The reading that's due, if one is, saved at once.
static bool climateTake(uint32_t early, bool awake) {
  if (!clOn || !timeKnown()) return false;
  uint32_t t = time(nullptr), slot = climateSlot(t, clEvery, early);
  if (!climateDue(slot, clLast)) return false;
  readSensors();
  for (int k = 0; k < 2 && !now.climate; k++) delay(20), readSensors();
  ClimateRec r = {t, CLIMATE_NONE, 0, 0, 0};
  if (now.climate) r.temp = lroundf(now.tempC * 100), r.hum = lroundf(now.humidity * 100);
  if (now.battery) r.mv = min(now.millivolts, (int)CLIMATE_MV);
  int16_t cap;
  if (gaugeWord(0x10, cap)) r.cap = cap;  // as the gauge counts: tenths of a mAh
  if (now.usb) r.mv |= CLIMATE_USB;
  if (awake) r.mv |= CLIMATE_AWAKE;
  clLast = slot;
  File f = LittleFS.open(climatePath(clStart), "a", true);
  bool ok = f && f.write((const uint8_t *)&r, sizeof r) == sizeof r;
  f.close();
  if (!ok) clFails++;
  clCantSave = !ok;
  return true;
}

// Seconds of sleep until the next reading; 0: none to wake for.
static uint32_t climateNext() {
  if (!clOn || (now.battery && !now.usb && now.millivolts < CLIMATE_FLAT_MV)) return 0;
  return climateWait(time(nullptr), clEvery, clLast);
}

// At the very start of setup(): woken by the timer for a reading, that's all the board does.
static void climateWake() {
  if (!clOn || esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER) return;
  sensorBus = i2cBus(I2C_NUM_1, PIN_SENSOR_SDA, PIN_SENSOR_SCL);
  if (sensorBus) {
    sht40 = i2cDevice(sensorBus, ADDR_SHT40);
    gauge = i2cDevice(sensorBus, ADDR_BQ27220);
  }
  climateClock();
  LittleFS.begin(false);  // never formats: that would take the readings with it
  climateTake(climateEarly(clEvery), false);
  LittleFS.end();
  clWakes++;
  if (clNap && !--clNap) return;
  sleepPins(rtcOff);
  uint32_t wait = climateNext();
  if (wait) esp_sleep_enable_timer_wakeup(wait * 1000000ULL);
  gpio_deep_sleep_hold_en();
  clWakeMs = millis();
  esp_deep_sleep_start();
}

// Any other start, once the flash is mounted: a recording goes on, after a crash or a flat battery too.
static void climateBegin() {
  bool asleep = esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_UNDEFINED;  // RTC memory kept
  if (!asleep) {
    clOn = prefs.getBool("clm_on", false);
    clEvery = prefs.getUInt("clm_every", CLIMATE_EVERY_S);
    clStart = prefs.getUInt("clm_start", 0);
    clLast = 0;
    File f = clOn ? LittleFS.open(climatePath(clStart), "r") : File();
    ClimateRec r;
    if (f && f.size() >= sizeof r && f.seek(f.size() / sizeof r * sizeof r - sizeof r) && f.read((uint8_t *)&r, sizeof r) == sizeof r)
      clLast = climateSlot(r.at, clEvery, climateEarly(clEvery));
  }
  clSent = prefs.getUInt("clm_sent", 0);
  if (!clOn) return;
  if (!asleep && !cfg::isSet("device.timezone")) {  // the zone came from the internet, which may not be there now
    setenv("TZ", prefs.getString("clm_tz", getenv("TZ")).c_str(), 1);
    tzset();
  }
  bool chip = climateClock();
  Serial.printf("climate: recording goes on, every %lu s, clock chip %s\n", (unsigned long)clEvery, chip ? "ok" : "has no time");
}

// Awake: once a second, from loop().
static void climateLoop() {
  if (!climateTake(0, true)) return;
  if (netUp()) climateSetChip();  // the internet's time, while there is one
  Serial.printf("climate: %.2f C, %.1f %%%s\n", now.tempC, now.humidity, clCantSave ? ", NOT SAVED" : "");
  if (screen == SCREEN_APP && app == APP_CLIMATE) render(false);
}

static void climateStart(uint32_t every = CLIMATE_EVERY_S) {
  clNoTime = !timeKnown();
  if (clNoTime) return;
  bool chip = climateSetChip();
  clOn = true, clEvery = every, clStart = time(nullptr), clLast = clWakes = clFails = clSent = 0;
  prefs.putBool("clm_on", true);
  prefs.putUInt("clm_sent", 0);
  prefs.putUInt("clm_every", clEvery);
  prefs.putUInt("clm_start", clStart);
  prefs.putString("clm_tz", getenv("TZ"));
  Serial.printf("climate: recording %lu, every %lu s, clock chip %s\n", (unsigned long)clStart, (unsigned long)clEvery, chip ? "set" : "MISSING");
  climateTake(0, true);
}

static void climateStop() {
  clOn = false;
  prefs.putBool("clm_on", false);
  Serial.println("climate: stopped");
}

// The made-up days gone: the log's own again, read afresh (no recording has this start).
static void climateDemoOff() {
  if (clDemo) clDemo = false, clDataOf = UINT32_MAX;
}

// Opened from the home screen it records; but a recording that was stopped stays up, to look at.
static void climateOpen(bool fromHome) {
  climateDemoOff();
  clNoTime = false;
  if (fromHome && !clOn && !LittleFS.exists(climatePath(clStart))) climateStart();
}

// ---------------------------------------------------------------- the broker

// From the net task, with WiFi up: the readings not yet on the broker, 50 at a time; a
// recording that was stopped too, until all of it is there. A broker that fails waits longer each time.
static void climateMqttTick() {
  if (!clStart || !cfg::flag("climate.mqtt") || !cfg::str("mqtt.host").length()) return;
  if (clMqttAt && millis() - clMqttAt < clMqttGap) return;
  uint32_t start = clStart;
  File f = LittleFS.open(climatePath(start), "r");
  uint32_t n = f ? f.size() / sizeof(ClimateRec) : 0;
  if (clSent > n) clSent = 0;  // another file under the same name: send it all
  if (clSent >= n) return;
  static const int BATCH = 50;
  ClimateRec batch[BATCH];
  int k = f.seek(clSent * sizeof(ClimateRec)) ? f.read((uint8_t *)batch, min<uint32_t>(n - clSent, BATCH) * sizeof(ClimateRec)) / sizeof(ClimateRec) : 0;
  f.close();
  if (k <= 0) return;
  String why;
  clMqttAt = millis();
  bool ok = publishClimate(start, batch, k, why);
  if (start != clStart) return;  // a new recording began meanwhile: it starts from 0
  clMqttFails = ok ? 0 : min<uint8_t>(clMqttFails + 1, 6);
  clMqttGap = ok ? 0 : backoffMs(clMqttFails);
  if (ok) {
    clSent += k;
    prefs.putUInt("clm_sent", clSent);
  }
  Serial.printf("climate: %d readings %s the broker%s%s (%lu of %lu there)\n", k, ok ? "sent to" : "NOT sent to", ok ? "" : ": ", why.c_str(),
                (unsigned long)clSent, (unsigned long)n);
}

// ---------------------------------------------------------------- the screen

static void climateLoad() {
  File f = LittleFS.open(climatePath(clStart), "r");
  uint32_t n = f ? f.size() / sizeof(ClimateRec) : 0;
  if (clDataOf == clStart && n == clTotal) return;
  if (!clData) clData = (ClimateRec *)heap_caps_malloc(CLIMATE_KEEP * sizeof(ClimateRec), MALLOC_CAP_SPIRAM);
  clDataOf = clStart, clTotal = n, clN = 0;
  if (!clData || !n) return;
  clN = min(n, CLIMATE_KEEP);
  f.seek((n - clN) * sizeof(ClimateRec));
  clN = f.read((uint8_t *)clData, clN * sizeof(ClimateRec)) / sizeof(ClimateRec);
}

// Local time as if it were UTC, to find round hours and midnights.
static uint32_t climateLocal(time_t t) {
  struct tm l = *localtime(&t);
  return climateUtc(l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, l.tm_hour, l.tm_min, l.tm_sec);
}

// One chart: the temperature or the humidity, its least and most in the title, a scale on the left.
static void climateChart(int x, int y, int w, int h, bool hum, bool hours) {
  auto value = [&](const ClimateRec &r) -> int { return hum ? r.hum : lroundf(shownTemp(r.temp / 100.0f) * 100); };
  int lo = INT_MAX, hi = INT_MIN;
  for (uint32_t k = 0; k < clN; k++)
    if (clData[k].temp != CLIMATE_NONE) lo = min(lo, value(clData[k])), hi = max(hi, value(clData[k]));
  if (lo > hi) return;
  int from, to;
  if (hum) climateScale(lo, hi, 500, 1000, from, to);
  else climateScale(lo, hi, 100, 200, from, to);

  char a[12], b[12], title[96];
  snprintf(a, sizeof a, "%.*f", hum ? 0 : 1, lo / 100.0), snprintf(b, sizeof b, "%.*f", hum ? 0 : 1, hi / 100.0);
  decimalFix(a), decimalFix(b);
  snprintf(title, sizeof title, "%s: %s ... %s%s", T(hum ? S_CLM_HUMIDITY : S_SET_TEMPERATURE), a, b, hum ? "%" : "");
  if (hum) text(x, y + 18, &FreeSansBold12pt7b, title);
  else {
    snprintf(title, sizeof title, "%s: %s ... ", T(S_SET_TEMPERATURE), a);
    text(x, y + 18, &FreeSansBold12pt7b, title);
    tempText(canvas->getCursorX(), y + 18, &FreeSansBold12pt7b, hi / 100.0f, 1, tempUnit());
  }

  const int left = x + 44, top = y + 32, pw = w - 44, ph = h - 32;
  canvas->drawRect(left, top, pw, ph, INK);
  for (int end = 0; end < 2; end++) {
    snprintf(a, sizeof a, "%d", (end ? to : from) / 100);
    textRight(left - 6, end ? top + 12 : top + ph, &FreeSans9pt7b, a);
  }
  for (int k = 1; k < 4; k++)
    for (int dx = 4; dx < pw; dx += 8) canvas->drawPixel(left + dx, top + ph * k / 4, INK);

  uint32_t t0 = clData[0].at, t1 = max(clData[clN - 1].at, t0 + 60), span = t1 - t0;
  uint32_t step = climateTick(span, pw / 85), l0 = climateLocal(t0);
  struct { int x, w; char s[24]; } mark[16];  // w < 0: pushed off its line to stay inside the chart
  int marks = 0;
  for (uint32_t l = (l0 / step + 1) * step; l < l0 + span; l += step) {
    int tx = left + (int)((uint64_t)(l - l0) * (pw - 1) / span);
    for (int dy = 4; dy < ph; dy += 6) canvas->drawPixel(tx, top + dy, INK);
    if (!hours || marks == 16) continue;
    time_t at = t0 + (l - l0);
    struct tm tm = *localtime(&at);
    char label[24];
    tStrftime(label, sizeof label, l % 86400 ? "%H:%M" : "%e %b", &tm);
    auto &m = mark[marks++];
    utf8Copy(m.s, label + (label[0] == ' '), sizeof m.s);
    int lw = textW(&FreeSans9pt7b, m.s), lx = tx - lw / 2;
    m.x = constrain(lx, left, left + pw - lw), m.w = m.x == lx ? lw : -lw;
  }
  // The lines are 85 px apart at least, so only a label pushed in at an end can meet its neighbour: then it's left out.
  for (int k = 0; k < marks; k++) {
    bool near = (k > 0 && mark[k].x < mark[k - 1].x + abs(mark[k - 1].w) + 8) || (k + 1 < marks && mark[k + 1].x < mark[k].x + abs(mark[k].w) + 8);
    if (mark[k].w > 0 || !near) text(mark[k].x, top + ph + 18, &FreeSans9pt7b, mark[k].s);
  }

  int px = 0, py = 0;
  uint32_t pat = 0;
  for (uint32_t k = 0; k < clN; k++) {
    const ClimateRec &r = clData[k];
    if (r.temp == CLIMATE_NONE || r.at < t0 || r.at > t1) continue;
    int cx = left + 1 + (int)((uint64_t)(r.at - t0) * (pw - 4) / span);
    int cy = top + ph - 3 - (int)((int64_t)(value(r) - from) * (ph - 5) / (to - from));
    if (pat && r.at - pat <= 3 * max(clEvery, (uint32_t)60)) {  // a longer gap stays a gap
      canvas->drawLine(px, py, cx, cy, INK);
      canvas->drawLine(px, py + 1, cx, cy + 1, INK);
    } else canvas->fillRect(cx, cy, 2, 2, INK);
    px = cx, py = cy, pat = r.at;
  }
}

static void drawClimate() {
  if (!clDemo) climateLoad();
  // The reading now, large, and the button.
  clBtnW = TALL ? W - 48 : 220, clBtnH = 50;
  clBtnX = W - 24 - clBtnW, clBtnY = TALL ? H - 70 : BODY_Y + 12;
  pillButton(clBtnX, clBtnY, clBtnW, clBtnH, T(clOn || clDemo ? S_TIMER_STOP : S_CLM_NEW), !clOn && !clDemo, &FreeSansBold12pt7b);
  int y = BODY_Y + 46;
  if (now.climate || clDemo) {  // the demo's: its last reading
    float tc = clDemo ? clData[clN - 1].temp / 100.0f : now.tempC, rh = clDemo ? clData[clN - 1].hum / 100.0f : now.humidity;
    int x = tempText(24, y, &FreeSansBold24pt7b, shownTemp(tc), 1, tempUnit());
    char hum[12];
    snprintf(hum, sizeof hum, "%.0f%%", rh);
    text(x + 36, y, &FreeSansBold24pt7b, hum);
  }
  // Is it recording, how much there is.
  char line[96], since[48];
  if (clDemo) snprintf(line, sizeof line, "%s", TF(S_CLM_ON, 5).c_str());
  else if (clOn) snprintf(line, sizeof line, clEvery % 60 ? "%s (%lu s)" : "%s", TF(S_CLM_ON, (int)(clEvery / 60)).c_str(), (unsigned long)clEvery);
  else snprintf(line, sizeof line, "%s", T(S_CLM_OFF));
  text(24, y + 40, &FreeSansBold12pt7b, line);
  if (clN) {
    time_t at = clData[0].at;
    struct tm tm = *localtime(&at);
    tStrftime(since, sizeof since, T(S_CLM_SINCE), &tm);
    String count = TP(S_CLM_N, clTotal) + " " + since;
    if (TALL) text(24, y + 68, &FreeSans12pt7b, count.c_str());
    else textRight(W - 24, y + 40, &FreeSans12pt7b, count.c_str());
  }
  int top = y + (TALL ? 88 : 58), bottom = (TALL ? clBtnY - 14 : H) - 30;
  const char *say = clNoTime ? T(S_CLM_NO_TIME) : clCantSave ? T(S_CLM_CANT_SAVE) : clOn && clN < 3 ? T(S_CLM_LEAVE) : !clN ? T(S_CLM_ABOUT) : nullptr;
  if (say) {
    for (const String &l : wrapped(&FreeSans18pt7b, say, W - 48)) text(24, top += 40, &FreeSans18pt7b, l.c_str());
    if (clN < 3 || clNoTime || clCantSave) return;
  }
  int h = (bottom - top - 12) / 2;
  climateChart(24, top, W - 48, h, false, false);
  climateChart(24, top + h + 12, W - 48, h, true, true);
}

static void climateTap(int x, int y) {
  if (x < clBtnX || x > clBtnX + clBtnW || y < clBtnY - 8 || y > clBtnY + clBtnH + 8) return;
  beep(2600, 25);
  climateDemoOff();
  if (clOn) climateStop();
  else climateStart();
  render(true);
}

static void climateIcon(int cx, int cy, int s, int t) {  // a thermometer, with its marks
  int r = s * 17 / 100, w = s * 11 / 100, x = cx - s / 8, bulb = cy + s * 30 / 100;
  canvas->fillRoundRect(x - w - 1, cy - s / 2, 2 * w + 3, s * 80 / 100, w, INK);
  canvas->fillCircle(x, bulb, r + t / 2, INK);
  canvas->fillRoundRect(x - w + t - 1, cy - s / 2 + t, 2 * (w - t) + 3, s * 80 / 100 - t, max(1, w - t), PAPER);
  canvas->fillCircle(x, bulb, r - t / 2, PAPER);
  canvas->fillCircle(x, bulb, max(2, r - t - 1), INK);
  canvas->fillRect(x - 1, cy - s / 10, 3, bulb - cy + s / 10, INK);
  for (int k = 0; k < 4; k++) canvas->fillRect(x + w + t + 2, cy - s * 42 / 100 + k * s * 15 / 100, s * (k % 2 ? 14 : 22) / 100, t, INK);
}

// ---------------------------------------------------------------- over the cable

//   climate                 what it's doing
//   climate start [secs]    a new recording (every 300 s)
//   climate stop
//   climate nap <n> [off]   asleep (or turned off) for n readings, then a start in full: a test with nobody at the buttons
//   climate list            every recording: its start, how many readings
//   climate dump [start]    one as CSV (the newest)
//   climate rm <start>      one deleted
//   climate demo [off]      five made-up days on the screen, to look at the charts (nothing is saved);
//                           they stay until the app is opened again, its button tapped, or "demo off"
static void climateCommand(String rest) {
  rest.trim();
  if (rest.startsWith("start")) {
    uint32_t every = rest.substring(5).toInt();
    climateStart(every >= 10 ? every : CLIMATE_EVERY_S);
    if (clNoTime) Serial.println("climate: the board doesn't know the time");
  } else if (rest == "stop") climateStop();
  else if (rest.startsWith("nap ") && clOn) {
    clNap = max(1L, rest.substring(4).toInt());
    rtcOff = rest.endsWith(" off");
    deepSleep(!rtcOff, rtcOff);
  }
  else if (rest == "list") {
    File dir = LittleFS.open(CLIMATE_DIR);
    for (File f = dir ? dir.openNextFile() : File(); f; f = dir.openNextFile())
      Serial.printf("climate: %s %u\n", String(f.name()).substring(0, String(f.name()).indexOf('.')).c_str(), (unsigned)(f.size() / sizeof(ClimateRec)));
    Serial.println("climate: END");
  } else if (rest.startsWith("dump")) {
    uint32_t start = rest.length() > 5 ? strtoul(rest.c_str() + 5, nullptr, 10) : clStart;
    File f = LittleFS.open(climatePath(start), "r");
    Serial.println("CLIMATE time,utc,temperature_c,humidity_pct,battery_v,battery_mah,usb,awake");
    ClimateRec r;
    while (f && f.read((uint8_t *)&r, sizeof r) == sizeof r) {
      time_t at = r.at;
      char when[24], measured[24] = ",";
      strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&at));
      if (r.temp != CLIMATE_NONE) snprintf(measured, sizeof measured, "%.2f,%.1f", r.temp / 100.0, r.hum / 100.0);
      Serial.printf("%s,%lu,%s,%.3f,%.1f,%d,%d\n", when, (unsigned long)r.at, measured, (r.mv & CLIMATE_MV) / 1000.0, r.cap / 10.0,
                    !!(r.mv & CLIMATE_USB), !!(r.mv & CLIMATE_AWAKE));
    }
    Serial.println("CLIMATE END");
  } else if (rest == "demo off") {
    climateDemoOff();
    if (screen == SCREEN_APP && app == APP_CLIMATE) render(true);
  } else if (rest == "demo") {
    if (!clData) clData = (ClimateRec *)heap_caps_malloc(CLIMATE_KEEP * sizeof(ClimateRec), MALLOC_CAP_SPIRAM);
    if (!clData) return;
    clDemo = true, clN = clTotal = 1440;
    for (uint32_t k = 0; k < clN; k++) {
      float day = (k * 300 + (uint32_t)time(nullptr) % 86400) / 86400.0f * 2 * PI;
      clData[k] = {(uint32_t)time(nullptr) - (clN - k) * 300, (int16_t)(1650 + 240 * sinf(day - 2) + k / 12 + random(12)),
                   (uint16_t)(6100 - 520 * sinf(day - 2.4f) + random(60)), 4000, 7000};
    }
    screen = SCREEN_APP, app = APP_CLIMATE;
    render(true);
  } else if (rest.startsWith("rm ")) {
    uint32_t start = strtoul(rest.c_str() + 3, nullptr, 10);
    if (clOn && start == clStart) Serial.println("climate: it's recording, stop it first");
    else Serial.printf("climate: %s\n", LittleFS.remove(climatePath(start)) ? "deleted" : "no such recording");
  } else {
    Serial.printf("climate: %s, every %lu s, recording %lu, next reading in %lu s; %lu wakes, the last one %lu ms, %lu not saved; clock chip %s\n",
                  clOn ? "on" : "off", (unsigned long)clEvery, (unsigned long)clStart, (unsigned long)climateNext(), (unsigned long)clWakes,
                  (unsigned long)clWakeMs, (unsigned long)clFails, climateChipTime() ? "ok" : "has no time");
  }
}
