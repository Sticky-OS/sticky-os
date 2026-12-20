// The Sticky OS app interface, version 5: the only thing an installable app
// (a package on the microSD card, /sd/apps/<id>/) and the firmware share.
//
// An app is a position-independent ELF built with the Sticky OS SDK
// (sdk/build.sh). It may call nothing in the firmware by name: the loader
// resolves no firmware symbols. Everything it can do goes through the
// sticky_api table it is handed, so the table is the whole contract and its
// version is what a package's manifest names ("api": 3).
//
// Rules for changing it: add fields only at the end, never reorder or remove
// them; bump STICKY_API_VERSION when you add some. The firmware runs any app
// whose api is <= its own (older tables are a prefix of newer ones).
//
// Plain C on both sides: no Arduino String, no C++ objects across the line.
#pragma once
#include <stdint.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STICKY_API_VERSION 5

enum { STICKY_INK = 0, STICKY_PAPER = 1, STICKY_GREY = 2 };  // e-paper colours
// 9pt, 12pt, bold 12pt, bold 18pt; v2 adds 18pt and bold 9pt.
enum { STICKY_FONT_SMALL = 0, STICKY_FONT_BODY = 1, STICKY_FONT_BOLD = 2, STICKY_FONT_TITLE = 3,
       STICKY_FONT_LARGE = 4, STICKY_FONT_SMALL_BOLD = 5 };

// v2: what sticky_app.event gets besides taps.
enum {
  STICKY_EV_MOVE = 1,   // the UP / DOWN buttons: a = -1 up, +1 down
  STICKY_EV_SWIPE = 2,  // a swipe on the app's part of the screen: a = dx, b = dy (pixels)
  STICKY_EV_OK = 3,     // the OK button
  STICKY_EV_TEXT = 4,   // the keyboard text_input() opened closed: a = 1 Done, 0 Cancel; text = what was typed
  STICKY_EV_HOST = 5,   // v3: a computer sent this app a message (see host_read): a = its index there; text = the message.
                        // a = -1, text null: channels were taken away, so read them all again.
                        // a = -2: the broker couldn't be read; text says why
  STICKY_EV_HASS = 6,   // v5: Home Assistant (see hass_send). a = -1: the connection changed (hass_state says how);
                        // a = 0: a message from Home Assistant, text its JSON, b its length
};
// v5: hass_state's answer.
enum { STICKY_HASS_OFF = 0,         // no Home Assistant address and token in Settings
       STICKY_HASS_CONNECTING = 1,  // on its way (or waiting to try again)
       STICKY_HASS_READY = 2,       // logged in: hass_send works
       STICKY_HASS_FAILED = 3 };    // it can't: why says (the token refused, no such address...)
typedef struct sticky_event {
  int type, a, b;
  const char *text;  // STICKY_EV_TEXT, STICKY_EV_HOST; valid during the call
} sticky_event;
// What event() returns: not handled (the firmware does what it would: UP / DOWN change app),
// handled, or handled and the app should be drawn again.
enum { STICKY_IGNORED = 0, STICKY_HANDLED = 1, STICKY_REDRAW = 3 };
enum { STICKY_INPUT_PLAIN = 1 };  // text_input: a search field, no automatic capitals

typedef struct sticky_api {
  uint16_t version;  // STICKY_API_VERSION of the firmware
  uint16_t size;     // sizeof(sticky_api) as the firmware knows it
  // The app's part of the screen: x 0..width-1, y top..height-1 (the status bar is above top).
  int16_t width, height, top;

  void (*fill_rect)(int x, int y, int w, int h, int colour);
  void (*rect)(int x, int y, int w, int h, int colour);
  void (*round_rect)(int x, int y, int w, int h, int r, int colour, int filled);
  void (*line)(int x0, int y0, int x1, int y1, int colour);
  void (*circle)(int cx, int cy, int r, int colour, int filled);
  // UTF-8 text with its baseline at y. text_width: where the ink ends.
  void (*text)(int x, int y, int font, int colour, const char *utf8);
  int (*text_width)(int font, const char *utf8);

  uint32_t (*millis)(void);
  // The local time; 0 while the board doesn't know it yet.
  int (*local_time)(int *hour, int *minute, int *second, int *weekday);
  void (*log)(const char *line);  // to the serial console, prefixed with the app's id
  void (*redraw)(void);           // draw the app again soon (from tap or a timer)

  void *(*alloc)(uint32_t bytes);  // PSRAM; whatever is left is freed when the app closes
  void (*free)(void *p);
  int (*format)(char *buf, uint32_t n, const char *fmt, ...);  // vsnprintf, %d %u %x %s %c

  // Read a file from the app's own package folder (e.g. "data/stops.bin"):
  // bytes read, or -1. Nothing outside that folder can be named.
  int (*read_file)(const char *name, uint32_t offset, void *buf, uint32_t n);

  // ---- v2
  int64_t (*utc)(void);           // seconds since 1970 (UTC); 0 while the board doesn't know the time
  const char *(*language)(void);  // the board's language: "en", "ro", "de"... (device.language)
  void (*triangle)(int x0, int y0, int x1, int y1, int x2, int y2, int colour, int filled);
  void (*thick_line)(int x0, int y0, int x1, int y1, int thickness, int colour);
  // Settings that last: a few small values under keys of [a-z0-9_], at most 24 characters,
  // each at most 1 KB. load: bytes read (up to n), -1 if none. save: 0 when kept.
  int (*load)(const char *key, void *buf, uint32_t n);
  int (*save)(const char *key, const void *buf, uint32_t n);
  // The firmware's keyboard over the app, with `initial` in it; the answer comes as STICKY_EV_TEXT.
  void (*text_input)(const char *title, const char *hint, const char *initial, int max_len, int flags);

  // ---- v3
  // Messages computers send this app: over the cable (the setup protocol's app_data) or through the
  // owner's MQTT broker (retained, under sticky/app/<app id>/<channel>; read while the app is open; only for an app whose manifest has "needs": {"host": true}). One app's messages are kept at a time: the open app's.
  // Each sender has a channel (its name: a-z, 0-9, _ and -, up to 31; "" for none). The newest
  // message of each channel is kept in RAM: up to 4 KB of text each, up to 8 channels, in the order
  // they first came. host_read(i, ...): the i-th channel (from 0), -1 when there is none; copies its
  // name and its message (each cut to fit, each ending in 0), *age_ms (may be null) how long ago it
  // came (for one from the broker: since the board first read it); returns the whole message's bytes, so
  // more than n - 1 says it was cut. A new message also comes as STICKY_EV_HOST while the app is open.
  int (*host_read)(int index, char *channel, uint32_t channel_n, char *buf, uint32_t n, uint32_t *age_ms);

  // ---- v4
  // Bounded HTTPS GET/POST to a host listed in the signed manifest's "needs": {"hosts": [...]}.
  // `method`: "GET" or "POST"; `body`: optional JSON body for POST (may be null).
  // Copies up to cap - 1 bytes + NUL into buf; sets *http_status (may be null).
  // Returns bytes read (>= 0), or < 0 on refusal / offline / network error.
  int (*http_req)(const char *method, const char *url, const char *body, char *buf, uint32_t cap, int *http_status);

  // ---- v5
  // The owner's Home Assistant, for an app whose manifest has "needs": {"hass": true}. The firmware
  // holds the connection to its websocket API (Settings: hass.url, hass.token) while the app is open
  // and logs in itself: the token never reaches the app. hass_send: one message (JSON, its "id" the
  // app's to number), 0 when queued, < 0 when not logged in (or too long: 16 KB). What comes back
  // comes as STICKY_EV_HASS, a message at a time (up to 256 KB), in order.
  int (*hass_send)(const char *json);
  // How the connection is: a STICKY_HASS_* value; why (may be null): a line saying why, for FAILED.
  int (*hass_state)(char *why, uint32_t n);
  // The owner's choice (Settings: hass.redraw): redraw for changes at most every this many seconds,
  // 0 as they come. What needs looking at appearing or clearing is drawn at once whatever it says.
  int (*hass_redraw)(void);
} sticky_api;

typedef struct sticky_app {
  uint16_t api;   // STICKY_API_VERSION the app was built against
  uint16_t size;  // sizeof(sticky_app)
  // open: make the app's state (api->alloc), nullptr is fine. draw: the whole
  // body, the firmware has cleared it. tap: 1 to be drawn again. close: last call.
  void *(*open)(const sticky_api *api);
  void (*draw)(void *state, const sticky_api *api);
  int (*tap)(void *state, const sticky_api *api, int x, int y);
  void (*close)(void *state, const sticky_api *api);
  // ---- v2 (size >= its offset): buttons, swipes, the keyboard's answer. STICKY_IGNORED etc.
  int (*event)(void *state, const sticky_api *api, const sticky_event *e);
} sticky_app;

// The entry the loader calls: argv[0] is where to put the app's sticky_app.
#define STICKY_APP(desc)                                                     \
  __attribute__((visibility("default"))) int app_main(int argc, char **argv) { \
    if (argc < 1) return -1;                                                 \
    *(const sticky_app **)argv[0] = &(desc);                                 \
    return 0;                                                                \
  }

#ifdef __cplusplus
}
#endif
