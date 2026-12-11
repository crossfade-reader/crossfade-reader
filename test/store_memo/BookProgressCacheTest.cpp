// 5j: Home's remembered reading percents (src/util/BookProgressCache.h).
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>

#include "util/BookProgressCache.h"

using namespace bookprogress;

namespace {
const uint8_t kPlaceA[10] = {3, 0, 12, 0, 33, 0, 0x10, 0x20, 0, 0};
const uint8_t kPlaceB[10] = {3, 0, 13, 0, 33, 0, 0x90, 0x20, 0, 0};
}  // namespace

TEST(BookProgressCache, PowerOnNoiseIsAnEmptyTable) {
  Table t;
  memset(&t, 0xA5, sizeof(t));
  EXPECT_FALSE(valid(t));
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 10), -1);
  ASSERT_TRUE(put(t, "/a.epub", kPlaceA, 10, 41));  // the first put starts it afresh
  EXPECT_TRUE(valid(t));
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 10), 41);
  EXPECT_EQ(t.entries[1].path, 0u);
}

TEST(BookProgressCache, AnswersOnlyForThePlaceThePercentWasWorkedOutFor) {
  Table t;
  reset(t);
  ASSERT_TRUE(put(t, "/a.epub", kPlaceA, 10, 41));
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 10), 41);
  EXPECT_EQ(find(t, "/a.epub", kPlaceB, 10), -1);  // the place moved (a sync, another device)
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 6), -1);   // an older file of the same book
  EXPECT_EQ(find(t, "/b.epub", kPlaceA, 10), -1);  // another book at the same place
}

TEST(BookProgressCache, TheReaderSavingANewPlaceReplacesTheBooksEntry) {
  Table t;
  reset(t);
  ASSERT_TRUE(put(t, "/a.epub", kPlaceA, 10, 41));
  ASSERT_TRUE(put(t, "/b.epub", kPlaceA, 10, 7));
  ASSERT_TRUE(put(t, "/a.epub", kPlaceB, 10, 42));
  EXPECT_EQ(find(t, "/a.epub", kPlaceB, 10), 42);
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 10), -1);
  EXPECT_EQ(find(t, "/b.epub", kPlaceA, 10), 7);
  int used = 0;
  for (const Entry& e : t.entries) used += e.path != 0;
  EXPECT_EQ(used, 2);
  EXPECT_TRUE(valid(t));
}

TEST(BookProgressCache, ZeroAndAHundredPercentAreRememberedAndNoPercentIsNot) {
  Table t;
  reset(t);
  ASSERT_TRUE(put(t, "/new.epub", kPlaceA, 4, 0));
  ASSERT_TRUE(put(t, "/done.epub", kPlaceA, 6, 100));
  EXPECT_EQ(find(t, "/new.epub", kPlaceA, 4), 0);
  EXPECT_EQ(find(t, "/done.epub", kPlaceA, 6), 100);
  EXPECT_FALSE(put(t, "/broken.epub", kPlaceA, 10, -1));  // the book would not load: asked again next time
  EXPECT_FALSE(put(t, "/broken.epub", kPlaceA, 0, 5));
  EXPECT_FALSE(put(t, "/broken.epub", kPlaceA, 11, 5));
  EXPECT_FALSE(put(t, "/broken.epub", kPlaceA, 10, 101));
  EXPECT_EQ(find(t, "/broken.epub", kPlaceA, 10), -1);
}

TEST(BookProgressCache, AFullTableDropsTheBookPutLongestAgo) {
  Table t;
  reset(t);
  char path[32];
  for (int i = 0; i < kEntries; i++) {
    snprintf(path, sizeof(path), "/book%d.epub", i);
    ASSERT_TRUE(put(t, path, kPlaceA, 10, i));
  }
  ASSERT_TRUE(put(t, "/book0.epub", kPlaceB, 10, 50));  // read again: the newest now
  ASSERT_TRUE(put(t, "/one-more.epub", kPlaceA, 10, 9));
  EXPECT_EQ(find(t, "/book0.epub", kPlaceB, 10), 50);
  EXPECT_EQ(find(t, "/book1.epub", kPlaceA, 10), -1);  // the oldest went
  EXPECT_EQ(find(t, "/book2.epub", kPlaceA, 10), 2);
  EXPECT_EQ(find(t, "/one-more.epub", kPlaceA, 10), 9);
  EXPECT_TRUE(valid(t));
}

TEST(BookProgressCache, AChangedByteMakesTheWholeTableUnusable) {
  Table t;
  reset(t);
  ASSERT_TRUE(put(t, "/a.epub", kPlaceA, 10, 41));
  t.entries[0].percent = 77;  // RTC memory disturbed
  EXPECT_FALSE(valid(t));
  EXPECT_EQ(find(t, "/a.epub", kPlaceA, 10), -1);
}
