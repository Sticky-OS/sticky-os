// The Draw app's stroke, Undo and Clear (drawpad.h): ./run.sh
#include <cstdio>
#include <set>
#include <utility>
#include <vector>
#include "drawpad.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) failed++, printf("line %d: %s\n", __LINE__, #x); } while (0)

// A page of 64 x 64, painted a pixel at a time.
static const int SIDE = 64, BYTES = SIDE * SIDE / 8;
static uint8_t buffers[3][BYTES];
static DrawPad pad;

static void fresh() {
  pad = DrawPad();
  pad.ink = buffers[0], pad.before = buffers[1], pad.start = buffers[2], pad.bytes = BYTES;
  memset(pad.ink, 0xFF, BYTES);
}

static bool inked(int x, int y) { return !(pad.ink[y * SIDE / 8 + x / 8] & (0x80 >> (x & 7))); }

static void paint(int x, int y, bool eraser) {
  uint8_t *b = &pad.ink[y * SIDE / 8 + x / 8], bit = 0x80 >> (x & 7);
  *b = eraser ? *b | bit : *b & ~bit;
  pad.unsaved = true;
}

// A finger down at x0, y0, dragged to x1, y1 and lifted.
static void stroke(int x0, int y0, int x1, int y1, bool eraser = false, int turn = 0) {
  pad.begin(eraser, turn);
  drawpadSegment(x0, y0, x1, y1, 2, 0, SIDE - 1, [eraser](int x, int y) { paint(x, y, eraser); });
  pad.end(eraser);
}

static std::vector<std::pair<int, int>> dots(int x0, int y0, int x1, int y1, int r, int top, int bottom) {
  std::vector<std::pair<int, int>> out;
  drawpadSegment(x0, y0, x1, y1, r, top, bottom, [&](int x, int y) { out.push_back({x, y}); });
  return out;
}

static void path() {
  // A dot: one stamp.
  CHECK(dots(5, 5, 5, 5, 2, 0, 63).size() == 1);
  // Both ends are stamped, and no gap is wider than the nib's step.
  for (int r : {2, 5, 16}) {
    auto d = dots(3, 7, 60, 40, r, 0, 63);
    CHECK(d.front() == std::make_pair(3, 7) && d.back() == std::make_pair(60, 40));
    for (size_t i = 1; i < d.size(); i++)
      CHECK(abs(d[i].first - d[i - 1].first) <= (r / 3 > 1 ? r / 3 : 1) && abs(d[i].second - d[i - 1].second) <= (r / 3 > 1 ? r / 3 : 1));
  }
  // Right to left and upwards too.
  auto back = dots(60, 40, 3, 7, 2, 0, 63);
  CHECK(back.front() == std::make_pair(60, 40) && back.back() == std::make_pair(3, 7));
  // Never above top or below bottom (the status bar and the toolbar).
  for (auto &p : dots(10, -50, 30, 500, 5, 8, 50)) CHECK(p.second >= 8 && p.second <= 50);
}

static void undo() {
  fresh();
  CHECK(pad.blank() && !pad.undo());
  stroke(10, 10, 40, 10);
  CHECK(inked(10, 10) && inked(40, 10) && !inked(10, 30) && pad.rotation == 0);
  stroke(10, 30, 40, 30);
  CHECK(pad.undo() && inked(10, 10) && !inked(10, 30));  // the last stroke only
  CHECK(pad.undo() && inked(10, 30));                    // again puts it back
  CHECK(pad.undo() && !inked(10, 30));
}

static void eraser() {
  fresh();
  stroke(10, 10, 40, 10);
  stroke(10, 30, 40, 30);
  stroke(50, 50, 60, 50, true);  // on bare paper: Undo still takes back the second line
  CHECK(pad.undo() && inked(10, 10) && !inked(10, 30));
  pad.undo();
  stroke(10, 30, 40, 30, true);
  CHECK(!inked(10, 30) && inked(10, 10) && pad.rotation == 0);
  CHECK(pad.undo() && inked(10, 30));
  // Rubbing out everything lets the screen turn; Undo brings the ink and its turn back.
  fresh();
  stroke(10, 10, 40, 10, false, 1);
  CHECK(pad.rotation == 1);
  stroke(10, 10, 40, 10, true, 1);
  CHECK(pad.blank() && pad.rotation == -1);
  CHECK(pad.undo() && inked(20, 10) && pad.rotation == 1);
  // The eraser on an empty page starts nothing.
  fresh();
  stroke(10, 10, 40, 10, true, 1);
  CHECK(pad.rotation == -1 && !pad.hasBefore);
}

static void clear() {
  fresh();
  CHECK(!pad.clear() && !pad.hasBefore);
  stroke(10, 10, 40, 10, false, 3);
  pad.unsaved = false;
  CHECK(pad.clear() && pad.blank() && pad.rotation == -1 && pad.unsaved);
  CHECK(!pad.clear());                                         // twice: Undo keeps the drawing
  CHECK(pad.undo() && inked(20, 10) && pad.rotation == 3);
  CHECK(pad.undo() && pad.blank() && pad.rotation == -1);
  // A new drawing after Clear takes the screen's turn then.
  stroke(10, 10, 40, 10, false, 2);
  CHECK(pad.rotation == 2);
}

int main() {
  path();
  undo();
  eraser();
  clear();
  printf("draw: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
