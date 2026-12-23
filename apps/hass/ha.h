// Home Assistant's websocket API, as the app speaks it: which dashboards there are, their layout
// (lovelace/config), the states of what they show (subscribe_entities) and the words for those
// states in the board's language (frontend/get_translations); and each view as the text app.c
// lays out. Plain C with nothing from the firmware but what it's handed: tested on a computer
// (test/ha_test.c, fed what a real Home Assistant sent).
//
// A view, a line each (what render.py in the old integration made, and what app.c reads):
//   V|title|index|views|epoch|dashboard|n
//   H|heading                      E|name|state|unit|kind (alert, on, off, num, text)
//                                  or time: state is then a moment, UTC seconds, for app.c to say how long ago
//   G|name|value|unit|pct          M|text          N|cards left out
#pragma once
#include <stdint.h>

#define HA_MAX_DASH 6        // the default dashboard and 5 more
#define HA_MAX_VIEWS 8       // what the board keeps
#define HA_MAX_ENT 160       // entities named by those dashboards
#define HA_VIEW_BYTES 4000   // one view's text
#define HA_SEND_MAX 16384    // one message out (the firmware's limit)

typedef struct {
  char id[64], state[40], name[48], unit[16], dc[24];
  char attr[16], attr_unit[8];  // what describes its state best besides it: a thermostat's temperature now...
  unsigned char has, wanted;    // its state has come; a dashboard names it
} ha_ent;

typedef struct {
  char url[48];      // its url_path, "" for the default one
  char title[44];
  int ask;           // the id of the lovelace/config asked for it, 0 when answered
  char *config;      // what came back (the "result" object), or null (none, or one the board can't show)
  int auto_gen;      // Home Assistant makes it up itself (an auto-generated default): not one to show
} ha_dash;

typedef int (*ha_send_fn)(void *ctx, const char *json);
typedef void *(*ha_alloc_fn)(uint32_t n);
typedef void (*ha_free_fn)(void *p);

typedef struct {
  ha_alloc_fn alloc;
  ha_free_fn free;
  ha_send_fn send;
  void *ctx;
  char lang[12];
  int next_id, list_id, trans_id, sub_id, ev_id, unsub_id;
  int listed;        // dashboards/list answered (this connection)
  int ready;         // every dashboard's layout has come: the views are what they will be
  int have_states;   // the states of what they show have come (or there's nothing to show)
  ha_dash dash[HA_MAX_DASH];
  int ndash;
  ha_ent *ent;       // HA_MAX_ENT of them
  int nent;
  char *trans;       // the translations' "resources" object, or null
  char *scratch;     // HA_SEND_MAX, for building what's sent
  char *body;        // HA_VIEW_BYTES + 1, a view's lines while they're made: not on the stack (the board's is 8 KB)
  char domains[160]; // the domains named, comma-separated: what translations were asked for
  int errors;        // malformed messages, results that failed
  char error[96];    // the last such failure, said plainly
} ha;

// What ha_message found changed.
enum { HA_NOTHING = 0, HA_STATES = 1, HA_LAYOUT = 2 };

int ha_init(ha *h, ha_alloc_fn al, ha_free_fn fr, ha_send_fn send, void *ctx);  // 0 when out of memory
void ha_free(ha *h);
// Logged in (again): ask for everything. lang: the board's ("en", "ro").
void ha_start(ha *h, const char *lang);
// One message from Home Assistant: an HA_* mask.
int ha_message(ha *h, const char *json, uint32_t n);

// The views the board can show (each dashboard's, in order, HA_MAX_VIEWS at most).
int ha_views(const ha *h);
// View i as text into out (cap >= HA_VIEW_BYTES + 1), and a name for it that stays the same while the
// dashboards do (for the view last looked at): "<url_path>#<its place>". epoch: when the states
// shown were last known to be current (0: now). default_name: the default dashboard's when it has none.
int ha_render(const ha *h, int i, uint32_t epoch, const char *default_name, char *out, int cap, char *chan, int chancap);

// For tests and the app: a value of a top-level field ("type", "id"...) of a message.
int ha_json_int(const char *json, uint32_t n, const char *key, int *out);
