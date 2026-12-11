// Where the listener is in a book (src/audio/BookLibrary.cpp), written every
// 15 s while playing: it must survive the power going at any moment, on a
// card whose rename cannot replace a file.
#include <HalStorage.h>
#include <gtest/gtest.h>

#include "BookLibrary.h"

using audio::BookState;
using audio::loadBookState;
using audio::saveBookState;

namespace {

constexpr const char* kBook = "/audiobooks/Treasure Island";

BookState at(const uint32_t ms) {
  BookState s;
  s.file = 3;
  s.positionMs = ms;
  s.speedX100 = 125;
  s.lastPlayed = 7;
  return s;
}

}  // namespace

TEST(BookState, SavesAndReplacesOnACardThatCannotRenameOver) {
  Storage.reset();
  BookState got;
  EXPECT_FALSE(loadBookState(kBook, got));
  for (uint32_t ms = 1000; ms <= 5000; ms += 1000) {
    ASSERT_TRUE(saveBookState(kBook, at(ms)));
    ASSERT_TRUE(loadBookState(kBook, got));
    EXPECT_EQ(got.positionMs, ms);
    EXPECT_EQ(got.file, 3);
    EXPECT_EQ(got.speedX100, 125);
  }
}

TEST(BookState, SurvivesThePowerGoingAtAnyStepOfASave) {
  // Find how many card changes one save makes, then cut the power after each
  // of them in turn (0 = before the first).
  Storage.reset();
  ASSERT_TRUE(saveBookState(kBook, at(1000)));
  ASSERT_TRUE(saveBookState(kBook, at(2000)));
  const int before = Storage.changes();
  ASSERT_TRUE(saveBookState(kBook, at(3000)));
  const int steps = Storage.changes() - before;
  ASSERT_GT(steps, 1);

  for (int cut = 0; cut <= steps; cut++) {
    for (int cut2 = -1; cut2 <= steps; cut2++) {
      Storage.reset();
      ASSERT_TRUE(saveBookState(kBook, at(1000)));
      ASSERT_TRUE(saveBookState(kBook, at(2000)));
      Storage.powerCutAfter(cut);
      saveBookState(kBook, at(3000));  // the power goes somewhere in here
      Storage.powerCutAfter(-1);       // ...and the Picco is started again
      BookState got;
      // Until c.8.3 the save removed the old file and then renamed the new one
      // into place: a cut between the two left no position at all.
      ASSERT_TRUE(loadBookState(kBook, got));
      EXPECT_TRUE(got.positionMs == 2000 || got.positionMs == 3000);
      EXPECT_EQ(got.speedX100, 125);

      // The next save, possibly cut short as well, still leaves a position.
      Storage.powerCutAfter(cut2);
      saveBookState(kBook, at(4000));
      Storage.powerCutAfter(-1);
      ASSERT_TRUE(loadBookState(kBook, got));
      EXPECT_TRUE(got.positionMs >= 2000 && got.positionMs <= 4000);
      if (cut2 < 0) EXPECT_EQ(got.positionMs, 4000u);

      // And an undisturbed save after all that lands.
      ASSERT_TRUE(saveBookState(kBook, at(5000)));
      ASSERT_TRUE(loadBookState(kBook, got));
      EXPECT_EQ(got.positionMs, 5000u);
    }
  }
}

TEST(BookState, ATornFileIsNotAPosition) {
  Storage.reset();
  ASSERT_TRUE(saveBookState(kBook, at(1000)));
  ASSERT_TRUE(saveBookState(kBook, at(2000)));
  char id[9];
  audio::bookId(kBook, id);
  const std::string path = std::string(audio::kBookStateDir) + "/" + id + ".state";
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(Storage.get(path, bytes));
  bytes.resize(bytes.size() / 2);  // half a record
  Storage.put(path, bytes);
  BookState got;
  ASSERT_TRUE(loadBookState(kBook, got));  // the copy kept beside it
  EXPECT_EQ(got.positionMs, 1000u);
}
