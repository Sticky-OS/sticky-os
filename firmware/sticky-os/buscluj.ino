// The BusCluj app: Cluj-Napoca's buses, trams and trolleybuses, from the
// timetables kept in flash (buscluj_data.*, made by firmware/tools/gen_buscluj.py)
// and read by buscluj_core.* (plain C++, tested on a computer).
// Skeleton: registration, icon and serial state; the screens follow.

static uint8_t bcFavArea = 255;  // the favourite neighbourhood (AREAS index), 255: none

// The app's icon: a trolleybus from the front, its two poles up to the wire.
static void busClujIcon(int cx, int cy, int s, int t) {
  int w = s * 56 / 100, h = s * 62 / 100, x = cx - w / 2, y = cy - h / 2 + s / 12;
  for (int k = 0; k < t; k++) canvas->drawRoundRect(x + k, y + k, w - 2 * k, h - 2 * k, max(2, s / 9 - k), INK);
  int gx = x + t + 4, gw = w - 2 * (t + 4);
  canvas->fillRoundRect(gx, y + t + 5, gw, h * 42 / 100, 3, INK);  // the windscreen
  int ly = y + h - t - s / 8;
  canvas->fillCircle(x + t + s / 10, ly, max(2, s / 18), INK);   // the lights
  canvas->fillCircle(x + w - t - s / 10 - 1, ly, max(2, s / 18), INK);
  int ww = max(4, s / 9), wh = max(4, s / 10);
  canvas->fillRect(x + s / 14, y + h, ww, wh, INK);  // the wheels
  canvas->fillRect(x + w - s / 14 - ww, y + h, ww, wh, INK);
  int wy = cy - s * 44 / 100;  // the wire, and the poles reaching it
  canvas->fillRect(cx - s * 46 / 100, wy, s * 92 / 100, max(2, t / 2), INK);
  thickLine(x + w / 4, y, x + w / 2 - s / 14, wy + 2, max(2, t / 2));
  thickLine(x + w * 3 / 4, y, x + w / 2 + s / 14, wy + 2, max(2, t / 2));
}

static void busClujBegin() {}
static void busClujOpen() { Serial.printf("buscluj: open\n"); }
static void busClujDemo(bool on) {}
static bool busClujSwipe(int dx, int dy) { return false; }
static bool busClujMove(int move) { return false; }
static void busClujOk() { render(true); }
static void busClujTap(int x, int y) {}
static void drawBusCluj() { textCentre(W / 2, H / 2, &FreeSansBold18pt7b, T(S_APP_BUSCLUJ)); }
void busClujCommand(String args) { Serial.printf("buscluj: favourite %d\n", bcFavArea); }
