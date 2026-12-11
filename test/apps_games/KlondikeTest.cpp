#include <gtest/gtest.h>

#include "apps/solitaire/Klondike.h"

using apps::solitaire::kFromWaste;
using apps::solitaire::Klondike;

namespace {

Klondike dealt() {
  int8_t deck[52];
  for (int i = 0; i < 52; i++) deck[i] = static_cast<int8_t>(i);
  Klondike k;
  k.deal(deck);
  return k;
}

int card(const int suit, const int rank) { return suit * 13 + rank; }

}  // namespace

TEST(Klondike, DealIsValidWithOneFaceUpCardPerPile) {
  const Klondike k = dealt();
  EXPECT_TRUE(k.validate());
  EXPECT_EQ(k.stockCount, 24);
  for (int p = 0; p < 7; p++) {
    EXPECT_EQ(k.size[p], p + 1);
    EXPECT_EQ(k.faceDown[p], p);
  }
}

TEST(Klondike, StockTurnsOverInDrawOrder) {
  Klondike k = dealt();
  const int first = k.stock[k.stockCount - 1];
  for (int i = 0; i < 24; i++) ASSERT_TRUE(k.drawFromStock());
  EXPECT_EQ(k.stockCount, 0);
  ASSERT_TRUE(k.drawFromStock());  // Turn the waste back over
  EXPECT_EQ(k.wasteCount, 0);
  ASSERT_TRUE(k.drawFromStock());
  EXPECT_EQ(k.waste[0], first);
  EXPECT_TRUE(k.validate());
}

TEST(Klondike, MovesTheWholeRunFromTheCardThatFits) {
  Klondike k = dealt();
  // Pile 0: black 9 (face down), red 8, black 7 face up. Pile 1: red 10.
  for (int p = 0; p < 7; p++) k.size[p] = k.faceDown[p] = 0;
  k.stockCount = k.wasteCount = 0;
  k.tableau[0][0] = static_cast<int8_t>(card(0, 1));
  k.tableau[0][1] = static_cast<int8_t>(card(1, 7));  // 8 of hearts
  k.tableau[0][2] = static_cast<int8_t>(card(3, 6));  // 7 of clubs
  k.size[0] = 3;
  k.faceDown[0] = 1;
  k.tableau[1][0] = static_cast<int8_t>(card(0, 8));  // 9 of spades
  k.size[1] = 1;

  ASSERT_EQ(k.runStartFor(0, 1), 1);
  ASSERT_TRUE(k.moveToTableau(0, 1));
  EXPECT_EQ(k.size[1], 3);
  EXPECT_EQ(k.tableau[1][2], card(3, 6));
  EXPECT_EQ(k.size[0], 1);
  EXPECT_EQ(k.faceDown[0], 0);  // Uncovered card turned face up
  EXPECT_EQ(k.moves, 1);
}

TEST(Klondike, RejectsSameColourAndNonKingsOnEmptyPiles) {
  Klondike k = dealt();
  for (int p = 0; p < 7; p++) k.size[p] = k.faceDown[p] = 0;
  k.tableau[0][0] = static_cast<int8_t>(card(0, 8));  // 9 of spades
  k.size[0] = 1;
  EXPECT_FALSE(k.canPlaceOnTableau(card(3, 7), 0));  // 8 of clubs
  EXPECT_TRUE(k.canPlaceOnTableau(card(2, 7), 0));   // 8 of diamonds
  EXPECT_FALSE(k.canPlaceOnTableau(card(2, 11), 1));
  EXPECT_TRUE(k.canPlaceOnTableau(card(2, 12), 1));
}

TEST(Klondike, FoundationsBuildUpBySuitFromTheWaste) {
  Klondike k = dealt();
  k.stockCount = 0;
  k.waste[0] = static_cast<int8_t>(card(2, 0));
  k.waste[1] = static_cast<int8_t>(card(2, 1));
  k.wasteCount = 2;
  EXPECT_FALSE(k.moveToFoundation(kFromWaste));  // 2 before the ace
  k.waste[0] = static_cast<int8_t>(card(2, 1));
  k.waste[1] = static_cast<int8_t>(card(2, 0));
  ASSERT_TRUE(k.moveToFoundation(kFromWaste));
  ASSERT_TRUE(k.moveToFoundation(kFromWaste));
  EXPECT_EQ(k.foundationTop[2], 1);
  EXPECT_EQ(k.wasteCount, 0);
}

TEST(Klondike, ValidateRejectsDuplicatesAndBadCounts) {
  Klondike k = dealt();
  k.stock[0] = k.stock[1];
  EXPECT_FALSE(k.validate());
  k = dealt();
  k.size[3] = 25;
  EXPECT_FALSE(k.validate());
  k = dealt();
  k.magic = 0;
  EXPECT_FALSE(k.validate());
  k = dealt();
  k.faceDown[2] = 3;  // All three cards face down
  EXPECT_FALSE(k.validate());
}
