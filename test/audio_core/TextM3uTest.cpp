#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

TEST(NaturalSort, DigitsCompareByValue) {
  EXPECT_TRUE(naturalLess("Chapter 2.mp3", "Chapter 10.mp3"));
  EXPECT_FALSE(naturalLess("Chapter 10.mp3", "Chapter 2.mp3"));
  EXPECT_TRUE(naturalLess("track9", "track10"));
  EXPECT_TRUE(naturalLess("a1b2", "a1b10"));
  EXPECT_EQ(naturalCompare("abc", "abc"), 0);
}

TEST(NaturalSort, CaseInsensitiveAscii) {
  EXPECT_EQ(naturalCompare("Hello", "hello"), 0);
  EXPECT_TRUE(naturalLess("apple", "Banana"));
  EXPECT_TRUE(naturalLess("Apple", "banana"));
}

TEST(NaturalSort, LeadingZerosAndPrefixes) {
  EXPECT_EQ(naturalCompare("01", "1"), 0);
  EXPECT_TRUE(naturalLess("track 01", "track 2"));
  EXPECT_TRUE(naturalLess("a", "ab"));
  EXPECT_TRUE(naturalLess("", "a"));
  EXPECT_FALSE(naturalLess("a", "a"));
  EXPECT_TRUE(naturalLess("file 99999999999999999999", "file 100000000000000000000"));
}

TEST(NaturalSort, TheIsNotSpecialCased) {
  EXPECT_TRUE(naturalLess("The Zebra", "Zebra"));  // sorts under T
  EXPECT_TRUE(naturalLess("The Zebra", "Apple") == false);
}

TEST(SortKey, StripsArticlesAndPunctuation) {
  char k[64];
  sortKey("The Beatles", k, sizeof(k));
  EXPECT_STREQ(k, "Beatles");
  sortKey("the beatles", k, sizeof(k));
  EXPECT_STREQ(k, "beatles");
  sortKey("A Tribe Called Quest", k, sizeof(k));
  EXPECT_STREQ(k, "Tribe Called Quest");
  sortKey("  \"Weird Al\"", k, sizeof(k));
  EXPECT_STREQ(k, "Weird Al\"");
  sortKey("...And Justice For All", k, sizeof(k));
  EXPECT_STREQ(k, "And Justice For All");
  sortKey("(The) Who", k, sizeof(k));
  EXPECT_STREQ(k, "The) Who");  // only a leading "The " is an article
}

TEST(SortKey, KeepsNonArticles) {
  char k[64];
  sortKey("A-ha", k, sizeof(k));
  EXPECT_STREQ(k, "A-ha");
  sortKey("Theater", k, sizeof(k));
  EXPECT_STREQ(k, "Theater");
  sortKey("The", k, sizeof(k));
  EXPECT_STREQ(k, "The");
  sortKey("A", k, sizeof(k));
  EXPECT_STREQ(k, "A");
  sortKey("", k, sizeof(k));
  EXPECT_STREQ(k, "");
}

TEST(SortKey, TruncatesAtCodePoint) {
  char k[6];
  sortKey("ab\xC3\xA9\xC3\xA9\xC3\xA9", k, sizeof(k));  // a b e' e' e' -> room for 5 bytes
  EXPECT_STREQ(k, "ab\xC3\xA9\xC3\xA9"[0] ? "ab\xC3\xA9" : "");
  EXPECT_EQ(std::strlen(k), 4u);
}

TEST(Utf8, InvalidBytesAreReplaced) {
  char out[16];
  Utf8Out o(out, sizeof(out));
  const uint8_t bad[] = {'a', 0xFF, 'b', 0xC3, 0x28, 'c'};
  o.putUtf8(bad, sizeof(bad));
  EXPECT_STREQ(out, "a?b?(c");
}

namespace {
struct Collect {
  std::vector<std::string> v;
  bool stopAfter = false;
};
bool onEntry(const char* p, void* ctx) {
  Collect* c = static_cast<Collect*>(ctx);
  c->v.push_back(p);
  return !c->stopAfter;
}
Collect parse(const std::string& text, const char* dir, bool stop = false) {
  Bytes b(text.begin(), text.end());
  MemFile f(b);
  Collect c;
  c.stopAfter = stop;
  EXPECT_TRUE(parseM3u(f, dir, onEntry, &c));
  return c;
}
}  // namespace

TEST(M3u, ResolvesRelativeAndSkipsDirectives) {
  Collect c =
      parse("#EXTM3U\r\n#EXTINF:123,Artist - Title\r\nsong one.mp3\r\n\r\n../other/two.flac\r\n./sub/three.m4a\r\n",
            "/sd/Music/Playlists");
  ASSERT_EQ(c.v.size(), 3u);
  EXPECT_EQ(c.v[0], "/sd/Music/Playlists/song one.mp3");
  EXPECT_EQ(c.v[1], "/sd/Music/other/two.flac");
  EXPECT_EQ(c.v[2], "/sd/Music/Playlists/sub/three.m4a");
}

TEST(M3u, BackslashesAbsoluteBomAndNoFinalNewline) {
  Collect c = parse("\xEF\xBB\xBF#EXTM3U\n\\sd\\Music\\a.mp3\nsub\\b.mp3\nlast.mp3", "/sd/lists/");
  ASSERT_EQ(c.v.size(), 3u);
  EXPECT_EQ(c.v[0], "/sd/Music/a.mp3");
  EXPECT_EQ(c.v[1], "/sd/lists/sub/b.mp3");
  EXPECT_EQ(c.v[2], "/sd/lists/last.mp3");
}

TEST(M3u, SkipsUrlsDriveLettersAndHonoursStop) {
  Collect c = parse("http://example.com/a.mp3\nC:\\Music\\b.mp3\nok.mp3\nsecond.mp3\n", "/m");
  ASSERT_EQ(c.v.size(), 2u);
  EXPECT_EQ(c.v[0], "/m/ok.mp3");
  Collect s = parse("a.mp3\nb.mp3\nc.mp3\n", "/m", true);
  EXPECT_EQ(s.v.size(), 1u);
}

TEST(M3u, DotDotAtRootAndLongLines) {
  Collect c = parse("../../x.mp3\n", "/a");
  ASSERT_EQ(c.v.size(), 1u);
  EXPECT_EQ(c.v[0], "/x.mp3");
  std::string longLine(2000, 'x');
  Collect d = parse(longLine + ".mp3\nshort.mp3\n", "/m");
  ASSERT_EQ(d.v.size(), 1u);  // the over-long line is dropped, parsing continues
  EXPECT_EQ(d.v[0], "/m/short.mp3");
}

TEST(FormatFromPath, Extensions) {
  EXPECT_EQ(static_cast<int>(formatFromPath("/a/b/Song.MP3")), static_cast<int>(Format::Mp3));
  EXPECT_EQ(static_cast<int>(formatFromPath("x.m4a")), static_cast<int>(Format::Mp4Aac));
  EXPECT_EQ(static_cast<int>(formatFromPath("x.M4B")), static_cast<int>(Format::Mp4Aac));
  EXPECT_EQ(static_cast<int>(formatFromPath("x.mp4")), static_cast<int>(Format::Mp4Aac));
  EXPECT_EQ(static_cast<int>(formatFromPath("x.Flac")), static_cast<int>(Format::Flac));
  EXPECT_EQ(static_cast<int>(formatFromPath("x.txt")), static_cast<int>(Format::Unknown));
  EXPECT_EQ(static_cast<int>(formatFromPath("noext")), static_cast<int>(Format::Unknown));
}
