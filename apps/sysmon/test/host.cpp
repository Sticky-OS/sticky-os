// System Monitor on this computer: the app with a stand-in firmware (no screen: drawing is recorded and
// checked to stay on the app's part of it), fed the messages computers send, good and bad,
// from several machines, in both orientations.
#include "sticky_app.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <map>
#include <string>
#include <utility>
#include <vector>

extern "C" int app_main(int, char **);
static long shapes;
static std::vector<std::string> shown;
static std::vector<std::pair<std::string, std::string>> host;  // channel, message: what the firmware keeps
static std::map<std::string, std::string> store;
static int saves;
static int W, H;
static const int TOP = 96;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void inside(int x, int y, int w, int h) { CHECK(x >= 0 && y >= TOP && w >= 0 && h >= 0 && x + w <= W && y + h <= H); shapes++; }
struct Rect { int x, y, w, h; };
static std::vector<Rect> fills;  // fill_rect only: a chart's bars and ticks among them
static void fr(int x, int y, int w, int h, int) { inside(x, y, w, h); fills.push_back({x, y, w, h}); }
static void rc(int x, int y, int w, int h, int) { inside(x, y, w, h); }
static void rr(int x, int y, int w, int h, int, int, int) { inside(x, y, w, h); }
static void ln(int x0, int y0, int x1, int y1, int) { inside(x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, abs(x1 - x0), abs(y1 - y0)); }
static void ci(int, int, int, int, int) { shapes++; }
static int tw(int f, const char *s) {
  int n = 0;  // characters, not bytes: a letter of two bytes is as wide as one of one
  for (; *s; s++) n += ((unsigned char)*s & 0xC0) != 0x80;
  return n * (f == 3 || f == 4 ? 16 : f == 0 || f == 5 ? 8 : 11);
}
static void tx(int x, int y, int f, int, const char *s) {
  CHECK(y > TOP && y < H);
  if (*s) {
    if (!(x >= 0 && x + tw(f, s) <= W)) printf("off screen at %d: %s\n", x, s);
    CHECK(x >= 0 && x + tw(f, s) <= W);
    shown.push_back(s);
  }
}
static uint32_t ms() { return 0; }
static int64_t nowUtc;  // 0: the board doesn't know the time
static int tzOff;       // the board's zone, seconds east of UTC
static int lt(int *h, int *m, int *s, int *wd) {
  if (!nowUtc) return 0;
  int t = (int)(((nowUtc + tzOff) % 86400 + 86400) % 86400);
  *h = t / 3600, *m = t % 3600 / 60, *s = t % 60, *wd = 0;
  return 1;
}
static void lg(const char *l) { printf("  app: %s\n", l); }
static void rd() {}
static void *al(uint32_t n) { void *p = malloc(n); if (p) memset(p, 0xA5, n); return p; }  // not zeroed: the app must set what it reads
static void fe(void *p) { free(p); }
static int fm(char *b, uint32_t n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
static int rf(const char *, uint32_t, void *, uint32_t) { return -1; }
static int64_t utc() { return nowUtc; }
static const char *langCode = "en";
static const char *lang() { return langCode; }
static void tri(int, int, int, int, int, int, int, int) { shapes++; }
static void thick(int, int, int, int, int, int) { shapes++; }
static int load(const char *k, void *b, uint32_t n) {
  auto it = store.find(k);
  if (it == store.end()) return -1;
  size_t c = it->second.size() < n ? it->second.size() : n;
  memcpy(b, it->second.data(), c);
  return (int)c;
}
static int save(const char *k, const void *b, uint32_t n) { store[k] = std::string((const char *)b, n), saves++; return 0; }
static void input(const char *, const char *, const char *, int, int) {}
static int hr(int i, char *chan, uint32_t cn, char *buf, uint32_t n, uint32_t *age) {
  if (i < 0 || i >= (int)host.size() || !buf || !n) return -1;
  if (chan && cn) { size_t c = host[i].first.size() < cn - 1 ? host[i].first.size() : cn - 1; memcpy(chan, host[i].first.data(), c), chan[c] = 0; }
  size_t k = host[i].second.size() < n - 1 ? host[i].second.size() : n - 1;
  memcpy(buf, host[i].second.data(), k), buf[k] = 0;
  if (age) *age = 5000;
  return (int)k;
}
static bool has(const char *t) { for (auto &s : shown) if (s == t) return true; return false; }
static const char ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static char enc(int pct) { return ALPHA[(pct * 63 + 50) / 100]; }
static int dec(char c) { return (int)((strchr(ALPHA, c) - ALPHA) * 100 + 31) / 63; }
static std::string pts(int n, int lo, int hi) {  // n points from lo to hi percent
  std::string s;
  for (int i = 0; i < n; i++) s += enc(lo + (hi - lo) * i / (n - 1));
  return s;
}
static std::string hhmm(int64_t epoch, int off) {
  int t = (int)(((epoch + off) % 86400 + 86400) % 86400);
  char b[8];
  snprintf(b, sizeof b, "%02d:%02d", t / 3600, t % 3600 / 60);
  return b;
}
static bool hasPart(const char *t) { for (auto &s : shown) if (s.find(t) != std::string::npos) return true; return false; }

int main() {
  const sticky_app *app = nullptr;
  char *argv[1] = {(char *)&app};
  if (app_main(1, argv) || !app || app->api != 3 || !app->event) return puts("no app"), 1;
  const char *mac = "Mac Studio|21:14\nCPU|12%|12\nMemory|30.1 / 48 GB|63\nDisk|868 / 926 GB|94\nBattery|100%, charging|100\nLoad|1.93 2.08 2.11|-\nUptime|30d 12h\n";
  const char *lin = "homeserver|21:15\nCPU|40%|40\n";
  for (int orient = 0; orient < 2; orient++) {
    W = orient ? 800 : 480, H = orient ? 480 : 800;
    sticky_api api = {STICKY_API_VERSION, sizeof(sticky_api), (int16_t)W, (int16_t)H, (int16_t)TOP,
                      fr, rc, rr, ln, ci, tx, tw, ms, lt, lg, rd, al, fe, fm, rf, utc, lang, tri, thick, load, save, input, hr, 0, 0, 0, 0};
    void *st = nullptr;
    nowUtc = 0, tzOff = 0;
    auto draw = [&](const char *what) {
      shown.clear(), fills.clear(), shapes = 0;
      app->draw(st, &api);
      for (auto &t : shown) CHECK(t[0] != '@');  // a row's past is never a row
      printf("%s %s: %ld shapes, %zu texts\n", orient ? "landscape" : "portrait", what, shapes, shown.size());
    };
    // A message as the firmware delivers it: kept under its channel, then the event with its index.
    auto send = [&](const std::string &chan, const std::string &m) {
      int i = 0;
      for (; i < (int)host.size() && host[i].first != chan; i++) {}
      if (i == (int)host.size()) host.push_back({chan, m});
      else host[i].second = m;
      sticky_event e = {STICKY_EV_HOST, i, 0, m.c_str()};
      return app->event(st, &api, &e);
    };
    auto ev = [&](int type, int a, int b) { sticky_event e = {type, a, b, nullptr}; return app->event(st, &api, &e); };
    const int HY = TOP + 30;  // a tap in the title line

    host.clear(), store.clear(), saves = 0;
    st = app->open(&api);
    draw("nothing yet");
    CHECK(has("Waiting for a computer."));
    CHECK(app->tap(st, &api, 100, 300) == 0 && ev(STICKY_EV_MOVE, 1, 0) == STICKY_IGNORED && ev(STICKY_EV_OK, 0, 0) == STICKY_IGNORED);

    // One machine: no pager, the buttons are the firmware's.
    CHECK(send("mac", mac) == STICKY_REDRAW);
    draw("one machine");
    CHECK(has("Mac Studio") && has("21:14") && has("CPU") && has("12%") && has("Uptime") && has("30d 12h") && has("CPU, last hour"));
    CHECK(!hasPart("1/1") && !has(">"));
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_IGNORED && ev(STICKY_EV_MOVE, -1, 0) == STICKY_IGNORED);
    CHECK(ev(STICKY_EV_SWIPE, -200, 0) == STICKY_IGNORED && app->tap(st, &api, W - 28, HY) == 0);

    // A second one: the pager appears; its messages don't redraw the first's screen.
    CHECK(send("linux", lin) == STICKY_REDRAW);
    draw("two machines, the first shown");
    CHECK(has("1/2") && has(">") && !has("<") && has("Mac Studio"));
    CHECK(send("linux", lin) == STICKY_HANDLED && send("mac", mac) == STICKY_REDRAW);
    CHECK(saves == 0);

    // The buttons: ignored at the ends, so the firmware changes app there.
    CHECK(ev(STICKY_EV_MOVE, -1, 0) == STICKY_IGNORED);
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW);
    draw("the second, by the DOWN button");
    CHECK(has("2/2") && has("<") && !has(">") && has("homeserver") && has("40%") && !has("Mac Studio"));
    CHECK(store["machine"] == "linux" && saves == 1);
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_IGNORED && saves == 1);
    // Swipes: right = the one before, left = the next; short, upright and past-the-end ones are not ours.
    CHECK(ev(STICKY_EV_SWIPE, 30, 0) == STICKY_IGNORED && ev(STICKY_EV_SWIPE, 100, 150) == STICKY_IGNORED && ev(STICKY_EV_SWIPE, 0, -200) == STICKY_IGNORED);
    CHECK(ev(STICKY_EV_SWIPE, 120, 10) == STICKY_REDRAW);
    draw("the first, by a swipe right");
    CHECK(has("1/2") && has("Mac Studio") && store["machine"] == "mac");
    CHECK(ev(STICKY_EV_SWIPE, 120, 0) == STICKY_IGNORED);
    CHECK(ev(STICKY_EV_SWIPE, -120, 0) == STICKY_REDRAW && ev(STICKY_EV_SWIPE, -120, 0) == STICKY_IGNORED);
    // The pager's two halves.
    CHECK(app->tap(st, &api, W - 28, HY) == 0);  // already the last
    CHECK(app->tap(st, &api, W - 150, HY) == 1);
    draw("the first, by the pager");
    CHECK(has("1/2") && has("Mac Studio"));
    CHECK(app->tap(st, &api, W - 150, HY) == 0 && app->tap(st, &api, 60, HY) == 0);
    CHECK(app->tap(st, &api, W - 28, HY) == 1 && app->tap(st, &api, W - 150, HY) == 1);

    // A row with a percent opens its chart; one without does nothing.
    int loadX = orient ? 420 : 30, loadY = orient ? TOP + 62 + 58 + 10 : TOP + 62 + 4 * 58 + 10;
    CHECK(app->tap(st, &api, loadX, loadY) == 0);
    CHECK(app->tap(st, &api, 30, TOP + 62 + 58 + 20) == 1);  // Memory
    draw("Memory, full screen");
    CHECK(has("< Back") && has("Memory") && has("30.1 / 48 GB") && has("1h") && has("24h") && has("7d") && has("30d") && has("-1h") && has("now") && hasPart("min 63%") && hasPart("max 63%") && has("1/2"));
    CHECK(!has("CPU") && hasPart("Mac Studio"));
    CHECK(send("mac", "Mac Studio|21:15\nCPU|50%|50\nMemory|40 / 48 GB|83\n") == STICKY_REDRAW);
    draw("Memory, a new message");
    CHECK(has("40 / 48 GB") && hasPart("min 63%") && hasPart("max 83%") && hasPart("avg 70%"));
    CHECK(app->tap(st, &api, 300, 400) == 0);  // nothing to tap in the chart
    CHECK(app->tap(st, &api, 30, HY) == 1);
    draw("back, by Back");
    CHECK(!has("< Back") && has("CPU") && has("50%"));
    CHECK(send("mac", mac) == STICKY_REDRAW);  // all six rows again
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1 && ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW && ev(STICKY_EV_OK, 0, 0) == STICKY_IGNORED);
    draw("back, by OK");
    CHECK(!has("< Back"));
    // In a chart, to another machine: the same row there if it has a percent, else that machine's rows.
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1 && ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW);
    draw("CPU, the second machine");
    CHECK(has("< Back") && has("CPU") && has("40%") && hasPart("homeserver") && has("2/2"));
    CHECK(ev(STICKY_EV_MOVE, -1, 0) == STICKY_REDRAW && ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    CHECK(app->tap(st, &api, 30, TOP + 62 + 58 + 20) == 1 && ev(STICKY_EV_SWIPE, -100, 0) == STICKY_REDRAW);
    draw("Memory isn't on the second: its rows");
    CHECK(!has("< Back") && has("homeserver") && has("CPU"));
    // The row shown loses its percent: back to the rows.
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1 && send("linux", "homeserver|21:16\nCPU|n/a|-\n") == STICKY_REDRAW);
    draw("the charted row has no percent now");
    CHECK(!has("< Back") && has("n/a"));

    // More than an hour of samples, some over 100, then a full house: the ninth is refused.
    for (int i = 0; i < 200; i++) send("linux", "M|t\nCPU|x|" + std::to_string(i % 140) + "\n");
    draw("a full hour");
    for (int i = 0; i < 6; i++) CHECK(send("m" + std::to_string(i), "Machine " + std::to_string(i) + "|t\nCPU|1%|1\n") == STICKY_REDRAW);
    CHECK(send("ninth", "Ninth|t\nCPU|1%|1\n") == STICKY_HANDLED);
    for (int i = 0; i < 12; i++) ev(STICKY_EV_MOVE, 1, 0);
    draw("eight machines, the last");
    CHECK(has("8/8") && has("Machine 5") && !has("Ninth"));
    CHECK(send("ninth", "Ninth|t\nCPU|1%|1\n") == STICKY_HANDLED && send("m5", "Machine 5|u\nCPU|2%|2\n") == STICKY_REDRAW);
    for (int i = 0; i < 12; i++) ev(STICKY_EV_MOVE, -1, 0);
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1);
    draw("CPU of the first, a full hour of gaps and bars");

    // Bad ones: empty, no rows, too many rows, fields too long, a cut UTF-8 character, no line ends, binary.
    for (std::string bad : {std::string(""), std::string("|"), std::string("\n\n\n"), std::string("only a title"),
                            std::string(1024, 'x'), std::string(1024, '|'), std::string(1024, '\n'),
                            std::string("T|s\n") + std::string(40, 'a') + "\xC4\x83|" + std::string(100, 'v') + "|999999999999\n",
                            std::string("T|s\nA|1|-5\nB|2|abc\nC||\n|v|3\nD|4|50|extra|more\n"),
                            std::string("a|b\n1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n"), std::string("\xff\xfe\x01|\x80\n\xC3|\xE2\x82|7\n"),
                            std::string(60, 'T') + "|" + std::string(60, 's') + "\n" + std::string(30, 'L') + "|" + std::string(60, 'v') + "|50\n"}) {
      send("mac", bad);
      draw("a bad message");
      for (int y = TOP + 10; y < H; y += 40)
        for (int x = 10; x < W; x += 90) app->tap(st, &api, x, y);
      draw("after taps all over");
      ev(STICKY_EV_OK, 0, 0);
    }
    // An unnamed sender (the cable), and an event whose index host_read doesn't know: the event's own text, channel "".
    host.clear();
    sticky_event raw = {STICKY_EV_HOST, 99, 0, "Cable|now\nCPU|7%|7\n"};
    CHECK(app->event(st, &api, &raw) == STICKY_HANDLED);  // full: no room for a new one
    app->close(st, &api);

    // Opened with messages waiting: all there, the machine last looked at shown.
    host = {{"mac", mac}, {"linux", lin}, {"", "Cable|now\nCPU|7%|7\n"}};
    store["machine"] = "linux";
    st = app->open(&api);
    draw("opened with three waiting, the second remembered");
    CHECK(has("2/3") && has("homeserver") && has("40%"));
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW);
    draw("the cable's");
    CHECK(has("3/3") && has("Cable") && store["machine"] == "");
    app->close(st, &api);
    st = app->open(&api);
    draw("opened again: the cable's remembered");
    CHECK(has("3/3") && has("Cable"));
    app->close(st, &api);

    // The remembered one comes later: shown when it does, unless another was chosen meanwhile.
    host.clear(), store["machine"] = "linux";
    st = app->open(&api);
    CHECK(send("mac", mac) == STICKY_REDRAW && send("linux", lin) == STICKY_REDRAW);
    draw("the remembered one arrived second");
    CHECK(has("2/2") && has("homeserver"));
    app->close(st, &api);
    host.clear(), store["machine"] = "linux";
    st = app->open(&api);
    send("mac", mac), send("m1", lin);
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW && send("linux", lin) == STICKY_REDRAW);
    draw("another was chosen first: it stays");
    CHECK(has("2/3"));
    // The one shown is taken off the broker: the firmware says "read them all again" (a = -1).
    host.erase(host.begin() + 1);
    CHECK(ev(STICKY_EV_HOST, -1, 0) == STICKY_REDRAW);
    draw("the one shown was taken away");
    CHECK(has("1/2") && has("Mac Studio") && !hasPart("m1"));
    // Another goes: the one shown stays the one shown.
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW);
    host.erase(host.begin());
    CHECK(ev(STICKY_EV_HOST, -1, 0) == STICKY_REDRAW);
    draw("another was taken away");
    CHECK(has("homeserver") && !hasPart("1/") && !hasPart("2/"));
    // An older message than the one shown (the broker's copy after the cable's newer one) isn't taken.
    CHECK(send("linux", "homeserver|t|2000\nCPU|41%|41\n") == STICKY_REDRAW);
    CHECK(send("linux", "homeserver|t|1000\nCPU|77%|77\n") == STICKY_HANDLED);
    draw("an older message");
    CHECK(has("41%") && !has("77%"));
    // The last goes: the empty screen, and why the broker can't be read (a = -2).
    host.clear();
    CHECK(ev(STICKY_EV_HOST, -1, 0) == STICKY_REDRAW);
    sticky_event why = {STICKY_EV_HOST, -2, 0, "Not authorized"};
    CHECK(app->event(st, &api, &why) == STICKY_REDRAW && app->event(st, &api, &why) == STICKY_HANDLED);
    draw("nothing, and the broker's reason");
    CHECK(has("Waiting for a computer.") && has("stickyos.org/monitor") && has("Broker: Not authorized"));
    app->close(st, &api);


    // ---------------------------------------------------------------- spans
    // The detail screen's chart box, and what is drawn in it: bars and ticks, all inside.
    const int GX = 20, GY = TOP + 132 + 44 + 6, GW = W - 40, GH = (H - 28 - GY) > 320 ? 320 : H - 28 - GY;
    auto bars = [&]() {
      int n = 0, rightmost = 0;
      for (auto &r : fills) {
        if (r.y < GY) continue;  // the selector's inked target
        CHECK(r.x >= GX + 2 && r.x + r.w <= GX + GW - 2 && r.y >= GY + 2 && r.y + r.h <= GY + GH - 2 && r.w >= 1 && r.h >= 1);
        if (r.x + r.w > rightmost) rightmost = r.x + r.w;
        n++;
      }
      if (n) CHECK(rightmost == GX + GW - 2);  // the newest touches the box's edge
      return n;
    };
    auto span = [&](int i) { return app->tap(st, &api, 20 + i * 84 + 38, TOP + 132 + 22); };
    host.clear(), store.clear(), nowUtc = 0;
    st = app->open(&api);
    std::string box = "Box|12:00\nCPU|50%|50\nMem|x|20\nLoad|1.0|-\n@h|0|" + pts(60, 0, 100) + "\n@d|0|" + pts(96, 10, 40) + "|" + pts(96, 50, 90) +
                      "\n@w|0|" + std::string(84, '.') + "|" + std::string(84, '.') + "\n";
    CHECK(send("box", box) == STICKY_REDRAW);
    draw("spans: the rows");
    CHECK(has("CPU") && has("Mem") && has("Load") && has("CPU, last hour") && !hasPart("@"));
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1);
    draw("spans: CPU, the hour as sent");
    CHECK(bars() == 60 && hasPart("min 0%") && hasPart("max 100%") && has("-1h") && has("now"));
    CHECK(span(0) == 0 && span(1) == 1 && span(1) == 0);
    draw("spans: CPU, 24 hours");
    CHECK(bars() == 96 * 2 && has("-24h"));  // a bar and its tick each
    {
      std::string lo = "min " + std::to_string(dec(enc(10))) + "%", hi = "max " + std::to_string(dec(enc(90))) + "%";
      CHECK(hasPart(lo.c_str()) && hasPart(hi.c_str()));
    }
    CHECK(span(2) == 1);
    draw("spans: CPU, 7 days of no data");
    CHECK(bars() == 0 && has("No data for this span yet") && !has("-7d"));
    CHECK(span(3) == 1);
    draw("spans: CPU, 30 days never sent");
    CHECK(bars() == 0 && has("No data for this span yet"));
    // The span stays: back, into another row, to another machine.
    CHECK(span(1) == 1 && ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    CHECK(app->tap(st, &api, 30, TOP + 62 + 58 + 20) == 1);
    draw("spans: Mem, still 24 hours, nothing sent for it");
    CHECK(has("Mem") && bars() == 0 && has("No data for this span yet"));
    // No @h for Mem: its hour is the messages' own samples.
    CHECK(span(0) == 1);
    draw("spans: Mem, the hour from the messages");
    CHECK(bars() == 1 && hasPart("min 20%"));
    send("box", box), send("box", box);
    draw("spans: Mem, three messages");
    CHECK(bars() == 3);
    CHECK(send("other", "Other|t\nA|1|1\nB|2|2\n") == STICKY_REDRAW && ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW && span(1) == 1);
    draw("spans: another machine, the same row");
    CHECK(has("B") && has("< Back"));
    CHECK(ev(STICKY_EV_MOVE, -1, 0) == STICKY_REDRAW && ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    // Lines that don't fit: a wrong letter, rows out of range, no points, a short run (the newest), a long one
    // (the extra left out), characters that mean nothing, the same span twice (the last counts).
    std::string odd = "Box|t\nCPU|50%|50\n@x|0|AAAA\n@h|9|" + pts(60, 0, 100) + "\n@h|0\n@h||AAAA\n@|0|AA\n@d|0|" + std::string(96, 'A') + "|" + std::string(96, '_') +
                      "\n@d|0|" + std::string(10, '_') + "\n@w|0|" + std::string(200, 'g') + "|" + std::string(3, '_') + "\n@m|0|!!~ " + std::string(86, 'A') +
                      "\n@h|3|" + std::string(60, '_') + "\n@d|99999999999999999999|" + std::string(96, '_') + "\n";
    host.clear();
    app->close(st, &api);
    st = app->open(&api);
    CHECK(send("box", odd) == STICKY_REDRAW);
    draw("odd lines: one row");
    CHECK(has("CPU") && has("50%") && !hasPart("AAAA") && !hasPart("___"));
    CHECK(app->tap(st, &api, 30, TOP + 62 + 58 + 20) == 0);  // no second row came of them
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1);
    draw("odd lines: the hour, from the message itself");
    CHECK(bars() == 1 && hasPart("min 50%"));
    CHECK(span(1) == 1);
    draw("odd lines: 24 hours, the last line, ten points");
    CHECK(bars() == 10 && hasPart("min 100%") && hasPart("max 100%"));
    CHECK(span(2) == 1);
    draw("odd lines: 7 days, 84 of 200, three highs");
    CHECK(bars() == 84 + 3 && hasPart("max 100%"));
    {
      std::string lo = "min " + std::to_string(dec('g')) + "%";
      CHECK(hasPart(lo.c_str()));
    }
    CHECK(span(3) == 1);
    draw("odd lines: 30 days, four that mean nothing");
    CHECK(bars() == 86 && hasPart("min 0%") && hasPart("max 0%") && has("-30d"));
    // A message without the span after one with it: that span has no data.
    CHECK(send("box", "Box|t\nCPU|50%|50\n") == STICKY_REDRAW);
    draw("the past left out of the next message");
    CHECK(bars() == 0 && has("No data for this span yet"));
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);

    // When it was measured: in the board's time once both clocks are known, and how long ago.
    nowUtc = 1796947200 + 13 * 3600 + 7 * 60, tzOff = 7200;
    auto timed = [&](long ago) { return std::string("Box|sender-time|") + std::to_string(nowUtc - ago) + "\nCPU|50%|50\n"; };
    send("box", timed(120));
    draw("measured 2 minutes ago");
    CHECK(has(hhmm(nowUtc - 120, tzOff).c_str()) && !hasPart("ago") && !hasPart("sender-time"));
    nowUtc += 5 * 60 + 59 - 120;  // the same message, as the board's clock goes on
    draw("measured 5 minutes ago");
    CHECK(has("5 min ago") && !hasPart(":"));
    nowUtc += 3 * 3600 + 3599 - 359;
    draw("measured 3 hours ago");
    CHECK(has("3 h ago"));
    nowUtc += 2 * 86400 + 5000 - 3 * 3600 - 3599;
    draw("measured 2 days ago");
    CHECK(has("2 d ago"));
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1);
    draw("measured 2 days ago, in the chart");
    CHECK(hasPart("2 d ago") && hasPart("Box, "));
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    // The board's language: the rows it knows by their key, the app's own words; a row without a key as sent.
    langCode = "ro";
    send("box", std::string("Box|t|") + std::to_string(nowUtc - 2 * 86400 - 5000) + "\nCPU|50%|50|cpu\nMemory|1 / 2 GB|50|mem\nGPU|9%|9\nUptime|3d|-|up\nX|1|5|nosuchkey\n");
    draw("in Romanian");
    CHECK(has("Memorie") && has("GPU") && has("Pornit de") && has("X") && !has("Memory") && has("acum 2 z") && has("CPU, ultima or\xC4\x83"));
    CHECK(app->tap(st, &api, 30, TOP + 62 + 20) == 1);
    draw("a chart in Romanian");
    CHECK(has("< \xC3\x8Enapoi") && hasPart("acum 2 z"));
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    langCode = "uk";
    draw("in Ukrainian");
    CHECK(has("\xD0\x9D\xD0\xB0\xD0\xB2\xD0\xB0\xD0\xBD\xD1\x82\xD0\xB0\xD0\xB6\xD0\xB5\xD0\xBD\xD0\xBD\xD1\x8F") == false && has("\xD0\x9F\xD0\xB0\xD0\xBC'\xD1\x8F\xD1\x82\xD1\x8C"));
    langCode = "xx";  // a language the app has no words for: English
    draw("in an unknown language");
    CHECK(has("Memory") && has("Uptime"));
    langCode = "en";
    // West of UTC, across midnight: 02:30 UTC is 21:30 the day before. East, the other way: 23:10 is 01:10.
    nowUtc = 1796947200 - 1796947200 % 86400 + 2 * 3600 + 30 * 60 + 60, tzOff = -5 * 3600;
    send("box", timed(60));
    draw("west of UTC, the day before");
    CHECK(has("21:30"));
    nowUtc = 1796947200 - 1796947200 % 86400 + 23 * 3600 + 10 * 60 + 30, tzOff = 7200;
    send("box", timed(30));
    draw("east of UTC, the day after");
    CHECK(has("01:10"));
    // Its clock ahead of the board's: no "ago". No epoch, a bad one, or no clock here: as the machine worded it.
    send("box", timed(-200));
    draw("measured a little in the future");
    CHECK(!hasPart("ago") && !hasPart("sender-time"));
    send("box", timed(-5000));  // far ahead: its clock is wrong, so its own words
    draw("measured far in the future");
    CHECK(has("sender-time"));
    send("box", "Box|sender-time\nCPU|50%|50\n");
    draw("no epoch");
    CHECK(has("sender-time"));
    send("box", "Box|sender-time|99999999999999\nCPU|50%|50\n");
    draw("an epoch past 32 bits");
    CHECK(has("sender-time"));
    send("box", "Box|sender-time|12ab\nCPU|50%|50\n");
    draw("an epoch that isn't a number");
    CHECK(has("sender-time"));
    nowUtc = 0;
    send("box", "Box|sender-time|1796947200\nCPU|50%|50\n");
    draw("the board doesn't know the time");
    CHECK(has("sender-time"));

    // As large as a message gets: 4096 bytes, eight rows, every span of each as far as it fits.
    std::string big = "Big machine|12:00|1796947200\n";
    for (int r = 0; r < 8; r++) big += "Row" + std::to_string(r) + "|" + std::to_string(r * 10) + "%|" + std::to_string(r * 10) + "\n";
    for (int r = 0; r < 8; r++) big += "@h|" + std::to_string(r) + "|" + pts(60, 5, 95) + "\n";
    for (int r = 0; r < 8 && big.size() < 3800; r++) big += "@d|" + std::to_string(r) + "|" + pts(96, 5, 50) + "|" + pts(96, 60, 100) + "\n";
    big += "@w|0|";
    while (big.size() < 4096) big += 'k';  // cut mid-run, no line end
    CHECK(big.size() == 4096);
    CHECK(send("big", big) == STICKY_REDRAW && ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW);
    draw("a 4096-byte message");
    CHECK(has("Big machine") && has("Row7") && has("70%"));
    CHECK(app->tap(st, &api, 30, TOP + 62 + 58 + 20) == 1 && span(0) == 1);
    draw("a 4096-byte message, Row1's hour");
    CHECK(bars() == 60);
    CHECK(span(1) == 1);
    draw("a 4096-byte message, Row1's day");
    CHECK(bars() == 96 * 2);
    for (int y = TOP + 10; y < H; y += 30)
      for (int x = 10; x < W; x += 50) app->tap(st, &api, x, y), app->draw(st, &api);
    app->close(st, &api);
    nowUtc = 0;

    // A firmware without host_read (a v2 table): the event's text still shows.
    sticky_api old = api;
    old.size = (uint16_t)offsetof(sticky_api, host_read);
    host.clear(), store.clear();
    st = app->open(&old);
    sticky_event e2 = {STICKY_EV_HOST, 0, 0, mac};
    CHECK(app->event(st, &old, &e2) == STICKY_REDRAW);
    shown.clear();
    app->draw(st, &old);
    CHECK(has("Mac Studio"));
    app->close(st, &old);
  }
  printf(fails ? "%d FAILED\n" : "sysmon: ok\n", fails);
  return fails ? 1 : 0;
}
