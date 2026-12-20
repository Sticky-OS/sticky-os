// Screenshots (the OK menu's Screenshot, buttons_core.h's BTN_SHOT): the screen as a PNG
// for the microSD card's /screenshots folder. Plain C++, no Arduino, so the host tests
// (firmware/test/shot/run.sh) build it as it is; taking one and saving it is the sketch's.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vector>

// The screen's buffers are the panel's own layout, NW x NH, whichever way the picture is
// turned (Adafruit GFX's setRotation, 0..3): `rot` turns it back to the picture as seen,
// as firmware/tools/board.py does (1: a quarter turn anticlockwise, 2: a half, 3: clockwise).
//
// Black and white: 1 bit a pixel, rows of w / 8 bytes, the leftmost pixel in the top bit,
// 1 white (the canvas). A PNG of bit depth 1, which shows 0 as black: the same.
bool shotPngMono(const uint8_t *px, int w, int h, int rot, std::vector<uint8_t> &out);
// Four greys: 2 bits a pixel, rows of w / 4 bytes, the leftmost in the top bits, 0 black,
// 3 white (the four-grey frame of a photo). A PNG of bit depth 2: the same levels.
bool shotPngGrey(const uint8_t *px, int w, int h, int rot, std::vector<uint8_t> &out);

// A file name for a screenshot: "2026-12-20_14-32-05.png" from the clock, or, the clock
// not set yet (year before 2024), "shot-0007.png" from n. Into buf; false if it's too small.
bool shotName(int year, int month, int day, int hour, int min, int sec, int n, char *buf, size_t size);

// zlib's CRC-32 and Adler-32 (the PNG's chunks and its zlib stream), for the tests too.
uint32_t shotCrc32(uint32_t crc, const uint8_t *p, size_t n);
uint32_t shotAdler32(uint32_t a, const uint8_t *p, size_t n);
