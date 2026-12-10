// Where installed apps live: on the board (LittleFS, /littlefs/apps) or on the
// microSD card (/sd/apps). Plain C++ and POSIX files, no Arduino, so the same
// code runs in the firmware and in a test on a computer (test/appstore_test.cpp)
// with two folders standing in for the board and the card.
//
// The rules:
//   - An app is a folder <root>/<id>/ (manifest.json, manifest.sig, app.elf, data/...).
//   - Apps go on the board unless they don't fit there (a quota for apps, and
//     some room always left for notes and photos); then on the card, if there is one.
//   - The board keeps small files of its own in <board>/: .oncard (the apps on
//     the card, "id<TAB>name" a line, so their icons can say "Card out" while
//     it's out), .blocked (apps that crashed the board) and .hidden (apps
//     taken off the home screen). They're on the board so they work without a card.
//   - The same id in both places: the board's copy is the one used.
#pragma once
#include <string>
#include <vector>

namespace appstore {

enum Where { BOARD = 0, CARD = 1 };

struct Roots {
  std::string board, card;  // "/littlefs/apps", "/sd/apps"
  bool cardIn;              // the card is mounted
};

struct Found {
  std::string id, name;  // name: only for an app on a card that's out (from .oncard)
  Where where;
  bool present;          // false: on the card, and the card is out
};

// The apps in both places, and those .oncard remembers while the card is out.
std::vector<Found> scan(const Roots &r);
// Writes <board>/.oncard from a scan made with the card in (names: id -> name).
bool saveCardRecord(const Roots &r, const std::vector<std::pair<std::string, std::string>> &cardApps);

std::string dir(const Roots &r, Where w, const std::string &id);
long treeBytes(const std::string &dir);  // what the files take, rounded up to 4 KB blocks
bool rmTree(const std::string &dir);
bool copyTree(const std::string &src, const std::string &dst);
std::string lastError();  // what copyTree last failed on: "mkdir <path>", "open <path>", "write <path>"
bool mkdirs(const std::string &base, const std::string &rel);  // the folders of rel (a file path) below base

// Where an app of `bytes` goes.
struct Space {
  long boardApps;   // bytes the apps on the board take now
  long boardQuota;  // the most apps may take on the board
  long boardFree;   // free bytes on the board's file system
  long reserve;     // left free on the board for notes and photos, whatever the quota
  bool cardIn;
  long cardFree;
};
enum Pick { PICK_BOARD, PICK_CARD, NO_ROOM_BOARD, NEEDS_CARD, NO_ROOM_CARD };
// want: -1 the board if it fits, else the card; BOARD or CARD: only there.
// replacing: bytes the app being replaced takes now in that place (freed by the install).
Pick pick(const Space &s, long bytes, int want, long replacingBoard = 0, long replacingCard = 0);
const char *pickText(Pick p);

// The small lists on the board: one id a line.
bool listHas(const Roots &r, const char *file, const std::string &id);
bool listSet(const Roots &r, const char *file, const std::string &id, bool on);
bool listClear(const Roots &r, const char *file);

}  // namespace appstore
