// Hello: the smallest Sticky OS app, to prove a package from the microSD card
// loads, draws and answers taps. Everything goes through `api`.
#include "sticky_app.h"

typedef struct {
  int taps;
  char greeting[64];
} hello_state;

static void *hello_open(const sticky_api *api) {
  hello_state *s = (hello_state *)api->alloc(sizeof(hello_state));
  if (!s) return 0;
  s->taps = 0;
  int n = api->read_file("data/greeting.txt", 0, s->greeting, sizeof s->greeting - 1);
  s->greeting[n > 0 ? n : 0] = 0;
  if (n <= 0) api->format(s->greeting, sizeof s->greeting, "Hello from the card");
  for (char *p = s->greeting; *p; p++) if (*p == '\n') *p = 0;
  api->log("opened");
  return s;
}

static void centre(const sticky_api *api, int y, int font, const char *t) {
  api->text((api->width - api->text_width(font, t)) / 2, y, font, STICKY_INK, t);
}

static void hello_draw(void *state, const sticky_api *api) {
  hello_state *s = (hello_state *)state;
  int top = api->top, w = api->width, h = api->height;
  char line[64];

  centre(api, top + 70, STICKY_FONT_TITLE, s ? s->greeting : "Hello");
  centre(api, top + 110, STICKY_FONT_BODY, "A signed app, loaded from microSD");

  int hh, mm, ss, wd;
  if (api->local_time(&hh, &mm, &ss, &wd)) api->format(line, sizeof line, "%02d:%02d", hh, mm);
  else api->format(line, sizeof line, "--:--");
  centre(api, top + (h - top) / 2 + 10, STICKY_FONT_TITLE, line);

  // The button: tap it and the count goes up.
  int bw = w * 2 / 3, bh = 90, bx = (w - bw) / 2, by = h - bh - 60;
  api->round_rect(bx, by, bw, bh, 18, STICKY_INK, 0);
  api->round_rect(bx + 1, by + 1, bw - 2, bh - 2, 17, STICKY_INK, 0);
  api->format(line, sizeof line, s && s->taps ? "Tapped %d time%s" : "Tap me", s ? s->taps : 0, s && s->taps == 1 ? "" : "s");
  centre(api, by + bh / 2 + 9, STICKY_FONT_BOLD, line);
  centre(api, h - 22, STICKY_FONT_SMALL, "hello 1.0.0 - API v1");
}

static int hello_tap(void *state, const sticky_api *api, int x, int y) {
  hello_state *s = (hello_state *)state;
  int bw = api->width * 2 / 3, bh = 90, bx = (api->width - bw) / 2, by = api->height - bh - 60;
  if (!s || x < bx || x > bx + bw || y < by || y > by + bh) return 0;
  s->taps++;
  char line[32];
  api->format(line, sizeof line, "tap %d", s->taps);
  api->log(line);
  return 1;
}

static void hello_close(void *state, const sticky_api *api) {
  api->log("closed");
  api->free(state);
}

static const sticky_app hello = {1, sizeof(sticky_app),  // api 1: it uses none of v2
                                 hello_open, hello_draw, hello_tap, hello_close};
STICKY_APP(hello)
