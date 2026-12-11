#include <gtest/gtest.h>

#include "apps/checkers/CheckersRules.h"

using namespace apps::checkers;

namespace {

Board empty() {
  Board b;
  return b;
}

Step step(int fr, int fc, int tr, int tc) {
  return Step{static_cast<int8_t>(fr), static_cast<int8_t>(fc), static_cast<int8_t>(tr), static_cast<int8_t>(tc)};
}

}  // namespace

TEST(CheckersRules, OpeningHasSevenMovesEachAndNoJumps) {
  Board b;
  b.reset();
  Step steps[48];
  EXPECT_EQ(b.legalSteps(true, steps, 48), 7);
  EXPECT_EQ(b.legalSteps(false, steps, 48), 7);
  EXPECT_FALSE(b.sideCanJump(true));
}

TEST(CheckersRules, CaptureIsMandatory) {
  Board b = empty();
  b.cells[5][2] = C_RED;
  b.cells[4][3] = C_BLACK;
  b.cells[5][6] = C_RED;
  EXPECT_FALSE(b.isLegal(true, step(5, 6, 4, 5)));  // A plain move while a jump exists
  EXPECT_TRUE(b.isLegal(true, step(5, 2, 3, 4)));
  Step steps[8];
  ASSERT_EQ(b.legalSteps(true, steps, 8), 1);
  EXPECT_TRUE(steps[0].jump());
}

TEST(CheckersRules, MenMoveForwardKingsBothWays) {
  Board b = empty();
  b.cells[4][3] = C_RED;
  EXPECT_FALSE(b.isLegal(true, step(4, 3, 5, 4)));
  b.cells[4][3] = C_RED_K;
  EXPECT_TRUE(b.isLegal(true, step(4, 3, 5, 4)));
}

TEST(CheckersRules, ChainContinuesWithTheSamePieceAndStopsOnCrowning) {
  Board b = empty();
  b.cells[6][1] = C_RED;
  b.cells[5][2] = C_BLACK;
  b.cells[3][4] = C_BLACK;
  const Step first = step(6, 1, 4, 3);
  const StepResult r1 = b.apply(first);
  EXPECT_TRUE(r1.jumped);
  ASSERT_TRUE(b.chainContinues(first, r1));
  EXPECT_FALSE(b.isLegal(true, step(4, 3, 3, 2), 4, 3));  // Plain step mid-chain

  Board k = empty();
  k.cells[2][1] = C_RED;
  k.cells[1][2] = C_BLACK;
  k.cells[1][4] = C_BLACK;  // Would be jumpable by a king from row 0
  const Step crown = step(2, 1, 0, 3);
  const StepResult r2 = k.apply(crown);
  EXPECT_TRUE(r2.crowned);
  EXPECT_EQ(k.cells[0][3], C_RED_K);
  EXPECT_FALSE(k.chainContinues(crown, r2));
}

TEST(CheckersRules, BlockedSideHasNoMove) {
  Board b = empty();
  b.cells[7][0] = C_RED;
  b.cells[6][1] = C_BLACK;
  b.cells[5][2] = C_BLACK;
  EXPECT_FALSE(b.hasMove(true));
  EXPECT_TRUE(b.hasMove(false));
}
