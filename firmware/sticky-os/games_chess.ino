// ---------------------------------------------------------------- Chess
//
// Chess: the rules are CrossPlay's (chess/ChessCore, ChessEngine, ChessPieces, MIT; src/crossplay/README.md),
// this tab draws them and takes the taps, like the other games (gHeader,
// gButton, gTarget; games.ino). Its state lives in PSRAM (chessS, made by chessEnsure()).
//
// You play White against the board. Tap a piece: its moves show as dots, its
// captures as corners; tap one to move. A pawn on the last row asks what to
// become. The board's move: a partial refresh shows yours and "Thinking...",
// then it searches (boards::kChessDepth / kChessBudget in boardgames.h, the
// one place to tune: about a second at most on the S3) and a second partial
// refresh shows its reply; a new game and the end are full refreshes. The
// loop does nothing else meanwhile: the panel shows the same picture, and a
// tap made while it thinks is read afterwards.
//
// The board as large as the screen allows, full screen (no status bar:
// chessFullScreen(), asked by sticky-os.ino's fullScreenOn()): 58 px squares
// sideways, the full width (60 px) upright. Beside it (below it upright): the
// Menu toggle, what's happening (small, always shown), the pieces taken; at
// the end, New game. The toggle opens the panel with Back, the levels, the
// tally, Undo and Resign / New game: beside the board sideways, a sheet under
// it upright. It stays open until toggled again, and closes by itself when you
// move. The board keeps its place and size either way, so opening the panel
// redraws nothing else. Home is still the swipe up from the bottom edge, UP
// and DOWN together, or Back.
//
// Squares: light ones plain, dark ones hatched with thin diagonal lines, the
// way printed chess diagrams do it. A white piece is only an outline, so each
// piece first clears its own silhouette, a pixel wider (chessS->mask, made
// from the bitmaps once): both colours sit on a clean white cut-out and read
// on either square. The last move's two squares are framed, a king in check
// has a thick frame, the picked piece's square is black.
//
// Targets, in ring order (UP / DOWN), and the ids `game pick <id>` takes:
//   100 + square  a square, 0 = a1 .. 63 = h8 (e2 = 112, e4 = 128): your pieces that can move;
//                 once one is picked, it (again: put it back) and where it can go
//   30..33        promotion: queen, rook, bishop, knight (while it asks)
//   10..16        the level: novice, beginner, easy, medium, hard, club, expert (pick directly)
//   17 / 18       level stepper: previous / next level
//   20            Undo (your last move and the board's reply)
//   21            Resign (tap twice) while a game is on; else 901 New game (ID_NEW)
//   900           Back (ID_BACK)
//   40            the Menu toggle: opens and closes the panel (Back, levels, Undo, Resign / New game are in it)
//   Panel closed: the squares, then the toggle (and New game at the end). Open: the panel's buttons first
//   (toggle, Back, levels, Undo, Resign / New game), then the squares, which stay playable.
//   1000 + from * 64 + to   (pick only, not drawn) play that move at once; a promotion becomes a queen.
//                 e2e4 = 1000 + 12 * 64 + 28 = 1796.
// OK with no ring: rings your first piece that can move (with one picked: its first move);
// while promoting: a queen; after the end: New game.
// `game peek`: "chess <FEN> | <white|black> to move | <playing|thinking|promoting|checkmate, you win|
//   checkmate, board wins|stalemate|draw by repetition|draw by fifty moves|draw by material|resigned>
//   | you <uci|-> | board <uci|-> (<nodes> nodes, <ms> ms) | level <n> | picked <square|-> | panel <open|closed>"

#include "boardgames.h"
#include "chess_room_proto.h"
#include "chess_room.h"

static const int CHESS_HIST = 512;  // plies kept for Undo and repetition; past it the oldest half goes

struct ChessState {
  bool made = false;
  chess::Position pos;
  boards::ChessEnd end = boards::END_NONE;
  bool thinking = false, promoting = false, resignArmed = false, panel = false;  // panel: the side panel is open
  int8_t sel = -1;                   // the picked square
  uint8_t promoFrom = 0, promoTo = 0;
  int plies = 0;                     // moves in hist; keys holds plies + 1 positions
  chess::Move hist[CHESS_HIST];
  chess::Undo undo[CHESS_HIST];
  uint64_t keys[CHESS_HIST + 1];
  char boardSan[10] = "";            // the board's last move, as it's written ("Nf6")
  uint32_t thinkMs = 0, thinkNodes = 0;
  chess::MoveList legal;             // the side to move's legal moves
  chess::MoveList rootScratch;       // scratch root list for chessChooseMove(), ~1 KB
  chess::SearchBuffers buf;          // CrossPlay search lists, ~5 KB (Novice..Easy)
  chessai::EngineState ai;           // upgraded engine state + 256 KB TT in PSRAM (Medium..Expert)
  uint32_t rng = 0;                  // xorshift32 state for lower-level move variety
  // Online two-Sticky room state (rooms.stickyos.org).
  bool online = false;
  uint8_t roomUi = 0;                // 0 board, 1 lobby, 2 invite QR, 3 join code
  chessroom::RoomGame roomGame;
  char roomErr[64] = "";
  char joinCode[12] = "", joinSecret[48] = "";
  uint32_t joinPollAt = 0;
  uint8_t mask[7][chessart::kPieceSize * chessart::kPieceSize / 8];  // each piece's silhouette, a pixel wider
  uint8_t fill[chessart::kPieceSize * chessart::kPieceSize];        // scratch for making them
};
static ChessState *chessS = nullptr;

enum : int16_t {
  CH_LEVEL0 = 10,
  CH_LEVEL_PREV = 17,
  CH_LEVEL_NEXT = 18,
  CH_UNDO = 20,
  CH_RESIGN = 21,
  CH_PROMO0 = 30,
  CH_PANEL = 40,
  CH_ROOM_MENU = 50,
  CH_ROOM_CREATE = 51,
  CH_ROOM_CODE = 52,
  CH_ROOM_TYPE = 53,
  CH_ROOM_INVITE = 54,
  CH_ROOM_LEAVE = 55,
  CH_ROOM_CLOSE = 56,
  CH_SOUND = 57,
  CH_SQ0 = 100,
};

static const uint8_t *chessArt(int type, bool solid, bool small) {
  using namespace chessart;
  switch (type) {
    case chess::Pawn: return solid ? (small ? kPawnSolidSmall : kPawnSolid) : (small ? kPawnLightSmall : kPawnLight);
    case chess::Knight: return solid ? (small ? kKnightSolidSmall : kKnightSolid) : (small ? kKnightLightSmall : kKnightLight);
    case chess::Bishop: return solid ? (small ? kBishopSolidSmall : kBishopSolid) : (small ? kBishopLightSmall : kBishopLight);
    case chess::Rook: return solid ? (small ? kRookSolidSmall : kRookSolid) : (small ? kRookLightSmall : kRookLight);
    case chess::Queen: return solid ? (small ? kQueenSolidSmall : kQueenSolid) : (small ? kQueenLightSmall : kQueenLight);
    default: return solid ? (small ? kKingSolidSmall : kKingSolid) : (small ? kKingLightSmall : kKingLight);
  }
}

// Each piece's mask: everything not reachable from the edge of its 48 x 48 box
// without crossing ink (of either colour's drawing), grown by a pixel.
static void chessMakeMasks() {
  const int N = chessart::kPieceSize, ROW = N / 8;
  uint8_t *f = chessS->fill;
  for (int t = chess::Pawn; t <= chess::King; t++) {
    const uint8_t *a = chessArt(t, false, false), *b = chessArt(t, true, false);
    for (int i = 0; i < N * N; i++) {
      int byte = (i / N) * ROW + (i % N) / 8, bit = 0x80 >> (i % 8);
      f[i] = (a[byte] | b[byte]) & bit ? 1 : 0;  // 1 ink, 0 not yet known, 2 outside
    }
    for (bool changed = true; changed;) {
      changed = false;
      for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
          uint8_t &v = f[y * N + x];
          if (v) continue;
          if (x == 0 || y == 0 || x == N - 1 || y == N - 1 || f[y * N + x - 1] == 2 || f[y * N + x + 1] == 2 || f[(y - 1) * N + x] == 2 ||
              f[(y + 1) * N + x] == 2)
            v = 2, changed = true;
        }
    }
    memset(chessS->mask[t], 0, sizeof chessS->mask[t]);
    for (int y = 0; y < N; y++)
      for (int x = 0; x < N; x++) {
        bool in = false;
        for (int dy = -1; dy <= 1 && !in; dy++)
          for (int dx = -1; dx <= 1 && !in; dx++) {
            int xx = x + dx, yy = y + dy;
            in = xx >= 0 && yy >= 0 && xx < N && yy < N && f[yy * N + xx] != 2;
          }
        if (in) chessS->mask[t][y * ROW + x / 8] |= 0x80 >> (x % 8);
      }
  }
}

// Made on first use. No function takes or returns ChessState: the sketch's
// generated prototypes come before this tab, so they can't name its types.
static void chessEnsure() {
  if (chessS) return;
  void *p = heap_caps_malloc(sizeof(ChessState), MALLOC_CAP_SPIRAM);
  chessS = p ? new (p) ChessState() : new ChessState();
  chessMakeMasks();
}

static bool chessOver() { return chessS->end != boards::END_NONE; }
static bool chessFlipped() { return chessS->online && !chessS->roomGame.amWhite(); }
static bool chessYourTurn() {
  if (chessOver()) return false;
  if (chessS->online) return !chessRoomSending() && chessS->roomGame.isMyTurn(chessS->pos);
  return !chessS->thinking && chessS->pos.whiteToMove;
}

// After every move (and an undo): the side to move's moves, and whether it's over.
static void chessSettle() {
  chessS->end = boards::chessEnd(chessS->pos, chessS->legal, chessS->keys, chessS->plies + 1);
}

static void chessApply(const chess::Move &m) {
  if (chessS->plies == CHESS_HIST) {  // full: the oldest half goes (an even number, so White still moved at the even plies)
    const int H2 = CHESS_HIST / 2;
    memmove(chessS->hist, chessS->hist + H2, H2 * sizeof(chess::Move));
    memmove(chessS->undo, chessS->undo + H2, H2 * sizeof(chess::Undo));
    memmove(chessS->keys, chessS->keys + H2, (H2 + 1) * sizeof(uint64_t));
    chessS->plies = H2;
  }
  bool oppMoved = chessS->online ? (chessS->pos.whiteToMove != chessS->roomGame.amWhite()) : !chessS->pos.whiteToMove;
  if (oppMoved) chess::moveToSan(chessS->pos, m, chessS->boardSan);
  int i = chessS->plies++;
  chessS->hist[i] = m;
  chess::makeMove(chessS->pos, m, chessS->undo[i]);
  chessS->keys[i + 1] = chess::positionKey(chessS->pos);
  chessSettle();
}

static void chessNew() {
  chessS->made = true;
  chess::setStartPosition(chessS->pos);
  chessS->plies = 0;
  chessS->keys[0] = chess::positionKey(chessS->pos);
  chessS->thinking = chessS->promoting = chessS->resignArmed = chessS->panel = false;
  chessS->sel = -1;
  chessS->boardSan[0] = 0;
  chessS->thinkMs = chessS->thinkNodes = 0;
  chessS->ai.clear();
  if (demoMode) {  // screenshots: an Italian game, White's knight picked with its moves showing
    for (const char *uci : {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "f8c5", "b1c3", "g8f6"}) {
      chessSettle();
      for (int i = 0; i < chessS->legal.count; i++) {
        char s[6];
        chess::moveToString(chessS->legal.moves[i], s);
        if (!strcmp(s, uci)) {
          chessApply(chessS->legal.moves[i]);
          break;
        }
      }
    }
    chessS->sel = 21;  // f3
  }
  chessSettle();
}

static void chessFinish(bool silent = false) {
  bool countIt = true;
  if (chessS->online) {
    if (chessS->roomGame.gameId <= chessRoomCountedGame()) countIt = false;
    else chessRoomMarkCounted(chessS->roomGame.gameId);
  }
  if (countIt) {
    GameProgress &p = gameProgress();
    bool amWhite = !chessS->online || chessS->roomGame.amWhite();
    bool won = (chessS->end == boards::END_MATE && chessS->pos.whiteToMove != amWhite) ||
               (chessS->end == boards::END_RESIGNED && chessS->online && chessS->roomGame.resignerWhite != amWhite);
    bool lost = (chessS->end == boards::END_MATE && chessS->pos.whiteToMove == amWhite) ||
                (chessS->end == boards::END_RESIGNED && (!chessS->online || chessS->roomGame.resignerWhite == amWhite));
    if (won) {
      p.chessWins++;
      if (!silent) beep(2400, 120);
    } else if (lost) {
      p.chessLosses++;
      if (!silent) beep(800, 200);
    } else {
      p.chessDraws++;
    }
    gamesChanged();
  }
  chessS->sel = -1, chessS->promoting = chessS->resignArmed = chessS->panel = false;  // the result and New game show without it
  gs->gFocusId = -1;
}

// The board's reply: searched on a copy (the search makes and unmakes moves on what it's given).
static void chessReply() {
  int lv = boards::clampChessLevel(gameProgress().chessLevel);
  if (chessS->rng == 0) chessS->rng = (uint32_t)esp_random() ^ (uint32_t)millis() ^ 0x9E3779B9u;
  chess::Position copy = chessS->pos;
  uint32_t t = millis();
  chess::SearchResult r = boards::chessChooseMove(copy, lv, chessS->buf, chessS->rootScratch, chessS->rng, &chessS->ai,
                                                  chessS->keys, chessS->plies + 1);
  chessS->thinkMs = millis() - t, chessS->thinkNodes = r.nodes;
  Serial.printf("chess: the board thought %lu ms, %lu nodes at level %d (depth %d)%s\n", (unsigned long)chessS->thinkMs,
                (unsigned long)r.nodes, lv, boards::kChessConfig[lv].depth, r.budgetExhausted ? " (budget reached)" : "");
  if (r.hasMove) chessApply(r.best);
}

// Your move, then the board's (or send to the online room).
static void chessPlay(const chess::Move &m) {
  chessS->sel = -1, chessS->promoting = chessS->resignArmed = chessS->panel = false;
  if (chessS->online) {
    char uci[8], payload[40], cid[24];
    chess::moveToString(m, uci);
    int ply = chessS->roomGame.appliedPlies;
    chessroom::formatMove(chessS->roomGame.gameId, ply, uci, payload);
    chessroom::makeCid(chessS->roomGame.gameId, ply, 'm', cid);
    chessApply(m);
    chessS->roomGame.appliedPlies++;
    chessS->boardSan[0] = 0;
    chessRoomSend(payload, cid);
    if (chessOver()) return chessFinish(), render(true);
    return render(false);
  }
  chessApply(m);
  if (chessOver()) return chessFinish(), render(true);
  chessS->thinking = true;
  render(false);
  chessReply();
  chessS->thinking = false;
  if (chessOver()) return chessFinish(), render(true);
  beep(2600, 15);
  render(false);
}

static int chessFindMove(int from, int to, int promo) {
  for (int i = 0; i < chessS->legal.count; i++) {
    const chess::Move &m = chessS->legal.moves[i];
    if (m.from == from && m.to == to && (!(m.flags & chess::FlagPromotion) || m.promotion == promo)) return i;
  }
  return -1;
}
static bool chessCanMove(int sq) {
  for (int i = 0; i < chessS->legal.count; i++)
    if (chessS->legal.moves[i].from == sq) return true;
  return false;
}
static bool chessCanUndo() { return !chessS->online && chessYourTurn() && !chessS->promoting && chessS->plies >= 2; }

static void chessTapSquare(int sq) {
  if (!chessYourTurn()) return;
  if (chessS->promoting) {
    if (sq == chessS->promoFrom) chessS->promoting = false, chessS->sel = -1, render(false);  // put back
    return;
  }
  int i = chessS->sel >= 0 ? chessFindMove(chessS->sel, sq, chess::Queen) : -1;
  if (i >= 0) {
    if (chessS->legal.moves[i].flags & chess::FlagPromotion) {  // what it becomes, first
      chessS->promoting = true, chessS->promoFrom = chessS->sel, chessS->promoTo = sq;
      gs->gFocusId = -1;
      return render(false);
    }
    return chessPlay(chessS->legal.moves[i]);
  }
  chessS->sel = sq != chessS->sel && chessCanMove(sq) ? sq : -1;
  chessS->resignArmed = false;
  render(false);
}

// ---- drawing

// Full screen (the usual case, chessFullScreen()) the board starts at the top; else under the status bar.
static int chessTop() { return fullScreenOn() ? 0 : BODY_Y; }
static void chessGeometry(int &x0, int &y0, int &s) {
  int top = chessTop();
  if (TALL) s = W / 8, x0 = (W - 8 * s) / 2, y0 = top + 48;
  else s = min(58, (H - top - 16) / 8), x0 = 8, y0 = top + (H - top - 8 * s) / 2;
}

static int chessSqX(int x0, int s, int sq) {
  int file = chessFlipped() ? (7 - (sq & 7)) : (sq & 7);
  return x0 + file * s;
}
static int chessSqY(int y0, int s, int sq) {
  int rank = chessFlipped() ? (sq >> 3) : (7 - (sq >> 3));
  return y0 + rank * s;
}

static void chessPiece(int x, int y, uint8_t piece) {
  int t = chess::pieceType(piece);
  canvas->drawBitmap(x, y, chessS->mask[t], chessart::kPieceSize, chessart::kPieceSize, PAPER);
  canvas->drawBitmap(x, y, chessArt(t, chess::isBlack(piece), false), chessart::kPieceSize, chessart::kPieceSize, INK);
}

static void chessFrame(int x, int y, int s, int t) {
  for (int k = 0; k < t; k++) canvas->drawRect(x + k, y + k, s - 2 * k, s - 2 * k, INK);
}

// The pieces one side has lost, small, from x along; returns the x after them.
static int chessCapturedRow(int x, int y, int maxX, bool white) {
  uint8_t lost[7];
  boards::chessCaptured(chessS->pos, white, lost);
  for (int t : {chess::Queen, chess::Rook, chess::Bishop, chess::Knight, chess::Pawn})
    for (int k = 0; k < lost[t]; k++) {
      const chessart::SmallInk &ink = chessart::kSmallInk[t];
      if (x + ink.width > maxX) return x;
      canvas->drawBitmap(x - ink.left, y, chessArt(t, !white, true), chessart::kSmallPieceSize, chessart::kSmallPieceSize, INK);
      x += ink.width + 3;
    }
  return x;
}

static String chessSay() {
  using namespace boards;
  if (chessS->promoting) return T(S_CHESS_PROMOTE);
  if (chessS->thinking) return T(S_CHESS_THINKING);
  bool amWhite = !chessS->online || chessS->roomGame.amWhite();
  switch (chessS->end) {
    case END_MATE:
      if (chessS->pos.whiteToMove != amWhite) return T(S_CHESS_MATE_WIN);
      return T(chessS->online ? S_CHESS_OPP_MATE_LOSE : S_CHESS_MATE_LOSE);
    case END_STALEMATE: return T(S_CHESS_STALEMATE);
    case END_REPETITION: return T(S_CHESS_REPETITION);
    case END_FIFTY: return T(S_CHESS_FIFTY);
    case END_MATERIAL: return T(S_CHESS_MATERIAL);
    case END_RESIGNED:
      if (chessS->online && chessS->roomGame.resignerWhite != amWhite) return T(S_CHESS_OPP_RESIGNED);
      return T(S_CHESS_RESIGNED);
    default: break;
  }
  if (chessS->resignArmed) return T(S_CHESS_RESIGN_SURE);
  if (chessS->online) {
    if (chessRoomSending()) return T(S_CHESS_SENDING);
    if (!chessS->roomGame.isMyTurn(chessS->pos)) return T(S_CHESS_WAIT_OPP);
  }
  if (chessS->sel >= 0) return T(S_CHESS_WHERE);
  bool check = chess::isInCheck(chessS->pos);
  if (chessS->boardSan[0]) {
    StrId playedId = chessS->online ? S_CHESS_OPP_PLAYED : S_CHESS_BOARD_PLAYED;
    return TF(playedId, chessS->boardSan) + " " + T(check ? S_CHESS_CHECK : S_CHESS_YOUR_MOVE);
  }
  if (chessS->online) return T(check ? S_CHESS_CHECK : S_CHESS_YOUR_MOVE);
  return T(check ? S_CHESS_CHECK : S_CHESS_START);
}

// The Menu toggle: three bars and a word; filled while the panel is open.
static void chessToggle(int x, int y, int w, int h) {
  bool open = chessS->panel;
  pillButton(x, y, w, h, "", open, &FreeSansBold12pt7b);
  uint16_t c = open ? PAPER : INK;
  int bx = x + 20, bw = 24;
  for (int i = 0; i < 3; i++) canvas->fillRect(bx, y + h / 2 - 10 + i * 8, bw, 4, c);
  canvas->setTextColor(c);
  const char *word = T(open ? S_CHESS_CLOSE : S_CHESS_MENU);  // smaller when a language's word is long
  int room = w - bw - 36;
  const GFXfont *f = textW(&FreeSansBold12pt7b, word) <= room ? &FreeSansBold12pt7b : &FreeSansBold9pt7b;
  text(bx + bw + 12, y + h / 2 + (f == &FreeSansBold12pt7b ? 8 : 6), f, fitted(f, word, room).c_str());
  canvas->setTextColor(INK);
  gTarget(x, y, w, h, CH_PANEL);
}

static void chessLevels(int x, int y, int w) {
  static const StrId LEVELS[boards::kChessLevels] = {S_CHESS_NOVICE, S_CHESS_BEGINNER, S_CHESS_EASY, S_CHESS_MEDIUM,
                                                     S_CHESS_HARD,   S_CHESS_CLUB,     S_CHESS_EXPERT};
  int lv = boards::clampChessLevel(gameProgress().chessLevel);
  const int bw = 54, gap = 8, cw = w - 2 * (bw + gap);
  // Left stepper button (<): outline when at minimum, targetable when > 0.
  if (lv > 0) gButton(x, y, bw, 48, "<", false, CH_LEVEL_PREV);
  else pillButton(x, y, bw, 48, "", false, &FreeSansBold12pt7b), textCentre(x + bw / 2, y + 32, &FreeSans12pt7b, "<");
  // Center pill: filled, shows the active difficulty name.
  const char *label = T(LEVELS[lv]);
  const GFXfont *f = textW(&FreeSansBold12pt7b, label) <= cw - 16 ? &FreeSansBold12pt7b : &FreeSansBold9pt7b;
  pillButton(x + bw + gap, y, cw, 48, fitted(f, label, cw - 16).c_str(), true, f);
  // Right stepper button (>): outline when at maximum, targetable when < max.
  int rx = x + w - bw;
  if (lv < boards::kChessLevels - 1) gButton(rx, y, bw, 48, ">", false, CH_LEVEL_NEXT);
  else pillButton(rx, y, bw, 48, "", false, &FreeSansBold12pt7b), textCentre(rx + bw / 2, y + 32, &FreeSans12pt7b, ">");
  // Progress pips underneath the stepper: filled up to the current level.
  const int step = 14, total = (boards::kChessLevels - 1) * step;
  int dx0 = x + w / 2 - total / 2, dy = y + 54;
  for (int i = 0; i < boards::kChessLevels; i++) {
    if (i <= lv) canvas->fillCircle(dx0 + i * step, dy, 3, INK);
    else canvas->drawCircle(dx0 + i * step, dy, 3, INK);
  }
}

static void chessTally(int cx, int y, int w) {
  GameProgress &p = gameProgress();
  String tally = TF(S_CHESS_TALLY, p.chessWins, p.chessDraws, p.chessLosses);
  const GFXfont *tf = textW(&FreeSans12pt7b, tally.c_str()) <= w ? &FreeSans12pt7b : &FreeSans9pt7b;
  textCentre(cx, y, tf, fitted(tf, tally, w).c_str());
}

// Undo, and Resign while a game is on (else New game), side by side.
static void chessUndoResign(int x, int y, int w) {
  int uw = (w - 12) * 2 / 5;
  if (chessCanUndo()) gButton(x, y, uw, 56, T(S_CHESS_UNDO), false, CH_UNDO);
  else pillButton(x, y, uw, 56, "", false, &FreeSansBold12pt7b), textCentre(x + uw / 2, y + 36, &FreeSans12pt7b, T(S_CHESS_UNDO));  // not now: outline, light type
  if (!chessOver() && chessS->plies > 0) gButton(x + uw + 12, y, w - uw - 12, 56, T(S_CHESS_RESIGN), chessS->resignArmed, CH_RESIGN);
  else gButton(x + uw + 12, y, w - uw - 12, 56, T(S_G_NEW_GAME), chessOver(), ID_NEW);
}

// What's happening, centred in w from baseline y; bold 18pt for the result, else 12pt.
static void chessStatus(int cx, int y, int w, int maxLines) {
  bool big = chessOver() && !TALL;
  gCentred(cx, y, big ? &FreeSansBold18pt7b : &FreeSansBold12pt7b, chessSay(), w, big ? 34 : 27, maxLines);
}

static void chessRoomBar(int x, int y, int w) {
  int hw = (w - 10) / 2;
  gButton(x, y, hw, 48, T(S_CHESS_INVITE), false, CH_ROOM_INVITE);
  gButton(x + hw + 10, y, w - hw - 10, 48, T(S_CHESS_LEAVE_ROOM), false, CH_ROOM_LEAVE);
  String rid = chessRoomId();
  textCentre(x + w / 2, y + 66, &FreeSans9pt7b, fitted(&FreeSans9pt7b, rid, w).c_str());
}

// Full-screen overlay for Online Room setup (lobby, invite QR, or 6-digit join code).
static void drawChessRoomOverlay() {
  int top = chessTop();
  canvas->fillRect(0, top, W, H - top, PAPER);
  gButton(16, top + 12, 110, 48, T(S_G_BACK), false, CH_ROOM_CLOSE);
  textCentre(W / 2, top + 44, &FreeSansBold18pt7b, T(S_CHESS_ONLINE));

  if (chessS->roomUi == 1) {  // Lobby: create or join
    int bw = min(360, W - 48), bx = (W - bw) / 2, by = top + (TALL ? 140 : 96);
    gButton(bx, by, bw, 58, T(S_CHESS_CREATE_ROOM), true, CH_ROOM_CREATE);
    gButton(bx, by + 76, bw, 58, T(S_CHESS_JOIN_CODE), false, CH_ROOM_CODE);
    gButton(bx, by + 152, bw, 58, T(S_CHESS_JOIN_TYPE), false, CH_ROOM_TYPE);
    if (chessRoomBusy()) textCentre(W / 2, by + 244, &FreeSans12pt7b, T(S_CHESS_SENDING));
    else if (chessS->roomErr[0]) gCentred(W / 2, by + 244, &FreeSans12pt7b, chessS->roomErr, W - 48, 26, 2);
  } else if (chessS->roomUi == 2) {  // Invite QR + room id + password
    String url = chessRoomInviteUrl(), rid = chessRoomId(), pw = chessRoomPassword();
    if (TALL) {
      int qr = 260;
      if (url.length()) drawQr((W - qr) / 2, top + 96, qr, url.c_str());
      textCentre(W / 2, top + 404, &FreeSansBold18pt7b, rid.c_str());
      if (pw.length()) textCentre(W / 2, top + 444, &FreeSans12pt7b, pw.c_str());
    } else {
      int qr = 260;
      if (url.length()) drawQr(40, top + 96, qr, url.c_str());
      int tx = 330, tw = W - tx - 24;
      textCentre(tx + tw / 2, top + 180, &FreeSansBold18pt7b, fitted(&FreeSansBold18pt7b, rid, tw).c_str());
      if (pw.length()) textCentre(tx + tw / 2, top + 228, &FreeSans12pt7b, fitted(&FreeSans12pt7b, pw, tw).c_str());
    }
  } else if (chessS->roomUi == 3) {  // 6-digit phone-assisted join code
    int cy = top + (TALL ? 240 : 170);
    textCentre(W / 2, cy, &FreeSansBold24pt7b, chessS->joinCode[0] ? chessS->joinCode : "...");
    textCentre(W / 2, cy + 56, &FreeSans12pt7b, T(S_CHESS_WAIT_OPP));
    if (chessS->roomErr[0]) gCentred(W / 2, cy + 96, &FreeSans12pt7b, chessS->roomErr, W - 48, 26, 2);
  }
}

// The panel, open: beside the board sideways, a sheet under it upright.
static void chessPanel(int x0, int y0, int s) {
  int top = chessTop();
  if (TALL) {
    int sy = y0 + 8 * s + 10, bx = 16 + 140 + 10;
    canvas->fillRect(0, sy, W, H - sy, PAPER);
    canvas->fillRect(0, sy, W, 3, INK);
    chessToggle(16, H - 76, 140, 56);
    gButton(16, sy + 14, 104, 48, T(S_G_BACK), false, ID_BACK);
    int tx = 16 + 104 + 16, tw = W - 16 - tx, n = min<int>(2, wrapped(&FreeSansBold12pt7b, chessSay(), tw).size());
    chessStatus(tx + tw / 2, n > 1 ? sy + 34 : sy + 46, tw, 2);
    if (chessS->online) chessRoomBar(16, sy + 80, W - 32);
    else chessLevels(16, sy + 80, W - 32);
    chessTally(W / 2, sy + 164, W - 32);
    if (chessS->online) gButton(16, sy + 178, W - 32, 42, T(gameProgress().chessSound ? S_CHESS_SOUND_ON : S_CHESS_SOUND_OFF), gameProgress().chessSound, CH_SOUND);
    else gButton(16, sy + 178, W - 32, 42, T(S_CHESS_ONLINE), false, CH_ROOM_MENU);
    chessUndoResign(bx, H - 76, W - 16 - bx);
  } else {
    int px = x0 + 8 * s + 16, pw = W - 12 - px;
    chessToggle(px, top + 8, 140, 56);
    gButton(px + 150, top + 8, pw - 150, 56, T(S_G_BACK), false, ID_BACK);
    if (chessS->online) chessRoomBar(px, top + 82, pw);
    else chessLevels(px, top + 82, pw);
    chessTally(px + pw / 2, top + 166, pw);
    chessStatus(px + pw / 2, top + 200, pw, 3);
    if (chessS->online) gButton(px, H - 124, pw, 44, T(gameProgress().chessSound ? S_CHESS_SOUND_ON : S_CHESS_SOUND_OFF), gameProgress().chessSound, CH_SOUND);
    else gButton(px, H - 124, pw, 44, T(S_CHESS_ONLINE), false, CH_ROOM_MENU);
    chessUndoResign(px, H - 68, pw);
  }
}

// The panel closed: the toggle, what's happening, the pieces taken; at the end, New game.
static void chessSide(int x0, int y0, int s) {
  int top = chessTop();
  if (TALL) {
    chessCapturedRow(x0 + 8, y0 - 34, W - 8, true);  // the board's catch (your pieces) over the board, yours under it
    chessCapturedRow(x0 + 8, y0 + 8 * s + 8, W - 8, false);
    chessStatus(W / 2, y0 + 8 * s + 66, W - 32, 2);
    chessToggle(16, H - 76, 140, 56);
    if (chessOver()) gButton(166, H - 76, W - 16 - 166, 56, T(S_G_NEW_GAME), true, ID_NEW);
  } else {
    int px = x0 + 8 * s + 16, pw = W - 12 - px;
    chessToggle(px, top + 8, 140, 56);
    chessStatus(px + pw / 2, top + 110, pw, 3);
    chessCapturedRow(px, top + 216, px + pw, true);
    chessCapturedRow(px, top + 246, px + pw, false);
    if (chessOver()) gButton(px, H - 76, pw, 56, T(S_G_NEW_GAME), true, ID_NEW);
  }
}

static void drawChess() {
  chessEnsure();
  if (!chessS->made) chessNew();
  if (chessS->roomUi != 0) return drawChessRoomOverlay();
  int x0, y0, s;
  chessGeometry(x0, y0, s);
  bool open = chessS->panel;
  if (open) chessPanel(x0, y0, s);  // first: its buttons come first in the ring
  const chess::Position &pos = chessS->pos;
  bool yours = chessYourTurn() && !chessS->promoting;
  int lastFrom = -1, lastTo = -1, king = -1;
  if (chessS->plies) lastFrom = chessS->hist[chessS->plies - 1].from, lastTo = chessS->hist[chessS->plies - 1].to;
  if (chess::isInCheck(pos))
    for (int sq = 0; sq < 64; sq++)
      if (pos.squares[sq] == (chess::King | (pos.whiteToMove ? 0 : chess::BlackFlag))) king = sq;

  // The squares: your side at the bottom (White offline, or Black when playing Black in a room).
  for (int sq = 0; sq < 64; sq++) {
    int x = chessSqX(x0, s, sq), y = chessSqY(y0, s, sq);
    bool dark = ((sq & 7) + (sq >> 3)) % 2 == 0;  // a1 is dark
    if (sq == chessS->sel) canvas->fillRect(x, y, s, s, INK);
    else if (dark)
      for (int yy = 0; yy < s; yy++)
        for (int xx = (4 - (x + y + yy) % 4) % 4; xx < s; xx += 4) canvas->drawPixel(x + xx, y + yy, INK);
    if (pos.squares[sq] != chess::Empty) chessPiece(x + (s - chessart::kPieceSize) / 2, y + (s - chessart::kPieceSize) / 2, pos.squares[sq]);
    if (sq == lastFrom || sq == lastTo) chessFrame(x, y, s, 3);  // after the piece: its white cut-out mustn't break the frame
    if (sq == king) chessFrame(x, y, s, 5);
  }
  chessFrame(x0 - 2, y0 - 2, 8 * s + 4, 2);

  // What can be tapped on the board, in ring order: the picked piece, where it can go, then your other pieces that can move.
  auto squareTarget = [&](int sq) { gTarget(chessSqX(x0, s, sq) + 6, chessSqY(y0, s, sq) + 6, s - 12, s - 12, CH_SQ0 + sq); };
  if (yours && chessS->sel >= 0) {
    squareTarget(chessS->sel);
    for (int i = 0; i < chessS->legal.count; i++) {
      const chess::Move &m = chessS->legal.moves[i];
      if (m.from != chessS->sel || ((m.flags & chess::FlagPromotion) && m.promotion != chess::Queen)) continue;
      int x = chessSqX(x0, s, m.to), y = chessSqY(y0, s, m.to), c = s / 2, k = s / 4;
      if (pos.squares[m.to] != chess::Empty || (m.flags & chess::FlagEnPassant)) {  // a capture: the square's corners
        canvas->fillTriangle(x, y, x + k, y, x, y + k, INK);
        canvas->fillTriangle(x + s - 1, y, x + s - 1 - k, y, x + s - 1, y + k, INK);
        canvas->fillTriangle(x, y + s - 1, x + k, y + s - 1, x, y + s - 1 - k, INK);
        canvas->fillTriangle(x + s - 1, y + s - 1, x + s - 1 - k, y + s - 1, x + s - 1, y + s - 1 - k, INK);
      } else {
        canvas->fillCircle(x + c, y + c, 11, PAPER);
        canvas->fillCircle(x + c, y + c, 8, INK);
      }
      squareTarget(m.to);
    }
  }
  if (yours)
    for (int sq = 0; sq < 64; sq++)
      if (sq != chessS->sel && chessCanMove(sq)) squareTarget(sq);
  if (chessS->promoting) {  // the four it can become, in a box over the board
    int bw = 4 * 64 + 24, bh = 64 + 64, bx = x0 + (8 * s - bw) / 2, by = y0 + (8 * s - bh) / 2;
    canvas->fillRoundRect(bx - 4, by - 4, bw + 8, bh + 8, 14, PAPER);
    for (int k = 0; k < 3; k++) canvas->drawRoundRect(bx + k, by + k, bw - 2 * k, bh - 2 * k, 12, INK);
    textCentre(bx + bw / 2, by + 34, &FreeSansBold12pt7b, T(S_CHESS_PROMOTE));
    static const uint8_t TYPES[4] = {chess::Queen, chess::Rook, chess::Bishop, chess::Knight};
    uint8_t colorFlag = chessFlipped() ? chess::BlackFlag : 0;
    for (int i = 0; i < 4; i++) {
      int cx = bx + 12 + i * 64, cy = by + 52;
      chessPiece(cx + 8, cy + 4, TYPES[i] | colorFlag);
      gTarget(cx + 4, cy, 56, 56, CH_PROMO0 + i);
    }
    int sq = chessS->promoFrom;
    gTarget(chessSqX(x0, s, sq) + 6, chessSqY(y0, s, sq) + 6, s - 12, s - 12, CH_SQ0 + sq);  // put it back
  }

  if (!open) chessSide(x0, y0, s);
}

// ---- the hooks

static void actChess(int id) {
  chessEnsure();
  if (!chessS->made) chessNew();
  if (id != CH_RESIGN) chessS->resignArmed = false;
  if (id == ID_BACK) return chessS->panel = false, gs->gGame = -1, gs->gFocusId = -1, render(false);
  if (id == ID_NEW) {
    if (chessS->online) {
      if (!chessOver() && chessS->plies > 0) return;  // never wipe an in-progress online game
      if (chessS->roomGame.gameId == 0xFFFFFFFFu) return;
      uint32_t nextId = chessS->roomGame.gameId + 1;
      bool nextCreatorWhite = !chessS->roomGame.creatorWhite;
      char payload[32], cid[24];
      chessroom::formatNewGame(nextId, nextCreatorWhite, payload);
      chessroom::makeCid(nextId, 0, 'n', cid);
      chessS->roomGame.gameId = nextId;
      chessS->roomGame.creatorWhite = nextCreatorWhite;
      chessS->roomGame.appliedPlies = 0;
      chessS->roomGame.resigned = false;
      chessNew();
      chessRoomSend(payload, cid);
      return gs->gFocusId = -1, render(true);
    }
    return chessNew(), gs->gFocusId = -1, render(true);
  }
  if (id == CH_PANEL) return chessS->panel = !chessS->panel, gs->gFocusId = -1, render(false);
  if (id == CH_ROOM_MENU) {
    chessS->panel = false;
    chessS->roomErr[0] = 0;
    chessS->roomUi = chessS->online ? 2 : 1;
    gs->gFocusId = -1;
    return render(false);
  }
  if (id == CH_ROOM_CLOSE) {
    chessS->roomUi = 0;
    chessS->roomErr[0] = 0;
    gs->gFocusId = -1;
    return render(true);
  }
  if (id == CH_ROOM_CREATE) {
    chessS->roomErr[0] = 0;
    chessRoomAsk(CR_CREATE);
    return render(false);
  }
  if (id == CH_ROOM_CODE) {
    chessS->roomErr[0] = 0;
    chessS->joinCode[0] = chessS->joinSecret[0] = 0;
    chessRoomAsk(CR_CODE);
    return render(false);
  }
  if (id == CH_ROOM_TYPE) {
    chessS->roomErr[0] = 0;
    gStartTyping(GAME_CHESS);
    return;
  }
  if (id == CH_ROOM_INVITE) {
    chessS->panel = false;
    chessS->roomUi = 2;
    if (!chessRoomInviteUrl().length()) chessRoomAsk(CR_INVITE);
    gs->gFocusId = -1;
    return render(false);
  }
  if (id == CH_ROOM_LEAVE) {
    chessRoomLeave();
    chessS->online = false;
    chessS->roomUi = 0;
    chessS->panel = false;
    chessNew();
    gs->gFocusId = -1;
    return render(true);
  }
  if (id == CH_SOUND) {
    gameProgress().chessSound = !gameProgress().chessSound;
    gamesChanged();
    if (gameProgress().chessSound) beep(2200, 45);
    return render(false);
  }
  if (id >= CH_LEVEL0 && id < CH_LEVEL0 + boards::kChessLevels) {
    gameProgress().chessLevel = id - CH_LEVEL0;
    gamesChanged();
    return render(false);  // the board's next move plays at it
  }
  if (id == CH_LEVEL_PREV || id == CH_LEVEL_NEXT) {
    int lv = boards::clampChessLevel(gameProgress().chessLevel + (id == CH_LEVEL_NEXT ? 1 : -1));
    gameProgress().chessLevel = lv;
    if (gs->gFocusId == CH_LEVEL_PREV && lv == 0) gs->gFocusId = CH_LEVEL_NEXT;
    else if (gs->gFocusId == CH_LEVEL_NEXT && lv == boards::kChessLevels - 1) gs->gFocusId = CH_LEVEL_PREV;
    gamesChanged();
    return render(false);
  }
  if (id == CH_UNDO) {
    if (!chessCanUndo()) return;
    for (int k = 0; k < 2; k++) chessS->plies--, chess::unmakeMove(chessS->pos, chessS->hist[chessS->plies], chessS->undo[chessS->plies]);
    chessS->sel = -1, chessS->boardSan[0] = 0;
    chessSettle();
    return render(false);
  }
  if (id == CH_RESIGN) {
    if (chessOver() || chessS->thinking) return;
    if (!chessS->resignArmed) return chessS->resignArmed = true, render(false);
    if (chessS->online) {
      char payload[24], cid[24];
      chessroom::formatResign(chessS->roomGame.gameId, payload);
      chessroom::makeCid(chessS->roomGame.gameId, chessS->roomGame.appliedPlies, 'r', cid);
      chessS->roomGame.resigned = true;
      chessS->roomGame.resignerWhite = chessS->roomGame.amWhite();
      chessRoomSend(payload, cid);
    }
    chessS->end = boards::END_RESIGNED;
    chessFinish();
    return render(true);
  }
  if (id >= CH_PROMO0 && id < CH_PROMO0 + 4 && chessS->promoting) {
    static const uint8_t TYPES[4] = {chess::Queen, chess::Rook, chess::Bishop, chess::Knight};
    int i = chessFindMove(chessS->promoFrom, chessS->promoTo, TYPES[id - CH_PROMO0]);
    chessS->promoting = false;
    if (i >= 0) return chessPlay(chessS->legal.moves[i]);
    return render(false);
  }
  if (id >= CH_SQ0 && id < CH_SQ0 + 64) return chessTapSquare(id - CH_SQ0);
  if (id >= boards::kMoveIdBase && id < boards::kMoveIdBase + 64 * 64 && chessYourTurn()) {  // `game pick`: a whole move
    int from = (id - boards::kMoveIdBase) / 64, to = (id - boards::kMoveIdBase) % 64, i = chessFindMove(from, to, chess::Queen);
    if (i >= 0) chessPlay(chessS->legal.moves[i]);
  }
}

// Demo mode ended (crossplayDemoEnded): the next open deals afresh.
static void chessForget() {
  if (chessS) {
    chessS->made = false;
    chessS->online = false;
  }
}

static void chessOpen() {
  chessEnsure();
  if (!demoMode && chessRoomInRoom()) {
    if (!chessS->online || !chessS->made) {
      chessS->online = true;
      chessS->roomGame.reset(chessRoomAmCreator());
      chessRoomResetReplay();
      chessNew();
    } else {
      chessRoomPollSoon();
    }
  } else if (!chessS->made || chessOver() || demoMode) {
    chessS->online = false;
    chessNew();
  }
  chessS->promoting = chessS->resignArmed = chessS->panel = false;
  chessS->roomUi = 0;
}

// A knight.
static void chessIcon(int cx, int cy, int s, int t) {
  int n = s >= chessart::kPieceSize ? chessart::kPieceSize : chessart::kSmallPieceSize;
  canvas->drawBitmap(cx - n / 2, cy - n / 2, chessArt(chess::Knight, true, n == chessart::kSmallPieceSize), n, n, INK);
}

static String chessLine() {
  GameProgress &p = gameProgress();
  if (chessS && chessS->made && !chessOver() && chessS->plies > 0) return TF(S_CHESS_L_MOVE, (int)chessS->pos.fullmoveNumber);
  if (p.chessWins + p.chessDraws + p.chessLosses) return TF(S_CHESS_L_TALLY, p.chessWins, p.chessDraws);
  return T(S_CHESS_L_HINT);
}

static void chessPeek(String &s) {
  using namespace boards;
  chessEnsure();
  if (!chessS->made) chessNew();
  char fen[96], u[8];
  chess::positionToFen(chessS->pos, fen);
  s += String("chess ") + fen + " | " + (chessS->pos.whiteToMove ? "white" : "black") + " to move | ";
  static const char *const ENDS[] = {"playing", "checkmate, ", "stalemate", "draw by repetition", "draw by fifty moves", "draw by material", "resigned"};
  if (chessS->end == END_NONE) s += chessS->thinking ? "thinking" : chessS->promoting ? "promoting" : "playing";
  else s += ENDS[chessS->end];
  if (chessS->end == END_MATE) s += chessS->pos.whiteToMove ? "board wins" : "you win";
  // Your last move and the board's: White's are the even plies.
  int last = chessS->plies - 1, you = last % 2 ? last - 1 : last, board = last % 2 ? last : last - 1;
  s += " | you ";
  if (you >= 0) chess::moveToString(chessS->hist[you], u), s += u;
  else s += "-";
  s += " | board ";
  if (board >= 0) chess::moveToString(chessS->hist[board], u), s += u;
  else s += "-";
  s += " (" + String(chessS->thinkNodes) + " nodes, " + String(chessS->thinkMs) + " ms) | level " + String(gameProgress().chessLevel) + " | picked ";
  if (chessS->sel >= 0) squareName(chessS->sel, u), s += u;
  else s += "-";
  s += chessS->panel ? " | panel open" : " | panel closed";
  if (chessS->online) s += " | room " + chessRoomId() + (chessS->roomGame.amWhite() ? " (white)" : " (black)");
  else if (chessS->roomUi) s += " | roomUi " + String(chessS->roomUi);
}

// sticky-os.ino's fullScreenOn(): Chess on screen hides the status bar, its board taking that room too.
// Not static, like booksFullScreen(): the generated prototype lets sticky-os.ino call it.
bool chessFullScreen() { return gs && gs->gGame == GAME_CHESS && !gs->gTyping; }

bool chessRoomOnScreen() {
  return screen == SCREEN_APP && app == APP_GAMES && gs && gs->gGame == GAME_CHESS && chessS && chessS->online;
}

bool chessRoomWaiting() {
  return chessS && chessS->online && !chessOver() && !chessS->roomGame.isMyTurn(chessS->pos);
}

void chessJoinTyped(const String &typed) {
  chessEnsure();
  int sp = typed.indexOf(' ');
  if (sp <= 0) {
    snprintf(chessS->roomErr, sizeof(chessS->roomErr), "%s", T(S_CHESS_ROOM_TYPE_HINT));
    chessS->roomUi = 1;
    return render(false);
  }
  String r = typed.substring(0, sp), pw = typed.substring(sp + 1);
  r.trim();
  pw.trim();
  chessS->roomErr[0] = 0;
  chessS->roomUi = 1;
  chessRoomAsk(CR_JOIN, r, pw);
  render(false);
}

void chessRoomTick() {
  if (!chessS) return;
  if (chessS->roomUi == 3 && chessS->joinCode[0] && !chessRoomBusy() && (int32_t)(millis() - chessS->joinPollAt) >= 0) {
    chessS->joinPollAt = millis() + 3000u;
    chessRoomAsk(CR_WAIT, chessS->joinCode, chessS->joinSecret);
  }
  ChessRoomResult res;
  if (!chessRoomFinish(res)) return;

  bool needRender = false, fullRefresh = false;
  if (res.error.length()) {
    snprintf(chessS->roomErr, sizeof(chessS->roomErr), "%s", res.error.c_str());
    if (res.status == 401 && (res.job == CR_POLL || res.job == CR_SEND)) {
      chessS->online = false;
      chessS->roomUi = 0;
      chessNew();
      fullRefresh = true;
    }
    needRender = true;
  } else if (res.job == CR_CREATE) {
    chessS->online = true;
    chessS->roomGame.reset(true);
    chessNew();
    chessS->roomUi = 2;  // show invite QR
    needRender = fullRefresh = true;
  } else if (res.job == CR_JOIN || res.job == CR_ACCEPT) {
    chessS->online = true;
    chessS->roomGame.reset(false);
    chessNew();
    chessS->roomUi = 0;
    needRender = fullRefresh = true;
  } else if (res.job == CR_CODE) {
    snprintf(chessS->joinCode, sizeof(chessS->joinCode), "%s", res.text.c_str());
    snprintf(chessS->joinSecret, sizeof(chessS->joinSecret), "%s", res.more.c_str());
    chessS->roomUi = 3;
    chessS->joinPollAt = millis() + 3000u;
    needRender = true;
  } else if (res.job == CR_WAIT) {
    if (res.status == 200 && res.room.length()) {
      chessRoomAsk(CR_ACCEPT, chessS->joinCode, chessS->joinSecret);
    } else {
      chessS->joinPollAt = millis() + 3000u;
    }
  } else if (res.job == CR_INVITE) {
    chessS->roomUi = 2;
    needRender = true;
  } else if ((res.job == CR_POLL || res.job == CR_SEND) && chessS->online) {
    if (res.resetReplay) {
      chessS->roomGame.reset(chessRoomAmCreator());
      chessNew();
      needRender = true;
    }
    bool gotOppMove = false;
    bool replaying = res.resetReplay || res.items.size() > 1;
    for (const ChessRoomItem &item : res.items) {
      chess::Move mv{};
      chessroom::ApplyResult ar =
          chessS->roomGame.applyItem(item.text.c_str(), item.mine, chessS->pos, chessS->rootScratch, &mv, chessOver());
      if (ar == chessroom::APPLY_NEW_GAME) {
        chessNew();
        needRender = fullRefresh = true;
      } else if (ar == chessroom::APPLY_MOVE) {
        chessApply(mv);
        if (!item.mine) gotOppMove = true;
        needRender = true;
        if (chessOver()) chessFinish(replaying), fullRefresh = true;
      } else if (ar == chessroom::APPLY_RESIGN) {
        chessS->end = boards::END_RESIGNED;
        chessFinish(replaying);
        needRender = fullRefresh = true;
      }
    }
    if (gotOppMove && !replaying && !chessOver() && gameProgress().chessSound) {
      beep(2000, 50);
      delay(40);
      beep(2600, 65);
    }
    if (res.job == CR_SEND) needRender = true;  // clear "Sending..."
  }

  if (needRender && screen == SCREEN_APP && app == APP_GAMES && gs && gs->gGame == GAME_CHESS) {
    render(fullRefresh);
  }
}

// OK with nothing ringed: your first piece that can move, or the picked one's first move; a queen when promoting.
static bool chessOk() {
  chessEnsure();
  if (chessS->promoting) return actChess(CH_PROMO0), true;
  if (!chessYourTurn()) return false;  // the end: New game
  for (const GTarget &t : gs->gHits)
    if (t.id >= CH_SQ0 && t.id < CH_SQ0 + 64 && t.id != CH_SQ0 + chessS->sel) {
      gs->gFocusId = t.id;
      render(false);
      return true;
    }
  return false;
}
