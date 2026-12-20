#pragma once

// The games (Checkers, Chess, Solitaire, Word Search, Crossword) worked with the keys alone (8a: a reader without a
// touchscreen, the X4 Classic; the focus model is crossfade/ui/CfFocus.h). The key mapping and the cursors are the
// older button firmware's (WriteInk on the X3: writeink-picco-leaudio, branch `picco`, src/apps/<game>/<Game>App.h,
// AppUi.h's menuStep() and drawBoardCursor(), AppHelp.h's HelpPager), on CrossFade's own pages. Pure, host-tested
// (test/apps_games/GameKeysTest.cpp); GameKit.h draws.
//
// The keys: the side pair is Up/Down, the front-left key is Back and Confirm, the front-right key is Left/Right.
// - A menu (a game's first page, Chess's New game, Crossword's Tools): a ring round one row at a time. Up/Down and
//   Left/Right alike move it a row, as the older firmware's menus (Left/Right go the way the reading goes: right to
//   left, Left is the next row); a press at the end goes round, a held key stops there. Confirm does what a tap on the
//   row does. A choice side by side (Chess's colour, Word Search's level) is one stop of the ring, and Confirm moves
//   the choice on by one, as the older firmware's "Play as" and "Level" rows did.
// - A list in pages (Word Search's themes, Crossword's puzzles and clues): the same, the page following the ring;
//   Left/Right turn the page, the ring on its first row. Its Previous / Next buttons are passed over.
// - "How to play": a direction turns the page (Up and Left back, Down and Right on; Left/Right as the reading goes),
//   Confirm is Next and on the last page Done; the ring is on that button. Back as before.
// - A dialog (game over): its two buttons, the first ringed; a press of any direction moves to the other.
// - The boards: a cursor moved by the direction keys as they point on the screen, stopping at the edges (a held key
//   repeats). Confirm picks up and puts down; Back puts down what is held, then leaves as before. Per game below.

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>

#include "apps/crossword/CrosswordPuzzle.h"
#include "crossfade/ui/CfFocus.h"

namespace apps::games::keys {

namespace ui = cf::ui;
using Kind = ui::FocusKey::Kind;

constexpr bool isDirection(const Kind k) {
  return k == Kind::Up || k == Kind::Down || k == Kind::Left || k == Kind::Right;
}

// The step of a direction key on a page's order (a menu's rows, the help's pages): Up -1, Down +1, Left and Right as
// the reading goes (cf::ui::sideStep: left to right, Right is +1). 0 for the other keys.
constexpr int orderStep(const Kind k, const bool rtl) {
  return k == Kind::Up     ? -1
         : k == Kind::Down ? 1
         : k == Kind::Left ? ui::sideStep(false, rtl)
         : k == Kind::Right ? ui::sideStep(true, rtl)
                            : 0;
}

// The rows and columns a direction key moves a board's cursor, as the key points on the screen.
struct BoardStep {
  int dr;
  int dc;
};
constexpr BoardStep boardStep(const Kind k) {
  return k == Kind::Up     ? BoardStep{-1, 0}
         : k == Kind::Down ? BoardStep{1, 0}
         : k == Kind::Left ? BoardStep{0, -1}
         : k == Kind::Right ? BoardStep{0, 1}
                            : BoardStep{0, 0};
}

// A board cursor (Checkers, Word Search: the older firmware's handlePlaying()) one square that way, stopping at the
// edges. True when it moved.
inline bool moveOnBoard(int& r, int& c, const int rows, const int cols, const Kind k) {
  const BoardStep s = boardStep(k);
  const int nr = r + s.dr;
  const int nc = c + s.dc;
  if ((s.dr == 0 && s.dc == 0) || nr < 0 || nr >= rows || nc < 0 || nc >= cols) return false;
  r = nr;
  c = nc;
  return true;
}

// --- "How to play" ---------------------------------------------------------------------------------------------

// The page a direction key turns to (the older firmware's HelpPager: Up/Left back, Down/Right on, no going round).
constexpr int helpPage(const int page, const int pages, const Kind k, const bool rtl) {
  const int next = page + orderStep(k, rtl);
  return next < 0 ? 0 : next >= pages ? (pages > 0 ? pages - 1 : 0) : next;
}

// --- Chess -------------------------------------------------------------------------------------------------------

// The cursor on the board's rows and columns (row 0 is Black's back rank): seen from Black the board is drawn turned
// round, so the keys go the other way in the board's terms (the older firmware's dir). Stops at the edges.
inline bool chessMove(int& r, int& c, const bool playerWhite, const Kind k) {
  const BoardStep s = boardStep(k);
  const int dir = playerWhite ? 1 : -1;
  const int nr = r + s.dr * dir;
  const int nc = c + s.dc * dir;
  if ((s.dr == 0 && s.dc == 0) || nr < 0 || nr > 7 || nc < 0 || nc > 7) return false;
  r = nr;
  c = nc;
  return true;
}
// The cursor's square is on the row drawn at the bottom (Down from there goes to Undo when it is shown).
constexpr bool chessOnBottomRow(const int r, const bool playerWhite) { return playerWhite ? r == 7 : r == 0; }
// Where the cursor starts a game: your king's square (the older firmware's startPlaying()).
constexpr int chessStartRow(const bool playerWhite) { return playerWhite ? 6 : 1; }
constexpr int kChessStartCol = 4;

// --- Solitaire ---------------------------------------------------------------------------------------------------

// The cursor's slots, as the touch version's taps name them: the top row, then the seven tableau piles.
constexpr int kSlotStock = 0;
constexpr int kSlotWaste = 1;
constexpr int kSlotFoundation = 2;  // the four foundations are one slot (a card goes to its suit's)
constexpr int kSlotPile0 = 3;
constexpr int kSlotCount = kSlotPile0 + 7;

// A direction key on the table (the older firmware's handlePlaying()): Left/Right step through the slots in their
// order (stock, waste, foundations, then the piles from the left), stopping at the ends; Up from a pile goes to the
// slot above it (the first pile to the stock, the second to the waste, the others to the foundations), remembering
// the pile; Down from the top row goes to the pile under it (from the foundations, the pile Up came from, at least
// the fourth). lastPile: the pile Up last left (0..6).
inline int solitaireStep(const int slot, int& lastPile, const Kind k) {
  int next = slot;
  switch (k) {
    case Kind::Left:
      if (slot > 0) next = slot - 1;
      break;
    case Kind::Right:
      if (slot < kSlotCount - 1) next = slot + 1;
      break;
    case Kind::Up:
      if (slot >= kSlotPile0) {
        lastPile = slot - kSlotPile0;
        next = lastPile == 0 ? kSlotStock : lastPile == 1 ? kSlotWaste : kSlotFoundation;
      }
      break;
    case Kind::Down:
      if (slot == kSlotStock) {
        next = kSlotPile0;
      } else if (slot == kSlotWaste) {
        next = kSlotPile0 + 1;
      } else if (slot == kSlotFoundation) {
        next = kSlotPile0 + (lastPile > 3 ? lastPile : 3);
      }
      break;
    default:
      break;
  }
  if (next >= kSlotPile0) lastPile = next - kSlotPile0;
  return next;
}

// --- Crossword ---------------------------------------------------------------------------------------------------

namespace xw = apps::crossword;

enum class GridMove : uint8_t {
  Turned,  // the cursor stayed and now marks the word the other way
  Moved,   // to the next white square that way
  Edge,    // nothing that way (Down at the foot of the grid goes to the buttons under it)
};

// A direction key on the grid (the older firmware's handlePlaying()): pressed across the word's direction on a square
// that has a word that way, it first turns the direction; else the cursor goes to the next white square that way,
// past blocks (CrosswordPuzzle.h step()), and the direction follows a word through it (fixDir()).
inline GridMove crosswordMove(const xw::Puzzle& p, int& r, int& c, xw::Dir& dir, const Kind k) {
  const BoardStep s = boardStep(k);
  if (s.dr == 0 && s.dc == 0) return GridMove::Edge;
  const bool vertical = s.dr != 0;
  if (vertical && dir == xw::Dir::Across && p.wordIndex(xw::Dir::Down, r, c) >= 0) {
    dir = xw::Dir::Down;
    return GridMove::Turned;
  }
  if (!vertical && dir == xw::Dir::Down && p.wordIndex(xw::Dir::Across, r, c) >= 0) {
    dir = xw::Dir::Across;
    return GridMove::Turned;
  }
  const int r0 = r;
  const int c0 = c;
  xw::step(p, r, c, s.dr, s.dc);
  if (p.wordIndex(dir, r, c) < 0) dir = dir == xw::Dir::Across ? xw::Dir::Down : xw::Dir::Across;
  return r == r0 && c == c0 ? GridMove::Edge : GridMove::Moved;
}

// The three buttons under the grid (Type, Clues, Tools), as the ring steps along them with Left/Right as they point;
// stops at the ends.
constexpr int buttonStep(const int at, const int count, const Kind k) {
  const int next = at + (k == Kind::Left ? -1 : k == Kind::Right ? 1 : 0);
  return next < 0 || next >= count ? at : next;
}

// --- The ring on a game's page drawn by hand (menus, lists in pages, dialogs) -------------------------------------

// The keys' focus on one of the page's targets (its HitTable, as drawn), kept between redraws by its id
// (cf::ui::HitFocus). The page tells it at each draw which page it is and which targets join or are passed over.
class GameFocus {
 public:
  // At the start of draw(): which page this is (a number of the game's own). Another page than the last one drawn
  // puts the ring on the target `first` (an id), or on the page's first target when first < 0. Forgets the joins.
  void begin(const int page, const int first = -1) {
    joinFirst_ = joinCount_ = 0;
    passFirst_ = passLast_ = -1;
    if (page == page_) return;
    page_ = page;
    if (first >= 0) {
      focus_.focusOn(first, 0);
    } else {
      focus_.reset();
    }
  }
  // The targets with ids first .. first + count - 1 are one control (a choice side by side): one stop of the ring, at
  // the first of them, and the ring goes round them all.
  void join(const int first, const int count) {
    joinFirst_ = first;
    joinCount_ = count;
  }
  // Targets with ids first .. last the ring passes over (a list's Previous / Next: Left/Right turn its pages).
  void passOver(const int first, const int last) {
    passFirst_ = first;
    passLast_ = last;
  }
  // The next draw puts the ring on this target (the page turned, a row chosen).
  void focusOn(const int id) { focus_.focusOn(id, 0); }
  // The next draw puts the ring on the top (last false) or the bottom target.
  void toEnd(const bool last) { focus_.toEnd(last); }
  // Another page next: begin() starts it afresh even with the same number.
  void forget() { page_ = -1; }

  // What a key does on the page.
  struct Act {
    enum class Kind : uint8_t { None, Moved, Tap, Back };
    Kind kind = Kind::None;
    int id = -1;  // Tap: the target's id
  };
  // A key on the page as drawn (`hits`). Up/Down, and Left/Right as the reading goes (rtl), move the ring one target
  // in the page's order (top to bottom, then from the left: the games are not mirrored); a press at the end goes
  // round, a held key stops. A page of a list in pages (page and pages given, pages > 1): the ring goes on to the
  // page after or before at the end of this one, and round from the last page to the first; Left/Right turn the page
  // instead (no going round), the ring on its top target. Confirm: Tap on the ringed target. Back: Back.
  Act key(const ui::FocusKey& key, const ui::HitTable& hits, const bool rtl, int* page = nullptr,
          const int pages = 1) {
    Act out;
    const bool paged = page && pages > 1;
    switch (key.kind) {
      case Kind::Confirm: {
        const int at = focus_.find(hits, skip, this);
        if (at < 0) return out;
        out.kind = Act::Kind::Tap;
        out.id = hits.at(at).id;
        return out;
      }
      case Kind::Back:
        out.kind = Act::Kind::Back;
        return out;
      case Kind::None:
        return out;
      default:
        break;
    }
    const bool side = key.kind == Kind::Left || key.kind == Kind::Right;
    const int delta = orderStep(key.kind, rtl);
    if (paged && side) {
      const int next = *page + delta;
      if (next < 0 || next >= pages) return out;
      *page = next;
      focus_.toEnd(false);
      out.kind = Act::Kind::Moved;
      return out;
    }
    const int from = focus_.find(hits, skip, this);
    int to = ui::walkStep(hits, from, delta, false, false, nullptr, nullptr, skip, this);
    if (to < 0 && paged) {
      // The end of this page: the page after or before; past the last (or the first) a press goes round.
      int next = *page + delta;
      if (next < 0 || next >= pages) {
        if (key.repeat) return out;
        next = delta > 0 ? 0 : pages - 1;
      }
      *page = next;
      focus_.toEnd(delta < 0);
      out.kind = Act::Kind::Moved;
      return out;
    }
    if (to < 0 && !key.repeat) to = ui::walkStep(hits, from, delta, true, false, nullptr, nullptr, skip, this);
    if (to < 0 || to == from) return out;
    focus_.focusOn(hits.at(to).id, hits.at(to).value);
    out.kind = Act::Kind::Moved;
    return out;
  }

  // At the end of draw(): the box the ring goes round (the target the focus is on, settled on the page as drawn: a
  // joined control's whole width). False when the page has none.
  bool ringBox(const ui::HitTable& hits, ui::Hit& box) {
    const int at = focus_.settle(hits, skip, this);
    if (at < 0) return false;
    box = hits.at(at);
    if (!joined(box.id)) return true;
    int x0 = box.x, y0 = box.y, x1 = box.x + box.w, y1 = box.y + box.h;
    for (int i = 0; i < hits.size(); ++i) {
      const ui::Hit& h = hits.at(i);
      if (!joined(h.id)) continue;
      x0 = h.x < x0 ? h.x : x0;
      y0 = h.y < y0 ? h.y : y0;
      x1 = h.x + h.w > x1 ? h.x + h.w : x1;
      y1 = h.y + h.h > y1 ? h.y + h.h : y1;
    }
    box.x = static_cast<int16_t>(x0);
    box.y = static_cast<int16_t>(y0);
    box.w = static_cast<int16_t>(x1 - x0);
    box.h = static_cast<int16_t>(y1 - y0);
    return true;
  }
  // The id of the target the ring is on, -1 when it is not drawn now.
  int focusedId(const ui::HitTable& hits) const {
    const int at = focus_.find(hits, skip, this);
    return at < 0 ? -1 : hits.at(at).id;
  }

 private:
  bool joined(const int id) const { return joinCount_ > 0 && id >= joinFirst_ && id < joinFirst_ + joinCount_; }
  static bool skip(const ui::Hit& h, const void* ctx) {
    const GameFocus* f = static_cast<const GameFocus*>(ctx);
    if (f->passFirst_ >= 0 && h.id >= f->passFirst_ && h.id <= f->passLast_) return true;
    return f->joined(h.id) && h.id != f->joinFirst_;
  }

  ui::HitFocus focus_;
  int page_ = -1;
  int joinFirst_ = 0;
  int joinCount_ = 0;
  int passFirst_ = -1;
  int passLast_ = -1;
};

// A control of n choices side by side, Confirm on it: the next choice, round to the first (the older firmware's rows
// "Play as" and "Level").
constexpr int nextChoice(const int chosen, const int n) { return n > 0 ? (chosen + 1) % n : 0; }

// "How to play" on a reader without a touchscreen: the touch reader's text (paragraphs a blank line apart, numbered
// from 0) with the paragraphs that speak of taps in the keys' words (each language's own strings, e.g.
// STR_GAME_CHECKERS_HOWTO_PLAY_KEYS), and the "(top left)" of the Back paragraph taken off, with the space before it:
// there the Back key is meant, not the link. The rest is the touch text, as it is. (Two whole texts a game would not
// fit the string tables of the Cyrillic languages: their offsets end at 64 KB.) A paragraph number past the end, or a
// Back paragraph without a "(...)", leaves that part as it is.
inline std::string keysHowTo(const char* touch, const std::initializer_list<std::pair<int, const char*>> keys,
                             const int backParagraph) {
  std::string out;
  if (!touch) return out;
  const std::string all = touch;
  int index = 0;
  size_t start = 0;
  while (true) {
    const size_t end = all.find("\n\n", start);
    std::string para = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
    for (const auto& k : keys) {
      if (k.first == index && k.second) para = k.second;
    }
    if (index == backParagraph) {
      const size_t open = para.find('(');
      const size_t close = open == std::string::npos ? std::string::npos : para.find(')', open);
      if (close != std::string::npos) {
        size_t from = open;
        while (from > 0 && para[from - 1] == ' ') --from;
        para.erase(from, close + 1 - from);
      }
    }
    if (index > 0) out += "\n\n";
    out += para;
    if (end == std::string::npos) break;
    start = end + 2;
    ++index;
  }
  return out;
}

}  // namespace apps::games::keys
