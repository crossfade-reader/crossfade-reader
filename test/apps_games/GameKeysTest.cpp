// The games worked with the keys alone (8a, src/apps/GameKeys.h): the older button firmware's cursors and the ring on
// the games' menus, lists in pages and dialogs.

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "StringFile.h"
#include "apps/GameKeys.h"

namespace gk = apps::games::keys;
namespace ui = cf::ui;
using K = ui::FocusKey::Kind;
using Act = gk::GameFocus::Act;

namespace {

ui::FocusKey press(const K k) {
  ui::FocusKey key;
  key.kind = k;
  return key;
}
ui::FocusKey held(const K k) {
  ui::FocusKey key = press(k);
  key.repeat = true;
  return key;
}

// A game's menu as GameKit draws it: three framed rows down the page (ids 100..102).
void menu(ui::HitTable& hits) {
  hits.clear();
  for (int i = 0; i < 3; ++i) hits.add(28, 240 + i * 88, 424, 56, 100 + i);
}

int ringed(gk::GameFocus& focus, const ui::HitTable& hits) {
  ui::Hit box{};
  return focus.ringBox(hits, box) ? box.id : -1;
}

// One page of a list in pages: up to eight rows (ids 600 + row of the whole list), then Previous and Next side by
// side at the foot.
void listPage(ui::HitTable& hits, const int page, const int rows) {
  hits.clear();
  for (int k = 0; k < 8; ++k) {
    const int i = page * 8 + k;
    if (i >= rows) break;
    hits.add(28, 150 + k * 68, 424, 56, 600 + i);
  }
  hits.add(28, 728, 206, 52, 650);
  hits.add(246, 728, 206, 52, 651);
}

}  // namespace

TEST(GameKeys, UpDownAndLeftRightStepAMenuLeftRightAsTheReadingGoes) {
  EXPECT_EQ(gk::orderStep(K::Up, false), -1);
  EXPECT_EQ(gk::orderStep(K::Down, false), 1);
  EXPECT_EQ(gk::orderStep(K::Left, false), -1);
  EXPECT_EQ(gk::orderStep(K::Right, false), 1);
  // Right to left: Left is the next row, Right the one before; Up and Down as they are.
  EXPECT_EQ(gk::orderStep(K::Left, true), 1);
  EXPECT_EQ(gk::orderStep(K::Right, true), -1);
  EXPECT_EQ(gk::orderStep(K::Down, true), 1);
  EXPECT_EQ(gk::orderStep(K::Confirm, false), 0);
}

TEST(GameKeys, ABoardCursorMovesAsTheKeyPointsAndStopsAtTheEdges) {
  int r = 5;
  int c = 0;
  EXPECT_FALSE(gk::moveOnBoard(r, c, 8, 8, K::Left));  // the edge: no going round
  EXPECT_TRUE(gk::moveOnBoard(r, c, 8, 8, K::Up));
  EXPECT_TRUE(gk::moveOnBoard(r, c, 8, 8, K::Right));
  EXPECT_EQ(r, 4);
  EXPECT_EQ(c, 1);
  r = 7;
  c = 7;
  EXPECT_FALSE(gk::moveOnBoard(r, c, 8, 8, K::Down));
  EXPECT_FALSE(gk::moveOnBoard(r, c, 8, 8, K::Right));
  EXPECT_FALSE(gk::moveOnBoard(r, c, 8, 8, K::Confirm));
  EXPECT_EQ(r, 7);
  EXPECT_EQ(c, 7);
  // Word Search's grid: its own size.
  r = 0;
  c = 11;
  EXPECT_FALSE(gk::moveOnBoard(r, c, 12, 12, K::Right));
  EXPECT_TRUE(gk::moveOnBoard(r, c, 12, 12, K::Down));
}

TEST(GameKeys, HowToPlayTurnsPagesWithoutGoingRound) {
  EXPECT_EQ(gk::helpPage(0, 3, K::Down, false), 1);
  EXPECT_EQ(gk::helpPage(0, 3, K::Right, false), 1);
  EXPECT_EQ(gk::helpPage(2, 3, K::Down, false), 2);
  EXPECT_EQ(gk::helpPage(0, 3, K::Up, false), 0);
  EXPECT_EQ(gk::helpPage(1, 3, K::Left, false), 0);
  // Right to left: Left turns on, Right back.
  EXPECT_EQ(gk::helpPage(1, 3, K::Left, true), 2);
  EXPECT_EQ(gk::helpPage(1, 3, K::Right, true), 0);
  EXPECT_EQ(gk::helpPage(0, 1, K::Down, false), 0);
}

TEST(GameKeys, ChessSeenFromBlackTheKeysGoTheOtherWayOnTheBoard) {
  // White: row 0 is drawn at the top.
  int r = gk::chessStartRow(true);
  int c = gk::kChessStartCol;
  EXPECT_EQ(r, 6);
  EXPECT_TRUE(gk::chessMove(r, c, true, K::Up));
  EXPECT_EQ(r, 5);
  EXPECT_TRUE(gk::chessMove(r, c, true, K::Left));
  EXPECT_EQ(c, 3);
  // Black: the board is drawn turned round, so Up on the screen is a row further down the board.
  r = gk::chessStartRow(false);
  c = gk::kChessStartCol;
  EXPECT_EQ(r, 1);
  EXPECT_TRUE(gk::chessMove(r, c, false, K::Up));
  EXPECT_EQ(r, 2);
  EXPECT_TRUE(gk::chessMove(r, c, false, K::Left));
  EXPECT_EQ(c, 5);
  // The edges as drawn: the bottom row is 7 for White, 0 for Black, and the cursor stops there.
  r = 0;
  EXPECT_TRUE(gk::chessOnBottomRow(r, false));
  EXPECT_FALSE(gk::chessMove(r, c, false, K::Down));
  r = 7;
  EXPECT_TRUE(gk::chessOnBottomRow(r, true));
  EXPECT_FALSE(gk::chessMove(r, c, true, K::Down));
  EXPECT_FALSE(gk::chessOnBottomRow(6, true));
}

TEST(GameKeys, SolitaireLeftRightStepTheSlotsUpDownGoBetweenTheRows) {
  int last = 0;
  // Left/Right: stock, waste, foundations, then the piles; no going round.
  EXPECT_EQ(gk::solitaireStep(gk::kSlotStock, last, K::Left), gk::kSlotStock);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotStock, last, K::Right), gk::kSlotWaste);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotFoundation, last, K::Right), gk::kSlotPile0);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0, last, K::Left), gk::kSlotFoundation);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0 + 6, last, K::Right), gk::kSlotPile0 + 6);
  // Up from a pile: the slot above it; the first pile to the stock, the second to the waste, the rest to the
  // foundations.
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0, last, K::Up), gk::kSlotStock);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0 + 1, last, K::Up), gk::kSlotWaste);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0 + 5, last, K::Up), gk::kSlotFoundation);
  EXPECT_EQ(last, 5);
  // Down from the foundations: back to the pile Up came from.
  EXPECT_EQ(gk::solitaireStep(gk::kSlotFoundation, last, K::Down), gk::kSlotPile0 + 5);
  // From the foundations reached along the top row (no pile left past the third): the fourth pile.
  last = 0;
  EXPECT_EQ(gk::solitaireStep(gk::kSlotFoundation, last, K::Down), gk::kSlotPile0 + 3);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotStock, last, K::Down), gk::kSlotPile0);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotWaste, last, K::Down), gk::kSlotPile0 + 1);
  // Up on the top row and Down on the piles stay.
  EXPECT_EQ(gk::solitaireStep(gk::kSlotWaste, last, K::Up), gk::kSlotWaste);
  EXPECT_EQ(gk::solitaireStep(gk::kSlotPile0 + 2, last, K::Down), gk::kSlotPile0 + 2);
}

TEST(GameKeys, CrosswordTurnsTheWordFirstThenMovesPastBlocks) {
  namespace xw = apps::crossword;
  // 1 2 3 # 4
  // 5 . . 6 .
  // 7 . . . .
  // 8 . . . .
  // # 9 . . .
  const std::string text =
      "P|Small|5x5\nG|CAT#S\nG|ARIAH\nG|REACE\nG|TALES\nG|#MEND\n"
      "A|1|a\nA|5|b\nA|7|c\nA|8|d\nA|9|e\nD|1|f\nD|2|g\nD|3|h\nD|4|i\nD|6|j\n";
  StringFile file(text);
  auto p = std::make_unique<xw::Puzzle>();
  ASSERT_EQ(static_cast<int>(xw::parsePuzzle(file, *p, 0)), static_cast<int>(xw::ParseResult::Ok));
  int r = 0;
  int c = 0;
  xw::Dir dir = xw::Dir::Across;
  // Down on 1 Across: first the word turns to 1 Down, the cursor staying.
  EXPECT_EQ(static_cast<int>(gk::crosswordMove(*p, r, c, dir, K::Down)), static_cast<int>(gk::GridMove::Turned));
  EXPECT_EQ(static_cast<int>(dir), static_cast<int>(xw::Dir::Down));
  EXPECT_EQ(r, 0);
  // Then it moves down the word.
  EXPECT_EQ(static_cast<int>(gk::crosswordMove(*p, r, c, dir, K::Down)), static_cast<int>(gk::GridMove::Moved));
  EXPECT_EQ(r, 1);
  // Right on a Down word where an Across word crosses: the word turns first.
  EXPECT_EQ(static_cast<int>(gk::crosswordMove(*p, r, c, dir, K::Right)), static_cast<int>(gk::GridMove::Turned));
  EXPECT_EQ(static_cast<int>(dir), static_cast<int>(xw::Dir::Across));
  EXPECT_EQ(c, 0);
  // The foot of 1 Down (a block under it, then the edge): Down has nowhere to go.
  r = 3;
  c = 0;
  dir = xw::Dir::Down;
  EXPECT_EQ(static_cast<int>(gk::crosswordMove(*p, r, c, dir, K::Down)), static_cast<int>(gk::GridMove::Edge));
  EXPECT_EQ(r, 3);
  // Across past the block in the top row; the square there has no Across word, so the word turns Down with it.
  r = 0;
  c = 2;
  dir = xw::Dir::Across;
  EXPECT_EQ(static_cast<int>(gk::crosswordMove(*p, r, c, dir, K::Right)), static_cast<int>(gk::GridMove::Moved));
  EXPECT_EQ(c, 4);
  EXPECT_EQ(static_cast<int>(dir), static_cast<int>(xw::Dir::Down));
  // The buttons under the grid: Left/Right along them, stopping at the ends.
  EXPECT_EQ(gk::buttonStep(0, 3, K::Left), 0);
  EXPECT_EQ(gk::buttonStep(0, 3, K::Right), 1);
  EXPECT_EQ(gk::buttonStep(2, 3, K::Right), 2);
  EXPECT_EQ(gk::buttonStep(1, 3, K::Up), 1);
}

TEST(GameFocus, AMenuStartsOnItsFirstRowAPressGoesRoundAHeldKeyStops) {
  ui::HitTable hits;
  menu(hits);
  gk::GameFocus focus;
  focus.begin(0);
  EXPECT_EQ(ringed(focus, hits), 100);
  EXPECT_EQ(static_cast<int>(focus.key(press(K::Down), hits, false).kind), static_cast<int>(Act::Kind::Moved));
  EXPECT_EQ(ringed(focus, hits), 101);
  focus.key(press(K::Down), hits, false);
  EXPECT_EQ(ringed(focus, hits), 102);
  // At the last row a held key stays; a press goes round to the first.
  EXPECT_EQ(static_cast<int>(focus.key(held(K::Down), hits, false).kind), static_cast<int>(Act::Kind::None));
  EXPECT_EQ(ringed(focus, hits), 102);
  focus.key(press(K::Down), hits, false);
  EXPECT_EQ(ringed(focus, hits), 100);
  focus.key(press(K::Up), hits, false);
  EXPECT_EQ(ringed(focus, hits), 102);
  // Confirm is a tap on the ringed row; Back is the page's.
  const Act tap = focus.key(press(K::Confirm), hits, false);
  EXPECT_EQ(static_cast<int>(tap.kind), static_cast<int>(Act::Kind::Tap));
  EXPECT_EQ(tap.id, 102);
  EXPECT_EQ(static_cast<int>(focus.key(press(K::Back), hits, false).kind), static_cast<int>(Act::Kind::Back));
}

TEST(GameFocus, LeftRightMoveAMenuRowTheWayTheReadingGoes) {
  ui::HitTable hits;
  menu(hits);
  gk::GameFocus focus;
  focus.begin(0);
  ringed(focus, hits);
  focus.key(press(K::Right), hits, false);
  EXPECT_EQ(ringed(focus, hits), 101);
  focus.key(press(K::Left), hits, false);
  EXPECT_EQ(ringed(focus, hits), 100);
  // Right to left: Left is the next row.
  focus.key(press(K::Left), hits, true);
  EXPECT_EQ(ringed(focus, hits), 101);
  focus.key(press(K::Right), hits, true);
  EXPECT_EQ(ringed(focus, hits), 100);
}

TEST(GameFocus, AnotherPageStartsOnTheRowAskedForTheSamePageKeepsTheRing) {
  ui::HitTable hits;
  menu(hits);
  gk::GameFocus focus;
  focus.begin(0, 102);
  EXPECT_EQ(ringed(focus, hits), 102);
  focus.key(press(K::Up), hits, false);
  // Drawn again (the same page): the ring stays where the keys put it.
  focus.begin(0, 102);
  EXPECT_EQ(ringed(focus, hits), 101);
  // Another page, then back: its first row (none asked for).
  focus.begin(1);
  focus.begin(0);
  EXPECT_EQ(ringed(focus, hits), 100);
  // A row asked for that is not drawn: the first.
  focus.begin(1, 999);
  EXPECT_EQ(ringed(focus, hits), 100);
}

TEST(GameFocus, AChoiceSideBySideIsOneStopAndTheRingGoesRoundIt) {
  // Chess's New game page: the colour (two segments), three difficulty rows, Start.
  ui::HitTable hits;
  hits.add(28, 175, 212, 56, 310);
  hits.add(240, 175, 212, 56, 311);
  for (int i = 1; i <= 3; ++i) hits.add(28, 285 + (i - 1) * 88, 424, 76, 320 + i);
  hits.add(28, 555, 424, 56, 330);
  gk::GameFocus focus;
  focus.begin(1);
  focus.join(310, 2);
  ui::Hit box{};
  ASSERT_TRUE(focus.ringBox(hits, box));
  EXPECT_EQ(box.id, 310);
  EXPECT_EQ(box.x, 28);
  EXPECT_EQ(box.w, 424);  // both segments
  const int order[] = {321, 322, 323, 330, 310};
  for (const int id : order) {
    focus.key(press(K::Right), hits, false);
    EXPECT_EQ(ringed(focus, hits), id);  // never the second segment
  }
  const Act tap = focus.key(press(K::Confirm), hits, false);
  EXPECT_EQ(tap.id, 310);
  EXPECT_EQ(gk::nextChoice(0, 2), 1);
  EXPECT_EQ(gk::nextChoice(1, 2), 0);
  EXPECT_EQ(gk::nextChoice(2, 3), 0);
}

TEST(GameFocus, ADialogsTwoButtonsAnyDirectionGoesToTheOther) {
  ui::HitTable hits;
  hits.add(54, 380, 200, 52, 9003);
  hits.add(266, 380, 200, 52, 9004);
  for (const bool rtl : {false, true}) {
    gk::GameFocus focus;
    focus.begin(2);
    EXPECT_EQ(ringed(focus, hits), 9003);  // the first button (New game), right to left too
    for (const K k : {K::Down, K::Up, K::Left, K::Right}) {
      const int before = ringed(focus, hits);
      focus.key(press(k), hits, rtl);
      EXPECT_NE(ringed(focus, hits), before);
    }
  }
}

TEST(GameFocus, AListInPagesTheRingGoesOnAcrossThePagesAndRound) {
  // 20 rows, 8 a page: three pages (8, 8, 4).
  constexpr int kRows = 20;
  constexpr int kPages = 3;
  ui::HitTable hits;
  gk::GameFocus focus;
  int page = 0;
  listPage(hits, page, kRows);
  focus.begin(1, 600 + 7);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 607);
  // Down from the last row: the next page, its first row (Previous / Next are passed over).
  EXPECT_EQ(static_cast<int>(focus.key(press(K::Down), hits, false, &page, kPages).kind),
            static_cast<int>(Act::Kind::Moved));
  EXPECT_EQ(page, 1);
  listPage(hits, page, kRows);
  focus.begin(1);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 608);
  // Up from the first row: the page before, its last row.
  focus.key(press(K::Up), hits, false, &page, kPages);
  EXPECT_EQ(page, 0);
  listPage(hits, page, kRows);
  focus.begin(1);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 607);
  // Up from the first row of all: a held key stays, a press goes round to the last row of the last page.
  focus.focusOn(600);
  ringed(focus, hits);
  EXPECT_EQ(static_cast<int>(focus.key(held(K::Up), hits, false, &page, kPages).kind),
            static_cast<int>(Act::Kind::None));
  focus.key(press(K::Up), hits, false, &page, kPages);
  EXPECT_EQ(page, 2);
  listPage(hits, page, kRows);
  focus.begin(1);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 619);
  // And Down from there round to the first.
  focus.key(press(K::Down), hits, false, &page, kPages);
  EXPECT_EQ(page, 0);
  listPage(hits, page, kRows);
  focus.begin(1);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 600);
}

TEST(GameFocus, LeftRightTurnAListsPagesWithoutGoingRound) {
  constexpr int kRows = 20;
  constexpr int kPages = 3;
  ui::HitTable hits;
  gk::GameFocus focus;
  int page = 0;
  listPage(hits, page, kRows);
  focus.begin(1, 603);
  focus.passOver(650, 651);
  ringed(focus, hits);
  EXPECT_EQ(static_cast<int>(focus.key(press(K::Left), hits, false, &page, kPages).kind),
            static_cast<int>(Act::Kind::None));
  EXPECT_EQ(page, 0);
  focus.key(press(K::Right), hits, false, &page, kPages);
  EXPECT_EQ(page, 1);
  listPage(hits, page, kRows);
  focus.begin(1);
  focus.passOver(650, 651);
  EXPECT_EQ(ringed(focus, hits), 608);  // the page's first row
  // Right to left: Left turns on.
  focus.key(press(K::Left), hits, true, &page, kPages);
  EXPECT_EQ(page, 2);
  focus.key(press(K::Left), hits, true, &page, kPages);
  EXPECT_EQ(page, 2);
  focus.key(press(K::Right), hits, true, &page, kPages);
  EXPECT_EQ(page, 1);
}

// "How to play" with the keys (8a): the touch text with the tap paragraphs in the keys' words, and the "(top left)" of
// the Back paragraph taken off; everything else as it is.
TEST(GameKeys, KeysHowToSwapsTheTapParagraphsAndTakesTopLeftOffBack) {
  const char* touch = "Rules.\n\nMore rules.\n\nTo play, tap a piece.\n\nBack (top left) saves the game.";
  EXPECT_EQ(gk::keysHowTo(touch, {{2, "To play, move to a piece and press Select."}}, 3),
            std::string("Rules.\n\nMore rules.\n\nTo play, move to a piece and press Select.\n\nBack saves the game."));
  // Two paragraphs swapped, Back not the last (Word Search's and Crossword's are followed by one more).
  EXPECT_EQ(gk::keysHowTo("A.\n\nTap B.\n\nTap C.\n\nBack (top left) saves.\n\nZ.",
                          {{1, "Select B."}, {2, "Select C."}}, 3),
            std::string("A.\n\nSelect B.\n\nSelect C.\n\nBack saves.\n\nZ."));
  // Right to left: the brackets are the same characters in the text's logical order.
  EXPECT_EQ(gk::keysHowTo("\xD8\xA3.\n\n\xD8\xB1\xD8\xAC\xD9\x88\xD8\xB9 (\xD8\xA3\xD8\xB9\xD9\x84\xD9\x89) "
                          "\xD9\x8A\xD8\xAD\xD9\x81\xD8\xB8.",
                          {}, 1),
            std::string("\xD8\xA3.\n\n\xD8\xB1\xD8\xAC\xD9\x88\xD8\xB9 \xD9\x8A\xD8\xAD\xD9\x81\xD8\xB8."));
  // Nothing to take off, a paragraph past the end, no text: left as it is.
  EXPECT_EQ(gk::keysHowTo("A.\n\nBack saves.", {{5, "never"}}, 1), std::string("A.\n\nBack saves."));
  EXPECT_EQ(gk::keysHowTo(nullptr, {{0, "x"}}, 0), std::string());
}
