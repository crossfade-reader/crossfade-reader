// Host tests for the CrossFade UI shell's pure logic: the Home carousel's order and what Home lists (RecentMerge),
// the recent ledger (RecentLedger), the settings pages' screens (CfPaginate) and the Settings > Audio card wording
// (CfAudioStatus).
// Built and run by test/crossfade_ui/run_host_tests.sh.

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "components/HeaderBackTapTarget.h"
#include "crossfade/about/CfAboutText.h"
#include "crossfade/home/CfIndexShortcuts.h"
#include "crossfade/home/CfRowWrap.h"
#include "crossfade/home/CfCalendarTile.h"
#include "crossfade/home/CfTileFit.h"
#include "crossfade/home/CfTiles.h"
#include "crossfade/home/CfTilePlans.h"
#include "crossfade/home/CfWeatherPages.h"
#include "crossfade/light/CfLightSchedule.h"
#include "crossfade/recent/RecentLedger.h"
#include "crossfade/recent/RecentMerge.h"
#include "crossfade/settings/CfAudioStatus.h"
#include "crossfade/settings/CfPaginate.h"
#include "crossfade/settings/CfSleepChoices.h"
#include "crossfade/ui/CfGeometry.h"
#include "crossfade/ui/CfGlyphsLine.h"
#include "images/CrossFadeCardMark.h"
#include "crossfade/ui/CfScale.h"

#include <utility>

using namespace cf;

namespace {

recent::Item item(const recent::Kind kind, const char* key, const uint32_t stamp) {
  recent::Item it;
  it.kind = kind;
  snprintf(it.key, sizeof(it.key), "%s", key);
  snprintf(it.title, sizeof(it.title), "%s", key);
  it.stamp = stamp;
  return it;
}

std::string keys(const recent::Item* items, const int n) {
  std::string s;
  for (int i = 0; i < n; ++i) {
    if (i) s += ",";
    s += items[i].key;
  }
  return s;
}

}  // namespace

// --- carousel order ---------------------------------------------------------------------------------------------

TEST(RecentMerge, StampedItemsComeFirstMostRecentFirst) {
  const recent::Item books[] = {item(recent::Kind::Book, "/a.epub", 3), item(recent::Kind::Book, "/b.epub", 1)};
  const recent::Item audio[] = {item(recent::Kind::Album, "album1", 5), item(recent::Kind::Album, "album2", 2)};
  recent::Item out[8];
  const int n = recent::merge(books, 2, audio, 2, false, out, 8);
  EXPECT_EQ(n, 4);
  EXPECT_EQ(keys(out, n), "album1,/a.epub,album2,/b.epub");
}

TEST(RecentMerge, UnstampedKeepListOrderBooksFirst) {
  const recent::Item books[] = {item(recent::Kind::Book, "/a.epub", 0), item(recent::Kind::Book, "/b.epub", 0)};
  const recent::Item audio[] = {item(recent::Kind::Album, "x", 0), item(recent::Kind::Episode, "y", 7)};
  recent::Item out[8];
  const int n = recent::merge(books, 2, audio, 2, false, out, 8);
  EXPECT_EQ(keys(out, n), "y,/a.epub,/b.epub,x");
}

TEST(RecentMerge, BooksOnlyLeavesAudioOut) {
  const recent::Item books[] = {item(recent::Kind::Book, "/a.epub", 1)};
  const recent::Item audio[] = {item(recent::Kind::Album, "x", 9)};
  recent::Item out[8];
  const int n = recent::merge(books, 1, audio, 1, true, out, 8);
  EXPECT_EQ(keys(out, n), "/a.epub");
}

TEST(RecentMerge, DuplicatesDroppedAndMaxHonoured) {
  const recent::Item books[] = {item(recent::Kind::Book, "/a.epub", 4), item(recent::Kind::Book, "/a.epub", 0),
                                item(recent::Kind::Book, "/c.epub", 0)};
  const recent::Item audio[] = {item(recent::Kind::Album, "x", 4), item(recent::Kind::Album, "z", 0)};
  recent::Item out[3];
  const int n = recent::merge(books, 3, audio, 2, false, out, 3);
  EXPECT_EQ(n, 3);
  // Equal stamps keep list order (books before audio); the second /a.epub is a duplicate.
  EXPECT_EQ(keys(out, n), "/a.epub,x,/c.epub");
}

TEST(RecentMerge, EmptyLists) {
  recent::Item out[2];
  EXPECT_EQ(recent::merge(nullptr, 0, nullptr, 0, false, out, 2), 0);
}

// --- what Home lists (7a): ten places, one of each audio kind, books for the rest ---------------------------------

namespace {

// n books "/b1.epub".."/bn.epub", the first used last (stamps n+100 .. 101): newest first, as CrossPoint keeps them.
int someBooks(recent::Item* out, const int n) {
  for (int i = 0; i < n; ++i) {
    char key[32];
    snprintf(key, sizeof(key), "/b%d.epub", i + 1);
    out[i] = item(recent::Kind::Book, key, static_cast<uint32_t>(100 + n - i));
  }
  return n;
}

int countKind(const recent::Item* items, const int n, const recent::Place place) {
  int c = 0;
  for (int i = 0; i < n; ++i) c += recent::placeOf(items[i]) == place ? 1 : 0;
  return c;
}

}  // namespace

TEST(RecentHome, PlacesFromKindAndKey) {
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Album, "Horses\x1fPatti Smith", 1)), recent::Place::Album);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Album, recent::kShuffleKey, 1)), recent::Place::Shuffle);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Album, "\x02radio:abc-123", 1)), recent::Place::Station);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Album, recent::kRadioBrowseKey, 1)), recent::Place::BrowsedStation);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Audiobook, "/Audiobooks/Dune", 1)), recent::Place::Audiobook);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Episode, "/Podcasts/x/1.mp3", 1)), recent::Place::Podcast);
  EXPECT_EQ(recent::placeOf(item(recent::Kind::Book, "/a.epub", 1)), recent::Place::None);
  EXPECT_TRUE(recent::isStation(item(recent::Kind::Album, "\x02radio:abc-123", 1)));
  EXPECT_TRUE(recent::isStation(item(recent::Kind::Album, recent::kRadioBrowseKey, 1)));
  EXPECT_FALSE(recent::isStation(item(recent::Kind::Album, "Horses\x1fPatti Smith", 1)));
  EXPECT_FALSE(recent::isStation(item(recent::Kind::Album, recent::kShuffleKey, 1)));
}

TEST(RecentHome, OneOfEachAudioKindTheLatestUsed) {
  // The music provider's list (albums and stations, latest first), then audiobooks and podcasts.
  const recent::Item audio[] = {
      item(recent::Kind::Album, "\x02radio:s2", 60),          item(recent::Kind::Album, "A2\x1fx", 55),
      item(recent::Kind::Album, recent::kShuffleKey, 50),     item(recent::Kind::Album, "\x02radio:s1", 45),
      item(recent::Kind::Album, recent::kRadioBrowseKey, 40), item(recent::Kind::Album, "A1\x1fx", 35),
      item(recent::Kind::Audiobook, "/ab1", 30),               item(recent::Kind::Audiobook, "/ab2", 32),
      item(recent::Kind::Episode, "/p1", 20),                  item(recent::Kind::Episode, "/p2", 10)};
  recent::Item out[recent::kAudioPlaces];
  const int n = recent::pickAudio(audio, 10, out, recent::kAudioPlaces);
  // List order kept; per kind the largest stamp (ab2 was used after ab1 though listed second).
  EXPECT_EQ(keys(out, n), std::string("\x02radio:s2,A2\x1fx,") + recent::kShuffleKey + "," + recent::kRadioBrowseKey +
                              ",/ab2,/p1");
}

TEST(RecentHome, UnstampedKindTakesTheFirstInItsList) {
  const recent::Item audio[] = {item(recent::Kind::Album, "A2\x1fx", 0), item(recent::Kind::Album, "A1\x1fx", 0),
                                item(recent::Kind::Episode, "/p1", 0), item(recent::Kind::Episode, "/p2", 0)};
  recent::Item out[recent::kAudioPlaces];
  const int n = recent::pickAudio(audio, 4, out, recent::kAudioPlaces);
  EXPECT_EQ(keys(out, n), "A2\x1fx,/p1");
}

TEST(RecentHome, CapsPerKindAndTenInAll) {
  recent::Item books[10];
  const int nb = someBooks(books, 10);
  // Much played: four albums, Shuffle Songs, three chosen stations, the browsed one, three audiobooks, three shows.
  const recent::Item audio[] = {
      item(recent::Kind::Album, "A4\x1fx", 90),           item(recent::Kind::Album, "A3\x1fx", 89),
      item(recent::Kind::Album, recent::kShuffleKey, 88), item(recent::Kind::Album, "A2\x1fx", 87),
      item(recent::Kind::Album, "\x02radio:s3", 86),       item(recent::Kind::Album, "\x02radio:s2", 85),
      item(recent::Kind::Album, recent::kRadioBrowseKey, 84), item(recent::Kind::Album, "\x02radio:s1", 83),
      item(recent::Kind::Album, "A1\x1fx", 82),           item(recent::Kind::Audiobook, "/ab3", 81),
      item(recent::Kind::Audiobook, "/ab2", 80),           item(recent::Kind::Audiobook, "/ab1", 79),
      item(recent::Kind::Episode, "/p3", 78),              item(recent::Kind::Episode, "/p2", 77),
      item(recent::Kind::Episode, "/p1", 76)};
  recent::Item out[recent::kHomePlaces];
  const int n = recent::homeList(books, nb, audio, 15, false, out, recent::kHomePlaces);
  EXPECT_EQ(n, 10);
  EXPECT_EQ(countKind(out, n, recent::Place::Album), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::Shuffle), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::Station), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::BrowsedStation), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::Audiobook), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::Podcast), 1);
  EXPECT_EQ(countKind(out, n, recent::Place::None), 4);
  // The four latest books (read after anything was played) and the latest of each audio kind, in the order used.
  EXPECT_EQ(keys(out, n), std::string("/b1.epub,/b2.epub,/b3.epub,/b4.epub,A4\x1fx,") + recent::kShuffleKey +
                              ",\x02radio:s3," + recent::kRadioBrowseKey + ",/ab3,/p3");
}

TEST(RecentHome, BooksFillTheAudioPlacesNotInUse) {
  recent::Item books[10];
  const int nb = someBooks(books, 10);
  // Only an album and an audiobook played: eight places for books.
  const recent::Item audio[] = {item(recent::Kind::Album, "A1\x1fx", 300), item(recent::Kind::Audiobook, "/ab1", 50)};
  recent::Item out[recent::kHomePlaces];
  const int n = recent::homeList(books, nb, audio, 2, false, out, recent::kHomePlaces);
  EXPECT_EQ(n, 10);
  EXPECT_EQ(countKind(out, n, recent::Place::None), 8);
  EXPECT_EQ(keys(out, n), "A1\x1fx,/b1.epub,/b2.epub,/b3.epub,/b4.epub,/b5.epub,/b6.epub,/b7.epub,/b8.epub,/ab1");
  // Nothing played: ten books.
  EXPECT_EQ(recent::homeList(books, nb, nullptr, 0, false, out, recent::kHomePlaces), 10);
  EXPECT_EQ(countKind(out, 10, recent::Place::None), 10);
  // Few books: all of them, and the audio.
  EXPECT_EQ(recent::homeList(books, 2, audio, 2, false, out, recent::kHomePlaces), 4);
}

TEST(RecentHome, AudioNeverSqueezedOutByNewerBooks) {
  // Ten books all read after anything was played (stamps 101..110 against audio's 1..6): merge() alone, cut at ten,
  // would show books only.
  recent::Item books[10];
  const int nb = someBooks(books, 10);
  const recent::Item audio[] = {
      item(recent::Kind::Album, "A1\x1fx", 6),           item(recent::Kind::Album, recent::kShuffleKey, 5),
      item(recent::Kind::Album, "\x02radio:s1", 4),       item(recent::Kind::Album, recent::kRadioBrowseKey, 3),
      item(recent::Kind::Audiobook, "/ab1", 2),           item(recent::Kind::Episode, "/p1", 1)};
  recent::Item out[recent::kHomePlaces];
  const int n = recent::homeList(books, nb, audio, 6, false, out, recent::kHomePlaces);
  EXPECT_EQ(n, 10);
  EXPECT_EQ(keys(out, n), std::string("/b1.epub,/b2.epub,/b3.epub,/b4.epub,A1\x1fx,") + recent::kShuffleKey +
                              ",\x02radio:s1," + recent::kRadioBrowseKey + ",/ab1,/p1");
  // The same with no stamps at all (a card from before the ledger): books first, the audio still in.
  recent::Item plainBooks[10];
  recent::Item plainAudio[6];
  for (int i = 0; i < 10; ++i) {
    plainBooks[i] = books[i];
    plainBooks[i].stamp = 0;
  }
  for (int i = 0; i < 6; ++i) {
    plainAudio[i] = audio[i];
    plainAudio[i].stamp = 0;
  }
  EXPECT_EQ(recent::homeList(plainBooks, 10, plainAudio, 6, false, out, recent::kHomePlaces), 10);
  EXPECT_EQ(countKind(out, 10, recent::Place::None), 4);
}

TEST(RecentHome, BooksOnlyShowsTenBooks) {
  recent::Item books[12];
  const int nb = someBooks(books, 12);
  const recent::Item audio[] = {item(recent::Kind::Album, "A1\x1fx", 900), item(recent::Kind::Episode, "/p1", 800)};
  recent::Item out[recent::kHomePlaces];
  const int n = recent::homeList(books, nb, audio, 2, true, out, recent::kHomePlaces);
  EXPECT_EQ(n, 10);
  EXPECT_EQ(countKind(out, n, recent::Place::None), 10);
  EXPECT_EQ(keys(out, n), "/b1.epub,/b2.epub,/b3.epub,/b4.epub,/b5.epub,/b6.epub,/b7.epub,/b8.epub,/b9.epub,/b10.epub");
}

TEST(RecentHome, PickingOneProviderAtATimeKeepsTheSameItems) {
  // Home picks from each provider's list as it comes, then homeList picks again from those: nothing changes.
  const recent::Item music[] = {item(recent::Kind::Album, "A2\x1fx", 9), item(recent::Kind::Album, "A1\x1fx", 8),
                                item(recent::Kind::Album, "\x02radio:s1", 7)};
  const recent::Item listen[] = {item(recent::Kind::Audiobook, "/ab1", 3), item(recent::Kind::Audiobook, "/ab2", 2)};
  recent::Item picked[recent::kAudioPlaces];
  int na = recent::pickAudio(music, 3, picked, recent::kAudioPlaces);
  na += recent::pickAudio(listen, 2, picked + na, recent::kAudioPlaces - na);
  EXPECT_EQ(keys(picked, na), "A2\x1fx,\x02radio:s1,/ab1");
  recent::Item out[recent::kHomePlaces];
  const int n = recent::homeList(nullptr, 0, picked, na, false, out, recent::kHomePlaces);
  EXPECT_EQ(keys(out, n), "A2\x1fx,\x02radio:s1,/ab1");
}

// --- ledger -----------------------------------------------------------------------------------------------------

TEST(RecentLedger, TouchOrdersUse) {
  recent::LedgerTable t;
  EXPECT_EQ(t.stampOf("/a.epub"), 0u);
  const uint32_t a = t.touch("/a.epub");
  const uint32_t b = t.touch("album\x1f" "artist");
  EXPECT_GT(b, a);
  EXPECT_EQ(t.stampOf("/a.epub"), a);
  EXPECT_GT(t.touch("/a.epub"), b);  // used again: most recent
  EXPECT_TRUE(t.dirty());
}

TEST(RecentLedger, BookStampedOnceUntilAnotherBook) {
  recent::LedgerTable t;
  EXPECT_TRUE(t.touchBookIfNew("/a.epub"));
  const uint32_t a = t.stampOf("/a.epub");
  t.touch("album");  // music played since
  EXPECT_FALSE(t.touchBookIfNew("/a.epub"));  // Home seen again with the same book first: no new stamp
  EXPECT_EQ(t.stampOf("/a.epub"), a);
  EXPECT_TRUE(t.touchBookIfNew("/b.epub"));
  EXPECT_GT(t.stampOf("/b.epub"), t.stampOf("album"));
}

TEST(RecentLedger, FullTableDropsOldest) {
  recent::LedgerTable t;
  char key[16];
  for (int i = 0; i < recent::LedgerTable::kCapacity + 3; ++i) {
    snprintf(key, sizeof(key), "k%d", i);
    t.touch(key);
  }
  EXPECT_EQ(t.count(), recent::LedgerTable::kCapacity);
  EXPECT_EQ(t.stampOf("k0"), 0u);
  EXPECT_EQ(t.stampOf("k2"), 0u);
  EXPECT_NE(t.stampOf("k3"), 0u);
}

TEST(RecentLedger, SerializeRoundTrip) {
  recent::LedgerTable t;
  t.touch("one");
  t.touchBookIfNew("/book.epub");
  uint8_t buf[recent::LedgerTable::kMaxBytes];
  const size_t n = t.serialize(buf, sizeof(buf));
  ASSERT_GT(n, 0u);
  recent::LedgerTable u;
  ASSERT_TRUE(u.parse(buf, n));
  EXPECT_EQ(u.stampOf("one"), t.stampOf("one"));
  EXPECT_FALSE(u.touchBookIfNew("/book.epub"));  // lastBook survives
  EXPECT_GT(u.touch("two"), t.stampOf("/book.epub"));  // the counter goes on
  EXPECT_FALSE(u.parse(buf, 5));
}

// --- settings screens -------------------------------------------------------------------------------------------

namespace {
settings::PageRow row(const int h, const bool starts) { return settings::PageRow{h, 36, starts}; }
}  // namespace

TEST(Paginate, OneScreenWhenEverythingFits) {
  const settings::PageRow rows[] = {row(54, true), row(54, false), row(54, false), row(60, true)};
  int starts[4];
  EXPECT_EQ(settings::paginate(rows, 4, 121, 121, 792, 742, starts, 4), 1);
  EXPECT_EQ(starts[0], 0);
}

TEST(Paginate, SplitsAndRepeatsTheLabel) {
  // Reader: preview to 217, then 3 sections of 50-px rows (6 + 3 + 5 rows).
  settings::PageRow rows[14];
  for (int i = 0; i < 14; ++i) rows[i] = row(50, i == 0 || i == 6 || i == 9);
  int starts[4];
  const int screens = settings::paginate(rows, 14, 217, 121, 792, 742, starts, 4);
  ASSERT_EQ(screens, 2);
  // Screen 1: 217 + 36 + 6*50 = 553; + 36 + 3*50 = 739 (fits 742); the next section's label + row does not.
  EXPECT_EQ(starts[1], 9);
  // Even: Text alone (to 553), Page and More on the next (121 + 36 + 150 + 36 + 250 = 593), not 739 and 407.
  ASSERT_EQ(settings::paginate(rows, 14, 217, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 6);
}

TEST(Paginate, ContinuedSectionCountsItsLabelAgain) {
  settings::PageRow rows[20];
  for (int i = 0; i < 20; ++i) rows[i] = row(50, i == 0);
  int starts[4];
  const int screens = settings::paginate(rows, 20, 121, 121, 792, 742, starts, 4);
  ASSERT_EQ(screens, 2);
  // (742 - 121 - 36) / 50 = 11 rows on the first screen; the second carries the label again.
  EXPECT_EQ(starts[1], 11);
}

TEST(Paginate, LabelNeverEndsAScreen) {
  // Row 10 starts a section: label + row must fit together, or both move.
  settings::PageRow rows[12];
  for (int i = 0; i < 12; ++i) rows[i] = row(50, i == 0 || i == 10);
  int starts[4];
  // 121 + 36 + 10*50 = 657; + 36 + 50 = 743 > 742: row 10 starts screen 2.
  ASSERT_EQ(settings::paginate(rows, 12, 121, 121, 792, 742, starts, 4), 2);
  EXPECT_EQ(starts[1], 10);
}

TEST(Paginate, HugeRowGetsItsOwnScreen) {
  const settings::PageRow rows[] = {row(50, true), row(900, false), row(50, false)};
  int starts[4];
  const int screens = settings::paginate(rows, 3, 121, 121, 792, 742, starts, 4);
  EXPECT_EQ(screens, 3);
  EXPECT_EQ(starts[1], 1);
  EXPECT_EQ(starts[2], 2);
}

TEST(Paginate, NoRows) {
  int starts[2] = {-1, -1};
  EXPECT_EQ(settings::paginate(nullptr, 0, 121, 121, 792, 742, starts, 2), 1);
  EXPECT_EQ(starts[0], 0);
}

TEST(Paginate, KeepTwoMovesASectionsLoneFirstRow) {
  // 9 rows, then a section of 4: 121 + 36 + 450 = 607; + 36 + 50 = 693 fits; its second row (743) does not.
  settings::PageRow rows[13];
  for (int i = 0; i < 13; ++i) rows[i] = row(50, i == 0 || i == 9);
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4), 2);
  EXPECT_EQ(starts[1], 10);  // keep 1: the section's first row stays alone at the foot
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4, 2), 2);
  EXPECT_EQ(starts[1], 9);  // keep 2: the whole section goes to the next screen
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 9);  // even, keep 1: between the sections (607 and 357, not 693 and 307)
}

TEST(Paginate, KeepTwoCarriesAnotherRowWithALoneLastRow) {
  // One section of 12 rows, then another: 11 rows fit (707), the 12th (757) does not.
  settings::PageRow rows[14];
  for (int i = 0; i < 14; ++i) rows[i] = row(50, i == 0 || i == 12);
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 14, 121, 121, 792, 742, starts, 4), 2);
  EXPECT_EQ(starts[1], 11);
  ASSERT_EQ(settings::paginate(rows, 14, 121, 121, 792, 742, starts, 4, 2), 2);
  EXPECT_EQ(starts[1], 10);  // the last two rows go on together
}

TEST(Paginate, KeepTwoMovesAShortSectionWhole) {
  // 8 rows, then a section of 3 that would split 2 + 1 (Device info's Storage), then 2 more: it moves whole.
  settings::PageRow rows[13];
  for (int i = 0; i < 13; ++i) rows[i] = row(50, i == 0 || i == 8 || i == 11);
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4), 2);
  EXPECT_EQ(starts[1], 10);
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4, 2), 2);
  EXPECT_EQ(starts[1], 8);
  ASSERT_EQ(settings::paginate(rows, 13, 121, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 8);  // even, keep 1: the break between the sections too
}

// Settings > System before 7b2 at 480x800: Device (4 rows), Clock (3), About (the 190 px card). Filling gave Device and
// Clock, then the card alone (577 and 347); even gives Device, then Clock and About (373 and 551).
TEST(Paginate, EvenScreensInsteadOfAStub) {
  const settings::PageRow rows[] = {row(54, true), row(54, false), row(54, false), row(54, false),
                                    row(54, true), row(60, false), row(54, false), row(190, true)};
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 8, 121, 121, 792, 742, starts, 4), 2);
  EXPECT_EQ(starts[1], 7);  // filling
  ASSERT_EQ(settings::paginate(rows, 8, 121, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 4);
}

// Never more screens than filling them takes: three sections that fill two screens stay on two, however uneven.
TEST(Paginate, NeverMoreScreensThanFilling) {
  settings::PageRow rows[15];
  for (int i = 0; i < 15; ++i) rows[i] = row(50, i == 0 || i == 11 || i == 13);
  int starts[4];
  // Filling: 11 rows (to 707), then 4 (to 393). Any section break before 11 would need a third screen.
  ASSERT_EQ(settings::paginate(rows, 15, 121, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 11);
}

// A section longer than a screen keeps the break filling gives it (with keep's rule), and the screens after it are
// still even.
TEST(Paginate, ALongSectionKeepsItsBreak) {
  settings::PageRow rows[16];
  for (int i = 0; i < 16; ++i) rows[i] = row(50, i == 0 || i == 14);
  int starts[4];
  // One section of 14 rows (11 fit), then one of 2: filling breaks inside the first at 11.
  ASSERT_EQ(settings::paginate(rows, 16, 121, 121, 792, 742, starts, 4, 1, true), 2);
  EXPECT_EQ(starts[1], 11);
  ASSERT_EQ(settings::paginate(rows, 16, 121, 121, 792, 742, starts, 4, 2, true), 2);
  EXPECT_EQ(starts[1], 11);  // three of the section go on, so keep 2 leaves it
}

// Three screens: a break no section break can replace stays, and the later ones move to section breaks.
TEST(Paginate, ThreeEvenScreens) {
  // Sections of 6, 6, 6, 4 rows: filling takes rows 0-9 (to 693), 10-19 (to 729) and 20-21, the last section split.
  settings::PageRow rows[22];
  for (int i = 0; i < 22; ++i) rows[i] = row(50, i == 0 || i == 6 || i == 12 || i == 18);
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 22, 121, 121, 792, 742, starts, 4), 3);
  EXPECT_EQ(starts[2], 20);  // filling splits the last section
  ASSERT_EQ(settings::paginate(rows, 22, 121, 121, 792, 742, starts, 4, 1, true), 3);
  // Nothing with three screens ends the first one higher than 693 (the first two sections alone need a third
  // screen after them), so its break stays; the second screen ends at the last section's start (593) and the last
  // section is whole on the third (357).
  EXPECT_EQ(starts[1], 10);
  EXPECT_EQ(starts[2], 18);
}

TEST(Paginate, KeepTwoLeavesABreakBetweenSections) {
  settings::PageRow rows[12];
  for (int i = 0; i < 12; ++i) rows[i] = row(50, i == 0 || i == 10);
  int starts[4];
  ASSERT_EQ(settings::paginate(rows, 12, 121, 121, 792, 742, starts, 4, 2), 2);
  EXPECT_EQ(starts[1], 10);
}

// --- Settings > Audio card ----------------------------------------------------------------------------------------

namespace {
audio::LeLinkStatus linkStatus(const audio::LeBudState left, const audio::LeBudState right) {
  audio::LeLinkStatus st;
  st.available = true;
  st.radio = true;
  snprintf(st.name, sizeof(st.name), "Zen Air Plus");
  st.saved = true;  // a chosen device
  st.bud[0].state = left;
  st.bud[0].rank = 1;
  st.bud[0].volumeSet = true;
  st.bud[1].state = right;
  st.bud[1].rank = 2;
  st.bud[1].volumeSet = true;
  return st;
}
}  // namespace

TEST(AudioCard, BothPlaying) {
  const auto c = settings::describeEarbuds(linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Streaming));
  EXPECT_TRUE(c.status == settings::CardStatus::Connected);
  EXPECT_TRUE(c.button == settings::CardButton::Disconnect);
  EXPECT_TRUE(c.showSides);
  EXPECT_TRUE(c.left == audio::LeBudWord::Playing);
  EXPECT_TRUE(c.right == audio::LeBudWord::Playing);
  EXPECT_TRUE(c.leftDot);
  EXPECT_TRUE(c.rightDot);
}

TEST(AudioCard, OnlyRightConnected) {
  const auto c = settings::describeEarbuds(linkStatus(audio::LeBudState::Absent, audio::LeBudState::Connected));
  EXPECT_TRUE(c.status == settings::CardStatus::OneSide);
  EXPECT_TRUE(c.button == settings::CardButton::Disconnect);
  EXPECT_FALSE(c.leftDot);
  EXPECT_TRUE(c.rightDot);
}

// 6q: one earbud connected; the card's status says what the other one is doing.
TEST(AudioCard, TheOtherEarbudStillComingIsConnecting) {
  auto c = settings::describeEarbuds(linkStatus(audio::LeBudState::Connected, audio::LeBudState::Searching));
  EXPECT_TRUE(c.status == settings::CardStatus::OneSide);
  EXPECT_TRUE(c.other == settings::OtherBud::Connecting);
  EXPECT_TRUE(c.otherIsRight);
  c = settings::describeEarbuds(linkStatus(audio::LeBudState::Configuring, audio::LeBudState::Streaming));
  EXPECT_TRUE(c.other == settings::OtherBud::Connecting);
  EXPECT_FALSE(c.otherIsRight);  // the left one is the one still coming
  EXPECT_TRUE(c.rightDot);
  EXPECT_FALSE(c.leftDot);
}

TEST(AudioCard, AnEarbudTheScanNeverSawIsNotFound) {
  auto st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Failed);
  st.bud[1].notSeen = true;  // the radio link's per-bud scan ended without a candidate (round 13: its own field)
  snprintf(st.bud[1].detail, sizeof(st.bud[1].detail), "not found");
  auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::OneSide);
  EXPECT_TRUE(c.other == settings::OtherBud::NotFound);
  EXPECT_TRUE(c.otherIsRight);
  // A reconnect that gave up on it says the same.
  st = linkStatus(audio::LeBudState::Connected, audio::LeBudState::Absent);
  st.reconnect = audio::LeReconnect::GaveUp;
  c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.other == settings::OtherBud::NotFound);
}

// Round 13: the field decides, not the link's English reason: the same words without it are a failure, and a field
// that is set says "not found" whatever the reason reads.
TEST(AudioCard, TheLinksNotSeenFieldDecidesNotTheReasonText) {
  auto st = linkStatus(audio::LeBudState::Connected, audio::LeBudState::Failed);
  snprintf(st.bud[1].detail, sizeof(st.bud[1].detail), "not found");
  EXPECT_TRUE(settings::describeEarbuds(st).other == settings::OtherBud::Failed);
  st.bud[1].notSeen = true;
  snprintf(st.bud[1].detail, sizeof(st.bud[1].detail), "%s", "");
  EXPECT_TRUE(settings::describeEarbuds(st).other == settings::OtherBud::NotFound);
  // Only while it is Failed: a bud that came back is not "not found" whatever the field held.
  st.bud[1].state = audio::LeBudState::Connecting;
  EXPECT_TRUE(settings::describeEarbuds(st).other == settings::OtherBud::Connecting);
}

TEST(AudioCard, AnEarbudSeenThenFailedCouldNotConnect) {
  for (const char* why : {"connection failed", "pairing failed", "not in pairing mode", "dropped"}) {
    auto st = linkStatus(audio::LeBudState::Connected, audio::LeBudState::Failed);
    snprintf(st.bud[1].detail, sizeof(st.bud[1].detail), "%s", why);
    const auto c = settings::describeEarbuds(st);
    EXPECT_TRUE(c.other == settings::OtherBud::Failed);
  }
}

TEST(AudioCard, BothConnectedOrNothingTriedAddsNothing) {
  EXPECT_TRUE(settings::describeEarbuds(linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Streaming)).other ==
              settings::OtherBud::None);
  // One connected, the other not being tried and nothing said about it: "Connected" alone.
  EXPECT_TRUE(settings::describeEarbuds(linkStatus(audio::LeBudState::Connected, audio::LeBudState::Absent)).other ==
              settings::OtherBud::None);
  // A single device has no other earbud.
  auto st = linkStatus(audio::LeBudState::Connected, audio::LeBudState::Absent);
  st.single = true;
  EXPECT_TRUE(settings::describeEarbuds(st).other == settings::OtherBud::None);
}

TEST(AudioCard, LookingOffersCancel) {
  const auto c = settings::describeEarbuds(linkStatus(audio::LeBudState::Searching, audio::LeBudState::Searching));
  EXPECT_TRUE(c.status == settings::CardStatus::Looking);
  EXPECT_TRUE(c.button == settings::CardButton::Cancel);
  EXPECT_TRUE(c.left == audio::LeBudWord::Searching);
}

TEST(AudioCard, NothingConnectedOffersConnect) {
  const auto c = settings::describeEarbuds(linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent));
  EXPECT_TRUE(c.status == settings::CardStatus::NotConnected);
  EXPECT_TRUE(c.button == settings::CardButton::Connect);
  EXPECT_FALSE(c.showSides);
  EXPECT_TRUE(c.forgettable);
}

TEST(AudioCard, WifiHoldsTheRadio) {
  auto st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  st.wifi = true;
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::WifiOff);
  EXPECT_TRUE(c.button == settings::CardButton::None);
  EXPECT_FALSE(c.forgettable);
}

// 5i: a radio that would not start keeps Connect (the card shows the link's own reason, not a restart instruction).
TEST(AudioCard, ARadioThatWouldNotStartKeepsConnect) {
  auto st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  st.available = false;
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::Unavailable);
  EXPECT_TRUE(c.button == settings::CardButton::Connect);
  EXPECT_TRUE(c.forgettable);
}

TEST(AudioCard, SingleDeviceHasNoSides) {
  auto st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Absent);
  st.single = true;
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::Connected);
  EXPECT_FALSE(c.showSides);
}

TEST(AudioCard, ReconnectGaveUp) {
  auto st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  st.reconnect = audio::LeReconnect::GaveUp;
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::NotFound);
  EXPECT_TRUE(c.button == settings::CardButton::Connect);
  EXPECT_TRUE(c.left == audio::LeBudWord::NotFound);
}

// Build 6: nothing chosen - the card leads to the device list, and there is nothing to forget.
TEST(AudioCard, NothingChosenOffersTheList) {
  audio::LeLinkStatus st;
  st.available = true;
  st.radio = true;
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::NotConnected);
  EXPECT_TRUE(c.button == settings::CardButton::Find);
  EXPECT_FALSE(c.forgettable);
  EXPECT_FALSE(c.showSides);
}

// Build 6: a device the reader cannot use says why in a few words; not while it is connected or being tried.
TEST(AudioCard, AnUnusableDeviceSaysWhy) {
  auto st = linkStatus(audio::LeBudState::Failed, audio::LeBudState::Absent);
  st.refusal = audio::LeRefusal::No48k;
  auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.status == settings::CardStatus::Failed);
  EXPECT_TRUE(c.refusal == audio::LeRefusal::No48k);
  EXPECT_TRUE(c.button == settings::CardButton::Connect);
  st.refusal = audio::LeRefusal::Passkey;
  c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.refusal == audio::LeRefusal::Passkey);
  st = linkStatus(audio::LeBudState::Searching, audio::LeBudState::Absent);
  st.refusal = audio::LeRefusal::No48k;
  EXPECT_TRUE(settings::describeEarbuds(st).refusal == audio::LeRefusal::None);
  st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Streaming);
  st.refusal = audio::LeRefusal::Passkey;
  EXPECT_TRUE(settings::describeEarbuds(st).refusal == audio::LeRefusal::None);
}

// Build 6: left and right on the card follow what each device reports, not its place in the set.
TEST(AudioCard, SidesFollowTheDevicesOwnReport) {
  auto st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Absent);
  st.bud[0].side = 2;  // the set's rank 1 is its right earbud
  const auto c = settings::describeEarbuds(st);
  EXPECT_TRUE(c.right == audio::LeBudWord::Playing);
  EXPECT_TRUE(c.left == audio::LeBudWord::NotConnected);
  EXPECT_TRUE(c.rightDot);
  EXPECT_FALSE(c.leftDot);
}

// 6c: Wired USB chosen - the card is greyed: no button, no sides, no reason line; Forget stays for a chosen device.
TEST(AudioCard, WiredOutputGreysTheCard) {
  auto st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  auto c = settings::describeEarbuds(st, true);
  EXPECT_TRUE(c.wired);
  EXPECT_TRUE(c.button == settings::CardButton::None);
  EXPECT_FALSE(c.showSides);
  EXPECT_TRUE(c.forgettable);
  // Whatever the link says meanwhile, nothing on the card connects.
  st = linkStatus(audio::LeBudState::Failed, audio::LeBudState::Absent);
  st.refusal = audio::LeRefusal::No48k;
  c = settings::describeEarbuds(st, true);
  EXPECT_TRUE(c.button == settings::CardButton::None);
  EXPECT_TRUE(c.refusal == audio::LeRefusal::None);
  st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Streaming);
  c = settings::describeEarbuds(st, true);
  EXPECT_TRUE(c.button == settings::CardButton::None);
  EXPECT_FALSE(c.showSides);
  st.available = false;  // the radio would not start: no Connect to try again with either
  EXPECT_TRUE(settings::describeEarbuds(st, true).button == settings::CardButton::None);
  // Nothing chosen: no way to the list from the card, nothing to forget.
  audio::LeLinkStatus none;
  none.available = true;
  none.radio = true;
  c = settings::describeEarbuds(none, true);
  EXPECT_TRUE(c.button == settings::CardButton::None);
  EXPECT_FALSE(c.forgettable);
  // Wi-Fi holding the radio still takes Forget away.
  st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  st.wifi = true;
  EXPECT_FALSE(settings::describeEarbuds(st, true).forgettable);
  // Back on the earbuds: the card as before.
  st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  c = settings::describeEarbuds(st, false);
  EXPECT_FALSE(c.wired);
  EXPECT_TRUE(c.button == settings::CardButton::Connect);
}

// Build 6: the device list's rows.
TEST(AudioDevices, TagsAndTheSavedPart) {
  audio::LeDevice d[4];
  d[0].chosen = true;
  d[0].saved = true;
  d[0].pair = true;
  d[1].saved = true;
  d[2].pair = true;
  d[2].nearby = true;
  d[3].nearby = true;
  EXPECT_TRUE(settings::deviceTag(d[0]) == settings::DeviceTag::Selected);
  EXPECT_TRUE(settings::deviceTag(d[1]) == settings::DeviceTag::Saved);
  EXPECT_TRUE(settings::deviceTag(d[2]) == settings::DeviceTag::Earbuds);
  EXPECT_TRUE(settings::deviceTag(d[3]) == settings::DeviceTag::None);
  EXPECT_EQ(settings::savedRows(d, 4), 2);
  EXPECT_EQ(settings::savedRows(d + 2, 2), 0);
  EXPECT_EQ(settings::savedRows(d, 0), 0);
}

TEST(AudioSummary, Kinds) {
  auto st = linkStatus(audio::LeBudState::Streaming, audio::LeBudState::Streaming);
  EXPECT_TRUE(settings::summarizeAudio(false, &st) == settings::AudioSummary::Wired);
  EXPECT_TRUE(settings::summarizeAudio(true, &st) == settings::AudioSummary::EarbudsConnected);
  st = linkStatus(audio::LeBudState::Connecting, audio::LeBudState::Absent);
  EXPECT_TRUE(settings::summarizeAudio(true, &st) == settings::AudioSummary::EarbudsLooking);
  st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  EXPECT_TRUE(settings::summarizeAudio(true, &st) == settings::AudioSummary::EarbudsNotConnected);
  st.wifi = true;
  EXPECT_TRUE(settings::summarizeAudio(true, &st) == settings::AudioSummary::EarbudsOff);
  EXPECT_TRUE(settings::summarizeAudio(true, nullptr) == settings::AudioSummary::Wired);
}

// 6p: the players' "not connected" note and the audio sleep screen name the device as the Settings root does.
TEST(AudioSummary, TheDeviceIsNamedByWhatItIs) {
  auto st = linkStatus(audio::LeBudState::Absent, audio::LeBudState::Absent);
  EXPECT_TRUE(settings::leNaming(st) == settings::LeNaming::Pair);  // "Earbuds not connected", "Earbuds"
  st.single = true;
  EXPECT_TRUE(settings::leNaming(st) == settings::LeNaming::Device);  // "Zen Air Plus not connected"
  // Connected or not, the naming is the same.
  st.bud[0].state = audio::LeBudState::Streaming;
  EXPECT_TRUE(settings::leNaming(st) == settings::LeNaming::Device);
  // Nothing chosen (the link names none), or no link: LE Audio.
  st.name[0] = '\0';
  EXPECT_TRUE(settings::leNaming(st) == settings::LeNaming::LeAudio);
  EXPECT_TRUE(settings::leNaming(audio::LeLinkStatus{}) == settings::LeNaming::LeAudio);
}

// --- The Tiles Home layout (CfTilesLayout.cpp) -----------------------------------------------------------------

namespace tiles = cf::home::tiles;

namespace {
tiles::Layout layoutOf(std::initializer_list<tiles::Entry> entries) {
  tiles::Layout l;
  for (const tiles::Entry& e : entries) l.e[l.count++] = e;
  return l;
}
// A kind by the number a saved layout holds.
tiles::Kind saved(const int number) { return static_cast<tiles::Kind>(number); }
}  // namespace

// The numbers saved layouts hold never change.
TEST(TilesLayout, SavedNumbersStay) {
  EXPECT_EQ(static_cast<int>(tiles::Kind::Books), 1);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Settings), 6);
  EXPECT_EQ(static_cast<int>(tiles::Kind::DateTime), 20);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Todo), 24);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Weather), 26);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Moon), 29);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Sign), 30);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Stop1), 31);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Stop2), 32);
  EXPECT_EQ(static_cast<int>(tiles::Kind::Calendar), 34);  // 33 was Your reading
}

// A layout saved by the build before this one, with the Sun (27), Air and UV (28) and Your reading (33) widgets:
// it loads without them, and everything else keeps its place and size.
TEST(TilesLayout, RetiredWidgetsAreDropped) {
  tiles::Layout l = layoutOf({{tiles::Kind::Books, tiles::Size::Small},
                              {saved(27), tiles::Size::Wide},
                              {tiles::Kind::Weather, tiles::Size::Large},
                              {saved(28), tiles::Size::Small},
                              {tiles::Kind::More, tiles::Size::Small},
                              {saved(33), tiles::Size::Large},
                              {tiles::Kind::Settings, tiles::Size::Small},
                              {tiles::Kind::Sign, tiles::Size::Wide}});
  tiles::repair(l);
  ASSERT_EQ(l.count, 5);
  EXPECT_EQ(l.e[0].kind, tiles::Kind::Books);
  EXPECT_EQ(l.e[1].kind, tiles::Kind::Weather);
  EXPECT_EQ(l.e[1].size, tiles::Size::Large);
  EXPECT_EQ(l.e[2].kind, tiles::Kind::More);
  EXPECT_EQ(l.e[3].kind, tiles::Kind::Settings);
  EXPECT_EQ(l.e[4].kind, tiles::Kind::Sign);
  EXPECT_EQ(l.e[4].size, tiles::Size::Wide);
}

TEST(TilesLayout, RetiredWidgetsAreNotOffered) {
  tiles::Kind kinds[32];
  const int n = tiles::allKinds(kinds, 32);
  EXPECT_EQ(n, 18);
  for (int i = 0; i < n; ++i) {
    const int number = static_cast<int>(kinds[i]);
    EXPECT_NE(number, 27);
    EXPECT_NE(number, 28);
    EXPECT_NE(number, 33);
  }
}

// The Calendar tile can be chosen wherever tiles are: it is offered, in all three sizes, kept by repair() at the
// size it was saved, and marked as one whose data comes over Wi-Fi.
TEST(TilesLayout, TheCalendarTileIsOfferedInThreeSizes) {
  tiles::Kind kinds[32];
  const int n = tiles::allKinds(kinds, 32);
  bool offered = false;
  for (int i = 0; i < n; ++i) offered = offered || kinds[i] == tiles::Kind::Calendar;
  EXPECT_TRUE(offered);
  const uint8_t all = static_cast<uint8_t>(tiles::Size::Small) | static_cast<uint8_t>(tiles::Size::Wide) |
                      static_cast<uint8_t>(tiles::Size::Large);
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Calendar), all);
  EXPECT_TRUE(tiles::isWidget(tiles::Kind::Calendar));
  EXPECT_TRUE(tiles::needsWifi(tiles::Kind::Calendar));
  tiles::Layout l = layoutOf({{tiles::Kind::Calendar, tiles::Size::Large},
                              {tiles::Kind::More, tiles::Size::Small},
                              {tiles::Kind::Settings, tiles::Size::Small}});
  tiles::repair(l);
  ASSERT_EQ(l.count, 3);
  EXPECT_EQ(l.e[0].kind, tiles::Kind::Calendar);
  EXPECT_EQ(l.e[0].size, tiles::Size::Large);
  tiles::Placed placed[tiles::kMaxEntries];
  ASSERT_EQ(tiles::place(l, 100, placed, tiles::kMaxEntries, tiles::kGridW), 3);
  EXPECT_EQ(placed[0].w, tiles::kGridW);
  EXPECT_EQ(placed[0].h, 2 * tiles::kTileH + tiles::kGap);
}

TEST(TilesLayout, RepairPutsMoreAndSettingsBackAndFixesSizes) {
  // Unknown kinds go, a section saved Wide becomes Small, a size that is no size becomes Small.
  tiles::Layout l = layoutOf({{tiles::Kind::Books, tiles::Size::Wide},
                              {saved(99), tiles::Size::Small},
                              {tiles::Kind::Todo, static_cast<tiles::Size>(3)},
                              {tiles::Kind::Focus, tiles::Size::Large}});
  tiles::repair(l);
  ASSERT_EQ(l.count, 5);
  EXPECT_EQ(l.e[0].size, tiles::Size::Small);
  EXPECT_EQ(l.e[1].kind, tiles::Kind::Todo);
  EXPECT_EQ(l.e[1].size, tiles::Size::Small);
  EXPECT_EQ(l.e[2].kind, tiles::Kind::Focus);
  EXPECT_EQ(l.e[2].size, tiles::Size::Small);
  EXPECT_EQ(l.e[3].kind, tiles::Kind::More);
  EXPECT_EQ(l.e[4].kind, tiles::Kind::Settings);

  // A count past the list is not read past it.
  tiles::Layout big;
  tiles::defaults(big);
  big.count = 200;
  tiles::repair(big);
  EXPECT_LE(big.count, tiles::kMaxEntries);

  // A full layout without them still gets More and Settings, in the last places.
  tiles::Layout full;
  for (int i = 0; i < tiles::kMaxEntries; ++i) full.e[full.count++] = {tiles::Kind::Books, tiles::Size::Small};
  tiles::repair(full);
  ASSERT_EQ(full.count, tiles::kMaxEntries);
  EXPECT_EQ(full.e[tiles::kMaxEntries - 2].kind, tiles::Kind::More);
  EXPECT_EQ(full.e[tiles::kMaxEntries - 1].kind, tiles::Kind::Settings);
  // Full, with Settings there and More missing: Settings keeps its place, the last other tile gives way.
  tiles::Layout nine;
  for (int i = 0; i < tiles::kMaxEntries - 1; ++i) nine.e[nine.count++] = {tiles::Kind::Music, tiles::Size::Small};
  nine.e[nine.count++] = {tiles::Kind::Settings, tiles::Size::Small};
  tiles::repair(nine);
  ASSERT_EQ(nine.count, tiles::kMaxEntries);
  EXPECT_EQ(nine.e[tiles::kMaxEntries - 2].kind, tiles::Kind::Settings);
  EXPECT_EQ(nine.e[tiles::kMaxEntries - 1].kind, tiles::Kind::More);
}

TEST(TilesLayout, SizesAndWifi) {
  const uint8_t all = static_cast<uint8_t>(tiles::Size::Small) | static_cast<uint8_t>(tiles::Size::Wide) |
                      static_cast<uint8_t>(tiles::Size::Large);
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Weather), all);
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Todo), all);
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Moon), all);
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Sign), all);  // Horoscope has a Large tile now
  EXPECT_EQ(tiles::sizesFor(tiles::Kind::Books), static_cast<uint8_t>(tiles::Size::Small));
  EXPECT_TRUE(tiles::needsWifi(tiles::Kind::Weather));
  EXPECT_TRUE(tiles::needsWifi(tiles::Kind::Stop1));
  EXPECT_TRUE(tiles::needsWifi(tiles::Kind::Sign));  // 6c: the horoscope is the fetched personal reading alone
  EXPECT_FALSE(tiles::needsWifi(tiles::Kind::Moon));
}

TEST(TilesLayout, PlacesTheDefaultSixAndALargeTile) {
  tiles::Layout l;
  tiles::defaults(l);
  l.e[l.count++] = {tiles::Kind::Weather, tiles::Size::Large};
  EXPECT_EQ(tiles::cellsUsed(l), 10);
  tiles::Placed placed[tiles::kMaxEntries];
  ASSERT_EQ(tiles::place(l, 194, placed, tiles::kMaxEntries, tiles::kGridW), 7);
  EXPECT_EQ(placed[0].x, 32);
  EXPECT_EQ(placed[0].y, 194);
  EXPECT_EQ(placed[0].w, 203);
  EXPECT_EQ(placed[0].h, 98);
  EXPECT_EQ(placed[1].x, 32 + 203 + 10);
  EXPECT_EQ(placed[2].y, 194 + 108);
  // The Large tile: full width, two rows and the gap between them, as the mock-up's 416 x 206.
  EXPECT_EQ(placed[6].x, 32);
  EXPECT_EQ(placed[6].y, 194 + 3 * 108);
  EXPECT_EQ(placed[6].w, 416);
  EXPECT_EQ(placed[6].h, 206);
  // A full-width tile after one Small tile starts its own row; what does not fit the five rows is left out.
  tiles::Layout odd = layoutOf({{tiles::Kind::Books, tiles::Size::Small},
                                {tiles::Kind::Todo, tiles::Size::Large},
                                {tiles::Kind::Moon, tiles::Size::Large},
                                {tiles::Kind::Weather, tiles::Size::Large}});
  ASSERT_EQ(tiles::place(odd, 0, placed, tiles::kMaxEntries, tiles::kGridW), 3);
  EXPECT_EQ(placed[1].y, 108);
  EXPECT_EQ(placed[2].y, 3 * 108);
}

TEST(TilesLayout, TheGridFollowsAWiderScreen) {
  // 552 px wide (EEGO A4): the same 32 px sides and 10 px gap, wider columns.
  tiles::Layout l;
  tiles::defaults(l);
  l.e[l.count++] = {tiles::Kind::Weather, tiles::Size::Large};
  tiles::Placed placed[tiles::kMaxEntries];
  ASSERT_EQ(tiles::place(l, 194, placed, tiles::kMaxEntries, 552 - 2 * tiles::kGridX), 7);
  EXPECT_EQ(placed[0].x, 32);
  EXPECT_EQ(placed[0].w, 239);
  EXPECT_EQ(placed[1].x, 32 + 239 + 10);
  EXPECT_EQ(placed[1].x + placed[1].w, 552 - 32);
  EXPECT_EQ(placed[6].w, 488);
  EXPECT_EQ(placed[6].h, 206);
}

TEST(TilesLayout, TallerRowsOnALargerScreensHome) {
  // 540 x 960 (scale 1.2): rows of 118 with 12 between, from y 233; the columns run the screen's width.
  tiles::Layout l;
  tiles::defaults(l);
  l.e[l.count++] = {tiles::Kind::Weather, tiles::Size::Large};
  tiles::Placed placed[tiles::kMaxEntries];
  ASSERT_EQ(tiles::place(l, 233, placed, tiles::kMaxEntries, 540 - 2 * tiles::kGridX, 118, 12), 7);
  EXPECT_EQ(placed[0].x, 32);
  EXPECT_EQ(placed[0].w, 232);
  EXPECT_EQ(placed[0].h, 118);
  EXPECT_EQ(placed[0].cellH, 118);
  EXPECT_EQ(placed[1].x, 32 + 232 + 12);
  EXPECT_EQ(placed[2].y, 233 + 130);
  EXPECT_EQ(placed[6].y, 233 + 3 * 130);
  EXPECT_EQ(placed[6].h, 2 * 118 + 12);
  // The fifth row ends 89 px over the bottom edge (the Picco's 76, scaled), clear of the now-playing bar at 894.
  EXPECT_EQ(placed[6].y + placed[6].h, 871);
  // The Picco's grid keeps its 98 px rows.
  ASSERT_EQ(tiles::place(l, 194, placed, tiles::kMaxEntries, tiles::kGridW), 7);
  EXPECT_EQ(placed[0].cellH, 98);
}

// --- Home's scale on a larger screen (CfScale.h) ------------------------------------------------------------------

TEST(HomeScale, ThePiccoAndTheShortScreenAreNotScaled) {
  const std::pair<int, int> sizes[] = {{480, 800}, {552, 768}, {480, 780}, {600, 800}};
  for (const auto& wh : sizes) {
    const ui::Scale s = ui::scaleFor(wh.first, wh.second);
    EXPECT_EQ(s.milli, 1000);
    EXPECT_EQ(s.fontStep, 0);
    EXPECT_FALSE(s.scaled());
  }
  // At 1 every measure is itself.
  const ui::Scale one;
  for (int v = 0; v <= 1000; ++v) EXPECT_EQ(one.px(v), v);
  EXPECT_EQ(one.px(-3), -3);
}

TEST(HomeScale, TallScreenGrowsByItsHeightWithTextOneSizeUp) {
  const ui::Scale s = ui::scaleFor(540, 960);
  EXPECT_EQ(s.milli, 1200);
  EXPECT_EQ(s.fontStep, 1);
  EXPECT_EQ(s.px(232), 278);  // the carousel
  EXPECT_EQ(s.px(353), 424);  // the rule under the title
  EXPECT_EQ(s.px(408), 490);  // the quick panel over Home
  EXPECT_EQ(s.px(98), 118);   // a tile
  EXPECT_EQ(s.px(-10), -12);
  // A tall, narrow screen is held to its width; under 1.1 the text keeps its size.
  const ui::Scale narrow = ui::scaleFor(480, 960);
  EXPECT_EQ(narrow.milli, 1050);
  EXPECT_EQ(narrow.fontStep, 0);
  // Steps of 0.05, rounded down.
  EXPECT_EQ(ui::scaleFor(600, 1000).milli, 1250);
  EXPECT_EQ(ui::scaleFor(600, 1030).milli, 1250);
}

// --- The Index Home's shortcuts (CfIndexShortcuts.cpp) ---------------------------------------------------------

namespace ix = cf::home::index;

TEST(TilesLayout, PodcastsTilePagesAndTexts) {
  using namespace cf::home::tiles;
  // One page per new episode, newest first, four at most; none still leaves the one page that says so.
  EXPECT_EQ(episodePages(0), 1);
  EXPECT_EQ(episodePages(1), 1);
  EXPECT_EQ(episodePages(3), 3);
  EXPECT_EQ(episodePages(40), kEpisodePages);
  EXPECT_EQ(sizesFor(Kind::NewEpisodes), static_cast<uint8_t>(Size::Small) | static_cast<uint8_t>(Size::Wide));
  EXPECT_EQ(static_cast<int>(Kind::NewEpisodes), 22);  // the saved number stays with the new name

  char out[32];
  durationText(0, "%d min", "%d h %d min", out, sizeof(out));
  EXPECT_STREQ(out, "");  // unknown: left out
  durationText(20, "%d min", "%d h %d min", out, sizeof(out));
  EXPECT_STREQ(out, "1 min");
  durationText(42 * 60 + 29, "%d min", "%d h %d min", out, sizeof(out));
  EXPECT_STREQ(out, "42 min");
  durationText(59 * 60 + 45, "%d min", "%d h %d min", out, sizeof(out));
  EXPECT_STREQ(out, "1 h 0 min");
  durationText(3900, "%d min", "%d h %d min", out, sizeof(out));
  EXPECT_STREQ(out, "1 h 5 min");

  char meta[64];
  joinParts("The Daily", "25 Nov", "31 min", meta, sizeof(meta));
  EXPECT_STREQ(meta, "The Daily \xC2\xB7 25 Nov \xC2\xB7 31 min");
  joinParts("The Daily", "", "31 min", meta, sizeof(meta));
  EXPECT_STREQ(meta, "The Daily \xC2\xB7 31 min");
  joinParts("", "25 Nov", nullptr, meta, sizeof(meta));
  EXPECT_STREQ(meta, "25 Nov");
  joinParts("", "", "", meta, sizeof(meta));
  EXPECT_STREQ(meta, "");
  // Too long for the buffer: cut, still terminated.
  char tiny[12];
  joinParts("A long show name", "25 Nov", "31 min", tiny, sizeof(tiny));
  EXPECT_EQ(strlen(tiny), 11u);
}

TEST(WeatherPages, PagesAndTurning) {
  using namespace cf::home::wxpages;
  EXPECT_EQ(pageCount(true), 4);
  EXPECT_EQ(pageCount(false), 1);  // nothing fetched: the one page that says so
  // A sideways swipe stops at the ends.
  EXPECT_EQ(turn(0, 4, 1), 1);
  EXPECT_EQ(turn(3, 4, 1), 3);
  EXPECT_EQ(turn(0, 4, -1), 0);
  EXPECT_EQ(turn(2, 4, -1), 1);
  EXPECT_EQ(turn(0, 1, 1), 0);
  // A tap on the dots goes round.
  EXPECT_EQ(next(0, 4), 1);
  EXPECT_EQ(next(3, 4), 0);
  EXPECT_EQ(next(0, 1), 0);
}

TEST(WeatherPages, HourRowsMergeTheNextSixAndTheThreeHourSteps) {
  using namespace cf::home::wxpages;
  using cf::cosmos::Condition;
  using cf::cosmos::Weather;
  Weather w;
  // Fetched at 15:15 at a place five hours behind UTC.
  w.utcOffset = -5 * 3600;
  w.asOf = 1796242500;  // 2 Dec 2026 20:15 UTC
  for (int i = 0; i < Weather::kNext; ++i) {
    w.next[i].hour = static_cast<int8_t>(16 + i);  // 16 .. 21
    w.next[i].temperature = static_cast<int16_t>(47 - i);
    w.next[i].rainChance = static_cast<int8_t>(i);
    w.next[i].condition = Condition::Clear;
  }
  w.nextCount = Weather::kNext;
  const int8_t steps[Weather::kHours] = {18, 21, 0, 3, 6, 9};  // 3, 6, ... 18 hours after 15:00
  for (int i = 0; i < Weather::kHours; ++i) {
    w.hours[i].hour = steps[i];
    w.hours[i].temperature = static_cast<int16_t>(30 + i);
    w.hours[i].condition = Condition::Cloudy;
  }
  w.hourCount = Weather::kHours;
  HourRow rows[kHourRows];
  const int n = hourRows(w, rows, kHourRows);
  ASSERT_EQ(n, 10);  // six, then midnight, 3, 6 and 9: the 18:00 and 21:00 steps are among the six already
  const int8_t want[10] = {16, 17, 18, 19, 20, 21, 0, 3, 6, 9};
  for (int i = 0; i < n; ++i) {
    EXPECT_EQ(rows[i].hour, want[i]) << i;
    EXPECT_EQ(rows[i].nextDay, i >= 6) << i;
  }
  EXPECT_EQ(rows[2].temperature, 45);  // the hour-by-hour value, not the step's
  EXPECT_EQ(rows[2].rainChance, 2);
  EXPECT_EQ(rows[6].temperature, 32);
  EXPECT_EQ(rows[6].condition, Condition::Cloudy);
  EXPECT_EQ(rows[6].rainChance, -1);  // absent stays absent

  // No fetch time (no clock then): the hours running backwards mark the next day.
  w.asOf = 0;
  ASSERT_EQ(hourRows(w, rows, kHourRows), 10);
  EXPECT_FALSE(rows[5].nextDay);
  EXPECT_TRUE(rows[6].nextDay);
  EXPECT_TRUE(rows[9].nextDay);

  // A late fetch: the next hours themselves cross midnight.
  w.asOf = 1796242500 + 8 * 3600;  // 23:15 local
  for (int i = 0; i < Weather::kNext; ++i) w.next[i].hour = static_cast<int8_t>(i);  // 0 .. 5
  const int8_t late[Weather::kHours] = {2, 5, 8, 11, 14, 17};
  for (int i = 0; i < Weather::kHours; ++i) w.hours[i].hour = late[i];
  ASSERT_EQ(hourRows(w, rows, kHourRows), 10);
  EXPECT_EQ(rows[0].hour, 0);
  EXPECT_TRUE(rows[0].nextDay);
  EXPECT_EQ(rows[9].hour, 17);
  EXPECT_TRUE(rows[9].nextDay);

  // Only what the cache holds: no next hours, three steps; and a cap on the count.
  w.nextCount = 0;
  w.hourCount = 3;
  ASSERT_EQ(hourRows(w, rows, kHourRows), 3);
  EXPECT_EQ(rows[2].hour, 8);
  EXPECT_EQ(hourRows(w, rows, 2), 2);
  w.hourCount = 0;
  EXPECT_EQ(hourRows(w, rows, kHourRows), 0);
}

// 7b3 (owner): ten rows where ten whole rows fit, else seven, else as many whole rows as fit; never a cut row.
TEST(WeatherPages, TenDaysOrSeven) {
  int h[10];
  for (int& x : h) x = 48;
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 480), 10);  // exactly ten
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 479), 7);   // one px short of ten: seven, not nine
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 336), 7);
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 335), 6);   // not even seven: the whole rows that fit
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 47), 0);
  // A row whose words wrap is taller: Today on two lines.
  h[0] = 60;
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 491), 7);
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 10, 492), 10);
  // An older saved forecast with five days: Today and five.
  EXPECT_EQ(home::wxpages::dayRowsShown(h, 6, 1000), 6);
  EXPECT_EQ(home::wxpages::dayRowsShown(nullptr, 6, 1000), 0);
}

// 7b3: the hourly words in the width the row really has: whole, else the day alone, else cut.
TEST(WeatherPages, WordsWholeOrTheirPart) {
  EXPECT_EQ(home::wxpages::wordsChoice(120, 30, 120), 0);
  EXPECT_EQ(home::wxpages::wordsChoice(121, 30, 120), 1);
  EXPECT_EQ(home::wxpages::wordsChoice(121, 0, 120), 2);    // nothing to fall back to
  EXPECT_EQ(home::wxpages::wordsChoice(200, 130, 120), 2);  // not even the part fits
}

TEST(WeatherPages, UvBands) {
  using namespace cf::home::wxpages;
  EXPECT_EQ(uvBand(0), 0);
  EXPECT_EQ(uvBand(24), 0);   // 2.4 shows as 2: Low
  EXPECT_EQ(uvBand(25), 1);   // 2.5 shows as 3: Moderate
  EXPECT_EQ(uvBand(54), 1);
  EXPECT_EQ(uvBand(60), 2);
  EXPECT_EQ(uvBand(79), 3);   // 7.9 shows as 8: Very high
  EXPECT_EQ(uvBand(104), 3);
  EXPECT_EQ(uvBand(110), 4);
  EXPECT_EQ(uvBand(140), 4);
}

// --- The front light schedule ------------------------------------------------------------------------------------

TEST(LightSchedule, NoonIsBrightAndCool) {
  using namespace cf::light;
  EXPECT_EQ(levelAt(12 * 60, 7 * 60 + 1, 16 * 60 + 29), kDay);
  EXPECT_EQ(levelAt(12 * 60, -1, -1), kDay);
  EXPECT_GT(kDay.brightness, kEvening.brightness);
  EXPECT_LT(kDay.warmth, kEvening.warmth);
  EXPECT_GT(kEvening.brightness, kNight.brightness);
  EXPECT_GT(kNight.brightness, 0);  // night is low, never off
  EXPECT_EQ(kNight.warmth, 100);
}

TEST(LightSchedule, DuskRampsFromDayToEvening) {
  using namespace cf::light;
  const int sunrise = 7 * 60 + 1;
  const int sunset = 16 * 60 + 29;  // New York, 2 December (Open-Meteo's times: 07:01, 16:29)
  EXPECT_EQ(levelAt(sunset - 31, sunrise, sunset), kDay);
  EXPECT_EQ(levelAt(sunset - 30, sunrise, sunset), kDay);  // the ramp's first minute is still the day's level
  const Level mid = levelAt(sunset, sunrise, sunset);
  EXPECT_EQ(mid.brightness, (kDay.brightness + kEvening.brightness) / 2);
  EXPECT_NEAR(mid.warmth, (kDay.warmth + kEvening.warmth) / 2, 1);
  EXPECT_EQ(levelAt(sunset + 30, sunrise, sunset), kEvening);
  EXPECT_EQ(levelAt(20 * 60, sunrise, sunset), kEvening);
  // It never jumps: a minute moves each value by at most one step of the ramp.
  Level before = levelAt(0, sunrise, sunset);
  for (int m = 1; m < 1440; ++m) {
    const Level now = levelAt(m, sunrise, sunset);
    EXPECT_LE(abs(now.brightness - before.brightness), 2) << m;
    EXPECT_LE(abs(now.warmth - before.warmth), 3) << m;
    EXPECT_GE(now.brightness, kNight.brightness) << m;
    before = now;
  }
  // And it meets itself at midnight.
  EXPECT_EQ(levelAt(1439, sunrise, sunset), levelAt(0, sunrise, sunset));
}

TEST(LightSchedule, TwoInTheMorningIsLowAndWarm) {
  using namespace cf::light;
  EXPECT_EQ(levelAt(2 * 60, 7 * 60 + 1, 16 * 60 + 29), kNight);
  EXPECT_EQ(levelAt(2 * 60, -1, -1), kNight);
  EXPECT_EQ(levelAt(23 * 60, 7 * 60 + 1, 16 * 60 + 29), kNight);
  // The evening gives way to the night around 22:00.
  const Level turning = levelAt(22 * 60, 7 * 60 + 1, 16 * 60 + 29);
  EXPECT_LT(turning.brightness, kEvening.brightness);
  EXPECT_GT(turning.brightness, kNight.brightness);
  // Dawn brings the day back.
  EXPECT_EQ(levelAt(6 * 60 + 30, 7 * 60 + 1, 16 * 60 + 29), kNight);
  EXPECT_EQ(levelAt(7 * 60 + 31, 7 * 60 + 1, 16 * 60 + 29), kDay);
}

TEST(LightSchedule, WithoutSunDataTheFixedHours) {
  using namespace cf::light;
  const Plan fixed = planFor(-1, -1);
  EXPECT_EQ(fixed.dawnStart, 6 * 60 + 30);
  EXPECT_EQ(fixed.dawnEnd, 7 * 60 + 30);
  EXPECT_EQ(fixed.duskStart, 18 * 60 + 30);
  EXPECT_EQ(fixed.duskEnd, 19 * 60 + 30);
  EXPECT_EQ(fixed.nightStart, 21 * 60 + 30);
  EXPECT_EQ(fixed.nightEnd, 22 * 60 + 30);
  // One of the two missing, or a pair that is no day (polar night): the fixed hours too.
  for (const Plan p : {planFor(7 * 60, -1), planFor(-1, 19 * 60), planFor(12 * 60, 12 * 60 + 30), planFor(900, 300)}) {
    EXPECT_EQ(p.dawnStart, fixed.dawnStart);
    EXPECT_EQ(p.duskStart, fixed.duskStart);
  }
  EXPECT_EQ(levelAt(7 * 60, -1, -1).brightness, (kNight.brightness + kDay.brightness) / 2);
  EXPECT_EQ(levelAt(19 * 60, -1, -1).brightness, (kDay.brightness + kEvening.brightness) / 2);
  // A midsummer day far north: the times stay in order inside the day.
  const Plan summer = planFor(10, 23 * 60 + 40);
  EXPECT_GE(summer.dawnStart, 0);
  EXPECT_LT(summer.dawnEnd, summer.duskStart);
  EXPECT_LE(summer.duskEnd, summer.nightStart);
  EXPECT_LE(summer.nightEnd, 1440);
  // A late sunset moves the night's time after it.
  const Plan late = planFor(5 * 60, 21 * 60);
  EXPECT_EQ(late.nightStart, 22 * 60);
  EXPECT_EQ(late.nightEnd, 23 * 60);
}

TEST(LightSchedule, BoundariesAreTheRampStarts) {
  using namespace cf::light;
  EXPECT_EQ(minutesToBoundary(12 * 60, -1, -1), 6 * 60 + 30);       // to 18:30
  EXPECT_EQ(minutesToBoundary(18 * 60 + 30, -1, -1), 3 * 60);      // at the dusk boundary: on to 21:30
  EXPECT_EQ(minutesToBoundary(23 * 60, -1, -1), 7 * 60 + 30);      // over midnight to 06:30
  EXPECT_EQ(minutesToBoundary(2 * 60, -1, -1), 4 * 60 + 30);
  EXPECT_EQ(minutesToBoundary(6 * 60 + 29, -1, -1), 1);
}

TEST(LightSchedule, AChangeByHandHoldsUntilTheNextBoundary) {
  using namespace cf::light;
  Follower f;
  const int64_t day = 20000LL * 1440;
  int64_t now = day + 12 * 60;
  Live light{{39, 100}, false};  // as the last session left it: dim, warm, off

  // The start: the schedule applies and switches the light on, whatever it was.
  Step s = step(f, light, now, -1, -1, true);
  EXPECT_TRUE(s.apply);
  EXPECT_TRUE(s.turnOn);
  EXPECT_EQ(s.level, kDay);
  light = Live{s.level, true};
  applied(f, light);

  // Nothing changed: nothing to do.
  now += 3;
  s = step(f, light, now, -1, -1, false);
  EXPECT_FALSE(s.apply);
  EXPECT_FALSE(f.holding);

  // The slider is moved: kept, through the checks that follow and a second change.
  light.level.brightness = 20;
  s = step(f, light, now, -1, -1, false);
  EXPECT_FALSE(s.apply);
  EXPECT_TRUE(f.holding);
  EXPECT_EQ(f.holdUntil, day + 18 * 60 + 30);
  light.level.warmth = 90;
  now = day + 18 * 60 + 29;
  s = step(f, light, now, -1, -1, false);
  EXPECT_FALSE(s.apply);
  EXPECT_TRUE(f.holding);

  // The dusk boundary: the schedule is back.
  now = day + 18 * 60 + 30;
  s = step(f, light, now, -1, -1, false);
  EXPECT_TRUE(s.apply);
  EXPECT_FALSE(f.holding);
  EXPECT_EQ(s.level, kDay);
  light = Live{s.level, true};
  applied(f, light);

  // Along the ramp it follows by itself.
  now = day + 19 * 60;
  s = step(f, light, now, -1, -1, false);
  EXPECT_TRUE(s.apply);
  EXPECT_FALSE(s.turnOn);
  EXPECT_EQ(s.level.brightness, (kDay.brightness + kEvening.brightness) / 2);
  light.level = s.level;
  applied(f, light);

  // Switched off by hand in the evening: it stays off until the night's boundary, then comes back low and warm.
  light.on = false;
  now = day + 20 * 60;
  s = step(f, light, now, -1, -1, false);
  EXPECT_FALSE(s.apply);
  EXPECT_TRUE(f.holding);
  EXPECT_EQ(f.holdUntil, day + 21 * 60 + 30);
  now = day + 23 * 60;
  s = step(f, light, now, -1, -1, false);
  EXPECT_TRUE(s.apply);
  EXPECT_TRUE(s.turnOn);
  EXPECT_EQ(s.level, kNight);
  light = Live{s.level, true};
  applied(f, light);

  // A hold made late at night lasts over midnight to the dawn boundary.
  light.level.brightness = 50;
  now = day + 23 * 60 + 30;
  step(f, light, now, -1, -1, false);
  EXPECT_TRUE(f.holding);
  EXPECT_EQ(f.holdUntil, day + 1440 + 6 * 60 + 30);

  // A wake or a restart applies the schedule again, hold or not.
  s = step(f, light, now + 5, -1, -1, true);
  EXPECT_TRUE(s.apply);
  EXPECT_TRUE(s.turnOn);
  EXPECT_FALSE(f.holding);
  EXPECT_EQ(s.level, kNight);
}

TEST(IndexShortcuts, AddUpToSixNoRepeats) {
  ix::Shortcuts s;
  EXPECT_TRUE(ix::add(s, "todo"));
  EXPECT_FALSE(ix::add(s, "todo"));
  EXPECT_FALSE(ix::add(s, ""));
  EXPECT_FALSE(ix::add(s, nullptr));
  EXPECT_FALSE(ix::add(s, "an-id-that-is-far-too-long"));
  for (const char* id : {"pomodoro", "calculator", "chess", "horoscope", "weather"}) EXPECT_TRUE(ix::add(s, id));
  EXPECT_EQ(s.count, ix::kMaxShortcuts);
  EXPECT_FALSE(ix::add(s, "solitaire"));  // full
  EXPECT_TRUE(ix::has(s, "weather"));
  EXPECT_FALSE(ix::has(s, "solitaire"));
}

TEST(IndexShortcuts, MoveAndRemove) {
  ix::Shortcuts s;
  for (const char* id : {"a", "b", "c"}) ix::add(s, id);
  EXPECT_FALSE(ix::move(s, 0, -1));
  EXPECT_FALSE(ix::move(s, 2, 1));
  EXPECT_FALSE(ix::move(s, 1, 2));
  EXPECT_TRUE(ix::move(s, 0, 1));
  EXPECT_STREQ(s.id[0], "b");
  EXPECT_STREQ(s.id[1], "a");
  EXPECT_TRUE(ix::move(s, 2, -1));
  EXPECT_STREQ(s.id[1], "c");
  EXPECT_STREQ(s.id[2], "a");
  EXPECT_FALSE(ix::remove(s, 3));
  EXPECT_FALSE(ix::remove(s, -1));
  EXPECT_TRUE(ix::remove(s, 0));
  ASSERT_EQ(s.count, 2);
  EXPECT_STREQ(s.id[0], "c");
  EXPECT_STREQ(s.id[1], "a");
  EXPECT_STREQ(s.id[2], "");
}

TEST(IndexShortcuts, FileRoundTripAndWhatIsDropped) {
  ix::Shortcuts s;
  for (const char* id : {"horoscope", "todo", "chess"}) ix::add(s, id);
  char text[128];
  const size_t n = ix::format(s, text, sizeof(text));
  EXPECT_STREQ(text, "horoscope\ntodo\nchess\n");
  ix::Shortcuts back;
  ix::parse(text, n, back);
  ASSERT_EQ(back.count, 3);
  EXPECT_STREQ(back.id[0], "horoscope");
  EXPECT_STREQ(back.id[2], "chess");
  char tiny[8];
  EXPECT_EQ(ix::format(s, tiny, sizeof(tiny)), 0u);  // does not fit: nothing, not half a list
  EXPECT_STREQ(tiny, "");

  // Edited by hand: spaces, Windows line ends, a comment, a blank line, a repeat, an id the build does not know,
  // a line too long to be an id, no newline at the end, and more than six.
  const char messy[] = "# shortcuts\r\n  todo \r\n\r\ntodo\ncalendar\nthis-is-not-an-id-at-all\n"
                       "a\nb\nc\nd\ne\nf\ng";
  const auto keep = [](const char* id) { return strcmp(id, "calendar") != 0; };
  ix::parse(messy, sizeof(messy) - 1, back, keep);
  ASSERT_EQ(back.count, ix::kMaxShortcuts);
  EXPECT_STREQ(back.id[0], "todo");
  EXPECT_STREQ(back.id[1], "a");
  EXPECT_STREQ(back.id[5], "e");
  ix::parse(nullptr, 0, back);
  EXPECT_EQ(back.count, 0);
  ix::parse("", 0, back);
  EXPECT_EQ(back.count, 0);
}

// With no shortcuts the six sections split three and three; with any, they fill the left column and the shortcuts
// (07 onward) the right.
TEST(IndexShortcuts, TableColumns) {
  ix::Table bare = ix::table(0);
  ASSERT_EQ(bare.nLeft, 3);
  ASSERT_EQ(bare.nRight, 3);
  EXPECT_EQ(bare.left[0].number, 1);
  EXPECT_EQ(bare.left[2].number, 3);
  EXPECT_EQ(bare.right[0].number, 4);
  EXPECT_EQ(bare.right[0].index, 3);  // Podcasts
  EXPECT_EQ(bare.right[2].number, 6);
  EXPECT_FALSE(bare.right[2].shortcut);

  ix::Table one = ix::table(1);
  ASSERT_EQ(one.nLeft, 6);
  ASSERT_EQ(one.nRight, 1);
  EXPECT_EQ(one.left[5].number, 6);
  EXPECT_FALSE(one.left[5].shortcut);
  EXPECT_EQ(one.right[0].number, 7);
  EXPECT_TRUE(one.right[0].shortcut);
  EXPECT_EQ(one.right[0].index, 0);

  ix::Table full = ix::table(6);
  ASSERT_EQ(full.nRight, 6);
  EXPECT_EQ(full.right[5].number, 12);
  EXPECT_EQ(full.right[5].index, 5);
  EXPECT_EQ(ix::table(9).nRight, 6);   // never more than six
  EXPECT_EQ(ix::table(-1).nRight, 3);  // nonsense counts as none
}

// --- The Transit and Horoscope tiles (CfTilePlans.h) ---------------------------------------------------------------

namespace tl = cf::home::tiles;

// A sideways swipe on the Transit tile goes from the first stop to the second, then to each one's other direction;
// the Second Transit tile keeps to its own stop.
TEST(TilePlans, TransitPages) {
  tl::StopPage pages[tl::kStopPages];
  const bool both[2] = {true, true};
  const bool others[2] = {true, true};
  ASSERT_EQ(tl::stopPages(0, both, others, pages), 4);
  EXPECT_EQ(pages[0].stop, 0);
  EXPECT_FALSE(pages[0].other);
  EXPECT_EQ(pages[1].stop, 1);  // one swipe: the second stop
  EXPECT_FALSE(pages[1].other);
  EXPECT_EQ(pages[2].stop, 0);
  EXPECT_TRUE(pages[2].other);
  EXPECT_EQ(pages[3].stop, 1);
  EXPECT_TRUE(pages[3].other);
  // A London stop saved before its other bound was kept: no page for it.
  const bool subwayOnly[2] = {true, false};
  ASSERT_EQ(tl::stopPages(0, both, subwayOnly, pages), 3);
  EXPECT_EQ(pages[2].stop, 0);
  EXPECT_TRUE(pages[2].other);
  // One stop.
  const bool one[2] = {true, false};
  const bool none[2] = {false, false};
  ASSERT_EQ(tl::stopPages(0, one, none, pages), 1);
  ASSERT_EQ(tl::stopPages(0, one, subwayOnly, pages), 2);
  EXPECT_EQ(tl::stopPages(0, none, none, pages), 0);
  // No first stop: the Transit tile says so rather than showing the second as its own.
  const bool second[2] = {false, true};
  EXPECT_EQ(tl::stopPages(0, second, others, pages), 0);
  // Second Transit.
  ASSERT_EQ(tl::stopPages(1, both, others, pages), 2);
  EXPECT_EQ(pages[0].stop, 1);
  EXPECT_FALSE(pages[0].other);
  EXPECT_EQ(pages[1].stop, 1);
  EXPECT_TRUE(pages[1].other);
  EXPECT_EQ(tl::stopPages(1, one, none, pages), 0);
}

TEST(TilePlans, UpcomingArrivals) {
  const uint32_t now = 1796243262;  // 2 Dec 2026 20:27:42 UTC
  const uint32_t times[5] = {now - 200, now + 18, now + 138, now + 438, now + 648};
  tl::Upcoming up;
  tl::upcoming(times, 5, now, 3, up);
  EXPECT_EQ(up.state, tl::ArrivalState::Live);
  ASSERT_EQ(up.count, 3);
  EXPECT_EQ(up.gone, 1);
  EXPECT_EQ(up.index[0], 1);  // the first one has gone
  EXPECT_EQ(up.minutes[0], 0);  // due
  EXPECT_EQ(up.minutes[1], 2);
  EXPECT_EQ(up.minutes[2], 7);
  EXPECT_EQ(up.at[2], now + 438);
  // A train is not gone until 30 s after its time.
  tl::upcoming(times, 5, now + 18 + 30, 3, up);
  EXPECT_EQ(up.index[0], 1);
  tl::upcoming(times, 5, now + 18 + 31, 3, up);
  EXPECT_EQ(up.index[0], 2);
  // Two wanted (the Small tile shows one, the tile's small line the next).
  tl::upcoming(times, 5, now, 1, up);
  EXPECT_EQ(up.count, 1);
  tl::upcoming(times, 5, now, 9, up);
  EXPECT_EQ(up.count, tl::Upcoming::kMax);
  // Every fetched arrival has gone by: the data is old. Not the same as an answer that held none.
  tl::upcoming(times, 5, now + 3600, 3, up);
  EXPECT_EQ(up.state, tl::ArrivalState::Passed);
  EXPECT_EQ(up.count, 0);
  EXPECT_EQ(up.gone, 5);
  tl::upcoming(times, 0, now, 3, up);
  EXPECT_EQ(up.state, tl::ArrivalState::None);
  tl::upcoming(nullptr, 3, now, 3, up);
  EXPECT_EQ(up.state, tl::ArrivalState::None);
  // No clock and no feed time: nothing can be called gone.
  tl::upcoming(times, 5, 0, 3, up);
  EXPECT_EQ(up.state, tl::ArrivalState::Live);
  EXPECT_EQ(up.count, 3);
  EXPECT_EQ(up.index[0], 0);
  EXPECT_EQ(up.minutes[0], 0);
  // A far arrival does not overflow the minutes.
  const uint32_t far[1] = {now + 40 * 86400u};
  tl::upcoming(far, 1, now, 3, up);
  EXPECT_EQ(up.minutes[0], 999);
}

TEST(TilePlans, LineAndDirectionWords) {
  char out[24];
  tl::lineName("victoria", "Victoria", out, sizeof(out));
  EXPECT_STREQ(out, "Victoria");
  tl::lineName("F", "FX", out, sizeof(out));  // an express run of the F: the stop's line is still the F
  EXPECT_STREQ(out, "F");
  tl::lineName("central", "", out, sizeof(out));
  EXPECT_STREQ(out, "Central");
  tl::lineName("waterloo-city", nullptr, out, sizeof(out));
  EXPECT_STREQ(out, "Waterloo-city");
  tl::lineName("", "Victoria", out, sizeof(out));  // every line
  EXPECT_STREQ(out, "");
  tl::lineName("piccadilly", "Piccadilly", out, 5);
  EXPECT_STREQ(out, "Picc");

  tl::directionText(false, "Manhattan", "to %s", out, sizeof(out));
  EXPECT_STREQ(out, "to Manhattan");
  tl::directionText(false, "N", "to %s", out, sizeof(out));
  EXPECT_STREQ(out, "Northbound");
  tl::directionText(false, "S", "to %s", out, sizeof(out));
  EXPECT_STREQ(out, "Southbound");
  tl::directionText(true, "Northbound", "to %s", out, sizeof(out));
  EXPECT_STREQ(out, "Northbound");
  tl::directionText(true, "", "to %s", out, sizeof(out));
  EXPECT_STREQ(out, "");
  // A direction named by the way itself is written as it is; a place gets "to".
  EXPECT_TRUE(tl::boundWord("Northbound"));
  EXPECT_TRUE(tl::boundWord("Inbound"));
  EXPECT_TRUE(tl::boundWord("outbound"));
  EXPECT_FALSE(tl::boundWord("Manhattan"));
  EXPECT_FALSE(tl::boundWord("Bound"));
  EXPECT_FALSE(tl::boundWord(""));
  EXPECT_FALSE(tl::boundWord(nullptr));
}

// The Large Horoscope tile with today's reading: three pages (the day's line and the overall score, more of the
// reading, the five scores); two when the whole reading fits on page 1 over the scores (then the transits are page
// 2). The lines are measured by the tile; only the choice is here. (Without a reading the tile draws no pages: it
// says it is not set up, or that nothing is fetched yet.)
TEST(TilePlans, HoroscopePages) {
  tl::SignPlan p = tl::signPlan(7, 4, 5);
  EXPECT_EQ(p.pages, 3);
  EXPECT_FALSE(p.compact);
  p = tl::signPlan(5, 4, 2);  // one line too long
  EXPECT_EQ(p.pages, 3);
  p = tl::signPlan(4, 4, 2);  // just fits
  EXPECT_EQ(p.pages, 2);
  EXPECT_TRUE(p.compact);
  p = tl::signPlan(2, 4, 0);  // short, and no transits to list
  EXPECT_EQ(p.pages, 1);
  EXPECT_TRUE(p.compact);
  p = tl::signPlan(0, 4, 3);  // scores and transits but no text: nothing for a page of its own
  EXPECT_EQ(p.pages, 2);
  EXPECT_TRUE(p.compact);
  p = tl::signPlan(3, 0, 3);  // no room over the scores
  EXPECT_EQ(p.pages, 3);
}

// What a Transit tile says for a stop (Transit-TileStates.dc.html).
TEST(TilePlans, StopStates) {
  using S = tl::StopState;
  using A = tl::ArrivalState;
  EXPECT_EQ(tl::stopState(false, false, false, false, A::None), S::NotSetUp);
  EXPECT_EQ(tl::stopState(false, true, true, true, A::Live), S::NotSetUp);
  EXPECT_EQ(tl::stopState(true, false, false, false, A::None), S::NeverFetched);
  EXPECT_EQ(tl::stopState(true, false, true, false, A::Live), S::Fresh);
  EXPECT_EQ(tl::stopState(true, false, true, false, A::Passed), S::Passed);
  EXPECT_EQ(tl::stopState(true, false, true, false, A::None), S::Passed);  // an answer with no train: refresh
  EXPECT_EQ(tl::stopState(true, true, false, false, A::None), S::Updating);
  EXPECT_EQ(tl::stopState(true, true, true, true, A::Live), S::Updating);
  EXPECT_EQ(tl::stopState(true, false, false, true, A::None), S::Failed);
  EXPECT_EQ(tl::stopState(true, false, true, true, A::Passed), S::Failed);
  // A failed fetch does not hide trains that are still to come.
  EXPECT_EQ(tl::stopState(true, false, true, true, A::Live), S::Fresh);
}

// 6p: a fetched stop with no train left to show says "None soon" when the answer listed none, "Tap to refresh" when
// the ones it listed have all gone by; after a failed fetch never "None soon".
TEST(TilePlans, NoneSoonOnlyWhenTheAnswerListedNone) {
  EXPECT_TRUE(tl::noneSoon(0, false));
  EXPECT_FALSE(tl::noneSoon(3, false));
  EXPECT_FALSE(tl::noneSoon(0, true));
  EXPECT_FALSE(tl::noneSoon(3, true));
}

// The line's mark on a Transit tile: the subway's letter in a disc, a London line's name in a bar.
TEST(LineMark, Subway) {
  using M = glyph::LineMark;
  M m = glyph::lineMark(1, "A", "");
  EXPECT_EQ(m.shape, M::Shape::Disc);
  EXPECT_STREQ(m.text, "A");
  EXPECT_STREQ(m.full, "");
  EXPECT_STREQ(glyph::lineMark(1, "f", nullptr).text, "F");
  EXPECT_STREQ(glyph::lineMark(1, "6X", "").text, "6");  // an express: the line's own mark
  EXPECT_STREQ(glyph::lineMark(1, "7X", "").text, "7");
  EXPECT_STREQ(glyph::lineMark(1, "FX", "").text, "F");
  EXPECT_STREQ(glyph::lineMark(1, "GS", "").text, "S");  // the shuttles
  EXPECT_STREQ(glyph::lineMark(1, "FS", "").text, "S");
  EXPECT_STREQ(glyph::lineMark(1, "H", "").text, "S");
  EXPECT_STREQ(glyph::lineMark(1, "SI", "").text, "SI");
  EXPECT_STREQ(glyph::lineMark(1, "SIR", "").text, "SI");
  // A stop that takes every line: the next arrival's.
  EXPECT_STREQ(glyph::lineMark(1, "", "Q").text, "Q");
  EXPECT_EQ(glyph::lineMark(1, "", "").shape, M::Shape::None);
  EXPECT_EQ(glyph::lineMark(1, nullptr, nullptr).shape, M::Shape::None);
  EXPECT_EQ(glyph::lineMark(1, "Broadway", "").shape, M::Shape::None);  // not a route
}

TEST(LineMark, London) {
  using M = glyph::LineMark;
  M m = glyph::lineMark(3, "victoria", "Victoria");
  EXPECT_EQ(m.shape, M::Shape::Bar);
  EXPECT_STREQ(m.text, "VIC");
  EXPECT_STREQ(m.full, "Victoria");
  m = glyph::lineMark(3, "hammersmith-city", "");
  EXPECT_STREQ(m.text, "H&C");
  EXPECT_STREQ(m.full, "Hammersmith & City");
  m = glyph::lineMark(3, "", "Waterloo & City");  // from the feed's name
  EXPECT_STREQ(m.text, "W&C");
  EXPECT_STREQ(m.full, "Waterloo & City");
  const char* ids[] = {"bakerloo", "central", "circle", "district", "jubilee", "metropolitan", "northern",
                       "piccadilly", "elizabeth", "dlr", "london-overground", "liberty", "lioness", "mildmay",
                       "suffragette", "weaver", "windrush", "tram"};
  const char* abbr[] = {"BAK", "CEN", "CIR", "DIS", "JUB", "MET", "NOR", "PIC", "ELZ",
                        "DLR", "OVG", "LIB", "LIO", "MIL", "SUF", "WEA", "WIN", "TRM"};
  for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
    m = glyph::lineMark(3, ids[i], "");
    EXPECT_EQ(m.shape, M::Shape::Bar);
    EXPECT_STREQ(m.text, abbr[i]);
    EXPECT_TRUE(m.full[0] >= 'A' && m.full[0] <= 'Z');
  }
  m = glyph::lineMark(3, "thameslink", "");  // not in the table: its first three letters
  EXPECT_STREQ(m.text, "THA");
  EXPECT_STREQ(m.full, "Thameslink");
  EXPECT_EQ(glyph::lineMark(3, "", "").shape, M::Shape::None);
  // A system without a mark yet.
  EXPECT_EQ(glyph::lineMark(0, "A", "").shape, M::Shape::None);
  EXPECT_EQ(glyph::lineMark(2, "Hudson", "").shape, M::Shape::None);
  // The plain mark for every other system (style 4): the line's code in a bar, so no Transit tile is without one.
  m = glyph::lineMark(4, "BAB", "");
  EXPECT_EQ(m.shape, M::Shape::Bar);
  EXPECT_STREQ(m.text, "BAB");
  EXPECT_STREQ(m.full, "");  // no longer name to show instead
  EXPECT_STREQ(glyph::lineMark(4, "u1", "").text, "U1");
  EXPECT_STREQ(glyph::lineMark(4, "Hudson", "").text, "HUDS");    // cut to four
  EXPECT_STREQ(glyph::lineMark(4, "", "Blue").text, "BLUE");      // from the feed's name
  EXPECT_STREQ(glyph::lineMark(4, "1-L", "").text, "1L");
  EXPECT_EQ(glyph::lineMark(4, "", "").shape, M::Shape::None);
}

// --- Tiles: lines that fit their box at every text size (5l) ---

namespace {
namespace fit = cf::home::fit;

// A line whose box is `h` at its own face and 2 or 3 px less at each smaller one (as the Inter sizes go).
fit::StackLine stackLine(const int h, const int gap = 0, const int drop = 0, const int maxStep = fit::kMaxSteps) {
  static const int kBoxes[] = {18, 21, 23, 25, 28, 30, 33, 35};
  int at = 0;
  while (at < 7 && kBoxes[at] != h) ++at;
  fit::StackLine l;
  for (int i = 0; i <= fit::kMaxSteps; ++i) l.height[i] = static_cast<int16_t>(kBoxes[at - i < 0 ? 0 : at - i]);
  l.gap = static_cast<uint8_t>(gap);
  l.drop = static_cast<uint8_t>(drop);
  l.maxStep = static_cast<uint8_t>(maxStep);
  return l;
}
}  // namespace

TEST(TileFit, LineTakesTheFirstFaceThatFits) {
  const int widths[3] = {220, 200, 181};
  fit::LineFit f = fit::fitLine(widths, 3, 230);
  EXPECT_EQ(f.step, 0);
  EXPECT_FALSE(f.cut);
  f = fit::fitLine(widths, 3, 200);
  EXPECT_EQ(f.step, 1);
  EXPECT_FALSE(f.cut);
  f = fit::fitLine(widths, 3, 181);
  EXPECT_EQ(f.step, 2);
  EXPECT_FALSE(f.cut);
  // Too wide even at the smallest: the smallest, cut with an ellipsis.
  f = fit::fitLine(widths, 3, 179);
  EXPECT_EQ(f.step, 2);
  EXPECT_TRUE(f.cut);
  // A line that may not change its face is only ever cut.
  f = fit::fitLine(widths, 1, 100);
  EXPECT_EQ(f.step, 0);
  EXPECT_TRUE(f.cut);
}

TEST(TileFit, LinesThatFitAreLeftAlone) {
  // A Small tile at the Medium text size: label 21, 2 px, large line 30, small line 21, in 80 px.
  fit::StackLine st[3] = {stackLine(21, 0, 0, 1), stackLine(30, 2), stackLine(21, 0, 1)};
  EXPECT_TRUE(fit::layoutStack(st, 3, 80));
  EXPECT_EQ(st[0].step, 0);
  EXPECT_EQ(st[1].step, 0);
  EXPECT_EQ(st[2].step, 0);
  EXPECT_EQ(st[0].top, 0);
  EXPECT_EQ(st[1].top, 23);
  EXPECT_EQ(st[2].top, 53);
  EXPECT_FALSE(st[2].dropped);
}

TEST(TileFit, SpacesGoBeforeAnyFaceDoes) {
  // The same tile at Large: 23 + 2 + 33 + 23 = 81 in 80. Without the 2 px it fits as it is.
  fit::StackLine st[3] = {stackLine(23, 0, 0, 1), stackLine(33, 2), stackLine(23, 0, 1)};
  EXPECT_TRUE(fit::layoutStack(st, 3, 80));
  EXPECT_EQ(st[0].step + st[1].step + st[2].step, 0);
  EXPECT_EQ(st[1].top, 23);
  EXPECT_EQ(st[2].top + st[2].height[0], 79);
}

TEST(TileFit, TheWideTransitTileAtEveryTextSize) {
  // Label, stop name, arrivals (3 px between). Small 18/25/30, Medium 21/28/33, Large 23/30/35, in 80 px.
  fit::StackLine s[3] = {stackLine(18, 0, 0, 1), stackLine(25, 3), stackLine(30, 3)};
  EXPECT_TRUE(fit::layoutStack(s, 3, 80));
  EXPECT_EQ(s[0].step + s[1].step + s[2].step, 0);
  EXPECT_EQ(s[2].top + s[2].height[0], 79);  // with its spaces

  fit::StackLine m[3] = {stackLine(21, 0, 0, 1), stackLine(28, 3), stackLine(33, 3)};
  EXPECT_TRUE(fit::layoutStack(m, 3, 80));
  EXPECT_EQ(m[0].step, 0);
  EXPECT_EQ(m[1].step, 0);
  EXPECT_EQ(m[2].step, 1);  // the tallest line gives a step: 21 + 28 + 30 = 79
  EXPECT_EQ(m[2].top + m[2].height[1], 79);

  // 5k at Large: 8 + 23 + 3 + 30 + 3 + 35 = 102 in a tile of 98, the last line on the border.
  fit::StackLine l[3] = {stackLine(23, 0, 0, 1), stackLine(30, 3), stackLine(35, 3)};
  EXPECT_TRUE(fit::layoutStack(l, 3, 80));
  EXPECT_EQ(l[0].step, 1);
  EXPECT_EQ(l[1].step, 1);
  EXPECT_EQ(l[2].step, 2);  // every line a step, then the tallest a second: 21 + 28 + 30 = 79, as at Medium
  EXPECT_EQ(l[2].top + l[2].height[2], 79);
  // The order of the lines is kept: none is over another.
  EXPECT_EQ(l[1].top, l[0].height[1]);
  EXPECT_EQ(l[2].top, l[1].top + l[1].height[1]);
}

TEST(TileFit, TheLeastImportantLineGoesLast) {
  // Three tall lines in a low box: every face goes down first, then the line that can be dropped.
  fit::StackLine st[3] = {stackLine(23, 0, 0, 1), stackLine(35, 2), stackLine(23, 0, 1)};
  EXPECT_TRUE(fit::layoutStack(st, 3, 55));
  EXPECT_EQ(st[0].step, 1);
  EXPECT_EQ(st[1].step, 2);
  EXPECT_TRUE(st[2].dropped);
  EXPECT_FALSE(st[0].dropped);
  EXPECT_FALSE(st[1].dropped);
  // Of two that may go, the higher number goes first, and only as many as needed.
  fit::StackLine two[3] = {stackLine(30, 0, 0, 0), stackLine(21, 0, 1, 0), stackLine(21, 0, 2, 0)};
  EXPECT_TRUE(fit::layoutStack(two, 3, 55));
  EXPECT_FALSE(two[1].dropped);
  EXPECT_TRUE(two[2].dropped);
  // Nothing may go and nothing can shrink: it says so, and the lines are placed all the same.
  fit::StackLine none[2] = {stackLine(30, 0, 0, 0), stackLine(30, 0, 0, 0)};
  EXPECT_FALSE(fit::layoutStack(none, 2, 50));
  EXPECT_EQ(none[1].top, 30);
}

TEST(TileFit, NeverCloserThanTenPixels) {
  // Whatever the three faces, the last line box ends at least kMinMargin over the border of a 98 px tile (the room
  // is its height less the 8 px over the head and that margin), unless nothing may shrink or go.
  static const int kBoxes[] = {18, 21, 23, 25, 28, 30, 33, 35};
  for (const int a : kBoxes) {
    for (const int b : kBoxes) {
      for (const int c : kBoxes) {
        fit::StackLine st[3] = {stackLine(a, 0, 0, 1), stackLine(b, 3), stackLine(c, 3, 1)};
        const int room = 98 - 8 - fit::kMinMargin;
        EXPECT_TRUE(fit::layoutStack(st, 3, room));
        int bottom = 0;
        for (const fit::StackLine& l : st) {
          if (!l.dropped) bottom = l.top + l.height[l.step];
        }
        EXPECT_TRUE(bottom <= room);
      }
    }
  }
}

// --- The Calendar tile (CfCalendarTile.h; CalTile-*.dc.html) ---------------------------------------------------------

namespace {
using tiles::CalPhase;
using tiles::CalSlot;
using tiles::CalState;

CalSlot slot(const int day, const CalPhase phase) {
  CalSlot s;
  s.day = static_cast<uint8_t>(day);
  s.phase = phase;
  return s;
}
// Thursday 3 December 2026, at hour:minute.
int64_t dec3(const int hour, const int minute) { return tiles::calMinutes(2026, 12, 3, hour, minute); }
}  // namespace

// Which state the tile is in (the States sheet), the first that holds.
TEST(CalendarTile, States) {
  // No calendars: nothing else matters.
  EXPECT_EQ(tiles::calState(false, false, false, false, false), CalState::NotSetUp);
  EXPECT_EQ(tiles::calState(false, true, true, true, true), CalState::NotSetUp);
  // While a fetch runs.
  EXPECT_EQ(tiles::calState(true, true, false, false, false), CalState::Updating);
  EXPECT_EQ(tiles::calState(true, true, true, true, true), CalState::Updating);
  // Calendars listed, nothing fetched yet.
  EXPECT_EQ(tiles::calState(true, false, false, false, false), CalState::NeverFetched);
  // The first fetch failed: retry, not "load".
  EXPECT_EQ(tiles::calState(true, false, false, true, false), CalState::Failed);
  // A later fetch failed and nothing stored is still to come.
  EXPECT_EQ(tiles::calState(true, false, true, true, false), CalState::Failed);
  // A later fetch failed, but stored events are still to come: they stay on the tile.
  EXPECT_EQ(tiles::calState(true, false, true, true, true), CalState::Events);
  EXPECT_EQ(tiles::calState(true, false, true, false, true), CalState::Events);
  // Fetched, and nothing in the days ahead.
  EXPECT_EQ(tiles::calState(true, false, true, false, false), CalState::Nothing);
}

// The tile never fetches by itself: only "Tap to load" and "Tap to retry" do.
TEST(CalendarTile, OnlyLoadAndRetryFetch) {
  EXPECT_TRUE(tiles::calTapFetches(CalState::NeverFetched));
  EXPECT_TRUE(tiles::calTapFetches(CalState::Failed));
  EXPECT_FALSE(tiles::calTapFetches(CalState::NotSetUp));
  EXPECT_FALSE(tiles::calTapFetches(CalState::Updating));
  EXPECT_FALSE(tiles::calTapFetches(CalState::Nothing));
  EXPECT_FALSE(tiles::calTapFetches(CalState::Events));
}

TEST(CalendarTile, MinutesFollowTheCalendar) {
  EXPECT_EQ(tiles::calMinutes(1970, 1, 1, 0, 0), 0);
  EXPECT_EQ(tiles::calMinutes(1970, 1, 2, 0, 1), 1441);
  // Across a month, a year and a leap day.
  EXPECT_EQ(tiles::calMinutes(2026, 12, 1, 0, 0) - tiles::calMinutes(2026, 11, 30, 23, 59), 1);
  EXPECT_EQ(tiles::calMinutes(2027, 1, 1, 0, 0) - tiles::calMinutes(2026, 12, 31, 0, 0), 1440);
  EXPECT_EQ(tiles::calMinutes(2028, 3, 1, 0, 0) - tiles::calMinutes(2028, 2, 28, 0, 0), 2 * 1440);
  EXPECT_EQ(tiles::calMinutes(2027, 3, 1, 0, 0) - tiles::calMinutes(2027, 2, 28, 0, 0), 1440);
}

// "Now" for an event in progress; ended events drop off as the clock passes.
TEST(CalendarTile, NowAndEnded) {
  const int64_t start = dec3(11, 0);
  const int64_t end = dec3(12, 0);
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(10, 24)), CalPhase::Ahead);
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(10, 59)), CalPhase::Ahead);
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(11, 0)), CalPhase::Now);   // from its first minute
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(11, 59)), CalPhase::Now);  // to its last
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(12, 0)), CalPhase::Ended);
  EXPECT_EQ(tiles::calPhase(false, start, end, dec3(18, 0)), CalPhase::Ended);
  // One that began yesterday evening and ends this morning is in progress until then.
  const int64_t lateStart = tiles::calMinutes(2026, 12, 2, 23, 0);
  EXPECT_EQ(tiles::calPhase(false, lateStart, dec3(2, 0), dec3(1, 0)), CalPhase::Now);
  EXPECT_EQ(tiles::calPhase(false, lateStart, dec3(2, 0), dec3(2, 0)), CalPhase::Ended);
  // One that runs past midnight is in progress tonight.
  EXPECT_EQ(tiles::calPhase(false, dec3(23, 0), tiles::calMinutes(2026, 12, 4, 1, 0), dec3(23, 30)), CalPhase::Now);
  // An all-day event is neither: it stays "All day" for its day.
  EXPECT_EQ(tiles::calPhase(true, dec3(0, 0), tiles::calMinutes(2026, 12, 4, 0, 0), dec3(15, 0)), CalPhase::AllDay);
  // No length (a reminder): ahead until its minute, then over.
  EXPECT_EQ(tiles::calPhase(false, start, start, dec3(10, 59)), CalPhase::Ahead);
  EXPECT_EQ(tiles::calPhase(false, start, start, dec3(11, 0)), CalPhase::Ended);
}

// The Small tile's one event.
TEST(CalendarTile, SmallTileEvent) {
  EXPECT_EQ(tiles::calSmallPick(nullptr, 0), -1);
  // Today's next timed event, before an all-day one of today that is listed first.
  const CalSlot today[] = {slot(0, CalPhase::AllDay), slot(0, CalPhase::Ahead), slot(0, CalPhase::Ahead),
                           slot(1, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calSmallPick(today, 4), 1);
  // One in progress is today's first.
  const CalSlot running[] = {slot(0, CalPhase::AllDay), slot(0, CalPhase::Now), slot(0, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calSmallPick(running, 3), 1);
  // Only an all-day event left today: that one, before tomorrow's.
  const CalSlot allDay[] = {slot(0, CalPhase::AllDay), slot(1, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calSmallPick(allDay, 2), 0);
  // Nothing today: the next day's first, all-day or not.
  const CalSlot later[] = {slot(1, CalPhase::AllDay), slot(1, CalPhase::Ahead), slot(4, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calSmallPick(later, 3), 0);
  // Ended ones are never picked.
  const CalSlot ended[] = {slot(0, CalPhase::Ended), slot(0, CalPhase::Ended), slot(2, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calSmallPick(ended, 3), 2);
  const CalSlot allEnded[] = {slot(0, CalPhase::Ended)};
  EXPECT_EQ(tiles::calSmallPick(allEnded, 1), -1);
}

// The Wide tile's pages: "1/4", and "1/5" with an all-day event of today first.
TEST(CalendarTile, WideTilePages) {
  uint8_t order[tiles::kCalWidePages];
  EXPECT_EQ(tiles::calWidePages(nullptr, 0, order), 0);
  // Four today and two tomorrow: the next four.
  const CalSlot six[] = {slot(0, CalPhase::Ahead), slot(0, CalPhase::Ahead), slot(0, CalPhase::Ahead),
                         slot(0, CalPhase::Ahead), slot(1, CalPhase::Ahead), slot(1, CalPhase::Ahead)};
  ASSERT_EQ(tiles::calWidePages(six, 6, order), 4);
  EXPECT_EQ(order[0], 0);
  EXPECT_EQ(order[3], 3);
  // An all-day event of today goes first and does not take one of the four.
  const CalSlot withAllDay[] = {slot(0, CalPhase::AllDay), slot(0, CalPhase::Now),   slot(0, CalPhase::Ahead),
                                slot(0, CalPhase::Ahead),  slot(1, CalPhase::Ahead), slot(1, CalPhase::Ahead)};
  ASSERT_EQ(tiles::calWidePages(withAllDay, 6, order), 5);
  EXPECT_EQ(order[0], 0);
  EXPECT_EQ(order[4], 4);
  // An all-day event of a later day counts as one of the four.
  const CalSlot laterAllDay[] = {slot(1, CalPhase::AllDay), slot(1, CalPhase::Ahead), slot(2, CalPhase::Ahead),
                                 slot(3, CalPhase::Ahead),  slot(3, CalPhase::Ahead)};
  EXPECT_EQ(tiles::calWidePages(laterAllDay, 5, order), 4);
  // Ended ones are skipped; fewer events, fewer pages.
  const CalSlot some[] = {slot(0, CalPhase::Ended), slot(0, CalPhase::Ahead), slot(2, CalPhase::Ahead)};
  ASSERT_EQ(tiles::calWidePages(some, 3, order), 2);
  EXPECT_EQ(order[0], 1);
  EXPECT_EQ(order[1], 2);
  // Never more than the tile has pages for.
  CalSlot many[12];
  for (CalSlot& s : many) s = slot(0, CalPhase::AllDay);
  EXPECT_EQ(tiles::calWidePages(many, 12, order), tiles::kCalWidePages);
}

// The words for when an event is (the Small and Wide sheets).
TEST(CalendarTile, WhenWords) {
  const tiles::CalWords words;
  char out[96];
  tiles::calSmallWhen(slot(0, CalPhase::Ahead), "11:00 am", "Thu", words, out, sizeof(out));
  EXPECT_STREQ(out, "11:00 am");
  tiles::calSmallWhen(slot(0, CalPhase::Now), "11:00 am", "Thu", words, out, sizeof(out));
  EXPECT_STREQ(out, "Now");
  tiles::calSmallWhen(slot(0, CalPhase::AllDay), "12:00 am", "Thu", words, out, sizeof(out));
  EXPECT_STREQ(out, "All day");
  tiles::calSmallWhen(slot(1, CalPhase::Ahead), "9:05 am", "Fri", words, out, sizeof(out));
  EXPECT_STREQ(out, "Tomorrow");
  tiles::calSmallWhen(slot(6, CalPhase::Ahead), "3:15 pm", "Wed", words, out, sizeof(out));
  EXPECT_STREQ(out, "Wed 3:15 pm");
  tiles::calSmallWhen(slot(3, CalPhase::AllDay), "12:00 am", "Sun", words, out, sizeof(out));
  EXPECT_STREQ(out, "Sun");

  tiles::calWideWhen(slot(0, CalPhase::Ahead), "11:00 am", "12:00 pm", "Thu 3 Dec", "Work", words, out, sizeof(out));
  EXPECT_STREQ(out, "11:00 am \xE2\x80\x93 12:00 pm \xC2\xB7 Work");
  tiles::calWideWhen(slot(0, CalPhase::Now), "11:00 am", "12:00 pm", "Thu 3 Dec", "Work", words, out, sizeof(out));
  EXPECT_STREQ(out, "Now \xC2\xB7 11:00 am \xE2\x80\x93 12:00 pm \xC2\xB7 Work");
  tiles::calWideWhen(slot(0, CalPhase::AllDay), "", "", "Thu 3 Dec", "Astro", words, out, sizeof(out));
  EXPECT_STREQ(out, "All day \xC2\xB7 Astro");
  tiles::calWideWhen(slot(1, CalPhase::Ahead), "9:05 am", "11:40 am", "Fri 4 Dec", "Gmail", words, out, sizeof(out));
  EXPECT_STREQ(out, "Tomorrow \xC2\xB7 9:05 am \xE2\x80\x93 11:40 am \xC2\xB7 Gmail");
  tiles::calWideWhen(slot(2, CalPhase::AllDay), "", "", "Sat 5 Dec", "Astro", words, out, sizeof(out));
  EXPECT_STREQ(out, "Sat 5 Dec \xC2\xB7 All day \xC2\xB7 Astro");
  // An event with no length has one time; a calendar with no name leaves no dot behind.
  tiles::calWideWhen(slot(0, CalPhase::Ahead), "6:30 pm", "", "Thu 3 Dec", "", words, out, sizeof(out));
  EXPECT_STREQ(out, "6:30 pm");
  // A small buffer is filled, not overrun.
  char tight[12];
  tiles::calWideWhen(slot(1, CalPhase::Ahead), "9:05 am", "11:40 am", "Fri 4 Dec", "Gmail", words, tight, sizeof(tight));
  EXPECT_TRUE(strlen(tight) < sizeof(tight));
}

// The Large tile's agenda at each text size. A Large tile is 206 px; under its head (10 px over it, the head's
// line, 6 px) and over its 10 px bottom margin: 162 px at Medium (head 18), 164 at Small (16), 159 at Large (21).
// A row is the 17 px line's box and 5 px: 23, 26, 28. A heading is 12 px and the head's line: 28, 30, 33.
TEST(CalendarTile, LargeAgendaFitsAtEveryTextSize) {
  // Medium, four events today and two tomorrow (the main mock-up): the four, the heading and one of tomorrow's.
  tiles::CalAgenda a = tiles::calAgenda(162, 26, 30, 4, 2);
  EXPECT_EQ(a.rows, 4);
  EXPECT_TRUE(a.heading);
  EXPECT_EQ(a.nextRows, 1);
  EXPECT_EQ(a.height, 160);
  // Small: the same and room to spare.
  a = tiles::calAgenda(164, 23, 28, 4, 2);
  EXPECT_EQ(a.rows, 4);
  EXPECT_TRUE(a.heading);
  EXPECT_EQ(a.nextRows, 1);
  // Large text: today's four still fit; tomorrow's heading with a row under it does not, so it is left out
  // (a heading is never the last thing on the tile).
  a = tiles::calAgenda(159, 28, 33, 4, 2);
  EXPECT_EQ(a.rows, 4);
  EXPECT_FALSE(a.heading);
  EXPECT_EQ(a.nextRows, 0);
  EXPECT_EQ(a.height, 112);
  // Large text, two today: both, and tomorrow's two under their heading.
  a = tiles::calAgenda(159, 28, 33, 2, 2);
  EXPECT_EQ(a.rows, 2);
  EXPECT_TRUE(a.heading);
  EXPECT_EQ(a.nextRows, 2);
  EXPECT_EQ(a.height, 2 * 28 + 33 + 2 * 28);
  // A long day: as many rows as fit, and no next day while this one is not shown whole.
  a = tiles::calAgenda(162, 26, 30, 9, 3);
  EXPECT_EQ(a.rows, 6);
  EXPECT_FALSE(a.heading);
  // "Nothing today" takes a row; tomorrow follows.
  a = tiles::calAgenda(162, 26, 30, 0, 2);
  EXPECT_EQ(a.rows, 1);
  EXPECT_TRUE(a.heading);
  EXPECT_EQ(a.nextRows, 2);
  // Nothing after this day: no heading.
  a = tiles::calAgenda(162, 26, 30, 2, 0);
  EXPECT_EQ(a.rows, 2);
  EXPECT_FALSE(a.heading);
  // Whatever the measures, nothing is placed past the room: the bottom margin holds.
  for (int room = 0; room <= 220; room += 7) {
    for (const int rowH : {23, 26, 28, 31}) {
      for (const int headH : {28, 30, 33}) {
        for (int day = 0; day <= 8; ++day) {
          for (int next = 0; next <= 6; ++next) {
            const tiles::CalAgenda p = tiles::calAgenda(room, rowH, headH, day, next);
            EXPECT_TRUE(p.height <= room || p.height == 0);
            EXPECT_EQ(p.height, p.rows * rowH + (p.heading ? headH : 0) + p.nextRows * rowH);
            if (p.heading) EXPECT_TRUE(p.nextRows >= 1);
            if (!p.heading) EXPECT_EQ(p.nextRows, 0);
          }
        }
      }
    }
  }
}

// The Small and Wide Calendar tiles' lines at the Large text size, in a 98 px tile (80 px of room: 8 over the head,
// 10 under the last line). Line boxes at Large: label 23, the large line 33, the title 28 (one step down 25, two
// 23), the small line 23, the 15 px last line 21 (it is the smallest face: one step down is the same, 18 here stands
// for the Small text size).
TEST(CalendarTile, SmallAndWideLinesFitAtLargeText) {
  // Small: head, time, title: 23 + 2 + 33 + 23 = 81. The space goes; no line is left out (the title is not one a
  // Calendar tile can do without).
  fit::StackLine small[3] = {stackLine(23, 0, 0, 1), stackLine(33, 2), stackLine(23)};
  EXPECT_TRUE(fit::layoutStack(small, 3, 80));
  for (const fit::StackLine& l : small) EXPECT_FALSE(l.dropped);
  EXPECT_TRUE(small[2].top + small[2].height[small[2].step] <= 80);
  // Wide, a title on one line: head 23, title 28, last line 21.
  fit::StackLine one[3] = {stackLine(23, 0, 0, 1), stackLine(28, 2), stackLine(21)};
  EXPECT_TRUE(fit::layoutStack(one, 3, 80));
  EXPECT_EQ(one[0].step + one[1].step + one[2].step, 0);
  // Wide, a long title on two lines: 23 + 28 + 28 + 21 = 100. The faces step down until all four fit, or the
  // title's second line is the one to go; the last line (when, and which calendar) always stays.
  fit::StackLine two[4] = {stackLine(23, 0, 0, 1), stackLine(28, 1), stackLine(28, 0, 1), stackLine(21)};
  EXPECT_TRUE(fit::layoutStack(two, 4, 80));
  EXPECT_FALSE(two[0].dropped);
  EXPECT_FALSE(two[1].dropped);
  EXPECT_FALSE(two[3].dropped);
  int bottom = 0;
  for (const fit::StackLine& l : two) {
    if (!l.dropped) bottom = l.top + l.height[l.step];
  }
  EXPECT_TRUE(bottom <= 80);
  // Wide, a state ("Tap to load" over the calendars' names): head 23, the cue 35, the names 21 (the line to go).
  fit::StackLine cue[3] = {stackLine(23, 0, 0, 1), stackLine(35, 3), stackLine(21, 0, 1)};
  EXPECT_TRUE(fit::layoutStack(cue, 3, 80));
  EXPECT_FALSE(cue[1].dropped);
  EXPECT_TRUE(cue[1].top + cue[1].height[cue[1].step] + (cue[2].dropped ? 0 : cue[2].height[cue[2].step]) <= 80);
}

// Device info's "Based on" row: CrossPoint's number without a development build's branch and commit.
TEST(AboutText, UpstreamNumberDropsTheDevelopmentSuffix) {
  char out[32];
  EXPECT_STREQ(about::upstreamNumber("2.0.0", out, sizeof(out)), "2.0.0");
  EXPECT_STREQ(about::upstreamNumber("2.0.0-dev-fix-5p-cdd348b9", out, sizeof(out)), "2.0.0");
  EXPECT_STREQ(about::upstreamNumber("2.0.0-rc+abc123", out, sizeof(out)), "2.0.0-rc+abc123");
  EXPECT_STREQ(about::upstreamNumber("dev-picco-sim", out, sizeof(out)), "dev-picco-sim");
  EXPECT_STREQ(about::upstreamNumber(nullptr, out, sizeof(out)), "");
  char small[4];
  EXPECT_STREQ(about::upstreamNumber("2.0.0-dev-x-y", small, sizeof(small)), "2.0");
}

// Settings > System's "Device info" row: the number and its first pre-release word, never a branch or commit.
TEST(AboutText, ShortVersionForTheSettingsRow) {
  char out[32];
  EXPECT_STREQ(about::shortVersion("1.0.1", out, sizeof(out)), "1.0.1");
  EXPECT_STREQ(about::shortVersion("1.0.0-dev-main-0123abcd", out, sizeof(out)), "1.0.0-dev");
  EXPECT_STREQ(about::shortVersion("1.0.1-rc+abc1234", out, sizeof(out)), "1.0.1-rc");
  EXPECT_STREQ(about::shortVersion("1.0.1-rc", out, sizeof(out)), "1.0.1-rc");
  EXPECT_STREQ(about::shortVersion("1.0.1+abc1234", out, sizeof(out)), "1.0.1");
  EXPECT_STREQ(about::shortVersion("dev-picco-sim", out, sizeof(out)), "dev-picco-sim");
  EXPECT_STREQ(about::shortVersion(nullptr, out, sizeof(out)), "");
  char small[4];
  EXPECT_STREQ(about::shortVersion("1.0.0-dev-x-y", small, sizeof(small)), "1.0");
}

// Device info's "Earbuds" row: the remembered devices by name while they fit, else how many.
TEST(AboutText, EarbudsValueNamesOrCounts) {
  char out[48];
  EXPECT_STREQ(about::earbudsValue(nullptr, 0, 26, out, sizeof(out)), "None");
  const char* one[] = {"Zen Air Plus"};
  EXPECT_STREQ(about::earbudsValue(one, 1, 26, out, sizeof(out)), "Zen Air Plus");
  const char* two[] = {"Zen Air Plus", "Buds"};
  EXPECT_STREQ(about::earbudsValue(two, 2, 26, out, sizeof(out)), "Zen Air Plus, Buds");
  const char* longer[] = {"Sample Buds", "Sample Headphones"};
  EXPECT_STREQ(about::earbudsValue(longer, 2, 26, out, sizeof(out)), "2 remembered");
  const char* unnamed[] = {""};
  EXPECT_STREQ(about::earbudsValue(unnamed, 1, 26, out, sizeof(out)), "Unnamed");
  const char* tooLong[] = {"A very long earbud name indeed"};
  EXPECT_STREQ(about::earbudsValue(tooLong, 1, 26, out, sizeof(out)), "1 remembered");
}

// The About card's marks (images/CrossFadeCardMark.h): each run-length picture fills its square exactly, sizes go
// up, and every one keeps the fade: ink and all five lighter steps, never an all-black mark (the brand's rule).
TEST(CardMark, EachSizeIsWholeAndKeepsTheFade) {
  int previous = 0;
  for (const CfCardMarkSize& m : CfCardMarks) {
    EXPECT_EQ(m.width, m.height);
    EXPECT_GT(m.height, previous);
    previous = m.height;
    int pixels = 0;
    int perStep[8] = {};
    for (size_t i = 0; i < m.bytes; ++i) {
      const int step = m.runs[i] >> 5;
      int len = (m.runs[i] & 31) + 1;
      if (len == 32 && i + 1 < m.bytes) len = 32 + m.runs[++i];
      perStep[step] += len;
      pixels += len;
    }
    EXPECT_EQ(pixels, m.width * m.height);
    for (int step = 1; step <= 6; ++step) EXPECT_GT(perStep[step], 0);
    EXPECT_EQ(perStep[7], 0);
  }
}

// --- right to left: the mirrored geometry and where taps land (CfGeometry.h) ----------------------------------------

namespace {
// The Picco's page as CfUi.h lays it out: 28 px sides, content 28..452.
constexpr int kW = 480;
constexpr int kSide = 28;
constexpr int kContentRight = kW - kSide;

// A segmented control's hits as the pages add them (CfUi.h segmentSpan): option k where it was drawn.
void addSegments(ui::HitTable& hits, const int x, const int w, const int n, const bool rtl, const int y, const int h) {
  for (int k = 0; k < n; ++k) {
    const int slot = ui::segmentSlot(k, n, rtl);
    const int sx = ui::segmentEdge(x, w, n, slot);
    hits.add(sx, y, ui::segmentEdge(x, w, n, slot + 1) - sx, h, 7, k);
  }
}
}  // namespace

TEST(Mirror, BoxesLandAtTheOtherEdge) {
  // Left to right nothing moves.
  EXPECT_EQ(ui::mirrorX(kSide, 10, kW, false), kSide);
  // The back chevron's 10 px box at the left margin goes to the right margin; a full-width row stays put.
  EXPECT_EQ(ui::mirrorX(kSide, 10, kW, true), kContentRight - 10);
  EXPECT_EQ(ui::mirrorX(kSide, kContentRight - kSide, kW, true), kSide);
  EXPECT_EQ(ui::mirrorX(0, kW, kW, true), 0);
  // Mirroring twice gives the box back, on every reader's width.
  for (const int w : {480, 540, 552}) {
    for (const int x : {0, 28, 100, 333}) EXPECT_EQ(ui::mirrorX(ui::mirrorX(x, 44, w, true), 44, w, true), x);
  }
  // Inside a tile that keeps its place (x 250, 200 wide, 12 px padding): a 28 px symbol at the tile's left padding
  // goes to its right padding, not to the screen's edge.
  EXPECT_EQ(ui::mirrorIn(262, 28, 250, 200, true), 450 - 12 - 28);
  EXPECT_EQ(ui::mirrorIn(262, 28, 250, 200, false), 262);
  EXPECT_EQ(ui::mirrorIn(kSide, 10, 0, kW, true), ui::mirrorX(kSide, 10, kW, true));
}

TEST(Mirror, TextKeepsToTheStartOfItsBox) {
  // A label 100 px wide in the content box: at the left margin, or right to left ending at the right margin.
  EXPECT_EQ(ui::startX(kSide, kContentRight - kSide, 100, false), kSide);
  EXPECT_EQ(ui::startX(kSide, kContentRight - kSide, 100, true), kContentRight - 100);
  // A value that ends at the right margin (textTo) starts at the left margin right to left: the mirror of its end.
  EXPECT_EQ(ui::mirrorX(kContentRight - 60, 60, kW, true), kSide);
}

TEST(Mirror, BackLinkTapFollowsTheArrow) {
  // "< Settings": a 16 px arrow column and an 80 px label at the left margin, on the 44 px row at y 36.
  const int w = 16 + 80;
  HeaderBackTapTarget::set(ui::mirrorX(kSide, w, kW, false), 36, w, 44);
  EXPECT_TRUE(HeaderBackTapTarget::containsUnpadded(40, 58));
  EXPECT_FALSE(HeaderBackTapTarget::containsUnpadded(440, 58));
  HeaderBackTapTarget::set(ui::mirrorX(kSide, w, kW, true), 36, w, 44);
  EXPECT_TRUE(HeaderBackTapTarget::containsUnpadded(440, 58));
  EXPECT_TRUE(HeaderBackTapTarget::containsUnpadded(kContentRight - 1, 58));
  EXPECT_FALSE(HeaderBackTapTarget::containsUnpadded(40, 58));
  HeaderBackTapTarget::clear();
}

TEST(Mirror, SegmentsRunFromTheRightEnd) {
  // A Settings row's two segments, 220 wide: left to right at the right end (x 232), option 0 first.
  ui::HitTable ltr;
  addSegments(ltr, kContentRight - 220, 220, 2, false, 100, 60);
  ASSERT_NE(ltr.find(250, 130), nullptr);
  EXPECT_EQ(ltr.find(250, 130)->value, 0);
  EXPECT_EQ(ltr.find(440, 130)->value, 1);
  EXPECT_EQ(ltr.find(100, 130), nullptr);  // the label's side
  // Right to left the control is at the left end and option 0 is its right half.
  ui::HitTable rtl;
  addSegments(rtl, ui::mirrorX(kContentRight - 220, 220, kW, true), 220, 2, true, 100, 60);
  ASSERT_NE(rtl.find(200, 130), nullptr);
  EXPECT_EQ(rtl.find(200, 130)->value, 0);
  EXPECT_EQ(rtl.find(40, 130)->value, 1);
  EXPECT_EQ(rtl.find(400, 130), nullptr);
  // Three options across the content: the first at the right end.
  ui::HitTable three;
  addSegments(three, kSide, kContentRight - kSide, 3, true, 0, 56);
  EXPECT_EQ(three.find(kContentRight - 5, 20)->value, 0);
  EXPECT_EQ(three.find(kW / 2, 20)->value, 1);
  EXPECT_EQ(three.find(kSide + 5, 20)->value, 2);
  // The edges are the drawn ones: slot by slot from the left, the last ending inside the 2 px border.
  EXPECT_EQ(ui::segmentEdge(232, 220, 2, 0), 234);
  EXPECT_EQ(ui::segmentEdge(232, 220, 2, 1), 342);
  EXPECT_EQ(ui::segmentEdge(232, 220, 2, 2), 232 + 220 - 2);
}

TEST(Mirror, FooterAndLevelBar) {
  // The footer's "next" link takes the right half; right to left the left half.
  const int half = kW / 2;
  ui::HitTable hits;
  hits.add(ui::mirrorX(half, half, kW, true), 748, half, 52, 1);
  EXPECT_NE(hits.find(100, 770), nullptr);
  EXPECT_EQ(hits.find(380, 770), nullptr);
  // The light's level bar (CfUi levelRow): right to left it sits between the percentage (now at the left) and the
  // label (at the right); the level is read from its left end either way (the bar fills left to right).
  const int barW = kContentRight - 52 - 12 - (kSide + 124 + 12);
  EXPECT_EQ(ui::mirrorX(kSide + 124 + 12, barW, kW, false), kSide + 124 + 12);
  EXPECT_EQ(ui::mirrorX(kSide + 124 + 12, barW, kW, true), kSide + 52 + 12);
  ui::HitTable bar;
  bar.add(ui::mirrorX(kSide + 124 + 12, barW, kW, true), 400, barW, 58, 3);
  EXPECT_NE(bar.find(kSide + 52 + 12 + barW / 4, 420), nullptr);
  EXPECT_EQ(bar.find(kContentRight - 30, 420), nullptr);  // the label's side
}

TEST(Mirror, SwitchKnobIsMirroredAsOnPhones) {
  // Left to right: off at the left end, on at the right end of the 44 px switch.
  EXPECT_EQ(ui::switchKnobX(false, false), 4);
  EXPECT_EQ(ui::switchKnobX(true, false), 24);
  // Right to left (Arabic, Hebrew phones): on is the knob at the left end, off at the right end.
  EXPECT_EQ(ui::switchKnobX(true, true), 4);
  EXPECT_EQ(ui::switchKnobX(false, true), 24);
  // The knob is the mirror of the left-to-right one inside the switch, whichever the state.
  for (const bool on : {false, true}) {
    EXPECT_EQ(ui::switchKnobX(on, true), ui::mirrorIn(ui::switchKnobX(on, false), 16, 0, 44, true));
  }
  // A row's switch, mirrored to the left margin: its knob when on is at the margin's end of it.
  const int sx = ui::mirrorX(kContentRight - 44, 44, kW, true);
  EXPECT_EQ(sx, kSide);
  EXPECT_EQ(sx + ui::switchKnobX(true, true), kSide + 4);
}

TEST(Mirror, DateEditorColumnsReadFromTheRight) {
  // Left to right the fields keep their columns.
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(ui::pickerColumn(i, false, false), i);
    EXPECT_EQ(ui::pickerColumn(i, true, false), i);
  }
  // Right to left the date reads day, month, year from the right.
  EXPECT_EQ(ui::pickerColumn(0, false, true), 2);
  EXPECT_EQ(ui::pickerColumn(1, false, true), 1);
  EXPECT_EQ(ui::pickerColumn(2, false, true), 0);
  // A time keeps hour before minute (its digits' order); AM/PM goes to their left.
  EXPECT_EQ(ui::pickerColumn(0, true, true), 1);
  EXPECT_EQ(ui::pickerColumn(1, true, true), 2);
  EXPECT_EQ(ui::pickerColumn(2, true, true), 0);
  EXPECT_LT(ui::pickerColumn(0, true, true), ui::pickerColumn(1, true, true));
  // Each is a column for every field, none shared.
  for (const bool time : {false, true}) {
    int seen = 0;
    for (int i = 0; i < 3; ++i) seen |= 1 << ui::pickerColumn(i, time, true);
    EXPECT_EQ(seen, 7);
  }
  // The + buttons' taps go where their columns are drawn (the editor: 20 px inside the content, 12 px gaps).
  const int inner = 20;
  const int gap = 12;
  const int colW = (kContentRight - kSide - 2 * inner - 2 * gap) / 3;
  ui::HitTable hits;
  for (int i = 0; i < 3; ++i) hits.add(kSide + inner + ui::pickerColumn(i, false, true) * (colW + gap), 200, colW, 48, 5, i);
  EXPECT_EQ(hits.find(kContentRight - inner - 10, 220)->value, 0);  // the day, at the right
  EXPECT_EQ(hits.find(kW / 2, 220)->value, 1);
  EXPECT_EQ(hits.find(kSide + inner + 10, 220)->value, 2);  // the year, at the left
}

TEST(Mirror, TapsOnAWhollyMirroredList) {
  // Left to right a tap is where it lands.
  EXPECT_EQ(ui::mirrorTap(40, kW, false), 40);
  // A tap is in a mirrored box exactly when its mirror is in the box drawn left to right, on every reader's width.
  for (const int w : {480, 540, 552}) {
    for (const int bx : {0, 28, 200}) {
      const int bw = 52;
      const int shown = ui::mirrorX(bx, bw, w, true);
      for (int x = shown - 2; x < shown + bw + 2; ++x) {
        const bool inShown = x >= shown && x < shown + bw;
        const int lx = ui::mirrorTap(x, w, true);
        EXPECT_EQ(inShown, lx >= bx && lx < bx + bw);
      }
    }
  }
  // A Podcasts row's button (52 px at the right margin left to right): right to left at the left margin.
  const int button = kContentRight - 52;
  EXPECT_EQ(ui::mirrorX(button, 52, kW, true), kSide);
  EXPECT_GE(ui::mirrorTap(kSide + 10, kW, true), button);
  EXPECT_LT(ui::mirrorTap(kSide + 10, kW, true), kContentRight);
  // The three tabs (New, Shows, On device) across the content: right to left New is the right third.
  const int sw = kContentRight - kSide;
  const auto tabAt = [&](const int x) { return (ui::mirrorTap(x, kW, true) - kSide) * 3 / sw; };
  EXPECT_EQ(tabAt(kContentRight - 5), 0);
  EXPECT_EQ(tabAt(kW / 2), 1);
  EXPECT_EQ(tabAt(kSide + 5), 2);
  // The "‹ Home" link's 150 px from the start edge: right to left the last 150 px.
  EXPECT_EQ(ui::mirrorX(0, 150, kW, true), kW - 150);
}

TEST(Mirror, HitTableFindsTheLastAddedAndPadsSmallTargets) {
  ui::HitTable hits;
  hits.add(0, 0, 480, 800, 1);
  hits.add(ui::mirrorX(kContentRight - 44, 44, kW, true), 300, 44, 24, 2);  // a switch, mirrored
  ASSERT_NE(hits.find(kSide + 10, 310), nullptr);
  EXPECT_EQ(hits.find(kSide + 10, 310)->id, 2);
  EXPECT_EQ(hits.find(kSide + 10, 290)->id, 2);  // 24 px high: padded to 44
  EXPECT_EQ(hits.find(kContentRight - 10, 310)->id, 1);
}

// --- The Index theme's rows (CfRowWrap): the name wraps, the tail (the event's time) is never cut ------------------

namespace {
// 10 px a character (a UTF-8 lead byte), as a stand-in for the font.
int tenPerLetter(const void*, const char* s) {
  int n = 0;
  for (; *s; ++s) n += (static_cast<unsigned char>(*s) & 0xC0) != 0x80;
  return n * 10;
}
}  // namespace

TEST(IndexRow, NameAndTimeOnOneLineWhenTheyFit) {
  home::rowwrap::Lines l;
  home::rowwrap::layout("Meeting with John", " \xC2\xB7 11:30 am", 300, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 1);
  EXPECT_STREQ(l.line[0], "Meeting with John \xC2\xB7 11:30 am");
  EXPECT_FALSE(l.shortened);
}

// The 6p cut ("Meeting … · Tue 11:30 am"): the name now wraps, and its last word goes down with the time.
TEST(IndexRow, TheNameWrapsAndTheTimeEndsTheSecondLine) {
  home::rowwrap::Lines l;
  home::rowwrap::layout("Meeting with John", " \xC2\xB7 11:30 am", 200, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "Meeting with");
  EXPECT_STREQ(l.line[1], "John \xC2\xB7 11:30 am");
  EXPECT_FALSE(l.shortened);
}

TEST(IndexRow, OnlyANameLongerThanTwoLinesEndsInAnEllipsisAndTheTimeStays) {
  home::rowwrap::Lines l;
  home::rowwrap::layout("Quarterly planning review with the whole design team", " \xC2\xB7 Thu 9:00 am", 220,
                        tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "Quarterly planning");
  EXPECT_TRUE(l.shortened);
  EXPECT_STREQ(l.line[1], "review\xE2\x80\xA6 \xC2\xB7 Thu 9:00 am");
  EXPECT_LE(tenPerLetter(nullptr, l.line[0]), 220);
  EXPECT_LE(tenPerLetter(nullptr, l.line[1]), 220);
}

TEST(IndexRow, WithoutATailATitleWrapsTheSameWay) {
  home::rowwrap::Lines l;
  home::rowwrap::layout("The Orchard Ledger", "", 120, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "The Orchard");
  EXPECT_STREQ(l.line[1], "Ledger");
  home::rowwrap::layout("A very long audiobook title that goes on", "", 120, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "A very long");
  EXPECT_STREQ(l.line[1], "audiobook t\xE2\x80\xA6");  // as much as fits, then the ellipsis (as wrapText())
  EXPECT_TRUE(l.shortened);
}

TEST(IndexRow, AWordWiderThanTheRowIsSplitBetweenLetters) {
  home::rowwrap::Lines l;
  home::rowwrap::layout("Donaudampfschifffahrt", " \xC2\xB7 9:00", 100, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "Donaudampf");
  EXPECT_TRUE(l.shortened);
  EXPECT_LE(tenPerLetter(nullptr, l.line[1]), 100);
  EXPECT_NE(strstr(l.line[1], " \xC2\xB7 9:00"), nullptr);
}

TEST(IndexRow, LettersOutsideAsciiAreNeverSplit) {
  home::rowwrap::Lines l;
  // "Встреча с Иваном" (16 letters, 29 bytes) with its time, 200 px: two lines, whole letters.
  home::rowwrap::layout("\xD0\x92\xD1\x81\xD1\x82\xD1\x80\xD0\xB5\xD1\x87\xD0\xB0 \xD1\x81 "
                        "\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBC",
                        " \xC2\xB7 11:30", 150, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "\xD0\x92\xD1\x81\xD1\x82\xD1\x80\xD0\xB5\xD1\x87\xD0\xB0 \xD1\x81");
  EXPECT_STREQ(l.line[1], "\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBC \xC2\xB7 11:30");
}

TEST(IndexRow, ANameThatFitsAloneButNotWithItsTimeStillKeepsTheTime) {
  home::rowwrap::Lines l;
  // One word: it cannot take a word down with it, so the time has the second line.
  home::rowwrap::layout("Dentist", " \xC2\xB7 Wed 8:45 am", 140, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[0], "Dentist");
  EXPECT_STREQ(l.line[1], "\xC2\xB7 Wed 8:45 am");
  // A time wider than the row is still drawn whole, and nothing of the name is said to be cut.
  home::rowwrap::layout("Dentist", " \xC2\xB7 Wed 8:45 am", 100, tenPerLetter, nullptr, l);
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.line[1], "\xC2\xB7 Wed 8:45 am");
  EXPECT_FALSE(l.shortened);
}

// --- The Large Weather tile's days and foot (CfWeatherPages: fitDays, spreadKeep) -------------------------------

// Five days in a 392 px row (480 px screen): 78 px columns, 6 px kept clear at their sides together.
TEST(WeatherTileDays, PairsBesideEachOtherWhereTheyFit) {
  const int hi[5] = {20, 20, 20, 20, 20};
  const int lo[5] = {18, 18, 18, 18, 18};
  const auto fit = home::wxpages::fitDays(hi, lo, 5, 392, 5, 2, 6, true);
  EXPECT_EQ(fit.days, 5);
  EXPECT_EQ(fit.gap, 5);
  EXPECT_FALSE(fit.stacked);
}

// 6p at Medium in °F: "52° 36°" was 73 px in a 78 px column, and the next pair began where it ended.
TEST(WeatherTileDays, CloserThenStackedThenFewerDays) {
  const int hi[5] = {38, 38, 38, 38, 38};
  const int lo[5] = {30, 30, 30, 30, 30};
  // 38 + 5 + 30 = 73 > 72; 38 + 2 + 30 = 70: closer.
  auto fit = home::wxpages::fitDays(hi, lo, 5, 392, 5, 2, 6, true);
  EXPECT_EQ(fit.days, 5);
  EXPECT_EQ(fit.gap, 2);
  EXPECT_FALSE(fit.stacked);
  // Wider still (Large text): the high over the low, five days kept.
  const int hiL[5] = {44, 44, 44, 44, 44};
  const int loL[5] = {36, 36, 36, 36, 36};
  fit = home::wxpages::fitDays(hiL, loL, 5, 392, 6, 2, 6, true);
  EXPECT_EQ(fit.days, 5);
  EXPECT_TRUE(fit.stacked);
  // No height for the extra line: four days, beside each other (98 px columns).
  fit = home::wxpages::fitDays(hiL, loL, 5, 392, 6, 2, 6, false);
  EXPECT_EQ(fit.days, 4);
  EXPECT_EQ(fit.gap, 6);
  EXPECT_FALSE(fit.stacked);
}

// Three digits and minus signs ("102° 88°", "-12° -21°"): the widest day decides for the row, so the columns stay
// equal.
TEST(WeatherTileDays, TheWidestDayDecidesForTheWholeRow) {
  const int hi[5] = {30, 30, 50, 30, 30};
  const int lo[5] = {24, 24, 38, 24, 24};
  auto fit = home::wxpages::fitDays(hi, lo, 5, 392, 5, 2, 6, false);
  EXPECT_EQ(fit.days, 4);  // 50 + 5 + 38 = 93 is over 98 - 6; 50 + 2 + 38 = 90 is not
  EXPECT_EQ(fit.gap, 2);
  fit = home::wxpages::fitDays(hi, lo, 5, 392, 5, 2, 6, true);
  EXPECT_EQ(fit.days, 5);  // stacked: 50 fits 78 - 6
  EXPECT_TRUE(fit.stacked);
  // A narrow tile and nothing fits: one day, as close as it goes.
  fit = home::wxpages::fitDays(hi, lo, 5, 60, 5, 2, 6, false);
  EXPECT_EQ(fit.days, 1);
}

// The foot at Medium: "Sunrise 7:01", "Sunset 4:29", "UV 1", "See more ›" (strong).
TEST(WeatherTileFoot, ItemsThatDoNotFitLeaveFromTheOneBeforeSeeMore) {
  const int w[4] = {110, 105, 40, 95};
  bool keep[4];
  // 350 + 3 gaps of 10 = 380: all fit 392.
  EXPECT_EQ(home::wxpages::spreadKeep(w, 4, 3, 392, 10, keep), 4);
  // 6p's line was wider than the tile: UV goes first, not drawn under "See more ›".
  EXPECT_EQ(home::wxpages::spreadKeep(w, 4, 3, 370, 10, keep), 3);
  EXPECT_TRUE(keep[0]);
  EXPECT_TRUE(keep[1]);
  EXPECT_FALSE(keep[2]);
  EXPECT_TRUE(keep[3]);
  // Narrower: Sunset too; "See more ›" always stays.
  EXPECT_EQ(home::wxpages::spreadKeep(w, 4, 3, 300, 10, keep), 2);
  EXPECT_TRUE(keep[0]);
  EXPECT_FALSE(keep[1]);
  EXPECT_TRUE(keep[3]);
}

TEST(WeatherTileFoot, WithoutAStrongItemTheLastLeavesFirst) {
  const int w[3] = {120, 130, 110};  // feels like, humidity, air (the second page)
  bool keep[3];
  EXPECT_EQ(home::wxpages::spreadKeep(w, 3, -1, 392, 10, keep), 3);
  EXPECT_EQ(home::wxpages::spreadKeep(w, 3, -1, 300, 10, keep), 2);
  EXPECT_TRUE(keep[0]);
  EXPECT_TRUE(keep[1]);
  EXPECT_FALSE(keep[2]);
}

// --- The Sleep Screen setting (CfSleepChoices): five offered, the stored numbers unchanged ------------------------

TEST(SleepChoices, FiveInTheOwnersOrder) {
  using namespace cf::sleep;
  ASSERT_EQ(kOfferedCount, 5);
  EXPECT_EQ(kOffered[0], kTiles);
  EXPECT_EQ(kOffered[1], kCover);
  EXPECT_EQ(kOffered[2], kCustom);
  EXPECT_EQ(kOffered[3], kDark);
  EXPECT_EQ(kOffered[4], kLight);
  // The stored numbers are CrossPoint's (settings.json files already on cards keep their meaning).
  EXPECT_EQ(kDark, 0);
  EXPECT_EQ(kLight, 1);
  EXPECT_EQ(kCustom, 2);
  EXPECT_EQ(kCover, 3);
  EXPECT_EQ(kTiles, 9);
  EXPECT_EQ(kWideTiles, 10);
  // A row and its stored number, both ways.
  for (int i = 0; i < kOfferedCount; ++i) {
    EXPECT_EQ(storedAt(static_cast<uint8_t>(i)), kOffered[i]);
    EXPECT_EQ(position(kOffered[i]), i);
  }
  EXPECT_EQ(storedAt(9), kTiles);  // past the list: the first
}

TEST(SleepChoices, OfferedNumbersLoadAsTheyAre) {
  using namespace cf::sleep;
  for (const uint8_t m : {kTiles, kCover, kCustom, kDark, kLight}) {
    const Loaded l = load(m);
    EXPECT_EQ(l.mode, m);
    EXPECT_FALSE(l.wide);
    EXPECT_FALSE(l.moved);
  }
}

TEST(SleepChoices, CoverAndCustomLoadsAsCover) {
  const auto l = cf::sleep::load(cf::sleep::kCoverCustom);
  EXPECT_EQ(l.mode, cf::sleep::kCover);
  EXPECT_FALSE(l.wide);
  EXPECT_TRUE(l.moved);
}

TEST(SleepChoices, TransparentLoadsAsCustom) {
  const auto l = cf::sleep::load(cf::sleep::kTransparent);
  EXPECT_EQ(l.mode, cf::sleep::kCustom);
  EXPECT_TRUE(l.moved);
}

TEST(SleepChoices, CoverAndTransparentLoadsAsCover) {
  const auto l = cf::sleep::load(cf::sleep::kCoverTransparent);
  EXPECT_EQ(l.mode, cf::sleep::kCover);
  EXPECT_TRUE(l.moved);
}

TEST(SleepChoices, NoneLoadsAsDark) {
  const auto l = cf::sleep::load(cf::sleep::kBlank);
  EXPECT_EQ(l.mode, cf::sleep::kDark);
  EXPECT_TRUE(l.moved);
}

TEST(SleepChoices, QuickResumeLoadsAsDark) {
  const auto l = cf::sleep::load(cf::sleep::kQuickResume);
  EXPECT_EQ(l.mode, cf::sleep::kDark);
  EXPECT_TRUE(l.moved);
}

TEST(SleepChoices, WideTilesLoadsAsTilesWithTheWideLayout) {
  const auto l = cf::sleep::load(cf::sleep::kWideTiles);
  EXPECT_EQ(l.mode, cf::sleep::kTiles);
  EXPECT_TRUE(l.wide);
  EXPECT_TRUE(l.moved);
  // Shown as the Tiles row until the file is saved again with Tiles.
  EXPECT_EQ(cf::sleep::position(cf::sleep::kWideTiles), 0);
}

TEST(SleepChoices, AMovedNumberStaysWhereItLanded) {
  using namespace cf::sleep;
  // Loaded once, saved with what it loaded as, loaded again: nothing moves the second time.
  for (uint8_t saved = 0; saved < kStoredCount; ++saved) {
    const Loaded first = load(saved);
    const Loaded again = load(first.mode);
    EXPECT_EQ(again.mode, first.mode);
    EXPECT_FALSE(again.moved);
    EXPECT_GE(position(first.mode), 0);
  }
  // A number no build stored: the fallback (Tiles unless told otherwise).
  EXPECT_EQ(load(200).mode, kTiles);
  EXPECT_TRUE(load(200).moved);
  EXPECT_EQ(load(200, kDark).mode, kDark);
}
