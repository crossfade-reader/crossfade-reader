#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

namespace {

struct T {
  const char* path;
  const char* title;
  const char* artist;
  const char* albumArtist;
  const char* album;
  uint16_t trackNo, discNo, year;
  uint32_t durationMs;
  bool cover;
};

TrackInfo make(const T& t) {
  TrackInfo ti;
  std::memset(&ti, 0, sizeof(ti));
  ti.format = Format::Mp3;
  std::strncpy(ti.title, t.title, sizeof(ti.title) - 1);
  std::strncpy(ti.artist, t.artist, sizeof(ti.artist) - 1);
  std::strncpy(ti.albumArtist, t.albumArtist, sizeof(ti.albumArtist) - 1);
  std::strncpy(ti.album, t.album, sizeof(ti.album) - 1);
  ti.trackNo = t.trackNo;
  ti.discNo = t.discNo;
  ti.year = t.year;
  ti.durationMs = t.durationMs;
  if (t.cover) {
    ti.coverType = CoverType::Jpeg;
    ti.coverOffset = 0x1'0000'0123ull;  // beyond 32 bits on purpose
    ti.coverLength = 777;
  }
  return ti;
}

const T kTracks[] = {
    {"/m/Beatles/Abbey Road/03 Something.mp3", "Something", "The Beatles", "", "Abbey Road", 3, 0, 1969, 183000, false},
    {"/m/Beatles/Abbey Road/01 Come Together.mp3", "Come Together", "The Beatles", "", "Abbey Road", 1, 0, 1969, 259000,
     true},
    {"/m/Beatles/Abbey Road/02 Something Else.mp3", "Maxwell's Silver Hammer", "The Beatles", "", "abbey road", 2, 0, 0,
     207000, false},
    {"/m/Beatles/Let It Be/01 Two of Us.mp3", "Two of Us", "The Beatles", "", "Let It Be", 1, 0, 1970, 217000, true},
    {"/m/Tribe/MM/01 Steppin.mp3", "Steppin' It Up", "A Tribe Called Quest", "", "Midnight Marauders", 1, 0, 1993,
     200000, false},
    {"/m/Beck/Odelay/01 Devils Haircut.mp3", "Devils Haircut", "Beck", "", "Odelay", 1, 0, 1996, 193000, false},
    {"/m/Beck/Sea Change/01 The Golden Age.mp3", "The Golden Age", "Beck", "", "Sea Change", 1, 0, 2002, 215000, false},
    {"/m/Comp/Disc 2/05 Beta.mp3", "Beta", "Zed", "Various Artists", "Greatest Hits", 5, 2, 2001, 100000, false},
    {"/m/Comp/Disc 1/01 Alpha.mp3", "Alpha", "Yan", "Various Artists", "Greatest Hits", 1, 1, 2001, 100000, false},
    {"/m/Comp/Disc 1/02 Gamma.mp3", "Gamma", "Xi", "Various Artists", "Greatest Hits", 2, 1, 2001, 100000, false},
    {"/m/Other/Greatest Hits/a.mp3", "Other Hit", "Some Band", "", "Greatest Hits", 1, 0, 1980, 90000, false},
    // no album tag: grouped by folder; filenames ordered naturally because there are no track numbers
    {"/m/Loose Folder/Track 10.mp3", "Ten", "Beck", "", "", 0, 0, 0, 1000, false},
    {"/m/Loose Folder/Track 2.mp3", "Two", "Beck", "", "", 0, 0, 0, 1000, false},
    {"/m/Loose Folder/Track 1.mp3", "", "Beck", "", "", 0, 0, 0, 1000, false},  // title falls back to the file name
};
constexpr int kN = sizeof(kTracks) / sizeof(kTracks[0]);

Bytes writeIndex(const T* tracks, int n, bool reverse = false) {
  VecSink sink;
  IndexWriter w(sink);
  for (int i = 0; i < n; i++) {
    const T& t = tracks[reverse ? n - 1 - i : i];
    EXPECT_TRUE(w.addTrack(t.path, make(t), 1000u + static_cast<uint32_t>(i), 5000u + static_cast<uint32_t>(i)));
  }
  EXPECT_TRUE(w.finish());
  return sink.d;
}

std::vector<std::string> albumNames(IndexReader& r) {
  std::vector<std::string> v;
  for (uint32_t i = 0; i < r.albumCount(); i++) {
    IndexAlbum a;
    EXPECT_TRUE(r.getAlbum(i, a));
    v.push_back(std::string(a.name) + "|" + a.artist);
  }
  return v;
}

}  // namespace

TEST(MusicIndex, RoundTripCountsAndGrouping) {
  Bytes data = writeIndex(kTracks, kN);
  MemFile f(data);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  EXPECT_EQ(r.trackCount(), static_cast<uint32_t>(kN));
  // albums: (artist, album) pairs, case-insensitive; same name by different artists stays apart
  auto names = albumNames(r);
  const std::vector<std::string> expect = {"Abbey Road|The Beatles",
                                           "Greatest Hits|Some Band",
                                           "Greatest Hits|Various Artists",
                                           "Let It Be|The Beatles",
                                           "Loose Folder|Beck",
                                           "Midnight Marauders|A Tribe Called Quest",
                                           "Odelay|Beck",
                                           "Sea Change|Beck"};
  EXPECT_TRUE(names == expect);
  // artists sorted by key: Beatles, Beck, Some Band, Tribe Called Quest, Various Artists
  ASSERT_EQ(r.artistCount(), 5u);
  const char* artists[] = {"The Beatles", "Beck", "Some Band", "A Tribe Called Quest", "Various Artists"};
  const uint32_t albumCounts[] = {2, 3, 1, 1, 1};
  const uint32_t trackCounts[] = {4, 5, 1, 1, 3};
  for (uint32_t i = 0; i < 5; i++) {
    IndexArtist a;
    ASSERT_TRUE(r.getArtist(i, a));
    EXPECT_STREQ(a.name, artists[i]);
    EXPECT_EQ(a.albumCount, albumCounts[i]);
    EXPECT_EQ(a.trackCount, trackCounts[i]);
  }
}

TEST(MusicIndex, AlbumDetailsYearCoverAndTrackOrder) {
  Bytes data = writeIndex(kTracks, kN);
  MemFile f(data);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  IndexAlbum ab;
  ASSERT_TRUE(r.getAlbum(0, ab));  // Abbey Road
  EXPECT_STREQ(ab.name, "Abbey Road");
  EXPECT_EQ(ab.trackCount, 3u);
  EXPECT_EQ(ab.year, 1969);  // lowest non-zero year
  uint32_t ids[8];
  ASSERT_EQ(r.albumTracks(0, ids, 8), 3);
  IndexTrack t;
  const char* order[] = {"Come Together", "Maxwell's Silver Hammer", "Something"};
  for (int i = 0; i < 3; i++) {
    ASSERT_TRUE(r.getTrackById(ids[i], t));
    EXPECT_STREQ(t.title, order[i]);
    EXPECT_EQ(t.albumIdx, 0u);
  }
  EXPECT_EQ(ab.firstTrack, ids[0]);
  ASSERT_TRUE(r.getTrackById(ab.coverTrack, t));  // first track in order that has art
  EXPECT_STREQ(t.title, "Come Together");
  EXPECT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));
  EXPECT_EQ(t.coverOffset, 0x1'0000'0123ull);
  EXPECT_EQ(t.coverLength, 777u);
  // paging
  uint32_t two[2];
  ASSERT_EQ(r.albumTracks(0, two, 2, 1), 2);
  EXPECT_EQ(two[0], ids[1]);
  EXPECT_EQ(r.albumTracks(0, two, 2, 3), 0);
  // compilation: disc 1 tracks before disc 2
  IndexAlbum gh;
  ASSERT_TRUE(r.getAlbum(2, gh));
  EXPECT_STREQ(gh.artist, "Various Artists");
  ASSERT_EQ(r.albumTracks(2, ids, 8), 3);
  const char* comp[] = {"Alpha", "Gamma", "Beta"};
  for (int i = 0; i < 3; i++) {
    ASSERT_TRUE(r.getTrackById(ids[i], t));
    EXPECT_STREQ(t.title, comp[i]);
  }
  EXPECT_EQ(gh.coverTrack, kIndexNone);
  // no track numbers: natural file name order, empty title falls back to the file name
  IndexAlbum loose;
  ASSERT_TRUE(r.getAlbum(4, loose));
  EXPECT_STREQ(loose.name, "Loose Folder");
  ASSERT_EQ(r.albumTracks(4, ids, 8), 3);
  const char* looseOrder[] = {"Track 1", "Two", "Ten"};
  for (int i = 0; i < 3; i++) {
    ASSERT_TRUE(r.getTrackById(ids[i], t));
    EXPECT_STREQ(t.title, looseOrder[i]);
  }
}

TEST(MusicIndex, SortedViews) {
  Bytes data = writeIndex(kTracks, kN);
  MemFile f(data);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  // songs by title key
  std::vector<std::string> titles;
  for (uint32_t i = 0; i < r.trackCount(); i++) {
    IndexTrack t;
    ASSERT_TRUE(r.getTrack(i, t));
    titles.push_back(t.title);
  }
  const std::vector<std::string> expect = {"Alpha",
                                           "Beta",
                                           "Come Together",
                                           "Devils Haircut",
                                           "Gamma",
                                           "Maxwell's Silver Hammer",
                                           "Other Hit",
                                           "Something",
                                           "Steppin' It Up",
                                           "Ten",
                                           "The Golden Age",
                                           "Track 1",
                                           "Two",
                                           "Two of Us"};
  // "The Golden Age" sorts under G; compute the expected order with the same rule
  std::vector<std::string> sorted = expect;
  std::sort(sorted.begin(), sorted.end(), [](const std::string& a, const std::string& b) {
    char ka[64], kb[64];
    sortKey(a.c_str(), ka, sizeof(ka));
    sortKey(b.c_str(), kb, sizeof(kb));
    return naturalLess(ka, kb);
  });
  EXPECT_TRUE(titles == sorted);
  EXPECT_STREQ(titles[4].c_str(), "Gamma");
  // artistAlbums: year then name
  IndexArtist a;
  uint32_t albums[8];
  ASSERT_TRUE(r.getArtist(0, a));
  ASSERT_STREQ(a.name, "The Beatles");
  ASSERT_EQ(r.artistAlbums(0, albums, 8), 2);
  IndexAlbum al;
  ASSERT_TRUE(r.getAlbum(albums[0], al));
  EXPECT_STREQ(al.name, "Abbey Road");  // 1969
  ASSERT_TRUE(r.getAlbum(albums[1], al));
  EXPECT_STREQ(al.name, "Let It Be");  // 1970
  EXPECT_EQ(al.artistIdx, 0u);
  // Beck: 1996 Odelay, 2002 Sea Change, then the year-less folder album last
  ASSERT_EQ(r.artistAlbums(1, albums, 8), 3);
  const char* beck[] = {"Odelay", "Sea Change", "Loose Folder"};
  for (int i = 0; i < 3; i++) {
    ASSERT_TRUE(r.getAlbum(albums[i], al));
    EXPECT_STREQ(al.name, beck[i]);
    EXPECT_EQ(al.artistIdx, 1u);
  }
}

TEST(MusicIndex, InsertionOrderDoesNotMatter) {
  Bytes a = writeIndex(kTracks, kN);
  Bytes b = writeIndex(kTracks, kN, /*reverse=*/true);
  MemFile fa(a), fb(b);
  IndexReader ra, rb;
  ASSERT_TRUE(ra.open(&fa));
  ASSERT_TRUE(rb.open(&fb));
  EXPECT_TRUE(albumNames(ra) == albumNames(rb));
  for (uint32_t i = 0; i < ra.trackCount(); i++) {
    IndexTrack x, y;
    ASSERT_TRUE(ra.getTrack(i, x));
    ASSERT_TRUE(rb.getTrack(i, y));
    EXPECT_STREQ(x.path, y.path);
  }
}

TEST(MusicIndex, FindByPathAndChangeDetection) {
  Bytes data = writeIndex(kTracks, kN);
  MemFile f(data);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  for (int i = 0; i < kN; i++) {
    const int64_t id = r.findTrackByPath(kTracks[i].path);
    ASSERT_GE(id, 0);
    IndexTrack t;
    ASSERT_TRUE(r.getTrackById(static_cast<uint32_t>(id), t));
    EXPECT_STREQ(t.path, kTracks[i].path);
    EXPECT_EQ(t.fileSize, 1000u + static_cast<uint32_t>(i));
    EXPECT_TRUE(r.trackUnchanged(static_cast<uint32_t>(id), 1000u + static_cast<uint32_t>(i),
                                 5000u + static_cast<uint32_t>(i)));
    EXPECT_FALSE(r.trackUnchanged(static_cast<uint32_t>(id), 1000u + static_cast<uint32_t>(i), 1));
    EXPECT_EQ(static_cast<int>(t.format), static_cast<int>(Format::Mp3));
  }
  EXPECT_EQ(r.findTrackByPath("/m/nope.mp3"), -1);
  EXPECT_EQ(r.findTrackByPath(""), -1);
  EXPECT_EQ(r.findTrackByPath("/m/Beatles/Abbey Road/01 Come Together.mp3x"), -1);
}

TEST(MusicIndex, EmptyAndInvalidFiles) {
  Bytes data = writeIndex(nullptr, 0);
  MemFile f(data);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  EXPECT_EQ(r.trackCount(), 0u);
  EXPECT_EQ(r.albumCount(), 0u);
  IndexTrack t;
  EXPECT_FALSE(r.getTrack(0, t));
  EXPECT_EQ(r.findTrackByPath("/x"), -1);
  Bytes good = writeIndex(kTracks, kN);
  Bytes badMagic = good;
  badMagic[0] = 'X';
  MemFile fm(badMagic);
  EXPECT_FALSE(r.open(&fm));
  Bytes badVersion = good;
  badVersion[4] = 9;
  MemFile fv(badVersion);
  EXPECT_FALSE(r.open(&fv));
  Bytes trunc(good.begin(), good.begin() + static_cast<long>(good.size() / 2));
  MemFile ft(trunc);
  EXPECT_FALSE(r.open(&ft));
  Bytes tiny(10, 0);
  MemFile fz(tiny);
  EXPECT_FALSE(r.open(&fz));
}

TEST(MusicIndex, RejectsOverlongPathsAndHonoursTheCap) {
  VecSink sink;
  IndexWriter w(sink);
  TrackInfo ti;
  std::memset(&ti, 0, sizeof(ti));
  std::string longPath(300, 'a');
  EXPECT_FALSE(w.addTrack(longPath.c_str(), ti, 1, 1));
  char path[32];
  uint32_t ok = 0;
  for (uint32_t i = 0; i < kIndexMaxTracks + 5; i++) {
    std::snprintf(path, sizeof(path), "/m/%06u.mp3", i);
    if (w.addTrack(path, ti, i, i)) ok++;
  }
  EXPECT_EQ(ok, kIndexMaxTracks);
  EXPECT_TRUE(w.finish());
  MemFile f(sink.d);
  IndexReader r;
  ASSERT_TRUE(r.open(&f));
  EXPECT_EQ(r.trackCount(), kIndexMaxTracks);
  EXPECT_EQ(r.findTrackByPath("/m/012345.mp3"), 12345);
}

namespace {
size_t g_cur = 0, g_peak = 0;
void* countingAlloc(size_t n) {
  uint8_t* p = static_cast<uint8_t*>(std::malloc(n + 16));
  if (!p) return nullptr;
  std::memcpy(p, &n, sizeof(n));
  g_cur += n;
  if (g_cur > g_peak) g_peak = g_cur;
  return p + 16;
}
void countingFree(void* q) {
  if (!q) return;
  uint8_t* p = static_cast<uint8_t*>(q) - 16;
  size_t n;
  std::memcpy(&n, p, sizeof(n));
  g_cur -= n;
  std::free(p);
}
void* plainAlloc(size_t n) { return std::malloc(n); }
void plainFree(void* p) { std::free(p); }

// Peak writer memory for n typical tracks (70 character paths, shared artists and albums).
size_t peakFor(uint32_t n) {
  setAllocator(countingAlloc, countingFree);
  g_cur = g_peak = 0;
  {
    VecSink sink;
    IndexWriter w(sink);
    for (uint32_t i = 0; i < n; i++) {
      char path[96], title[64], artist[32], album[32];
      std::snprintf(path, sizeof(path), "/Music/Artist %04u/Album %05u/%02u Some Rather Long Track Name.flac", i / 100,
                    i / 12, i % 12 + 1);
      std::snprintf(title, sizeof(title), "Track Title Number %u", i);
      std::snprintf(artist, sizeof(artist), "Artist %04u", i / 100);
      std::snprintf(album, sizeof(album), "Album %05u", i / 12);
      TrackInfo ti;
      std::memset(&ti, 0, sizeof(ti));
      std::strcpy(ti.title, title);
      std::strcpy(ti.artist, artist);
      std::strcpy(ti.album, album);
      ti.trackNo = static_cast<uint16_t>(i % 12 + 1);
      EXPECT_TRUE(w.addTrack(path, ti, i, i));
    }
    EXPECT_TRUE(w.finish());
  }
  const size_t peak = g_peak;
  EXPECT_EQ(g_cur, 0u);  // everything released
  setAllocator(plainAlloc, plainFree);
  return peak;
}
}  // namespace

TEST(MusicIndex, WriterMemoryIsBounded) {
  const size_t p5k = peakFor(5000);
  const size_t p20k = peakFor(20000);
  std::printf("[ info ] writer peak heap: 5000 tracks = %zu KB, 20000 tracks = %zu KB\n", p5k / 1024, p20k / 1024);
  EXPECT_LT(p5k, 1000u * 1024);
  EXPECT_LT(p20k, 3900u * 1024);
}

TEST(MusicIndex, CustomAllocatorIsUsedForEverything) {
  setAllocator(countingAlloc, countingFree);
  g_cur = g_peak = 0;
  {
    Bytes data = writeIndex(kTracks, kN);
    EXPECT_GT(g_peak, 0u);
  }
  EXPECT_EQ(g_cur, 0u);
  setAllocator(plainAlloc, plainFree);
}
