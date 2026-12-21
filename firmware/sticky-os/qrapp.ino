// The QR codes app: Guest WiFi QR and up to 6 arbitrary website / URL / text
// QR cards, set from the setup app (qr.wifi_ssid, qr.wifi_pass, qr.wifi_auth,
// qr.wifi_hidden, qr.cards).
//
// Starts hidden on the home screen until Guest WiFi or at least one QR card is
// configured (same behaviour as Bus). The WiFi password is never displayed on
// screen or printed on the serial port.
//
//   swipe left / right, up / down   next / previous card (when multiple cards)
//   UP / DOWN, OK                   next / previous card (OK: next)
//   tap Prev / Next buttons         previous / next card
//   double-tap                      full-screen QR (no status bar, edge to edge)

struct QrEntry {
  bool isWifi;
  bool isOpen;
  char title[64];
  char sub[QR_CARD_PAYLOAD_MAX + 1];
  char payload[QR_WIFI_PAYLOAD_MAX + 1];
};

static const int QR_MAX_ENTRIES = QR_MAX_CARDS + 2;  // Tailscale login + Guest WiFi + up to 6 cards
RTC_DATA_ATTR static int qrShown;                    // which card is on screen, kept across deep sleep
static QrEntry *qrEntries;                           // PSRAM (~3.8 KB): built on draw
static QrCard *qrCardScratch;                        // PSRAM (~1.4 KB): card parse scratch
static QrCode *qrMatrix;                             // PSRAM (~420 B): encoded matrix
static bool qrDemoOn;
static int qrPrevX, qrPrevY, qrPrevW, qrPrevH;
static int qrNextX, qrNextY, qrNextW, qrNextH;

static void qrBegin() {
  qrEntries = (QrEntry *)heap_caps_calloc(QR_MAX_ENTRIES, sizeof(QrEntry), MALLOC_CAP_SPIRAM);
  if (!qrEntries) qrEntries = (QrEntry *)calloc(QR_MAX_ENTRIES, sizeof(QrEntry));
  qrCardScratch = (QrCard *)heap_caps_calloc(QR_MAX_CARDS, sizeof(QrCard), MALLOC_CAP_SPIRAM);
  if (!qrCardScratch) qrCardScratch = (QrCard *)calloc(QR_MAX_CARDS, sizeof(QrCard));
  qrMatrix = (QrCode *)heap_caps_calloc(1, sizeof(QrCode), MALLOC_CAP_SPIRAM);
  if (!qrMatrix) qrMatrix = (QrCode *)calloc(1, sizeof(QrCode));
}

// Extracts a short readable host from an http(s):// URL for unlabelled cards.
static void qrUrlHost(const char *url, char *out, size_t outCap) {
  out[0] = '\0';
  const char *p = url;
  if (!strncmp(p, "https://", 8)) p += 8;
  else if (!strncmp(p, "http://", 7)) p += 7;
  else return;
  size_t len = 0;
  while (p[len] && p[len] != '/' && p[len] != '?' && p[len] != '#' && len + 1 < outCap) len++;
  if (!len) return;
  memcpy(out, p, len);
  out[len] = '\0';
}

// True when Guest WiFi or at least one custom QR card is configured.
static bool qrConfigured() {
  char ts[QR_CARD_PAYLOAD_MAX + 1];
  if (tsLoginUrl(ts, sizeof ts)) return true;  // Tailscale waits for a login (tailscale.h)
  if (cfg::str("qr.wifi_ssid").length() > 0) return true;
  QrCard one;
  return qrParseCards(cfg::str("qr.cards").c_str(), &one, 1) > 0;
}

// Builds the current list of QR cards (demo mode: non-private sample cards).
static int qrBuildEntries() {
  if (!qrEntries) return 0;
  int n = 0;
  if (qrDemoOn) {
    QrEntry &w = qrEntries[n++];
    memset(&w, 0, sizeof w);
    w.isWifi = true;
    w.isOpen = false;
    strlcpy(w.title, T(S_QR_GUEST_WIFI), sizeof w.title);
    strlcpy(w.sub, "Guest-WiFi", sizeof w.sub);
    qrWifiPayload("Guest-WiFi", "welcome-sticky", "WPA", false, w.payload, sizeof w.payload);

    QrEntry &u = qrEntries[n++];
    memset(&u, 0, sizeof u);
    strlcpy(u.title, "Sticky OS", sizeof u.title);
    strlcpy(u.sub, "https://stickyos.org", sizeof u.sub);
    strlcpy(u.payload, "https://stickyos.org", sizeof u.payload);

    QrEntry &t = qrEntries[n++];
    memset(&t, 0, sizeof t);
    strlcpy(t.title, "House note", sizeof t.title);
    strlcpy(t.sub, "Coffee beans are in the top cupboard.", sizeof t.sub);
    strlcpy(t.payload, "Coffee beans are in the top cupboard.", sizeof t.payload);
    return n;
  }

  // Tailscale waiting for a login (tailscale.enabled, no auth key): its link first.
  {
    QrEntry &t = qrEntries[n];
    memset(&t, 0, sizeof t);
    if (tsLoginUrl(t.payload, QR_CARD_PAYLOAD_MAX + 1)) {
      strlcpy(t.title, T(S_QR_TAILSCALE), sizeof t.title);
      strlcpy(t.sub, t.payload, sizeof t.sub);
      n++;
    }
  }

  String ssid = cfg::str("qr.wifi_ssid");
  if (ssid.length() > 0) {
    String pass = cfg::str("qr.wifi_pass");
    String auth = cfg::str("qr.wifi_auth");
    bool hidden = cfg::flag("qr.wifi_hidden");
    QrEntry &w = qrEntries[n];
    memset(&w, 0, sizeof w);
    if (qrWifiPayload(ssid.c_str(), pass.c_str(), auth.c_str(), hidden, w.payload, sizeof w.payload)) {
      w.isWifi = true;
      w.isOpen = (auth == "nopass");
      strlcpy(w.title, T(S_QR_GUEST_WIFI), sizeof w.title);
      strlcpy(w.sub, ssid.c_str(), sizeof w.sub);
      n++;
    }
  }

  if (qrCardScratch) {
    String raw = cfg::str("qr.cards");
    int count = qrParseCards(raw.c_str(), qrCardScratch, QR_MAX_CARDS);
    for (int i = 0; i < count && n < QR_MAX_ENTRIES; i++) {
      QrEntry &e = qrEntries[n++];
      memset(&e, 0, sizeof e);
      strlcpy(e.payload, qrCardScratch[i].payload, sizeof e.payload);
      strlcpy(e.sub, qrCardScratch[i].payload, sizeof e.sub);
      if (qrCardScratch[i].label[0]) {
        strlcpy(e.title, qrCardScratch[i].label, sizeof e.title);
      } else {
        char host[64];
        qrUrlHost(qrCardScratch[i].payload, host, sizeof host);
        strlcpy(e.title, host[0] ? host : T(S_QR_CARD_DEFAULT), sizeof e.title);
      }
    }
  }
  return n;
}

static int qrCardCount() { return qrBuildEntries(); }
static bool qrOnFirst() { return qrShown == 0; }
static void qrShowFirst() { qrShown = 0; }  // the first card: the Tailscale login when there is one

// Draws a QrCode sharply into the white square (x, y, side, side) using exact
// integer module scaling and at least 4 modules of white quiet zone per side.
static void qrDrawMatrix(int x, int y, int side, const QrCode &qr) {
  canvas->fillRect(x, y, side, side, PAPER);
  if (!qr.ok()) return;
  int totalMods = qr.size + 8;  // >= 4 modules of quiet zone on every side
  int mod = max(1, side / totalMods);
  int px = qr.size * mod;
  int ox = x + (side - px) / 2;
  int oy = y + (side - px) / 2;
  for (int my = 0; my < qr.size; my++) {
    for (int mx = 0; mx < qr.size; mx++) {
      if (qr.get(mx, my)) canvas->fillRect(ox + mx * mod, oy + my * mod, mod, mod, INK);
    }
  }
}

// Wraps text that may be a long spaceless URL cleanly into at most `maxLines` lines.
static std::vector<String> qrWrapText(const GFXfont *font, const String &s, int width, int maxLines) {
  std::vector<String> out;
  if (!s.length() || maxLines <= 0) return out;
  if (s.indexOf(' ') >= 0) {
    auto lines = wrapped(font, s, width);
    for (size_t i = 0; i < lines.size() && (int)out.size() < maxLines; i++) {
      if ((int)i == maxLines - 1 && lines.size() > (size_t)maxLines)
        out.push_back(fitted(font, lines[i] + "...", width));
      else
        out.push_back(fitted(font, lines[i], width));
    }
    return out;
  }
  // No spaces (e.g. a URL): split cleanly at character/slash boundaries across lines.
  String rest = s;
  while (rest.length() && (int)out.size() < maxLines) {
    if (textW(font, rest.c_str()) <= width || (int)out.size() == maxLines - 1) {
      out.push_back(fitted(font, rest, width));
      break;
    }
    int cut = rest.length();
    while (cut > 1 && textW(font, rest.substring(0, cut).c_str()) > width) {
      cut--;
      while (cut > 1 && (rest[cut] & 0xC0) == 0x80) cut--;  // stay on UTF-8 boundary
    }
    // Prefer breaking after '/' or '?' or '-' if one is in the second half of the line.
    int nice = -1;
    for (int k = cut - 1; k > cut / 2; k--) {
      char c = rest[k];
      if (c == '/' || c == '?' || c == '&' || c == '-' || c == '.') { nice = k + 1; break; }
    }
    if (nice > 0 && nice < cut) cut = nice;
    out.push_back(rest.substring(0, cut));
    rest = rest.substring(cut);
  }
  return out;
}

static void qrDrawNavButtons(int x, int y, int w, int h, int idx, int count) {
  const int btnW = min(96, (w - 84) / 2);
  qrPrevX = x, qrPrevY = y, qrPrevW = btnW, qrPrevH = h;
  qrNextX = x + w - btnW, qrNextY = y, qrNextW = btnW, qrNextH = h;
  pillButton(qrPrevX, qrPrevY, qrPrevW, qrPrevH, T(S_QR_PREV), false, &FreeSansBold9pt7b);
  pillButton(qrNextX, qrNextY, qrNextW, qrNextH, T(S_QR_NEXT), false, &FreeSansBold9pt7b);
  char page[16];
  snprintf(page, sizeof page, "%d / %d", idx + 1, count);
  textCentre(x + w / 2, y + h / 2 + 7, &FreeSansBold12pt7b, page);
}

static void drawQrApp() {
  qrPrevX = qrPrevY = qrNextX = qrNextY = 10000;
  qrPrevW = qrPrevH = qrNextW = qrNextH = 0;

  int count = qrBuildEntries();
  if (!count) return drawSetupHint(T(S_QR_SETUP_TITLE), T(S_QR_SETUP));
  int idx = qrShown = ((qrShown % count) + count) % count;
  const QrEntry &e = qrEntries[idx];

  bool encoded = qrMatrix && qrEncodeAuto(e.payload, *qrMatrix);
  bool full = fullScreenOn();

  // ---- Full-screen mode: edge-to-edge QR + crisp title/subtitle, no status bar or buttons.
  if (full) {
    char page[16];
    snprintf(page, sizeof page, "%d / %d", idx + 1, count);

    if (!TALL) {
      // Landscape 800x480: giant 456x456 QR on the left, clean info centred on the right.
      const int side = 456, qx = 12, qy = 12;
      if (encoded) qrDrawMatrix(qx, qy, side, *qrMatrix);
      else textCentre(qx + side / 2, qy + side / 2, &FreeSansBold12pt7b, T(S_QR_ERR));

      const int ix = qx + side + 20, iw = W - ix - 24;
      const GFXfont *tf = textW(&FreeSansBold24pt7b, e.title) <= iw ? &FreeSansBold24pt7b : &FreeSansBold18pt7b;
      int tStep = (tf == &FreeSansBold24pt7b) ? 48 : 38;
      auto tLines = qrWrapText(tf, e.title, iw, 2);
      auto sLines = qrWrapText(&FreeSans12pt7b, e.sub, iw, 4);

      int extraH = e.isWifi ? 34 : 0;
      int blockH = extraH + (int)tLines.size() * tStep + 14 + (int)sLines.size() * 30 + (e.isOpen ? 28 : 0);
      int y = max(48, (H - blockH) / 2);
      if (e.isWifi) {
        wifiIcon(ix, y, 4);
        text(ix + 40, y + 17, &FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
        y += 42;
      }
      for (const String &l : tLines) { text(ix, y + tStep - 12, tf, l.c_str()); y += tStep; }
      y += 12;
      for (const String &l : sLines) { text(ix, y + 20, &FreeSans12pt7b, l.c_str()); y += 30; }
      if (e.isOpen) text(ix, y + 22, &FreeSans9pt7b, T(S_QR_OPEN));
      if (count > 1) textRight(W - 20, H - 16, &FreeSansBold9pt7b, page);
      return;
    }

    // Portrait 480x800: giant 456x456 QR below sleep-moon clearance (y=48), crisp text below.
    const int side = 456, qx = (W - side) / 2, qy = 48;
    if (encoded) qrDrawMatrix(qx, qy, side, *qrMatrix);
    else textCentre(W / 2, qy + side / 2, &FreeSansBold12pt7b, T(S_QR_ERR));

    const int iw = W - 48;
    const GFXfont *tf = textW(&FreeSansBold24pt7b, e.title) <= iw ? &FreeSansBold24pt7b : &FreeSansBold18pt7b;
    int tStep = (tf == &FreeSansBold24pt7b) ? 46 : 38;
    auto tLines = qrWrapText(tf, e.title, iw, 2);
    auto sLines = qrWrapText(&FreeSans12pt7b, e.sub, iw, 3);

    int y = qy + side + 36;
    if (e.isWifi) {
      int tw = textW(&FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
      int sx = (W - (38 + tw)) / 2;
      wifiIcon(sx, y - 18, 4);
      text(sx + 38, y - 1, &FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
      y += 32;
    }
    for (const String &l : tLines) { textCentre(W / 2, y + tStep - 16, tf, l.c_str()); y += tStep; }
    y += 10;
    for (const String &l : sLines) { textCentre(W / 2, y + 18, &FreeSans12pt7b, l.c_str()); y += 30; }
    if (e.isOpen) textCentre(W / 2, y + 20, &FreeSans9pt7b, T(S_QR_OPEN));
    if (count > 1) textCentre(W / 2, H - 18, &FreeSansBold9pt7b, page);
    return;
  }

  // ---- Normal mode (with status bar)
  if (!TALL) {
    // Landscape 800x480: 408x408 QR on the left, details + prev/next on the right.
    const int side = 408, qx = 20, qy = BODY_Y + 14;
    if (encoded) qrDrawMatrix(qx, qy, side, *qrMatrix);
    else textCentre(qx + side / 2, qy + side / 2, &FreeSansBold12pt7b, T(S_QR_ERR));

    const int ix = qx + side + 24, iw = W - ix - 24;
    int y = BODY_Y + 34;
    if (e.isWifi) {
      wifiIcon(ix, y - 14, 4);
      text(ix + 40, y + 3, &FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
      y += 38;
    }
    const GFXfont *tf = textW(&FreeSansBold18pt7b, e.title) <= iw ? &FreeSansBold18pt7b : &FreeSansBold12pt7b;
    int tStep = (tf == &FreeSansBold18pt7b) ? 38 : 28;
    auto tLines = qrWrapText(tf, e.title, iw, 2);
    for (const String &l : tLines) { text(ix, y + tStep - 10, tf, l.c_str()); y += tStep; }
    y += 12;

    int navTop = count > 1 ? (H - (settings.fullTried ? 64 : 84)) : (H - (settings.fullTried ? 24 : 44));
    int maxSub = max(1, (navTop - y - (e.isOpen ? 28 : 8)) / 28);
    auto sLines = qrWrapText(&FreeSans12pt7b, e.sub, iw, min(5, maxSub));
    for (const String &l : sLines) { text(ix, y + 18, &FreeSans12pt7b, l.c_str()); y += 28; }
    if (e.isOpen && y + 24 < navTop) text(ix, y + 20, &FreeSans9pt7b, T(S_QR_OPEN));

    if (count > 1) qrDrawNavButtons(ix, navTop, iw, 46, idx, count);
    if (!settings.fullTried) textCentre(ix + iw / 2, H - 12, &FreeSans9pt7b, fitted(&FreeSans9pt7b, T(S_QR_FULL_HINT), iw).c_str());
    return;
  }

  // Portrait 480x800: 440x440 QR on top, details + prev/next below.
  const int side = 440, qx = (W - side) / 2, qy = BODY_Y + 16;
  if (encoded) qrDrawMatrix(qx, qy, side, *qrMatrix);
  else textCentre(W / 2, qy + side / 2, &FreeSansBold12pt7b, T(S_QR_ERR));

  const int ix = 24, iw = W - 48;
  int y = qy + side + 26;
  if (e.isWifi) {
    int tw = textW(&FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
    int sx = (W - (38 + tw)) / 2;
    wifiIcon(sx, y - 16, 4);
    text(sx + 38, y + 1, &FreeSansBold9pt7b, T(S_QR_SCAN_WIFI));
    y += 28;
  }
  const GFXfont *tf = textW(&FreeSansBold18pt7b, e.title) <= iw ? &FreeSansBold18pt7b : &FreeSansBold12pt7b;
  int tStep = (tf == &FreeSansBold18pt7b) ? 36 : 28;
  auto tLines = qrWrapText(tf, e.title, iw, 2);
  for (const String &l : tLines) { textCentre(W / 2, y + tStep - 12, tf, l.c_str()); y += tStep; }
  y += 8;

  int navTop = count > 1 ? (H - (settings.fullTried ? 66 : 88)) : (H - (settings.fullTried ? 24 : 44));
  int maxSub = max(1, (navTop - y - (e.isOpen ? 26 : 8)) / 28);
  auto sLines = qrWrapText(&FreeSans12pt7b, e.sub, iw, min(3, maxSub));
  for (const String &l : sLines) { textCentre(W / 2, y + 18, &FreeSans12pt7b, l.c_str()); y += 28; }
  if (e.isOpen && y + 22 < navTop) textCentre(W / 2, y + 18, &FreeSans9pt7b, T(S_QR_OPEN));

  if (count > 1) qrDrawNavButtons(ix, navTop, iw, 48, idx, count);
  if (!settings.fullTried) textCentre(W / 2, H - 12, &FreeSans9pt7b, fitted(&FreeSans9pt7b, T(S_QR_FULL_HINT), iw).c_str());
}

// The home-screen icon: crisp 3-corner QR code with a small pattern bottom-right.
static void qrIcon(int cx, int cy, int s, int t) {
  int side = (s * 88 / 100);
  int x = cx - side / 2, y = cy - side / 2;
  int f = max(8, side * 38 / 100);      // finder square size
  int inn = max(2, f / 3);              // inner solid square
  int lt = max(2, min(t, max(2, f / 4)));
  auto finder = [&](int fx, int fy) {
    canvas->fillRect(fx, fy, f, f, INK);
    canvas->fillRect(fx + lt, fy + lt, f - 2 * lt, f - 2 * lt, PAPER);
    int ox = (f - inn) / 2;
    canvas->fillRect(fx + ox, fy + ox, inn, inn, INK);
  };
  finder(x, y);
  finder(x + side - f, y);
  finder(x, y + side - f);
  // Bottom-right data modules (clean 2x2 + corner accent)
  int bx = x + side - f, by = y + side - f;
  int u = max(3, f / 3);
  canvas->fillRect(bx, by, u, u, INK);
  canvas->fillRect(bx + f - u, by, u, u, INK);
  canvas->fillRect(bx + u, by + u, u, u, INK);
  canvas->fillRect(bx, by + f - u, u, u, INK);
  canvas->fillRect(bx + f - u, by + f - u, u, u, INK);
}

static bool qrHit(int x, int y, int rx, int ry, int rw, int rh) {
  return rw > 0 && x >= rx - 10 && x <= rx + rw + 10 && y >= ry - 10 && y <= ry + rh + 10;
}

static bool onQrButton(int x, int y) {
  return qrHit(x, y, qrPrevX, qrPrevY, qrPrevW, qrPrevH) || qrHit(x, y, qrNextX, qrNextY, qrNextW, qrNextH);
}

static void qrStep(int delta) {
  int count = qrBuildEntries();
  if (count < 2) return;
  qrShown = ((qrShown + delta) % count + count) % count;
  Serial.printf("qr: card %d of %d\n", qrShown + 1, count);
  render(false);
}

static void qrTap(int x, int y) {
  if (qrHit(x, y, qrPrevX, qrPrevY, qrPrevW, qrPrevH)) return qrStep(-1);
  if (qrHit(x, y, qrNextX, qrNextY, qrNextW, qrNextH)) return qrStep(1);
}

// Swipe left/right or up/down switches cards when multiple cards exist.
static bool qrSwipe(int dx, int dy) {
  int count = qrBuildEntries();
  if (count < 2) return false;
  bool vertical = abs(dy) > abs(dx);
  int delta = vertical ? (dy < 0 ? 1 : -1) : (dx < 0 ? 1 : -1);
  qrStep(delta);
  return true;
}

static void qrDemo(bool on) { qrDemoOn = on; }

// Serial "qr" dev command: list cards (NEVER printing WiFi password),
// or "qr next", "qr prev", "qr <1..N>", "qr full".
static void qrCommand(String args) {
  args.trim();
  int count = qrBuildEntries();
  if (args == "next") {
    screen = SCREEN_APP, app = APP_QR;
    if (count > 1) qrShown = (qrShown + 1) % count;
    render(false);
  } else if (args == "prev") {
    screen = SCREEN_APP, app = APP_QR;
    if (count > 1) qrShown = (qrShown + count - 1) % count;
    render(false);
  } else if (args == "full") {
    screen = SCREEN_APP, app = APP_QR;
    toggleFullScreen();
  } else if (args.length() && isdigit((unsigned char)args[0])) {
    int pick = args.toInt() - 1;
    if (count > 0) qrShown = constrain(pick, 0, count - 1);
    screen = SCREEN_APP, app = APP_QR;
    render(false);
  }
  int shown = count ? ((qrShown % count) + count) % count : 0;
  Serial.printf("qr: %d cards, showing %d, full %s\n", count, count ? shown + 1 : 0,
                settings.fullScreen >> APP_QR & 1 ? "on" : "off");
  for (int i = 0; i < count; i++) {
    const QrEntry &e = qrEntries[i];
    if (e.isWifi) {
      String auth = qrDemoOn ? String("WPA") : cfg::str("qr.wifi_auth");
      Serial.printf("qr: %d wifi \"%s\" ssid=\"%s\" auth=%s\n", i + 1, e.title, e.sub, auth.c_str());
    } else {
      Serial.printf("qr: %d card \"%s\" (%u bytes)\n", i + 1, e.title, (unsigned)strlen(e.payload));
    }
  }
}
