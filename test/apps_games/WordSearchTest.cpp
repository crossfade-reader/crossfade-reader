#include <gtest/gtest.h>

#include <cstring>

#include "apps/wordsearch/WordSearchGen.h"

using namespace apps::wordsearch;

TEST(WordSearch, SameSeedSameGrid) {
  Puzzle a, b, c;
  a.generate(3, Level::Normal, 1234);
  b.generate(3, Level::Normal, 1234);
  c.generate(3, Level::Normal, 1235);
  EXPECT_EQ(memcmp(a.grid, b.grid, sizeof(a.grid)), 0);
  EXPECT_NE(memcmp(a.grid, c.grid, sizeof(a.grid)), 0);
}

TEST(WordSearch, EveryThemeAndLevelPlacesItsWordsWhereTheyRead) {
  for (int t = 0; t < kThemeCount; t++) {
    for (int l = 0; l < 3; l++) {
      for (uint32_t seed = 1; seed < 20; seed++) {
        Puzzle p;
        p.generate(static_cast<uint8_t>(t), static_cast<Level>(l), seed * 7919u);
        const LevelSpec& s = spec(static_cast<Level>(l));
        EXPECT_GE(p.count, s.words - 1) << kThemes[t].name;
        for (int i = 0; i < p.count; i++) {
          const Placement& pl = p.placed[i];
          for (int k = 0; k < pl.length; k++) {
            const int r = pl.row + pl.dr * k;
            const int c = pl.col + pl.dc * k;
            ASSERT_TRUE(r >= 0 && c >= 0 && r < p.size && c < p.size);
            EXPECT_EQ(p.grid[r][c], p.word(i)[k]);
          }
          // Allowed directions only.
          bool allowed = false;
          for (int d = 0; d < s.dirs; d++) allowed |= kDirs[d][0] == pl.dr && kDirs[d][1] == pl.dc;
          EXPECT_TRUE(allowed);
        }
        for (int r = 0; r < p.size; r++)
          for (int c = 0; c < p.size; c++) EXPECT_TRUE(p.grid[r][c] >= 'A' && p.grid[r][c] <= 'Z');
      }
    }
  }
}

TEST(WordSearch, MatchAcceptsEitherEndFirstAndSkipsFound) {
  Puzzle p;
  p.generate(0, Level::Hard, 42);
  ASSERT_GT(p.count, 0);
  const Placement& pl = p.placed[0];
  const int er = pl.row + pl.dr * (pl.length - 1);
  const int ec = pl.col + pl.dc * (pl.length - 1);
  EXPECT_EQ(p.match(pl.row, pl.col, er, ec, 0), 0);
  EXPECT_EQ(p.match(er, ec, pl.row, pl.col, 0), 0);
  EXPECT_EQ(p.match(pl.row, pl.col, er, ec, 1), -1);
  // Not a straight line.
  EXPECT_EQ(p.match(0, 0, 1, 2, 0), -1);
}
