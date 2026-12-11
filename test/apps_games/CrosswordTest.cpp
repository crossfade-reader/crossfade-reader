#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <sstream>

#include "StringFile.h"
#include "apps/crossword/CrosswordPuzzle.h"

using namespace apps::crossword;

namespace {

// A 5 x 5 with two blocks: numbering as on paper.
//   C A T # S        1 2 3 # 4
//   A . . . .        5 . . 6 .
//   R . . . .        7 . . . .
//   . . . . .        8 . . . .
//   # . . . .        # 9 . . .
const char* kSmall =
    "# comment\n"
    "P|Small|5x5\n"
    "G|CAT#S\n"
    "G|ARIAH\n"
    "G|REACE\n"
    "G|TALES\n"
    "G|#MEND\n"
    "A|1|Pet that purrs\n"
    "A|5|Song in an opera\n"
    "A|7|Get to\n"
    "A|8|Stories\n"
    "A|9|Repair\n"
    "D|1|Vehicle\n"
    "D|2|Hearing organ\n"
    "D|3|Consumed\n"
    "D|4|Female\n"
    "D|6|Expert\n"
    "\n"
    "P|Second|3x3\n"
    "G|ABC\n"
    "G|DEF\n"
    "G|GHI\n";

std::unique_ptr<Puzzle> parse(const std::string& text, ParseResult& result, const size_t offset = 0) {
  StringFile file(text);
  file.seek(offset);
  auto p = std::make_unique<Puzzle>();
  result = parsePuzzle(file, *p, static_cast<uint32_t>(offset));
  return p;
}

}  // namespace

TEST(Crossword, ScanFindsEveryPuzzleWithItsSize) {
  StringFile file(kSmall);
  BankEntry entries[8];
  ASSERT_EQ(scanBank(file, entries, 8), 2);
  EXPECT_EQ(entries[0].rows, 5);
  EXPECT_EQ(entries[1].cols, 3);
  EXPECT_EQ(std::string(kSmall).substr(entries[1].offset, 9), "P|Second|");
}

TEST(Crossword, ParsesAndNumbersAmericanStyle) {
  ParseResult r;
  auto p = parse(kSmall, r, std::string(kSmall).find("P|Small"));
  ASSERT_EQ(r, ParseResult::Ok);
  EXPECT_STREQ(p->title, "Small");
  EXPECT_EQ(p->number[0][0], 1);
  EXPECT_EQ(p->number[0][4], 4);
  EXPECT_EQ(p->number[1][0], 5);
  EXPECT_EQ(p->number[1][3], 6);
  EXPECT_EQ(p->number[4][1], 9);
  EXPECT_EQ(p->acrossCount, 5);
  EXPECT_EQ(p->wordCount, 10);
  const int five = p->findWord(Dir::Across, 5);
  ASSERT_GE(five, 0);
  EXPECT_EQ(p->words[five].length, 5);
  EXPECT_STREQ(p->clue(p->words[five]), "Song in an opera");
  // Square (1, 3) is in 5 Across and 6 Down.
  EXPECT_EQ(p->wordIndex(Dir::Across, 1, 3), five);
  EXPECT_EQ(p->words[p->wordIndex(Dir::Down, 1, 3)].number, 6);
  EXPECT_EQ(p->wordIndex(Dir::Across, 0, 3), -1);
  EXPECT_EQ(p->whiteCount(), 23);
}

TEST(Crossword, RejectsMissingClueAndBadGrid) {
  ParseResult r;
  std::string text = kSmall;
  text.erase(text.find("D|6|Expert\n"), 11);
  parse(text, r, text.find("P|Small"));
  EXPECT_EQ(r, ParseResult::MissingClue);

  parse("P|Bad|3x3\nG|AB\nG|ABC\nG|ABC\nA|1|x\n", r);
  EXPECT_EQ(r, ParseResult::BadGrid);
  parse("P|Bad|3x3\nG|ABC\nG|A1C\nG|ABC\nA|1|x\n", r);
  EXPECT_EQ(r, ParseResult::BadGrid);
  parse("P|Bad|20x3\n", r);
  EXPECT_EQ(r, ParseResult::BadHeader);
  parse("P|Bad|3x3\nG|ABC\nG|DEF\nG|GHI\nA|2|no such word\n", r);
  EXPECT_EQ(r, ParseResult::BadClue);
}

TEST(Crossword, StepSkipsBlocksAndStopsAtEdges) {
  ParseResult r;
  auto p = parse(kSmall, r, std::string(kSmall).find("P|Small"));
  ASSERT_EQ(r, ParseResult::Ok);
  int row = 0, col = 2;
  step(*p, row, col, 0, 1);
  EXPECT_EQ(col, 4);  // jumped the block at (0, 3)
  step(*p, row, col, 0, 1);
  EXPECT_EQ(col, 4);
  row = 3;
  col = 0;
  step(*p, row, col, 1, 0);  // only a block below, then the edge
  EXPECT_EQ(row, 3);
}

TEST(Crossword, FillWordTakesLettersAndBlanks) {
  ParseResult r;
  auto p = parse(kSmall, r, std::string(kSmall).find("P|Small"));
  ASSERT_EQ(r, ParseResult::Ok);
  char entries[kMaxSize][kMaxSize] = {};
  const int w = p->findWord(Dir::Across, 5);
  EXPECT_EQ(fillWord(*p, entries, w, "ar.ah"), 4);
  char text[kMaxSize + 1];
  wordText(*p, entries, w, text);
  EXPECT_STREQ(text, "AR.AH");
  EXPECT_EQ(fillWord(*p, entries, w, "AR"), 2);
  wordText(*p, entries, w, text);
  EXPECT_STREQ(text, "AR...");
}

// The bank shipped in src/apps/crossword parses completely.
TEST(Crossword, ShippedBankParses) {
  std::ifstream in(CROSSWORD_BANK);
  ASSERT_TRUE(in.good());
  std::stringstream ss;
  ss << in.rdbuf();
  const std::string text = ss.str();
  StringFile file(text);
  BankEntry entries[128];
  const int n = scanBank(file, entries, 128);
  EXPECT_GE(n, 24);
  for (int i = 0; i < n; i++) {
    ParseResult r;
    auto p = parse(text, r, entries[i].offset);
    EXPECT_EQ(r, ParseResult::Ok) << "puzzle " << i + 1;
    EXPECT_EQ(p->rows, entries[i].rows);
    for (int w = 0; w < p->wordCount; w++) EXPECT_GE(p->words[w].length, 3) << "puzzle " << i + 1;
  }
}
