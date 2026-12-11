// 5j: a store save that changes nothing does not write to the card (lib/Serialization/WriteMemo.h).
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>

#include "WriteMemo.h"

namespace {
bool same(WriteMemo& m, const char* path, const char* text) { return m.same(path, text, strlen(text)); }
void record(WriteMemo& m, const char* path, const char* text) { m.record(path, text, strlen(text)); }
}  // namespace

TEST(WriteMemo, APathNeverSeenIsWritten) {
  WriteMemo m;
  EXPECT_FALSE(same(m, "/.crosspoint/state.json", "{}"));
  EXPECT_FALSE(m.knows("/.crosspoint/state.json"));
}

TEST(WriteMemo, TheSameTextAgainIsNotWritten) {
  WriteMemo m;
  record(m, "/.crosspoint/state.json", "{\"openEpubPath\":\"/a.epub\"}");
  EXPECT_TRUE(same(m, "/.crosspoint/state.json", "{\"openEpubPath\":\"/a.epub\"}"));
  EXPECT_TRUE(same(m, "/.crosspoint/state.json", "{\"openEpubPath\":\"/a.epub\"}"));
}

TEST(WriteMemo, AnyChangeIsWritten) {
  WriteMemo m;
  record(m, "/s.json", "{\"a\":1}");
  EXPECT_FALSE(same(m, "/s.json", "{\"a\":2}"));   // the same length
  EXPECT_FALSE(same(m, "/s.json", "{\"a\":10}"));  // another length
  EXPECT_FALSE(same(m, "/s.json", ""));
  record(m, "/s.json", "{\"a\":2}");
  EXPECT_TRUE(same(m, "/s.json", "{\"a\":2}"));
  EXPECT_FALSE(same(m, "/s.json", "{\"a\":1}"));  // and back again is a change too
}

TEST(WriteMemo, TheFirstSaveAfterALoadIsComparedWithWhatWasLoaded) {
  WriteMemo m;
  record(m, "/recent.json", "{\"books\":[]}");  // readDocFromFile
  EXPECT_TRUE(same(m, "/recent.json", "{\"books\":[]}"));
  EXPECT_FALSE(same(m, "/recent.json", "{\"books\":[{\"path\":\"/a.epub\"}]}"));
}

TEST(WriteMemo, AFailedWriteIsForgottenSoTheNextSaveWrites) {
  WriteMemo m;
  record(m, "/s.json", "old");
  // A write of "new" fails: writeDocToFile() calls forget() and never record().
  m.forget("/s.json");
  EXPECT_FALSE(same(m, "/s.json", "new"));
  EXPECT_FALSE(same(m, "/s.json", "old"));  // not even the old text counts as on the card
  m.forget("/never-seen.json");             // harmless
}

TEST(WriteMemo, PathsAreKeptApart) {
  WriteMemo m;
  record(m, "/a.json", "one");
  record(m, "/b.json", "two");
  EXPECT_TRUE(same(m, "/a.json", "one"));
  EXPECT_FALSE(same(m, "/a.json", "two"));
  EXPECT_TRUE(same(m, "/b.json", "two"));
  m.forget("/a.json");
  EXPECT_TRUE(same(m, "/b.json", "two"));
}

TEST(WriteMemo, AFullTableDropsThePathUsedLongestAgoWhichIsThenSimplyWritten) {
  WriteMemo m;
  char path[32];
  for (int i = 0; i < WriteMemo::kSlots; i++) {
    snprintf(path, sizeof(path), "/f%d.json", i);
    record(m, path, "x");
  }
  EXPECT_TRUE(same(m, "/f0.json", "x"));  // used now: /f1.json is the oldest
  record(m, "/new.json", "x");
  EXPECT_TRUE(m.knows("/f0.json"));
  EXPECT_FALSE(m.knows("/f1.json"));
  EXPECT_FALSE(same(m, "/f1.json", "x"));
  EXPECT_TRUE(same(m, "/new.json", "x"));
  for (int i = 2; i < WriteMemo::kSlots; i++) {
    snprintf(path, sizeof(path), "/f%d.json", i);
    EXPECT_TRUE(m.knows(path));
  }
}

TEST(WriteMemo, TheHashSeesEveryByte) {
  EXPECT_NE(WriteMemo::hash("ab", 2), WriteMemo::hash("ba", 2));
  EXPECT_NE(WriteMemo::hash("a\0b", 3), WriteMemo::hash("a\0c", 3));
  EXPECT_EQ(WriteMemo::hash("", 0), 14695981039346656037ull);
}
