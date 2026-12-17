// A stand-in firmware for running an app on a computer: the API with no screen
// (drawing is counted, text is measured as 11 px a byte), so its screens, taps,
// events and saved settings run under the sanitizers. Not a picture: that needs a board.
#include "sticky_app.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <map>
#include <string>
#include <vector>
#include <ctime>

extern "C" int app_main(int, char **);
static long draws, texts;
static std::map<std::string, std::string> store;
static std::string typedTitle;
static bool typing;
static int64_t nowUtc = 1796194200;  // Wednesday 2 December 2026, 08:50 in Bucharest
static std::vector<std::string> shown;

static void fr(int, int, int, int, int) { draws++; }
static void rr(int, int, int, int, int, int, int) { draws++; }
static void ln(int, int, int, int, int) { draws++; }
static void ci(int, int, int, int, int) { draws++; }
static void tx(int, int, int, int, const char *s) { texts++, shown.push_back(s); }
static int tw(int f, const char *s) { return (int)strlen(s) * (f == 3 || f == 4 ? 16 : 11); }
static uint32_t ms() { return 0; }
static int lt(int *h, int *m, int *s, int *w) { return 0; }
static void lg(const char *l) { printf("  app: %s\n", l); }
static void rd() {}
static void *al(uint32_t n) { return calloc(1, n); }
static void fe(void *p) { free(p); }
static int fm(char *b, uint32_t n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
static int rf(const char *, uint32_t, void *, uint32_t) { return -1; }
static int64_t utc() { return nowUtc; }
static const char *langCode = "en";
static const char *lang() { return langCode; }
static void tri(int, int, int, int, int, int, int, int) { draws++; }
static void thick(int, int, int, int, int, int) { draws++; }
static int load(const char *k, void *b, uint32_t n) { auto it = store.find(k); if (it == store.end()) return -1; memcpy(b, it->second.data(), std::min<size_t>(n, it->second.size())); return (int)std::min<size_t>(n, it->second.size()); }
static int save(const char *k, const void *b, uint32_t n) { store[k] = std::string((const char *)b, n); return 0; }
static void input(const char *t, const char *h, const char *i, int m, int f) { typing = true, typedTitle = t; }

int main() {
  const sticky_app *app = nullptr;
  char *argv[1] = {(char *)&app};
  if (app_main(1, argv) || !app || app->api > STICKY_API_VERSION || !app->event) return puts("no app"), 1;
  for (int orient = 0; orient < 2; orient++)
  for (const char *l : {"en", "ro"}) {
    langCode = l;
    sticky_api api = {STICKY_API_VERSION, sizeof(sticky_api), (int16_t)(orient ? 800 : 480), (int16_t)(orient ? 480 : 800), 96,
                      fr, fr, rr, ln, ci, tx, tw, ms, lt, lg, rd, al, fe, fm, rf, utc, lang, tri, thick, load, save, input, 0, 0};
    void *st = app->open(&api);
    auto draw = [&](const char *what) { shown.clear(); draws = texts = 0; app->draw(st, &api); printf("%s %s %s: %ld shapes, %ld texts; first: %s | %s\n", orient ? "landscape" : "portrait", l, what, draws, texts, shown.size() > 0 ? shown[0].c_str() : "", shown.size() > 3 ? shown[3].c_str() : ""); };
    // Taps go to the centre of a target: the app's ids aren't visible here, so tap by scanning.
    auto tapAt = [&](int x, int y) { int r = app->tap(st, &api, x, y); return r; };
    draw("home (no favourite)");
    tapAt(orient ? 600 : 360, orient ? 440 : 755);  // Neighborhoods (bottom right / landscape: lower button)
    draw("after tapping Neighborhoods");
    tapAt(orient ? 360 : 440, 96 + 4 + 48 + 8 + 10 + 48 + 27);  // the first row's star
    draw("after starring the first");
    tapAt(28, 96 + 4 + 24);  // back
    draw("back home");
    for (int k = 0; k < 4; k++) { int r = app->event(st, &api, new sticky_event{STICKY_EV_SWIPE, 0, -200, nullptr}); printf("  swipe up -> %d\n", r); }
    sticky_event mv = {STICKY_EV_MOVE, 1, 0, nullptr};
    printf("  move down -> %d\n", app->event(st, &api, &mv));
    tapAt(orient ? 100 : 120, orient ? 370 : 755);  // Lines
    draw("lines");
    tapAt(28, 96 + 4 + 48 + 8 + 24);  // the search field
    printf("  search keyboard asked: %s (%s)\n", typing ? "yes" : "no", typedTitle.c_str());
    sticky_event te = {STICKY_EV_TEXT, 1, 0, "Mănăștur"};
    app->event(st, &api, &te);
    draw("lines, search Mănăștur");
    te.text = "zzzz";
    app->event(st, &api, &te);
    draw("lines, search zzzz");
    te.text = "";
    app->event(st, &api, &te);
    app->draw(st, &api);  // the firmware draws after an event, so the taps see this screen
    tapAt(100, 96 + 4 + 48 + 8 + 48 + 10 + 30);  // the first line
    draw("a line");
    for (int t : {0, 6 * 3600, 22 * 3600}) { nowUtc = 1796194200 + t; draw("a line, later"); }
    nowUtc = 0;
    draw("a line, clock unknown");
    nowUtc = 1796194200;
    sticky_event ok = {STICKY_EV_OK, 0, 0, nullptr};
    printf("  OK -> %d\n", app->event(st, &api, &ok));
    app->close(st, &api);
    printf("  saved prefs: %zu bytes\n", store.count("prefs") ? store["prefs"].size() : 0);
  }
  return 0;
}
