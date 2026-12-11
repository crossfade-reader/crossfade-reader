// Host tests for the recent ledger's book stamps (src/crossfade/recent/RecentLedger): a book opened in the reader
// is the most recent use every time it is opened; drawing Home does not stamp it again.
// test/recent_ledger/run_host_tests.sh

#include <gtest/gtest.h>

#include "crossfade/recent/RecentLedger.h"

using cf::recent::LedgerTable;

// The bug: read a book, play music, read the same book again. Home's touchBookIfNew() saw "the last book, already
// stamped" and left the music ahead of it.
TEST(RecentLedgerBooks, ABookOpenedAgainGoesAheadOfMusicPlayedSince) {
  LedgerTable t;
  t.touchBookOpened("/a.epub");
  const uint32_t music = t.touch("album:x");
  EXPECT_TRUE(music > t.stampOf("/a.epub"));
  t.touchBookOpened("/a.epub");  // the reader opens the same book again
  EXPECT_TRUE(t.stampOf("/a.epub") > music);
}

TEST(RecentLedgerBooks, HomeDrawnAgainDoesNotMoveTheBookAheadOfLaterAudio) {
  LedgerTable t;
  t.touchBookOpened("/a.epub");
  const uint32_t book = t.stampOf("/a.epub");
  EXPECT_FALSE(t.touchBookIfNew("/a.epub"));  // Home, the same book first in the recents
  const uint32_t music = t.touch("album:x");
  EXPECT_FALSE(t.touchBookIfNew("/a.epub"));  // Home again after the music
  EXPECT_EQ(t.stampOf("/a.epub"), book);
  EXPECT_TRUE(music > book);
}

TEST(RecentLedgerBooks, AnotherBookOpenedThenTheFirstAgain) {
  LedgerTable t;
  t.touchBookOpened("/a.epub");
  t.touchBookOpened("/b.epub");
  EXPECT_TRUE(t.stampOf("/b.epub") > t.stampOf("/a.epub"));
  EXPECT_FALSE(t.touchBookIfNew("/b.epub"));
  t.touchBookOpened("/a.epub");
  EXPECT_TRUE(t.stampOf("/a.epub") > t.stampOf("/b.epub"));
  EXPECT_FALSE(t.touchBookIfNew("/a.epub"));
}

// 5j: opening the book that is already the most recent use changes nothing, so nothing is written to the card.
TEST(RecentLedgerBooks, TheSameBookOpenedAgainWithNothingSinceLeavesTheLedgerClean) {
  LedgerTable t;
  const uint32_t first = t.touchBookOpened("/a.epub");
  EXPECT_TRUE(t.dirty());
  t.clean();
  EXPECT_EQ(t.touchBookOpened("/a.epub"), first);
  EXPECT_FALSE(t.dirty());
  EXPECT_FALSE(t.touchBookIfNew("/a.epub"));
  EXPECT_FALSE(t.dirty());
  const uint32_t music = t.touch("album:x");  // something else was used: the next open moves the book again
  EXPECT_TRUE(t.dirty());
  t.clean();
  EXPECT_EQ(t.touch("album:x"), music);  // the same album again: nothing to write either
  EXPECT_FALSE(t.dirty());
  EXPECT_TRUE(t.touchBookOpened("/a.epub") > music);
  EXPECT_TRUE(t.dirty());
}

TEST(RecentLedgerBooks, ABookOpenedThatWasNotTheLastBookIsWrittenEvenWhenItsStampIsNewest) {
  LedgerTable t;
  t.touchBookOpened("/a.epub");
  t.touch("/b.epub");  // stamped by another route: the newest stamp, but not "the last book"
  t.clean();
  t.touchBookOpened("/b.epub");
  EXPECT_TRUE(t.dirty());
  EXPECT_FALSE(t.touchBookIfNew("/b.epub"));
}

// A book the reader never told the ledger about (opened by an older build): Home still stamps it once.
TEST(RecentLedgerBooks, HomeStillStampsABookTheLedgerNeverSaw) {
  LedgerTable t;
  t.touch("album:x");
  EXPECT_TRUE(t.touchBookIfNew("/old.epub"));
  EXPECT_FALSE(t.touchBookIfNew("/old.epub"));
}

TEST(RecentLedgerBooks, TheOpenedBookSurvivesTheFile) {
  LedgerTable t;
  t.touchBookOpened("/a.epub");
  t.touch("album:x");
  uint8_t buf[LedgerTable::kMaxBytes];
  const size_t n = t.serialize(buf, sizeof(buf));
  ASSERT_TRUE(n > 0);
  LedgerTable u;
  ASSERT_TRUE(u.parse(buf, n));
  EXPECT_FALSE(u.touchBookIfNew("/a.epub"));
  EXPECT_TRUE(u.stampOf("album:x") > u.stampOf("/a.epub"));
  u.touchBookOpened("/a.epub");
  EXPECT_TRUE(u.stampOf("/a.epub") > u.stampOf("album:x"));
}
