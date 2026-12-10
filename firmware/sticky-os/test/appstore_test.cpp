// Where installed apps live, tried on a computer: two folders stand in for the
// board's flash and the microSD card, and the card goes in and out.
//   c++ -std=c++17 -I../src/sdapp test/appstore_test.cpp src/sdapp/appstore.cpp && ./a.out
// (run from firmware/sticky-os; test/run.sh does it)
#include "appstore.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace appstore;
static int fails, checks;
#define CHECK(c)                                                         \
  do {                                                                   \
    checks++;                                                            \
    if (!(c)) fails++, printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
  } while (0)

static void put(const std::string &path, long bytes) {
  FILE *f = fopen(path.c_str(), "wb");
  for (long i = 0; i < bytes; i++) fputc('x', f);
  fclose(f);
}
static void pkg(const std::string &root, const std::string &id, long elfBytes) {
  mkdir(root.c_str(), 0777);
  std::string d = root + "/" + id;
  mkdir(d.c_str(), 0777);
  mkdir((d + "/data").c_str(), 0777);
  put(d + "/manifest.json", 300);
  put(d + "/manifest.sig", 71);
  put(d + "/app.elf", elfBytes);
  put(d + "/data/x.bin", 100);
}
static std::string ids(const std::vector<Found> &v) {
  std::string s;
  for (auto &f : v) s += f.id + (f.where == BOARD ? "@b" : f.present ? "@c" : "@out") + " ";
  return s;
}

int main() {
  char tmpl[] = "/tmp/appstore-XXXXXX";
  std::string base = mkdtemp(tmpl);
  Roots r{base + "/littlefs/apps", base + "/sd/apps", true};
  mkdir((base + "/littlefs").c_str(), 0777);
  mkdir((base + "/sd").c_str(), 0777);
  const long MB = 1024 * 1024, Q = 4 * MB, RES = 1 * MB;

  puts("1. A new board, no card: apps go on the board");
  r.cardIn = false;
  CHECK(scan(r).empty());
  CHECK(pick({0, Q, 18 * MB, RES, false, 0}, 80 * 1024, -1) == PICK_BOARD);
  pkg(r.board, "clujbus", 75000);
  CHECK(ids(scan(r)) == "clujbus@b ");
  long used = treeBytes(r.board);
  CHECK(used >= 75000 + 300 + 71 + 100 && used < 120000);
  printf("     clujbus takes %ld bytes on the board (4 KB blocks)\n", used);

  puts("2. Too big for the board's app quota, no card: needs a card");
  CHECK(pick({used, Q, 18 * MB, RES, false, 0}, 5 * MB, -1) == NEEDS_CARD);
  CHECK(pick({3900 * 1024, Q, 18 * MB, RES, false, 0}, 300 * 1024, -1) == NEEDS_CARD);  // the quota, not the flash
  puts("3. The flash nearly full of photos: the reserve is kept");
  CHECK(pick({used, Q, RES + 50 * 1024, RES, false, 0}, 80 * 1024, -1) == NEEDS_CARD);
  CHECK(pick({used, Q, RES + 200 * 1024, RES, false, 0}, 80 * 1024, -1) == PICK_BOARD);

  puts("4. A card goes in: the big app goes on the card; small ones still on the board");
  r.cardIn = true;
  CHECK(pick({used, Q, 18 * MB, RES, true, 28000 * MB}, 5 * MB, -1) == PICK_CARD);
  CHECK(pick({used, Q, 18 * MB, RES, true, 28000 * MB}, 40 * 1024, -1) == PICK_BOARD);
  CHECK(pick({used, Q, 18 * MB, RES, true, 512 * 1024}, 5 * MB, -1) == NO_ROOM_CARD);   // a full card
  CHECK(pick({used, Q, 18 * MB, RES, true, 28000 * MB}, 40 * 1024, CARD) == PICK_CARD);  // asked for the card
  CHECK(pick({used, Q, 18 * MB, RES, false, 0}, 40 * 1024, CARD) == NEEDS_CARD);
  pkg(r.card, "tides", 5 * MB);
  pkg(r.card, "kakuro", 90000);
  CHECK(ids(scan(r)) == "clujbus@b kakuro@c tides@c ");
  CHECK(saveCardRecord(r, {{"kakuro", "Kakuro"}, {"tides", "Tides"}}));

  puts("5. Replacing an app counts the old copy's room as free");
  long q2 = Q - 100 * 1024;  // nearly full
  CHECK(pick({q2, Q, 18 * MB, RES, false, 0}, 150 * 1024, -1) == NEEDS_CARD);
  CHECK(pick({q2, Q, 18 * MB, RES, false, 0}, 150 * 1024, -1, 120 * 1024) == PICK_BOARD);

  puts("6. The card comes out: its apps stay listed as Card out, the board's are unchanged");
  r.cardIn = false;
  auto v = scan(r);
  CHECK(ids(v) == "clujbus@b kakuro@out tides@out ");
  CHECK(v.size() == 3 && v[1].name == "Kakuro" && !v[1].present);

  puts("7. The same id in both places: the board's copy wins");
  r.cardIn = true;
  pkg(r.card, "clujbus", 75000);
  CHECK(ids(scan(r)) == "clujbus@b kakuro@c tides@c ");
  rmTree(r.card + "/clujbus");

  puts("8. Moving kakuro to the board: copy, then delete the card's copy");
  CHECK(copyTree(dir(r, CARD, "kakuro"), dir(r, BOARD, "kakuro")));
  CHECK(treeBytes(dir(r, BOARD, "kakuro")) == treeBytes(dir(r, CARD, "kakuro")));
  CHECK(rmTree(dir(r, CARD, "kakuro")));
  CHECK(ids(scan(r)) == "clujbus@b kakuro@b tides@c ");
  CHECK(saveCardRecord(r, {{"tides", "Tides"}}));
  r.cardIn = false;
  CHECK(ids(scan(r)) == "clujbus@b kakuro@b tides@out ");

  puts("9. Another card (or the apps deleted on a computer): the record follows the card");
  r.cardIn = true;
  rmTree(r.card);
  mkdir(r.card.c_str(), 0777);
  CHECK(ids(scan(r)) == "clujbus@b kakuro@b ");
  CHECK(saveCardRecord(r, {}));
  r.cardIn = false;
  CHECK(ids(scan(r)) == "clujbus@b kakuro@b ");

  puts("10. Blocked and hidden lists live on the board, so they work without a card");
  CHECK(!listHas(r, ".blocked", "kakuro"));
  CHECK(listSet(r, ".blocked", "kakuro", true) && listHas(r, ".blocked", "kakuro"));
  CHECK(listSet(r, ".blocked", "kakuro", true));  // twice: once in the list
  CHECK(listSet(r, ".hidden", "clujbus", true) && listHas(r, ".hidden", "clujbus") && !listHas(r, ".hidden", "kakuro"));
  CHECK(listSet(r, ".hidden", "clujbus", false) && !listHas(r, ".hidden", "clujbus"));
  CHECK(!listHas(r, ".blocked", "kak"));  // whole lines only
  CHECK(listClear(r, ".blocked") && !listHas(r, ".blocked", "kakuro"));
  CHECK(!listSet(r, ".hidden", "../etc", true));

  puts("11. Junk in the folders is ignored: files, dot folders, bad names, a broken .oncard");
  put(r.board + "/stray.txt", 10);
  mkdir((r.board + "/.incoming").c_str(), 0777);
  mkdir((r.board + "/Bad Name").c_str(), 0777);
  FILE *f = fopen((r.board + "/.oncard").c_str(), "wb");
  fputs("../x\tEvil\nok_one\n\n\tNoId\n", f);
  fclose(f);
  CHECK(ids(scan(r)) == "clujbus@b kakuro@b ok_one@out ");

  puts("12. Removing an app removes its folder and its saved settings");
  mkdir((dir(r, BOARD, "kakuro") + "/.state").c_str(), 0777);
  put(dir(r, BOARD, "kakuro") + "/.state/level", 4);
  CHECK(rmTree(dir(r, BOARD, "kakuro")));
  CHECK(access(dir(r, BOARD, "kakuro").c_str(), F_OK) != 0);
  CHECK(mkdirs(r.board, "x/data/deep/file.bin") && access((r.board + "/x/data/deep").c_str(), F_OK) == 0);

  rmTree(base);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
