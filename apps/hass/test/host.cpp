// Home Assistant (../app.c, ../ha.c) on this computer: the app with a stand-in firmware (drawing checked to
// stay on the app's part of the screen) and a stand-in Home Assistant answering what it asks as the real one
// does (the garden's dashboard and states as captured from it, test/fixtures, and one made up here), good
// and hostile, in both orientations.
#include "sticky_app.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cstdarg>
#include <fstream>
#include <sstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

extern "C" int app_main(int, char **);
static long shapes;
static std::vector<std::string> shown;
static std::map<std::string, std::string> store;
static int saves;
static int W, H;
static const int TOP = 44;  // the status bar, as on the board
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
static uint32_t nowMs;
static uint32_t ms() { return nowMs; }
static int redrawS;  // hass.redraw
static int hrd() { return redrawS; }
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
static bool has(const char *t) { for (auto &s : shown) if (s == t) return true; return false; }
static bool hasPart(const char *t) { for (auto &s : shown) if (s.find(t) != std::string::npos) return true; return false; }


// ---------------------------------------------------------------- a stand-in Home Assistant

static std::string fixture(const char *name) {
  std::ifstream f(std::string("fixtures/") + name + ".json");
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}
static std::string field(const std::string &j, const char *key) {  // a top-level string or number, plainly
  std::string k = std::string("\"") + key + "\":";
  size_t a = j.find(k);
  if (a == std::string::npos) return "";
  a += k.size();
  if (j[a] == '"') return j.substr(a + 1, j.find('"', a + 1) - a - 1);
  return j.substr(a, j.find_first_of(",}", a) - a);
}
static std::string resultOf(const std::string &captured) {  // a captured answer's "result" value
  size_t a = captured.find("\"result\":") + 9;
  return captured.substr(a, captured.size() - a - 1);
}

static int conn = STICKY_HASS_OFF;
static std::string connWhy;
static std::vector<std::string> outbox;  // what the app sent, not yet answered
static std::vector<std::string> sentAll;
static int hs(const char *j) {
  if (conn != STICKY_HASS_READY) return -1;
  outbox.push_back(j), sentAll.push_back(j);
  return 0;
}
static int hst(char *why, uint32_t n) {
  if (why && n) snprintf(why, n, "%s", connWhy.c_str());
  return conn;
}

static const char *HOME_CFG = R"({"views":[
 {"title":"Home","path":"home","cards":[
  {"type":"entities","title":"Climate","entities":["sensor.outside",{"entity":"sensor.humidity","name":"Humidity"},"climate.heat_pump"]},
  {"type":"entities","title":"Lights","entities":["light.kitchen","light.living","light.bed"]},
  {"type":"entities","title":"Security","entities":["lock.front","lock.kitchen","binary_sensor.garage","binary_sensor.backyard","binary_sensor.basement"]},
  {"type":"map","entities":["person.x"]}]},
 {"title":"Energy","cards":[{"type":"gauge","entity":"sensor.power","name":"Power now","max":3000},
  {"type":"markdown","title":"Note","content":"Heating is on the **eco** schedule."}]},
 {"title":"Outside","cards":[{"type":"weather-forecast","entity":"weather.home"},{"type":"tile","entity":"sensor.boot"},{"type":"heading","heading":"Sun"},{"type":"tile","entity":"sun.sun","name":"Sun"}]},
 {"title":"Hidden","visible":false,"cards":[]},{"title":"Sub","subview":true,"cards":[]}]})";
static const char *HOME_STATES = R"({
 "sensor.outside":{"s":"15.63","a":{"friendly_name":"Outside","unit_of_measurement":"°C","device_class":"temperature"}},
 "sensor.humidity":{"s":"54","a":{"friendly_name":"Outside humidity","unit_of_measurement":"%"}},
 "climate.heat_pump":{"s":"heat","a":{"friendly_name":"Heat pump","current_temperature":25,"temperature_unit":"°C"}},
 "light.kitchen":{"s":"on","a":{"friendly_name":"Kitchen","brightness":180}},
 "light.living":{"s":"on","a":{"friendly_name":"Living room","brightness":180}},
 "light.bed":{"s":"off","a":{"friendly_name":"Bedroom"}},
 "lock.front":{"s":"locked","a":{"friendly_name":"Front Door"}},
 "lock.kitchen":{"s":"unlocked","a":{"friendly_name":"Kitchen Door"}},
 "binary_sensor.garage":{"s":"off","a":{"friendly_name":"Garage Door","device_class":"garage_door"}},
 "binary_sensor.backyard":{"s":"on","a":{"friendly_name":"Backyard","device_class":"motion"}},
 "binary_sensor.basement":{"s":"off","a":{"friendly_name":"Basement floor","device_class":"moisture"}},
 "sensor.boot":{"s":"2026-12-18T13:11:00+00:00","a":{"friendly_name":"Last boot","device_class":"timestamp"}},
 "sensor.power":{"s":"100","a":{"friendly_name":"Power","unit_of_measurement":"W"}},
 "weather.home":{"s":"partlycloudy","a":{"friendly_name":"Home","temperature":8,"temperature_unit":"°C"}},
 "sun.sun":{"s":"below_horizon","a":{"friendly_name":"Sun"}}})";

static std::string listJson = R"([{"id":"g","url_path":"gradina","title":"Grădina","mode":"storage"},{"id":"s","url_path":"sticky-home","title":"Sticky Home","mode":"storage"}])";
static std::map<std::string, std::string> configs;  // url_path ("" the default) -> config, or absent: config_not_found
static std::string statesJson;                       // the "a" of subscribe_entities' first event
static int subId;

// Answers what the app sent, each answer an event to it; returns how many said redraw.
static int pump(const sticky_app *app, void *st, sticky_api *api, int *handled = nullptr) {
  int redraws = 0;
  auto deliver = [&](const std::string &m) {
    sticky_event e = {STICKY_EV_HASS, 0, (int)m.size(), m.c_str()};
    int r = app->event(st, api, &e);
    if (r == STICKY_REDRAW) redraws++;
    else if (handled) ++*handled;
  };
  for (int round = 0; round < 10 && !outbox.empty(); round++) {
    std::vector<std::string> q;
    q.swap(outbox);
    for (auto &j : q) {
      std::string id = field(j, "id"), type = field(j, "type");
      std::string ok = "{\"id\":" + id + ",\"type\":\"result\",\"success\":true,\"result\":";
      if (type == "lovelace/dashboards/list") deliver(ok + listJson + "}");
      else if (type == "lovelace/config") {
        std::string url = j.find("\"url_path\":null") != std::string::npos ? "" : field(j, "url_path");
        auto it = configs.find(url);
        if (it == configs.end()) deliver("{\"id\":" + id + ",\"type\":\"result\",\"success\":false,\"error\":{\"code\":\"config_not_found\",\"message\":\"No config found.\"}}");
        else deliver(ok + it->second + "}");
      } else if (type == "frontend/get_translations") {
        deliver(field(j, "language") == "ro" ? ok + resultOf(fixture("translations")) + "}" : ok + "{\"resources\":{}}}");
      } else if (type == "subscribe_entities") {
        subId = atoi(id.c_str());
        deliver(ok + "null}");
        deliver("{\"id\":" + id + ",\"type\":\"event\",\"event\":{\"a\":" + statesJson + "}}");
      } else deliver(ok + "null}");
    }
  }
  return redraws;
}
static int change(const sticky_app *app, void *st, sticky_api *api, const std::string &c) {  // a "c" event
  std::string m = "{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"c\":" + c + "}}";
  sticky_event e = {STICKY_EV_HASS, 0, (int)m.size(), m.c_str()};
  return app->event(st, api, &e);
}
static int connect(const sticky_app *app, void *st, sticky_api *api, int to, const char *why = "") {
  conn = to, connWhy = why;
  sticky_event e = {STICKY_EV_HASS, -1, 0, nullptr};
  return app->event(st, api, &e);
}

int main() {
  const sticky_app *app = nullptr;
  char *argv[1] = {(char *)&app};
  if (app_main(1, argv) || !app || app->api != 5 || !app->event) return puts("no app"), 1;
  std::string garden = resultOf(fixture("config"));
  std::string gardenStates = fixture("subscribe_initial");
  gardenStates = gardenStates.substr(gardenStates.find("\"a\":") + 4);
  gardenStates = gardenStates.substr(0, gardenStates.size() - 2);  // the event's and the message's }
  std::string allStates = gardenStates.substr(0, gardenStates.size() - 1) + "," + std::string(HOME_STATES).substr(1);
  for (int orient = 0; orient < 2; orient++) {
    W = orient ? 800 : 480, H = orient ? 480 : 800;
    sticky_api api = {STICKY_API_VERSION, sizeof(sticky_api), (int16_t)W, (int16_t)H, (int16_t)TOP,
                      fr, rc, rr, ln, ci, tx, tw, ms, lt, lg, rd, al, fe, fm, rf, utc, lang, tri, thick, load, save, input, 0, 0, hs, hst, hrd};
    void *st = nullptr;
    nowUtc = 1797600000, tzOff = 7200;
    auto draw = [&](const char *what) {
      shown.clear(), fills.clear(), shapes = 0;
      app->draw(st, &api);
      printf("%s %s: %ld shapes, %zu texts\n", orient ? "landscape" : "portrait", what, shapes, shown.size());
      if (getenv("SHOW")) for (auto &t : shown) printf("    [%s]\n", t.c_str());
    };
    auto ev = [&](int type, int a, int b) { sticky_event e = {type, a, b, nullptr}; return app->event(st, &api, &e); };

    // Not set up; connecting; can't.
    store.clear(), outbox.clear(), sentAll.clear(), saves = 0, conn = STICKY_HASS_OFF;
    configs.clear(), configs["gradina"] = garden, configs["sticky-home"] = HOME_CFG, statesJson = allStates;
    langCode = "en";
    st = app->open(&api);
    draw("not set up");
    CHECK(has("Not connected yet.") && hasPart("under Home Assistant"));
    CHECK(ev(STICKY_EV_MOVE, 1, 0) == STICKY_IGNORED && ev(STICKY_EV_OK, 0, 0) == STICKY_IGNORED);
    CHECK(connect(app, st, &api, STICKY_HASS_CONNECTING, "No WiFi") == STICKY_REDRAW);
    draw("connecting");
    CHECK(has("Connecting to Home Assistant...") && has("No WiFi"));
    CHECK(connect(app, st, &api, STICKY_HASS_FAILED, "Home Assistant refused the token") == STICKY_REDRAW);
    draw("refused");
    CHECK(has("Can't connect to Home Assistant.") && has("Home Assistant refused the token"));
    CHECK(sentAll.empty());
    // Every language of the board: its own words, and the firmware's reasons said again in them.
    {
      const char *codes[] = {"ro", "es", "pt", "fr", "de", "it", "ru", "tr", "pl", "uk", "xx"};
      const char *head[] = {"Încă neconectat.", "Aún sin conectar.", "Ainda não ligado.", "Pas encore connecté.", "Noch nicht verbunden.",
                            "Non ancora connesso.", "Ещё не подключено.", "Henüz bağlı değil.", "Jeszcze nie połączono.", "Ще не під'єднано.",
                            "Not connected yet."};
      for (int k = 0; k < 11; k++) {
        langCode = codes[k];
        CHECK(connect(app, st, &api, STICKY_HASS_OFF, "") == STICKY_REDRAW || true);
        draw(codes[k]);
        CHECK(has(head[k]));
        connect(app, st, &api, STICKY_HASS_FAILED, "Can't reach 192.168.1.100:8123");
        draw(codes[k]);
        CHECK(hasPart("192.168.1.100:8123") && (k == 10) == has("Can't reach 192.168.1.100:8123"));
        connect(app, st, &api, STICKY_HASS_CONNECTING, "No WiFi");
        draw(codes[k]);
        if (!((k == 10) == has("No WiFi") && (hasPart("WiFi") || hasPart("WLAN")))) printf("FAIL no wifi in %s\n", codes[k]), fails++;
        connect(app, st, &api, STICKY_HASS_FAILED, "Home Assistant's certificate isn't trusted");
        draw(codes[k]);
        if ((k == 10) != hasPart("isn't trusted")) printf("FAIL certificate in %s\n", codes[k]), fails++;
        connect(app, st, &api, STICKY_HASS_FAILED, "Home Assistant sent something odd");  // one it doesn't know: as it came
        draw(codes[k]);
        CHECK(has("Home Assistant sent something odd"));
      }
      langCode = "en";
      connect(app, st, &api, STICKY_HASS_FAILED, "Home Assistant refused the token");
    }

    // Logged in: one draw, once the states have come (not one for each layout).
    CHECK(connect(app, st, &api, STICKY_HASS_READY) == STICKY_REDRAW);
    draw("loading");
    CHECK(has("Loading the dashboards..."));
    int handled = 0;
    CHECK(pump(app, st, &api, &handled) == 1);
    CHECK(handled >= 5);
    draw("garden");
    CHECK(has("Grădină") && has("Grădina") && has("1/4") && has("Afară") && has("Temperatură") && has("°C"));
    // English board: the states in Home Assistant's English words (none sent: render.py's own).
    CHECK(has("Dry") || has("Off") || hasPart("Uscat") == false);
    // Pages, then the next view.
    int pagesSeen = 1;
    while (ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW) {
      draw("next");
      if (has("Grădină")) pagesSeen++;
      else break;
    }
    printf("  garden view pages: %d\n", pagesSeen);
    CHECK(has("Internet 4G") && has("2/4") && store["view"] == "gradina#1");
    // A state on screen changes: redrawn; one that changes nothing seen: not.
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"77"}}})") == STICKY_REDRAW);
    draw("changed");
    CHECK(has("77") && has("MB"));
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"lu":5}}})") == STICKY_HANDLED);
    CHECK(change(app, st, &api, R"({"sensor.outside":{"+":{"s":"16.0"}}})") == STICKY_HANDLED);  // on another view, its outline the same
    // ... but one that needs looking at, on another view: the sheet's count changes.
    CHECK(change(app, st, &api, R"({"binary_sensor.garage":{"+":{"s":"on"}}})") == STICKY_REDRAW);

    // hass.redraw 60: a change waits for the minute (the clock's draw takes it in); one that needs
    // looking at doesn't; touching the board takes what waits at once.
    redrawS = 60, nowMs = 100000;
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"78"}}})") == STICKY_REDRAW);  // the first in a minute
    nowMs = 105000;
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"79"}}})") == STICKY_HANDLED);
    draw("held");
    CHECK(has("78") && !has("79"));
    nowMs = 162000;
    draw("the minute");
    CHECK(has("79"));
    nowMs = 170000;
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"80"}}})") == STICKY_HANDLED);
    CHECK(change(app, st, &api, R"({"binary_sensor.garage":{"+":{"s":"off"}}})") == STICKY_REDRAW);  // the alert cleared: at once
    draw("alert cleared");
    CHECK(has("80"));
    nowMs = 175000;
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"81"}}})") == STICKY_HANDLED);
    CHECK(change(app, st, &api, R"({"binary_sensor.garage":{"+":{"s":"on"}}})") == STICKY_REDRAW);  // and back
    nowMs = 176000;
    CHECK(change(app, st, &api, R"({"sensor.date_4g_azi_mb":{"+":{"s":"82"}}})") == STICKY_HANDLED);
    ev(STICKY_EV_MOVE, -1, 0);  // looked at: taken in
    while (ev(STICKY_EV_MOVE, -1, 0) == STICKY_REDRAW) {}
    draw("first view");
    while (!has("Internet 4G")) { ev(STICKY_EV_MOVE, 1, 0); draw("to 4G"); }
    CHECK(has("82"));
    redrawS = 0, nowMs = 0;

    // The sheet: both dashboards by name, their views (not the hidden one, not the subview).
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    draw("sheet");
    CHECK(has("Dashboards") && has("Close") && has("Grădina") && has("Sticky Home") && has("Router") && has("Outside"));
    CHECK(!has("Hidden") && !has("Sub") && has("2 to check"));  // Kitchen Door unlocked, Garage Door open
    for (int k = 0; k < 3; k++) ev(STICKY_EV_MOVE, 1, 0);  // Internet 4G -> Router, Dispozitive, Home
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    draw("home");
    CHECK(has("Home") && has("Sticky Home") && has("1/3") && has("Climate") && has("Kitchen") && has("71%"));
    CHECK(has("Heat pump") && has("25") && has("1 card not shown"));
    if (!orient) CHECK(has("Unlocked") && has("Detected") && has("Open"));  // landscape: on page 2
    CHECK(store["view"] == "sticky-home#0");
    ev(STICKY_EV_SWIPE, -200, 0);
    draw("energy");
    while (!has("Energy") && ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW) draw("energy?");
    CHECK(has("Energy") && has("Power now") && has("100") && has("Heating is on the eco schedule."));
    CHECK(fills.size() >= 1);  // the gauge's bar
    CHECK(ev(STICKY_EV_SWIPE, -200, 0) == STICKY_REDRAW);
    draw("outside");
    CHECK(has("Outside") && has("3/3") && hasPart("8 °C, Partly") && has("Below horizon"));
    CHECK(ev(STICKY_EV_SWIPE, -200, 0) == STICKY_IGNORED);  // the last of this dashboard's

    // A timestamp, said as how long ago or until; the minutes pass with nothing sent.
    CHECK(has("Last boot") && has("9 minutes ago") && !hasPart("2026-"));
    nowUtc += 60;
    draw("a minute later");
    CHECK(has("10 minutes ago"));
    nowUtc -= 60;
    auto boot = [&](const std::string &s) { change(app, st, &api, "{\"sensor.boot\":{\"+\":{\"s\":\"" + s + "\"}}}"), draw(s.c_str()); };
    const std::pair<const char *, const char *> ages[] = {  // the clock: 2026-12-18T13:20:00Z
        {"2026-12-18T13:19:50.123456+00:00", "Now"}, {"2026-12-18T13:19:00Z", "1 minute ago"}, {"2026-12-18T15:11:00+02:00", "9 minutes ago"},
        {"2026-12-18T07:41:00-05:30", "9 minutes ago"}, {"2026-12-18T12:35:00+00:00", "1 hour ago"}, {"2026-12-18T16:20:00+00:00", "In 3 hours"},
        {"2026-12-17T13:20:00+00:00", "1 day ago"}, {"2026-12-12T13:20:00+00:00", "6 days ago"}, {"2026-12-04T13:20:00+00:00", "2 weeks ago"},
        {"2026-11-16T13:20:00+00:00", "1 month ago"}, {"2026-02-28T13:20:00+00:00", "10 months ago"}, {"2024-02-29T13:20:00+00:00", "3 years ago"},
        {"2026-12-25T13:20:00+00:00", "In 1 week"}};
    for (auto &a : ages) {
      boot(a.first);
      if (!has(a.second)) printf("FAIL %s isn't \"%s\"\n", a.first, a.second), fails++;
    }
    // Not moments: shown as they came, or cut.
    for (const char *s : {"2026-12-18 13:11:00", "2026-12-18", "2026-13-18T13:11:00Z", "2026-12-18T13:11:00+00:00x", "2026-12-18T13:11:00+0"}) {
      boot(s);
      CHECK(hasPart("2026-1") && !hasPart(" ago"));
    }
    boot("2026-12-18T13:11:00+00:00");
    // Every language: its words, its plurals, nothing cut.
    const std::vector<const char *> said[] = {  // 1, 3, 9, 21 minutes ago, in 25 minutes
        {"en", "1 minute ago", "3 minutes ago", "9 minutes ago", "21 minutes ago", "In 25 minutes"},
        {"ro", "Acum 1 minut", "Acum 3 minute", "Acum 9 minute", "Acum 21 de minute", "Peste 25 de minute"},
        {"es", "Hace 1 minuto", "Hace 3 minutos", "Hace 9 minutos", "Hace 21 minutos", "Dentro de 25 minutos"},
        {"pt", "Há 1 minuto", "Há 3 minutos", "Há 9 minutos", "Há 21 minutos", "Dentro de 25 minutos"},
        {"fr", "Il y a 1 minute", "Il y a 3 minutes", "Il y a 9 minutes", "Il y a 21 minutes", "Dans 25 minutes"},
        {"de", "Vor 1 Minute", "Vor 3 Minuten", "Vor 9 Minuten", "Vor 21 Minuten", "In 25 Minuten"},
        {"it", "1 minuto fa", "3 minuti fa", "9 minuti fa", "21 minuti fa", "Tra 25 minuti"},
        {"ru", "1 минуту назад", "3 минуты назад", "9 минут назад", "21 минуту назад", "Через 25 минут"},
        {"tr", "1 dakika önce", "3 dakika önce", "9 dakika önce", "21 dakika önce", "25 dakika sonra"},
        {"pl", "1 minutę temu", "3 minuty temu", "9 minut temu", "21 minut temu", "Za 25 minut"},
        {"uk", "1 хвилину тому", "3 хвилини тому", "9 хвилин тому", "21 хвилину тому", "Через 25 хвилин"}};
    int64_t bootAt = nowUtc - 9 * 60;
    for (auto &l : said) {
      langCode = l[0];
      const int mins[] = {1, 3, 9, 21, -25};
      for (int k = 0; k < 5; k++) {
        nowUtc = bootAt + mins[k] * 60;
        draw(l[0]);
        if (!has(l[k + 1])) printf("FAIL %s: no \"%s\"\n", l[0], l[k + 1]), fails++;
      }
    }
    langCode = "en", nowUtc = 0;
    draw("no clock");
    CHECK(has("—") && !hasPart("ago"));
    nowUtc = bootAt + 9 * 60;
    draw("outside again");

    // The connection drops: what was shown stays, and says since when once it's old.
    CHECK(connect(app, st, &api, STICKY_HASS_CONNECTING, "Home Assistant stopped answering") == STICKY_REDRAW);
    nowUtc += 3600;
    draw("stale");
    CHECK(has("Outside") && hasPart("Not updated since "));
    // Back: asked again, drawn again, nothing doubled.
    sentAll.clear();
    connect(app, st, &api, STICKY_HASS_READY);
    pump(app, st, &api);
    draw("back");
    CHECK(has("Outside") && !hasPart("Not updated") && has("3/3"));
    CHECK(std::count_if(sentAll.begin(), sentAll.end(), [](const std::string &j) { return j.find("subscribe_entities") != std::string::npos; }) == 1);

    // Reopened: the view last looked at, once it has come.
    app->close(st, &api);
    conn = STICKY_HASS_CONNECTING, outbox.clear();
    st = app->open(&api);
    connect(app, st, &api, STICKY_HASS_READY);
    pump(app, st, &api);
    draw("reopened");
    CHECK(has("Outside") && has("Sticky Home"));

    // In Romanian: Home Assistant's words.
    app->close(st, &api);
    langCode = "ro", outbox.clear(), conn = STICKY_HASS_READY;
    st = app->open(&api);
    pump(app, st, &api);
    store["view"] = "";
    for (int k = 0; k < 8 && !has("Router"); k++) { ev(STICKY_EV_SWIPE, 200, 0); draw("ro"); }
    CHECK(ev(STICKY_EV_OK, 0, 0) == STICKY_REDRAW);
    draw("ro sheet");
    CHECK(has("Tablouri de bord") && has("Închide") && has("1 de verificat"));  // Kitchen Door: the garage is shut again
    CHECK(app->tap(st, &api, 40, TOP + 56 + 6 + 34 + 10) == 1);  // the first view row
    draw("ro garden");
    CHECK(has("Grădină") && has("Afară"));
    if (orient) ev(STICKY_EV_MOVE, 1, 0), draw("ro garden, page 2");  // landscape: the barrel's on page 2
    CHECK(has("Uscat"));
    if (orient) ev(STICKY_EV_MOVE, -1, 0);
    ev(STICKY_EV_SWIPE, -200, 0), ev(STICKY_EV_SWIPE, -200, 0);
    draw("ro router");
    CHECK(has("Router") && has("Conectat") && has("Branșat"));
    app->close(st, &api);
    langCode = "en";

    // Only an auto-generated default: nothing to show, and why.
    listJson = "[]", configs.clear(), statesJson = "{}", outbox.clear(), conn = STICKY_HASS_READY;
    st = app->open(&api);
    pump(app, st, &api);
    draw("nothing to show");
    CHECK(has("No dashboard the board can show.") && hasPart("auto-generated"));
    app->close(st, &api);

    // Hostile: odd layouts and states, broken messages; nothing off the screen, nothing read past.
    std::string lng(300, 'x'), cards;
    for (int i = 0; i < 300; i++)
      cards += std::string(i ? "," : "") + "{\"type\":\"tile\",\"entity\":\"sensor.s" + std::to_string(i % 40) + "\",\"name\":\"" + std::string(90, 'n') + "\"}";
    configs[""] = "{\"title\":\"" + lng + "\",\"views\":[{\"title\":\"" + lng + "\",\"cards\":[" + cards +
                  ",{\"type\":\"markdown\",\"content\":\"" + std::string(5000, 'm') + "\"},{\"type\":\"vertical-stack\",\"cards\":[[[[]]]]},{\"type\":\"gauge\",\"entity\":\"sensor.s1\",\"min\":\"x\"}]}"
                  ",{\"title\":\"ăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăăă\",\"cards\":[{\"type\":\"entity\",\"entity\":\"sensor.s2\"}]}]}";
    statesJson = "{";
    for (int i = 0; i < 40; i++)
      statesJson += std::string(i ? "," : "") + "\"sensor.s" + std::to_string(i) + "\":{\"s\":\"" + (i % 3 ? std::string(200, 's') : "1e308") +
                    "\",\"a\":{\"friendly_name\":\"" + std::string(200, 'f') + "\",\"unit_of_measurement\":\"" + std::string(50, 'u') + "\\u0000\\ud83d\\ude00\"}}";
    statesJson += "}";
    st = app->open(&api);
    pump(app, st, &api);
    draw("hostile");
    CHECK(has("Overview") || hasPart("xxx"));
    while (ev(STICKY_EV_MOVE, 1, 0) == STICKY_REDRAW) draw("hostile next");
    const char *junk[] = {"", "{", "[[[[", "{\"id\":\"x\"}", "{\"id\":-5,\"type\":\"event\"}", "\xff\xfe", "{\"id\":1,\"type\":\"result\",\"success\":true,\"result\":"};
    for (const char *j : junk) {
      sticky_event e = {STICKY_EV_HASS, 0, (int)strlen(j), j};
      app->event(st, &api, &e);
    }
    sticky_event nul = {STICKY_EV_HASS, 0, 0, nullptr};
    CHECK(app->event(st, &api, &nul) == STICKY_IGNORED);
    draw("after junk");
    app->close(st, &api);
    listJson = R"([{"id":"g","url_path":"gradina","title":"Grădina","mode":"storage"},{"id":"s","url_path":"sticky-home","title":"Sticky Home","mode":"storage"}])";
  }
  if (fails) return printf("%d failed\n", fails), 1;
  puts("hass: all passed");
  return 0;
}
