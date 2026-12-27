// The Draw app: quick scribbles with a finger. The ink is its own picture in
// PSRAM, laid out as the canvas is, and copied under the status bar and the
// toolbar on each redraw. It is meant as a sticky note, not a document: it is
// written to flash once it is left alone (so it is still there after a sleep or
// a restart), and Save puts a PNG on the microSD card's /drawings folder.

static const int DRAW_TOOL_H = 60;  // the toolbar at the bottom
enum { DRAW_THIN, DRAW_THICK, DRAW_ERASE, DRAW_PENS };
static const int DRAW_RADIUS[DRAW_PENS] = {2, 5, 16};
enum { DRAW_B_UNDO, DRAW_B_PEN, DRAW_B_CLEAR, DRAW_B_SAVE, DRAW_BUTTONS };
static const char *const DRAW_FILE = "/draw.bin";  // on LittleFS: one byte of rotation, then the picture
static const char *const DRAW_TMP = "/draw.tmp";   // the next one, until it is whole

static GFXcanvas1 *drawInk;  // NW x NH, drawn with the screen's rotation; drawPad holds its bytes
static bool drawScreenDirty;
static int drawPen = DRAW_THIN;
static bool drawFailed;      // the last write to flash didn't work: it is tried again
static uint32_t drawFailAt;  // when, so that isn't on every pass of loop()

// What the finger on the glass is doing.
enum { DRAW_UP, DRAW_STROKE, DRAW_BAR, DRAW_TOOL, DRAW_IGNORE };
static int drawFinger = DRAW_UP;
static int drawX0, drawY0, drawX, drawY;
static uint8_t drawId;
static uint32_t drawSeen, drawDownAt;
static uint32_t drawPressAt;  // the touch's first sample, by the sampler's clock
static bool drawSwallow;  // something came over the screen with the finger down: drop the rest of its touch

static const size_t DRAW_BYTES = NW / 8 * NH;

// The picture, made (and read back from flash) when first needed.
static bool drawBegin() {
  if (drawInk) return true;
  GFXcanvas1 *c = new GFXcanvas1(NW, NH);
  uint8_t *before = (uint8_t *)heap_caps_malloc(DRAW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  uint8_t *start = (uint8_t *)heap_caps_malloc(DRAW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!c || !c->getBuffer() || !before || !start) {
    delete c;
    free(before);
    free(start);
    return false;
  }
  c->fillScreen(PAPER);
  File f = LittleFS.exists(DRAW_FILE) ? LittleFS.open(DRAW_FILE, "r") : File();
  if (f && f.size() == DRAW_BYTES + 1) {
    int turn = f.read();
    if (turn >= 0 && turn < 4 && f.read(c->getBuffer(), DRAW_BYTES) == DRAW_BYTES) drawPad.rotation = turn;
    else c->fillScreen(PAPER);
  }
  if (f) f.close();
  drawPad.ink = c->getBuffer();
  drawPad.before = before;
  drawPad.start = start;
  drawPad.bytes = DRAW_BYTES;
  drawInk = c;
  return true;
}

// Onto flash: before a deep sleep, which forgets PSRAM, after Clear, and from
// drawTick(). The copy there is replaced only by a whole new one.
static void drawSync() {
  if (!drawInk || !drawPad.unsaved) return;
  if (drawPad.rotation < 0) {  // cleared: nothing to bring back
    LittleFS.remove(DRAW_FILE);
    drawPad.unsaved = drawFailed = false;
    return;
  }
  File f = LittleFS.open(DRAW_TMP, "w");
  bool ok = f && f.write((uint8_t)drawPad.rotation) == 1 && f.write(drawPad.ink, DRAW_BYTES) == DRAW_BYTES;
  if (f) f.close();
  if (ok) {  // close() says nothing: look at what got there
    File w = LittleFS.open(DRAW_TMP, "r");
    ok = w && w.size() == DRAW_BYTES + 1;
    if (w) w.close();
  }
  if (ok && LittleFS.rename(DRAW_TMP, DRAW_FILE)) {
    drawPad.unsaved = drawFailed = false;
    return;
  }
  LittleFS.remove(DRAW_TMP);
  Serial.println("draw: couldn't keep the drawing on flash");
  if (!drawFailed) shotSay(T(S_DRAW_FAILED), "");  // said once, not at every try
  drawFailed = true;
  drawFailAt = millis();
}

// From loop(): a restart (an update, a reset) doesn't pass through a sleep, so
// also written on leaving Draw, or after half a minute with no finger.
static void drawTick() {
  bool here = screen == SCREEN_APP && app == APP_DRAW;
  if (drawPad.unsaved && drawFinger == DRAW_UP && (!here || millis() - drawSeen > 30000) &&
      (!drawFailed || millis() - drawFailAt > 60000))
    drawSync();
}

// Draw is what the finger writes on: nothing is over it.
static bool drawActive() {
  return screen == SCREEN_APP && app == APP_DRAW && !setupMode && !updScreen && !revertNotice && !okMenuOpen && !pickOpen &&
         !lockedNow && !lockPadUp;
}

static int drawButtonAt(int x) { return constrain(x * DRAW_BUTTONS / W, 0, DRAW_BUTTONS - 1); }

static void drawToolbar() {
  int y = H - DRAW_TOOL_H;
  canvas->fillRect(0, y, W, DRAW_TOOL_H, PAPER);
  canvas->drawFastHLine(0, y, W, INK);
  static const StrId PEN_LABELS[DRAW_PENS] = {S_DRAW_THIN, S_DRAW_THICK, S_DRAW_ERASER};
  const StrId labels[DRAW_BUTTONS] = {S_DRAW_UNDO, PEN_LABELS[drawPen], S_DRAW_CLEAR, S_DRAW_SAVE};
  for (int i = 0; i < DRAW_BUTTONS; i++) {
    int left = i * W / DRAW_BUTTONS, right = (i + 1) * W / DRAW_BUTTONS;
    canvas->drawRoundRect(left + 6, y + 8, right - left - 12, DRAW_TOOL_H - 16, 10, INK);
    textCentre((left + right) / 2, y + 36, &FreeSansBold9pt7b, T(labels[i]));
  }
}

// The whole screen: the ink, then the bar over its top and the toolbar over its foot.
static void drawDrawApp() {
  if (!drawBegin()) {
    textCentre(W / 2, H / 2, &FreeSans12pt7b, T(S_OUT_OF_MEMORY));
    return;
  }
  // Turned since it was drawn: the screen goes back the way the ink is.
  if (drawPad.rotation >= 0 && drawPad.rotation != rotation) setRotation(drawPad.rotation);
  memcpy(canvas->getBuffer(), drawPad.ink, DRAW_BYTES);
  drawBar();
  drawToolbar();
}

// A round nib dragged from one point to the next, kept between the bar and the toolbar.
static void drawSegment(int x0, int y0, int x1, int y1) {
  int r = DRAW_RADIUS[drawPen];
  uint16_t colour = drawPen == DRAW_ERASE ? PAPER : INK;
  drawInk->setRotation(rotation);  // x, y are the screen's
  drawpadSegment(x0, y0, x1, y1, r, BAR_H + r, H - DRAW_TOOL_H - r - 1,
                 [r, colour](int x, int y) { drawInk->fillCircle(x, y, r, colour); });
  drawPad.unsaved = drawScreenDirty = true;
}

// The drawing alone, without the bar or the toolbar, as a PNG on the card.
static void drawExport() {
  if (drawPad.blank()) return;  // nothing to save
  if (!cardMount()) return shotSay(T(S_SHOT_NO_CARD), "");
  std::vector<uint8_t> png;
  bool ok = shotPngMono(drawPad.ink, NW, NH, drawPad.rotation < 0 ? rotation : drawPad.rotation, png);
  String name;
  if (!ok || !cardSavePng("drawings", png, name)) {
    return shotSay(T(S_DRAW_FAILED), "");
  }
  Serial.printf("draw: drawings/%s, %u bytes\n", name.c_str(), (unsigned)png.size());
  shotSay(T(S_DRAW_SAVED), "drawings/" + name);
}

static void drawButton(int b) {
  beep(2600, 30);
  switch (b) {
    case DRAW_B_UNDO:
      if (!drawPad.undo()) return;
      break;
    case DRAW_B_PEN: drawPen = (drawPen + 1) % DRAW_PENS; break;
    case DRAW_B_CLEAR:
      if (drawPad.clear()) drawSync();  // now: a restart mustn't bring back what was cleared
      return render(true);  // a full refresh: no ghosts of what was there
    case DRAW_B_SAVE: return drawExport();
  }
  render(false);
}

static void drawLift() {
  int was = drawFinger;
  drawFinger = DRAW_UP;
  int dy = drawY - drawY0;
  drawPad.end(drawPen == DRAW_ERASE);
  if (was == DRAW_BAR) {  // as everywhere: pull down for quick settings, tap for home
    if (dy > 70) openQuick();
    else if (abs(drawX - drawX0) < 40 && abs(dy) < 40) goHome();
  } else if (was == DRAW_TOOL) {
    if (dy < -70) goHome();  // up from the bottom edge
    else if (abs(drawX - drawX0) < 40 && abs(dy) < 40 && drawSeen - drawPressAt < 1000)  // not a resting hand
      drawButton(drawButtonAt(drawX0));
  }
}

// Every sample the touch task queued, in order (in the other screens loop()
// takes one a pass and only the ends of a gesture matter).
static void drawTouch() {
  if (!drawBegin()) return;
  TouchSample ts;
  while (drawActive() && touchQPop(ts)) {
    if (ts.count <= 0) {
      drawLift();
      continue;
    }
    int x, y;
    touchToScreen(ts.p, x, y);
    // A pause with no lift, or another finger first in the report: not one line.
    bool down = drawFinger == DRAW_UP || ts.at - drawSeen > 150;
    bool other = !down && ts.p.id != drawId;
    lastActivity = millis();
    drawSeen = ts.at;
    drawId = ts.p.id;
    if (down || other) {
      bool bar = y < BAR_H + 10, tool = y >= H - DRAW_TOOL_H;  // the bar's tap area, as tap()
      // The other finger only carries a line on, on the paper: a resting palm
      // never presses a button, and Undo still takes back the whole stroke.
      if (other && (drawFinger != DRAW_STROKE || bar || tool)) {
        drawFinger = DRAW_IGNORE;
        continue;
      }
      if (down) {
        drawPad.end(drawPen == DRAW_ERASE);  // if its lift was missed
        drawPressAt = ts.at;
        touchDowns++;
      }
      drawX0 = drawX = x;
      drawY0 = drawY = y;
      drawDownAt = millis();
      if (bar) drawFinger = DRAW_BAR;
      else if (tool) drawFinger = DRAW_TOOL;
      else {
        drawFinger = DRAW_STROKE;
        if (down) drawPad.begin(drawPen == DRAW_ERASE, rotation);
        drawSegment(x, y, x, y);
      }
      continue;
    }
    if (drawFinger == DRAW_STROKE) drawSegment(drawX, drawY, x, y);
    drawX = x;
    drawY = y;
  }
  // No report for a while: the finger is off the glass.
  if (drawFinger != DRAW_UP && millis() - drawSeen > 150) drawLift();
  // Onto the screen as soon as the panel can take it (a moment into a new stroke, so it isn't one dot).
  if (drawScreenDirty && drawActive() && panelIdle() && millis() - drawDownAt > 60) {
    drawScreenDirty = false;
    render(false);
  }
}

// Something else is on screen. A finger still down was drawing or pressing here:
// what is left of that touch mustn't act on what came over it.
static void drawLeave() {
  if (drawFinger != DRAW_UP) {
    drawFinger = DRAW_UP;
    drawSwallow = true;
    drawPad.end(drawPen == DRAW_ERASE);
  }
  if (!drawSwallow) return;
  TouchSample ts;
  while (touchQPop(ts)) {
    drawSeen = ts.at;
    if (ts.count <= 0) {
      drawSwallow = false;
      return;
    }
  }
  if (millis() - drawSeen > 150) drawSwallow = false;
}

static void drawAppIcon(int cx, int cy, int s) {  // a pencil over a squiggle
  int r = s / 2, t = max(3, s / 16);
  thickLine(cx - r / 4, cy + r / 4, cx + r * 3 / 4, cy - r * 3 / 4, t * 3);
  canvas->fillTriangle(cx - r * 2 / 3, cy + r * 2 / 3, cx - r * 2 / 5, cy + r / 6, cx - r / 6, cy + r * 2 / 5, INK);
  int x = cx - r / 4, y = cy + r * 3 / 4;
  thickLine(x, y, x + r / 3, y - r / 6, t);
  thickLine(x + r / 3, y - r / 6, x + r * 2 / 3, y + r / 8, t);
  thickLine(x + r * 2 / 3, y + r / 8, x + r, y - r / 8, t);
}
