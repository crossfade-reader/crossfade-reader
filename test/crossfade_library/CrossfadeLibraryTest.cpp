#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "crossfade/library/LibraryPages.h"

using namespace cf::library;

namespace {
// Every index row the entries after the pins show, in order.
std::vector<int> rowsAfterPins(const Pins& p, const int indexRows) {
  std::vector<int> out;
  for (int e = p.shown; e < entryCount(p, indexRows); ++e) out.push_back(rowFor(p, e));
  return out;
}
}  // namespace

TEST(LibraryPins, NoPinsIsTheIndexAsItIs) {
  const uint16_t asc[2] = {3, 7};
  const Pins p = pinsFor(asc, 2, 10, true, false);
  EXPECT_EQ(p.shown, 0);
  EXPECT_EQ(entryCount(p, 10), 10);
  EXPECT_EQ(rowFor(p, 0), 0);
  EXPECT_EQ(rowFor(p, 9), 9);
}

TEST(LibraryPins, PinnedBooksAreNotShownTwice) {
  // Ten books; the two opened last are rows 3 and 7 of the oldest-first order: 6 and 2 newest first.
  const uint16_t asc[2] = {3, 7};
  const Pins p = pinsFor(asc, 2, 10, true, true);
  EXPECT_EQ(p.shown, 2);
  ASSERT_EQ(p.skipCount, 2);
  EXPECT_EQ(p.skip[0], 2);
  EXPECT_EQ(p.skip[1], 6);
  EXPECT_EQ(entryCount(p, 10), 10);
  EXPECT_EQ(rowsAfterPins(p, 10), (std::vector<int>{0, 1, 3, 4, 5, 7, 8, 9}));
}

TEST(LibraryPins, ABookOutsideTheIndexStillShowsOnTop) {
  // Opened from Browse Files outside /books: pinned, with no index row to skip.
  const uint16_t asc[3] = {kNoRow, 0, 42};
  const Pins p = pinsFor(asc, 3, 5, false, true);
  EXPECT_EQ(p.shown, 3);
  EXPECT_EQ(p.skipCount, 1);
  EXPECT_EQ(entryCount(p, 5), 7);
  EXPECT_EQ(rowsAfterPins(p, 5), (std::vector<int>{1, 2, 3, 4}));
}

TEST(LibraryPins, AnEmptyIndexKeepsThePins) {
  const uint16_t asc[2] = {kNoRow, kNoRow};
  const Pins p = pinsFor(asc, 2, 0, true, true);
  EXPECT_EQ(entryCount(p, 0), 2);
}

TEST(LibraryPins, SkippedRowsAreSortedWhateverTheStoreOrder) {
  const uint16_t asc[4] = {9, 0, 5, 1};
  const Pins p = pinsFor(asc, 4, 10, false, true);
  ASSERT_EQ(p.skipCount, 4);
  for (int i = 1; i < p.skipCount; ++i) EXPECT_LT(p.skip[i - 1], p.skip[i]);
  EXPECT_EQ(rowsAfterPins(p, 10), (std::vector<int>{2, 3, 4, 6, 7, 8}));
}

TEST(LibraryPages, SixRowsOnThePiccoAtMediumAndFiveAtLarge) {
  // The band under the sort control (196) to above the count (736); rows at the faces' minimum heights.
  EXPECT_EQ(listLayout(196, 736, 86).rows, 6);
  EXPECT_EQ(listLayout(196, 736, 86).rowH, 90);
  EXPECT_EQ(listLayout(196, 736, 80).rows, 6);
  EXPECT_EQ(listLayout(196, 736, 97).rows, 5);
  EXPECT_EQ(listLayout(196, 736, 97).rowH, 108);
  // Rows are whole and even: never more than the band.
  for (int minH = 40; minH < 200; ++minH) {
    const ListLayout l = listLayout(196, 736, minH);
    EXPECT_LE(l.rows * l.rowH, 540);
    EXPECT_GE(l.rowH, minH);
  }
  EXPECT_EQ(listLayout(196, 200, 86).rows, 1);  // a band too small still draws one row
}

TEST(LibraryPages, ThreeCoversAcrossTwoRowsOnThePicco) {
  const GridLayout g = gridLayout(424, 196, 736, 64);
  EXPECT_EQ(g.cols, 3);
  EXPECT_EQ(g.cellW, 124);
  EXPECT_EQ(g.coverH, 176);
  EXPECT_EQ(g.rows, 2);
  EXPECT_LE(g.cols * g.cellW + (g.cols - 1) * g.gap, 424);
  // A taller screen gets a third row; the width keeps three across.
  EXPECT_EQ(gridLayout(484, 196, 896, 64).rows, 2);
  EXPECT_GE(gridLayout(424, 196, 1100, 64).rows, 3);
  // Two lines of title at the larger text sizes (6m): the rows close up rather than lose the second row.
  const GridLayout tall = gridLayout(424, 204, 736, 8 + 2 * 30 + 10);
  EXPECT_EQ(tall.rows, 2);
  EXPECT_LE(2 * tall.pitch, 736 - 204);
}

TEST(LibraryPages, PagesStartOnWholePages) {
  EXPECT_EQ(pageStart(0, 6), 0);
  EXPECT_EQ(pageStart(5, 6), 0);
  EXPECT_EQ(pageStart(6, 6), 6);
  EXPECT_EQ(pageStart(392, 6), 390);
  // Switching to five rows keeps the page that holds the first entry.
  EXPECT_EQ(pageStart(12, 5), 10);
  EXPECT_EQ(clampPage(396, 393, 6), 390);
  EXPECT_EQ(clampPage(0, 0, 6), 0);
  EXPECT_EQ(nextPage(0, 393, 6), 6);
  EXPECT_EQ(nextPage(390, 393, 6), 390);
  EXPECT_EQ(previousPage(6, 6), 0);
  EXPECT_EQ(previousPage(0, 6), 0);
}

TEST(LibraryPages, CountLabel) {
  char s[32];
  countLabel(s, sizeof(s), 0, 6, 393);
  EXPECT_STREQ(s, "1\xE2\x80\x93" "6 / 393");
  countLabel(s, sizeof(s), 390, 6, 393);
  EXPECT_STREQ(s, "391\xE2\x80\x93" "393 / 393");
  countLabel(s, sizeof(s), 0, 6, 3);
  EXPECT_STREQ(s, "1\xE2\x80\x93" "3 / 3");
  countLabel(s, sizeof(s), 0, 6, 0);
  EXPECT_STREQ(s, "");
}

// Where the Library was left: kept as sealed, and anything RTC memory holds after a power-on is not used.
TEST(LibraryPlace, ASealedPlaceComesBackAsItWas) {
  Place p{};
  sealPlace(p, 1, 0b011, 54);
  ASSERT_TRUE(placeValid(p, 3));
  EXPECT_EQ(p.tab, 1);
  EXPECT_EQ(p.descendingTabs, 0b011);
  EXPECT_EQ(p.first, 54);
}

TEST(LibraryPlace, NothingKeptOrChangedIsNotUsed) {
  Place zero{};
  EXPECT_FALSE(placeValid(zero, 3));  // the simulator's plain memory, or a cleared slot
  Place p{};
  sealPlace(p, 2, 0b001, 12);
  Place changed = p;
  changed.first = 18;  // one field changed after sealing
  EXPECT_FALSE(placeValid(changed, 3));
  Place badTab{};
  sealPlace(badTab, 3, 0, 0);  // no fourth tab
  EXPECT_FALSE(placeValid(badTab, 3));
  Place badBits{};
  sealPlace(badBits, 0, 0b1000, 0);
  EXPECT_FALSE(placeValid(badBits, 3));
}

TEST(LibraryPlace, TheFirstEntryStaysInItsField) {
  Place p{};
  sealPlace(p, 0, 1, -5);
  EXPECT_EQ(p.first, 0);
  sealPlace(p, 0, 1, 70000);
  EXPECT_EQ(p.first, 0xFFFF);
  EXPECT_TRUE(placeValid(p, 3));
  // Past the end of the list as it is now: the last page (CfLibraryActivity::loadPage clamps it).
  EXPECT_EQ(clampPage(p.first, 393, 6), 390);
}

// The keys (8a): one book a press, in the list and the covers alike; before the first book are the tabs.
TEST(LibraryKeys, OneBookAPressAndTheTabsBeforeTheFirst) {
  EXPECT_EQ(entryStep(0, 5, -1, 1), 1);
  EXPECT_EQ(entryStep(3, 5, -1, 1), 4);
  EXPECT_EQ(entryStep(4, 5, -1, 1), kStepEnd);
  EXPECT_EQ(entryStep(4, 5, -1, -1), 3);
  EXPECT_EQ(entryStep(0, 5, -1, -1), kStepAbove);
  // The search's Find row after the matches is one more entry.
  EXPECT_EQ(entryStep(4, 5, 5, 1), 5);
  EXPECT_EQ(entryStep(5, 5, 5, 1), kStepEnd);
  EXPECT_EQ(entryStep(5, 5, 5, -1), 4);
  // Nothing to step through, or a step from nothing shown.
  EXPECT_EQ(entryStep(0, 0, -1, 1), kStepEnd);
  EXPECT_EQ(entryStep(7, 5, -1, 1), kStepEnd);
}

// In the covers (three across) the Find row starts a row of its own: the gap after the last book is stepped over.
TEST(LibraryKeys, TheGapBeforeTheCoversFindRowIsSteppedOver) {
  // Seven books: [0 1 2] [3 4 5] [6 . .], the Find row at 9.
  EXPECT_EQ(entryStep(6, 7, 9, 1), 9);
  EXPECT_EQ(entryStep(9, 7, 9, -1), 6);
  EXPECT_EQ(entryStep(9, 7, 9, 1), kStepEnd);
  EXPECT_EQ(entryStep(8, 7, 9, 1), kStepEnd);  // the gap itself is never an entry
}

TEST(LibraryKeys, TheRingsEntryIsKeptSealed) {
  EXPECT_EQ(focusOf(sealFocus(0)), 0);
  EXPECT_EQ(focusOf(sealFocus(37)), 37);
  EXPECT_EQ(focusOf(sealFocus(70000)), 0xFFFF);
  EXPECT_EQ(focusOf(0), -1);           // nothing kept (the simulator's plain memory)
  EXPECT_EQ(focusOf(sealFocus(5) ^ 4), -1);  // changed after sealing
}
