// For cards.py: one dashboard (argv[1]: its lovelace/config result) and its states (argv[2]: a
// subscribe_entities "a" event), each view as ha.c makes it, between ==== lines.
extern "C" {
#include "../ha.h"
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
static int sendf(void *, const char *) { return 0; }
static void *al(uint32_t n) { return malloc(n); }
static std::string slurp(const char *p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
int main(int argc, char **argv) {
  if (argc < 4) return 2;
  ha h;
  ha_init(&h, al, free, sendf, nullptr);
  ha_start(&h, "en");
  std::string list = "{\"id\":1,\"type\":\"result\",\"success\":true,\"result\":[]}";
  ha_message(&h, list.data(), list.size());
  std::string cfg = "{\"id\":3,\"type\":\"result\",\"success\":true,\"result\":" + slurp(argv[1]) + "}";
  ha_message(&h, cfg.data(), cfg.size());
  std::string st = "{\"id\":" + std::to_string(h.sub_id) + ",\"type\":\"event\",\"event\":{\"a\":" + slurp(argv[2]) + "}}";
  ha_message(&h, st.data(), st.size());
  static char buf[HA_VIEW_BYTES + 1];
  char chan[40];
  for (int i = 0; i < ha_views(&h); i++) {
    ha_render(&h, i, (uint32_t)atoi(argv[3]), "", buf, sizeof buf, chan, sizeof chan);
    printf("%s====\n", buf);
  }
  ha_free(&h);
}
