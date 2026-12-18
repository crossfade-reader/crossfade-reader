// Audiobooks' list and book page (src/apps/audiobooks/BookListModel.h): the order of the books, a row's second
// line, the pages at every approved panel and text size, and what is remembered.
#include <LibraryText.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "BookListModel.h"

using namespace apps::audiobooks::model;

namespace {

struct Book {
  const char* path;
  const char* title;
  const char* author;
  uint32_t lastPlayed;
  uint32_t arrival;
};

std::vector<std::string> order(const std::vector<Book>& books, const Sort s, const bool reversed) {
  std::vector<Facts> f;
  for (const Book& b : books) {
    Facts x;
    x.path = b.path;
    x.title = b.title;
    x.author = b.author;
    x.lastPlayed = b.lastPlayed;
    x.arrival = b.arrival;
    f.push_back(x);
  }
  std::vector<uint16_t> idx(books.size());
  sortBooks(f.data(), static_cast<int>(f.size()), s, reversed, idx.data());
  std::vector<std::string> out;
  for (const uint16_t i : idx) out.push_back(books[i].title);
  return out;
}

const std::vector<Book> kShelf = {
    {"/audiobooks/Pride", "Pride and Prejudice", "Jane Austen", 20, 100},
    {"/audiobooks/Sherlock", "The Adventures of Sherlock Holmes", "Sir Arthur Conan Doyle", 19, 101},
    {"/audiobooks/Carol", "A Christmas Carol", "Charles Dickens", 17, 102},
    {"/audiobooks/Monte", "The Count of Monte Cristo", "Alexandre Dumas", 0, 300},
    {"/audiobooks/Dracula", "Dracula", "Bram Stoker", 0, 200},
    {"/audiobooks/Emma", "Emma", "Jane Austen", 0, 250},
    {"/audiobooks/Eyre", "Jane Eyre", "Charlotte Bront\xC3\xAB", 18, 103},
    {"/audiobooks/Alice.m4b", "Alice's Adventures in Wonderland", "", 15, 104},
    {"/audiobooks/an", "An Old-Fashioned Girl", "Louisa May Alcott", 0, 0},
    {"/audiobooks/emma2", "emma", "jane austen", 0, 0},
};

}  // namespace

// --- Order -----------------------------------------------------------------------------------------------------------

TEST(AudiobooksOrder, RecentIsLastListenedFirstThenNewestOnTheCard) {
  const auto got = order(kShelf, Sort::Recent, false);
  const std::vector<std::string> want = {
      "Pride and Prejudice", "The Adventures of Sherlock Holmes", "Jane Eyre", "A Christmas Carol",
      "Alice's Adventures in Wonderland",
      // Never played: newest on the card first; the two with no date by title (then path).
      "The Count of Monte Cristo", "Emma", "Dracula", "An Old-Fashioned Girl", "emma"};
  EXPECT_EQ(got, want);
}

TEST(AudiobooksOrder, ReversedIsExactlyBackwards) {
  for (const Sort s : {Sort::Recent, Sort::Title, Sort::Author}) {
    auto fwd = order(kShelf, s, false);
    const auto back = order(kShelf, s, true);
    std::reverse(fwd.begin(), fwd.end());
    EXPECT_EQ(back, fwd) << "sort " << static_cast<int>(s);
  }
}

TEST(AudiobooksOrder, TitleIsTheLibrarysFoldArticlesIncluded) {
  const auto got = order(kShelf, Sort::Title, false);
  // As the Library's title order (library::fold: case and accents ignored, "The" / "A" / "An" kept).
  std::vector<std::pair<std::string, std::string>> keyed;
  for (const Book& b : kShelf) keyed.emplace_back(library::fold(b.title), b.title);
  std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  ASSERT_EQ(got.size(), keyed.size());
  for (size_t i = 0; i < got.size(); i++) {
    if (i + 1 < got.size() && keyed[i].first == keyed[i + 1].first) continue;  // ties: below
    EXPECT_EQ(library::fold(got[i]), keyed[i].first);
  }
  const auto at = [&](const char* t) { return std::find(got.begin(), got.end(), t) - got.begin(); };
  // "The Count of Monte Cristo" is under T, "A Christmas Carol" under A, "An Old-Fashioned Girl" under A too.
  EXPECT_GT(at("The Count of Monte Cristo"), at("Pride and Prejudice"));
  EXPECT_LT(at("A Christmas Carol"), at("Alice's Adventures in Wonderland"));
  EXPECT_LT(at("Alice's Adventures in Wonderland"), at("An Old-Fashioned Girl"));
  EXPECT_LT(at("The Adventures of Sherlock Holmes"), at("The Count of Monte Cristo"));
  EXPECT_EQ(got.front(), "A Christmas Carol");
}

TEST(AudiobooksOrder, TitleTiesGoByAuthorThenPath) {
  const std::vector<Book> books = {
      {"/audiobooks/b", "Emma", "Jane Austen", 0, 0},
      {"/audiobooks/a", "EMMA", "Jane Austen", 0, 0},
      {"/audiobooks/c", "Emma", "Alexander Smith", 0, 0},
  };
  std::vector<Facts> f(3);
  for (int i = 0; i < 3; i++) {
    f[i].path = books[i].path;
    f[i].title = books[i].title;
    f[i].author = books[i].author;
  }
  uint16_t idx[3];
  sortBooks(f.data(), 3, Sort::Title, false, idx);
  // Austen before Smith; the two by Austen by path.
  EXPECT_EQ(idx[0], 1);
  EXPECT_EQ(idx[1], 0);
  EXPECT_EQ(idx[2], 2);
}

TEST(AudiobooksOrder, AuthorBySurnameNoAuthorLast) {
  const auto got = order(kShelf, Sort::Author, false);
  // Alcott, Austen (Emma, emma, Pride: by title, then path), Bronte, Dickens, Doyle, Dumas, Stoker; no author last.
  std::vector<std::string> want = {"An Old-Fashioned Girl",
                                   "Emma",
                                   "emma",
                                   "Pride and Prejudice",
                                   "Jane Eyre",
                                   "A Christmas Carol",
                                   "The Adventures of Sherlock Holmes",
                                   "The Count of Monte Cristo",
                                   "Dracula",
                                   "Alice's Adventures in Wonderland"};
  EXPECT_EQ(got, want);
  const auto back = order(kShelf, Sort::Author, true);
  EXPECT_EQ(back.front(), "Alice's Adventures in Wonderland");  // reversed: the book with no author first
}

TEST(AudiobooksOrder, StableBetweenVisits) {
  for (const Sort s : {Sort::Recent, Sort::Title, Sort::Author}) {
    auto shuffled = kShelf;
    std::reverse(shuffled.begin(), shuffled.end());
    EXPECT_EQ(order(kShelf, s, false), order(shuffled, s, false)) << "sort " << static_cast<int>(s);
  }
}

TEST(AudiobooksOrder, DirectionMarkAsTheLibrarys) {
  EXPECT_TRUE(markPointsDown(Sort::Recent, false));  // newest first
  EXPECT_FALSE(markPointsDown(Sort::Recent, true));
  EXPECT_FALSE(markPointsDown(Sort::Title, false));  // A to Z
  EXPECT_TRUE(markPointsDown(Sort::Title, true));
  EXPECT_FALSE(markPointsDown(Sort::Author, false));
}

TEST(AudiobooksOrder, EmptyAndSingle) {
  sortBooks(nullptr, 0, Sort::Title, false, nullptr);
  Facts one;
  one.title = "Only";
  uint16_t idx = 9;
  sortBooks(&one, 1, Sort::Recent, true, &idx);
  EXPECT_EQ(idx, 0);
}

// --- What is remembered ----------------------------------------------------------------------------------------------

TEST(AudiobooksPrefs, RoundTripAndDefaults) {
  Prefs p;
  EXPECT_EQ(p.sort, Sort::Recent);
  EXPECT_FALSE(p.grid);
  p.sort = Sort::Author;
  p.flip(Sort::Title);
  p.flip(Sort::Author);
  p.grid = true;
  const Prefs q = unpackPrefs(packPrefs(p));
  EXPECT_EQ(q.sort, Sort::Author);
  EXPECT_TRUE(q.isReversed(Sort::Title));
  EXPECT_TRUE(q.isReversed(Sort::Author));
  EXPECT_FALSE(q.isReversed(Sort::Recent));
  EXPECT_TRUE(q.grid);
  // Anything else on the card: the defaults.
  PrefsBlob bad = packPrefs(p);
  bad.check ^= 1;
  EXPECT_EQ(unpackPrefs(bad).sort, Sort::Recent);
  PrefsBlob zero{};
  EXPECT_FALSE(unpackPrefs(zero).grid);
  PrefsBlob sort3 = packPrefs(p);
  sort3.bits = static_cast<uint8_t>((sort3.bits & ~0x03u) | 0x03u);
  sort3.check = static_cast<uint8_t>(sort3.bits ^ 0x5Au);
  EXPECT_EQ(unpackPrefs(sort3).sort, Sort::Recent);
}

// --- A row ---------------------------------------------------------------------------------------------------------

TEST(AudiobooksRow, DetailByState) {
  const Words w;
  char out[64];
  const uint32_t total = (13 * 60 + 7) * 60000u;  // 13 h 7 min
  detail(State::NotStarted, 0, total, 100, w, out, sizeof(out));
  EXPECT_STREQ(out, "13 h 7 min");
  detail(State::InProgress, total - (4 * 60 + 51) * 60000u, total, 100, w, out, sizeof(out));
  EXPECT_STREQ(out, "4 h 51 min left");
  // At the listening speed: 1.5x leaves two thirds of the time.
  detail(State::InProgress, total - 90 * 60000u, total, 150, w, out, sizeof(out));
  EXPECT_STREQ(out, "1 h 0 min left");
  detail(State::Finished, total, total, 100, w, out, sizeof(out));
  EXPECT_STREQ(out, "Finished");
  // Nothing known or nothing left: no detail.
  detail(State::NotStarted, 0, 0, 100, w, out, sizeof(out));
  EXPECT_STREQ(out, "");
  detail(State::InProgress, total, total, 100, w, out, sizeof(out));
  EXPECT_STREQ(out, "");
  // The UI language's words.
  Words de;
  de.minutes = "%d Min.";
  de.hoursMinutes = "%d Std. %d Min.";
  de.left = "noch %s";
  detail(State::InProgress, 0, 75 * 60000u, 100, de, out, sizeof(out));
  EXPECT_STREQ(out, "noch 1 Std. 15 Min.");
}

TEST(AudiobooksRow, PercentOnlyInProgressAndNever100) {
  EXPECT_EQ(percentShown(State::InProgress, 63, 100), 63);
  EXPECT_EQ(percentShown(State::InProgress, 0, 100), 0);
  EXPECT_EQ(percentShown(State::InProgress, 999, 1000), 99);
  EXPECT_EQ(percentShown(State::InProgress, 1000, 1000), 99);
  EXPECT_EQ(percentShown(State::NotStarted, 0, 100), -1);
  EXPECT_EQ(percentShown(State::Finished, 100, 100), -1);
  EXPECT_EQ(stateOf(false, false), State::NotStarted);
  EXPECT_EQ(stateOf(true, false), State::InProgress);
  EXPECT_EQ(stateOf(true, true), State::Finished);
  EXPECT_EQ(stateOf(false, true), State::Finished);
}

namespace {
// 8 px a byte: enough to tell what fits.
int eight(void*, const char* s) { return 8 * static_cast<int>(strlen(s)); }
}  // namespace

TEST(AudiobooksRow, SecondLineWholeWhenItFits) {
  MetaLines m;
  metaLines("Jane Austen", "4 h 51 min left", 1, 400, &eight, nullptr, m);
  EXPECT_EQ(m.fit, MetaFit::Whole);
  EXPECT_STREQ(m.first, "Jane Austen \xC2\xB7 4 h 51 min left");
  EXPECT_EQ(m.lines(), 1);
}

TEST(AudiobooksRow, SecondLineWrapsUnderAOneLineTitle) {
  MetaLines m;
  metaLines("Robert Louis Stevenson", "4 h 2 min left", 1, 200, &eight, nullptr, m);
  EXPECT_EQ(m.fit, MetaFit::Wrapped);
  EXPECT_STREQ(m.first, "Robert Louis Stevenson");
  EXPECT_STREQ(m.second, "\xC2\xB7 4 h 2 min left");  // the time never split
  EXPECT_EQ(m.lines(), 2);
}

TEST(AudiobooksRow, SecondLineIsTheAuthorUnderATwoLineTitle) {
  MetaLines m;
  metaLines("Sir Arthur Conan Doyle", "8 h 27 min left", 2, 200, &eight, nullptr, m);
  EXPECT_EQ(m.fit, MetaFit::AuthorOnly);
  EXPECT_STREQ(m.first, "Sir Arthur Conan Doyle");
  EXPECT_EQ(m.lines(), 1);
}

TEST(AudiobooksRow, SecondLineWithoutAnAuthorOrADetail) {
  MetaLines m;
  metaLines("", "Finished", 2, 10, &eight, nullptr, m);
  EXPECT_STREQ(m.first, "Finished");
  EXPECT_EQ(m.lines(), 1);
  metaLines("Bram Stoker", "", 1, 10, &eight, nullptr, m);
  EXPECT_STREQ(m.first, "Bram Stoker");
  EXPECT_EQ(m.lines(), 1);
  metaLines(nullptr, nullptr, 1, 10, &eight, nullptr, m);
  EXPECT_STREQ(m.first, "");
}

// --- Pages -----------------------------------------------------------------------------------------------------------

namespace {
// The faces' measures at each interface text size (the simulator's log, "audiobooks layout": the row title's line
// step and line, the second line's line).
struct Size {
  const char* name;
  int titleStep, titleLine, metaLine;
};
constexpr Size kSmall{"Small", 29, 28, 23};
constexpr Size kMedium{"Medium", 32, 30, 25};
constexpr Size kLarge{"Large", 35, 33, 28};

int rows(const int h, const Size& s, const bool find) {
  const int rowH = rowHeight(s.titleStep, s.metaLine);
  return pageRows(h, rowsTop(find, findRowHeight(s.titleLine)), rowH);
}
}  // namespace

TEST(AudiobooksPages, RowAndFindRowGrowWithTheText) {
  EXPECT_EQ(rowHeight(kSmall.titleStep, kSmall.metaLine), 96);  // the Podcasts row
  EXPECT_EQ(rowHeight(kMedium.titleStep, kMedium.metaLine), 103);
  EXPECT_EQ(rowHeight(kLarge.titleStep, kLarge.metaLine), 112);
  EXPECT_EQ(findRowHeight(kSmall.titleLine), 52);  // Podcasts' Find row
  EXPECT_EQ(findRowHeight(kMedium.titleLine), 54);
  EXPECT_EQ(findRowHeight(kLarge.titleLine), 57);
  EXPECT_EQ(rowsTop(false, 52), 195);  // under the segments (143 + 44 + 8)
  EXPECT_EQ(rowsTop(true, 52), 247);   // under the Find row (frame 1a)
}

TEST(AudiobooksPages, RowsPerPageOnEveryPanelAndTextSize) {
  struct Want {
    int w, h;
    const Size* size;
    int without, with;  // rows without the Find row (this build) and with it
  };
  const Want table[] = {
      // Picco, Sticky, PaperMono, EINK4, X4 Pro
      {480, 800, &kSmall, 5, 5},
      {480, 800, &kMedium, 5, 4},
      {480, 800, &kLarge, 4, 4},
      // T5 S3 Pro Lite
      {540, 960, &kSmall, 7, 6},
      {540, 960, &kMedium, 6, 6},
      {540, 960, &kLarge, 6, 5},
      // EEGOREAD A4 / A4 Lite: the shortest
      {552, 768, &kSmall, 5, 4},
      {552, 768, &kMedium, 4, 4},
      {552, 768, &kLarge, 4, 3},
  };
  for (const Want& t : table) {
    EXPECT_EQ(rows(t.h, *t.size, false), t.without) << t.w << "x" << t.h << " " << t.size->name;
    EXPECT_EQ(rows(t.h, *t.size, true), t.with) << t.w << "x" << t.h << " " << t.size->name << " Find";
    // Whole rows only: the last one ends above the count's 70 px foot.
    const int top = rowsTop(true, findRowHeight(t.size->titleLine));
    const int rowH = rowHeight(t.size->titleStep, t.size->metaLine);
    EXPECT_LE(top + rows(t.h, *t.size, true) * rowH, t.h - kFoot);
  }
  EXPECT_EQ(pageRows(300, 195, 103), 1);  // never none
}

TEST(AudiobooksPages, CoversThreeAcrossOnEveryPanel) {
  // Under each cover: 8 px, two title lines (25 px at Medium), 12 px for the meter.
  const int below = 8 + 2 * 25 + 12;
  const Grid g480 = gridLayout(480, 800, 207, below);
  EXPECT_EQ(g480.cols, 3);
  EXPECT_EQ(g480.cell, 124);  // the mock-up's 124 px covers
  EXPECT_EQ(g480.rows, 2);
  EXPECT_LE(207 + g480.rows * g480.pitch - 22, 800 - kFoot);
  const Grid g540 = gridLayout(540, 960, 207, below);
  EXPECT_EQ(g540.cell, 144);
  EXPECT_EQ(g540.rows, 3);
  const Grid g552 = gridLayout(552, 768, 207, below);
  EXPECT_EQ(g552.cell, 148);
  EXPECT_GE(g552.rows, 2);
  EXPECT_LE(207 + g552.rows * g552.pitch - 22, 768 - kFoot + 10);
}

TEST(AudiobooksPages, ChapterPagesOpenAtTheCurrentChapter) {
  EXPECT_EQ(chapterRows(800, 373, 56), 7);  // frame 2a: "8–14 / 37"
  EXPECT_EQ(pageStart(8, 7), 7);
  EXPECT_EQ(pageStart(6, 7), 0);
  EXPECT_EQ(pageStart(0, 7), 0);
  EXPECT_EQ(pageStart(5, 0), 0);
  EXPECT_EQ(chapterRows(400, 373, 56), 1);
}

// 7a-19 (A5): the book coming in, its title on two lines, its words and its bar: the row grows so the bar keeps 4 px
// clear of the row's foot (as Podcasts' rows), at every text size measured on the panels (title step, meta line).
TEST(AudiobooksRow, ABookComingInKeepsItsBarOffTheRule) {
  struct Size {
    int titleStep, metaLine;
  };
  const Size sizes[] = {{29, 23}, {33, 26}, {37, 29}, {25, 20}};
  for (const Size& z : sizes) {
    const int rowH = rowHeight(z.titleStep, z.metaLine);
    const int two = comingInRowHeight(rowH, z.titleStep, 2, 1, z.metaLine);
    const int block = comingInBlock(z.titleStep, 2, 1, z.metaLine);
    EXPECT_GE(two, rowH);
    // Centred: the bar's foot (the block's) at least 4 px above the row's foot, the title 4 px under its top; exactly
    // so when the row had to grow.
    EXPECT_GE((two - block) / 2, kComingInPad);
    EXPECT_GE(two - (two - block) / 2 - block, kComingInPad);
    if (two > rowH) EXPECT_EQ(two - (two - block) / 2 - block, kComingInPad);
    EXPECT_EQ(comingInExtra(rowH, z.titleStep, z.metaLine), two - rowH);
    // One title line: the row as any other.
    EXPECT_EQ(comingInRowHeight(rowH, z.titleStep, 1, 1, z.metaLine), rowH);
  }
  // 480 x 800 Medium (7a-18b's photo): a 96 px row, the block 96 px: the bar was on the rule; now 104.
  EXPECT_EQ(comingInBlock(29, 2, 1, 23), 96);
  EXPECT_EQ(comingInRowHeight(96, 29, 2, 1, 23), 104);
}
