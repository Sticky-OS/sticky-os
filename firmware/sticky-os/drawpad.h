// What the Draw app does to its picture: a stroke's path, Undo and Clear.
// Plain C++, so it is tested on a computer: firmware/test/draw/run.sh.
// The picture is 1 bit a pixel (0 ink, 1 paper); the caller owns the three
// buffers and paints the nib (draw.ino, with the canvas).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct DrawPad {
  uint8_t *ink = nullptr;     // the picture
  uint8_t *before = nullptr;  // as it was before the last stroke or Clear (Undo)
  uint8_t *start = nullptr;   // as the stroke under way found it
  size_t bytes = 0;           // of each of the three
  int rotation = -1;          // the quarter turns the ink was made in, -1 while it is empty
  int beforeRotation = -1, startRotation = -1;
  bool hasBefore = false, stroking = false;
  bool unsaved = false;  // differs from the copy in flash

  bool blank() const {
    for (size_t i = 0; i < bytes; i++)
      if (ink[i] != 0xFF) return false;
    return true;
  }

  // A finger came down on the paper, with the screen turned `turn` quarter turns.
  void begin(bool eraser, int turn) {
    memcpy(start, ink, bytes);
    startRotation = rotation;
    stroking = true;
    if (!eraser && rotation < 0) rotation = turn;
  }

  // It lifted: the stroke is an Undo step, unless it changed nothing (the
  // eraser on bare paper). Rubbing out everything lets the screen turn again.
  void end(bool eraser) {
    if (!stroking) return;
    stroking = false;
    if (eraser && blank()) rotation = -1;
    if (!memcmp(start, ink, bytes)) return;
    uint8_t *t = start;
    start = before;
    before = t;
    beforeRotation = startRotation;
    hasBefore = true;
  }

  // The last step taken back; again puts it back. False if there is none.
  bool undo() {
    if (!hasBefore) return false;
    for (size_t i = 0; i < bytes; i++) {
      uint8_t t = ink[i];
      ink[i] = before[i];
      before[i] = t;
    }
    int t = rotation;
    rotation = beforeRotation;
    beforeRotation = t;
    unsaved = true;
    return true;
  }

  // Empties the page, as an Undo step. False if it was empty already (Undo keeps what it had).
  bool clear() {
    if (blank()) {
      rotation = -1;
      return false;
    }
    memcpy(before, ink, bytes);
    beforeRotation = rotation;
    hasBefore = true;
    memset(ink, 0xFF, bytes);
    rotation = -1;
    unsaved = true;
    return true;
  }
};

// A nib of radius r dragged from one point to the next, kept between the
// heights top and bottom: calls dot(x, y) wherever it stamps, both ends included.
template <class Dot>
static void drawpadSegment(int x0, int y0, int x1, int y1, int r, int top, int bottom, Dot dot) {
  y0 = y0 < top ? top : y0 > bottom ? bottom : y0;
  y1 = y1 < top ? top : y1 > bottom ? bottom : y1;
  int dx = x1 - x0, dy = y1 - y0;
  int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy), gap = r / 3 > 1 ? r / 3 : 1;
  for (int i = 0; i < steps; i += gap) dot(x0 + dx * i / steps, y0 + dy * i / steps);
  dot(x1, y1);
}
