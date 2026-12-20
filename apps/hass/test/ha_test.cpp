// ha.c (Home Assistant's API and the dashboards as text) on this computer, fed what a real Home
// Assistant sent (test/fixtures, captured from the garden's): ./run.sh
extern "C" {
#include "../ha.h"
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static std::vector<std::string> sent;
static int sendf(void *, const char *j) { sent.push_back(j); return 0; }
static void *al(uint32_t n) { void *p = malloc(n); if (p) memset(p, 0xA5, n); return p; }
static void fr(void *p) { free(p); }
static std::string fixture(const char *name) {
  std::ifstream f(std::string("fixtures/") + name + ".json");
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}
static int idOf(const std::string &j) { int v = -1; ha_json_int(j.c_str(), (uint32_t)j.size(), "id", &v); return v; }
static std::string withId(std::string j, int id) {  // a captured answer, renumbered to what was asked
  size_t a = j.find("\"id\":"), b = j.find_first_of(",}", a);
  return j.replace(a, b - a, "\"id\":" + std::to_string(id));
}
static int feed(ha *h, const std::string &j) { return ha_message(h, j.c_str(), (uint32_t)j.size()); }
static const std::string *find(const char *type) {
  for (auto &s : sent) if (s.find(std::string("\"type\":\"") + type + "\"") != std::string::npos) return &s;
  return nullptr;
}
static std::string view(ha *h, int i, std::string *chan = nullptr) {
  static char buf[HA_VIEW_BYTES + 1];
  char c[40];
  ha_render(h, i, 0, "Overview", buf, sizeof buf, c, sizeof c);
  if (chan) *chan = c;
  return buf;
}

int main() {
  ha h;
  CHECK(ha_init(&h, al, fr, sendf, nullptr));
  ha_start(&h, "ro");
  CHECK(find("lovelace/dashboards/list") && find("subscribe_events"));
  int listId = idOf(*find("lovelace/dashboards/list"));
  sent.clear();
  CHECK(feed(&h, withId(fixture("dashboards"), listId)) == HA_NOTHING);
  // The default dashboard and each listed one asked for.
  int asks = 0, defId = -1, gardenId = -1;
  for (auto &s : sent)
    if (s.find("lovelace/config") != std::string::npos) {
      asks++;
      if (s.find("\"url_path\":null") != std::string::npos) defId = idOf(s);
      if (s.find("gradina-moldovenesti") != std::string::npos) gardenId = idOf(s);
    }
  CHECK(asks == 3 && defId > 0 && gardenId > 0);  // default, map, gradina-moldovenesti
  int mapId = -1;
  for (auto &s : sent) if (s.find("\"url_path\":\"map\"") != std::string::npos) mapId = idOf(s);
  sent.clear();
  CHECK(feed(&h, withId(fixture("config_default"), defId)) == HA_LAYOUT);  // config_not_found: auto-generated
  CHECK(h.dash[0].auto_gen && !h.dash[0].config);
  CHECK(feed(&h, "{\"id\":" + std::to_string(mapId) + ",\"type\":\"result\",\"success\":true,\"result\":{\"strategy\":{\"type\":\"map\"}}}") == HA_LAYOUT);
  CHECK(sent.empty());  // still waiting for the garden's
  CHECK(feed(&h, withId(fixture("config"), gardenId)) == HA_LAYOUT);
  CHECK(h.ready);
  CHECK(ha_views(&h) == 4);
  const std::string *sub = find("subscribe_entities"), *tr = find("frontend/get_translations");
  CHECK(sub && tr);
  if (!sub || !tr) return 1;
  CHECK(sub->find("sensor.date_4g_azi_mb") != std::string::npos);
  CHECK(tr->find("\"language\":\"ro\"") != std::string::npos && tr->find("binary_sensor") != std::string::npos);
  int subId = idOf(*sub), trId = idOf(*tr);
  // Before the states: names as ids, states as —.
  std::string v0 = view(&h, 0);
  CHECK(v0.find("V|") == 0 && v0.find("|Grădina|2\n") != std::string::npos);
  CHECK(v0.find("\xe2\x80\x94") != std::string::npos);
  CHECK(feed(&h, withId(fixture("subscribe_result"), subId)) == HA_NOTHING);
  CHECK(feed(&h, withId(fixture("subscribe_initial"), subId)) == HA_STATES);
  CHECK(feed(&h, withId(fixture("translations"), trId)) == HA_STATES);
  for (int i = 0; i < ha_views(&h); i++) {
    std::string chan, t = view(&h, i, &chan);
    printf("---- %s\n%s", chan.c_str(), t.c_str());
    CHECK(t.size() < HA_VIEW_BYTES);
  }
  std::string chan;
  view(&h, 0, &chan);
  CHECK(chan == "gradina-moldovenesti#0");
  // A state that changes, as subscribe_entities sends it; one that goes; one with an attribute gone.
  std::string t1 = view(&h, 1);
  CHECK(feed(&h, "{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"c\":{\"sensor.date_4g_azi_mb\":{\"+\":{\"s\":\"123.456\",\"lu\":1}}}}}") == HA_STATES);
  std::string t2 = view(&h, 1);
  CHECK(t1 != t2 && t2.find("|123.5|MB|num") != std::string::npos);
  CHECK(feed(&h, "{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"c\":{\"sensor.date_4g_azi_mb\":{\"+\":{\"lu\":2}}}}}") == HA_NOTHING);
  CHECK(feed(&h, "{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"c\":{\"sensor.date_4g_azi_mb\":{\"-\":{\"a\":[\"unit_of_measurement\"]}}}}}") == HA_STATES);
  CHECK(view(&h, 1).find("|123.5||num") != std::string::npos);
  CHECK(feed(&h, "{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"r\":[\"sensor.date_4g_azi_mb\"]}}") == HA_STATES);
  CHECK(feed(&h, "{\"id\":999,\"type\":\"event\",\"event\":{\"r\":[\"sensor.date_4g_azi_mb\"]}}") == HA_NOTHING);  // not ours
  // A dashboard edited: asked for again, the subscription kept while the entities are the same.
  int evId = 2;
  sent.clear();
  feed(&h, "{\"id\":" + std::to_string(evId) + ",\"type\":\"event\",\"event\":{\"event_type\":\"lovelace_updated\",\"data\":{\"url_path\":\"gradina-moldovenesti\"}}}");
  CHECK(find("lovelace/dashboards/list"));
  // Coalesced messages, broken ones: nothing breaks.
  CHECK(feed(&h, "[{\"id\":1,\"type\":\"pong\"},{\"id\":" + std::to_string(subId) + ",\"type\":\"event\",\"event\":{\"a\":{}}}]") == HA_NOTHING);
  const char *bad[] = {"", "{", "[", "{\"id\":", "{\"id\":3,\"type\":\"result\",\"success\":true,\"result\":{\"views\":[{\"cards\":[{\"type\":\"tile\",\"entity\":", "\"x\"", "nul", "{\"a\":\"\\u12\"}", "{\"id\":1e999}"};
  for (const char *b : bad) feed(&h, b);
  // The truncation byte by byte of a real message never reads past it (asan would say).
  std::string cfg = withId(fixture("config"), gardenId);
  for (size_t n = 0; n < cfg.size(); n += 7) { std::string part = cfg.substr(0, n); ha_message(&h, part.data(), (uint32_t)part.size()); }
  ha_free(&h);
  if (fails) return printf("%d failed\n", fails), 1;
  puts("ha: all passed");
  return 0;
}
