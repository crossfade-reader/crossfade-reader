// Host tests for Podcasts' Find (7a-14): reading the directory's answers (src/audio/PodcastDirectory.cpp) against
// Apple's real answers saved on 2026-12-14 (fixtures/: a search for "history", the US top chart, a lookup by id, the
// History category's chart), the JSON field reader under it (src/radio/RadioJson.h: escapes, \uXXXX, cuts on a
// character's boundary), answers cut short or not JSON at all, the picture addresses, the questions' addresses, the
// same-feed rule and the country the charts start from.
// test/podcast_find/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "audio/PodcastDirectory.h"
#include "radio/RadioJson.h"

namespace dir = audio::podcast::dir;

namespace {

std::string fixture(const char* name) {
  std::ifstream in(std::string(FIXTURE_DIR) + "/" + name, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

int read(const dir::Answer kind, const std::string& body, dir::FoundList& out) {
  return dir::apple().read(kind, body.data(), body.size(), out);
}

bool validUtf8(const char* s) {
  for (const auto* p = reinterpret_cast<const unsigned char*>(s); *p;) {
    const int n = *p < 0x80 ? 1 : (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 0;
    if (n == 0) return false;
    for (int i = 1; i < n; i++) {
      if ((p[i] & 0xC0) != 0x80) return false;
    }
    p += n;
  }
  return true;
}

}  // namespace

// --- Apple's answers -----------------------------------------------------------------------------------------------

TEST(PodcastFind, SearchAnswerKeepsShowsWithAFeed) {
  dir::FoundList list;
  // 20 results, two of them without a feed address ("Dark History", "Conspiracy Theories"): left out.
  ASSERT_EQ(read(dir::Answer::Search, fixture("search-history.json"), list), 18);
  ASSERT_EQ(list.count(), 18);
  const dir::Found& f = list.at(0);
  EXPECT_STREQ(f.name, "History That Doesn't Suck");
  EXPECT_STREQ(f.author, "Prof. Greg Jackson");
  EXPECT_STREQ(f.genre, "History");
  EXPECT_EQ(f.episodes, 241);
  EXPECT_EQ(f.id, 1291579828u);
  EXPECT_FALSE(f.explicitShow);
  EXPECT_STREQ(f.feedUrl, "https://rss.amperwave.net/v2/feed/audacynetwork/e69da14a26973f1dc761432876205254");
  EXPECT_NE(strstr(f.artwork, "mza_17847109988024788034.jpg/100x100bb.jpg"), nullptr);
  // Raw UTF-8 in the answer stays as it is.
  EXPECT_STREQ(list.at(2).author, "The HISTORY\xC2\xAE Channel | Back Pocket Studios");
  for (int i = 0; i < list.count(); i++) {
    EXPECT_STRNE(list.at(i).name, "Dark History");
    EXPECT_TRUE(list.at(i).feedUrl[0]);
    EXPECT_EQ(list.about(i)[0], '\0');  // a search gives no descriptions
  }
  // An id past 32 bits ("History's Greatest Mysteries", 6801242598).
  bool big = false;
  for (int i = 0; i < list.count(); i++) big = big || list.at(i).id == 6801242598ull;
  EXPECT_TRUE(big);
}

TEST(PodcastFind, TopChartHasNoFeedButAnIdAndTheExplicitMark) {
  dir::FoundList list;
  ASSERT_EQ(read(dir::Answer::Top, fixture("top-us.json"), list), 20);
  EXPECT_STREQ(list.at(0).name, "The Daily");
  EXPECT_STREQ(list.at(0).author, "The New York Times");
  EXPECT_STREQ(list.at(0).genre, "News");
  EXPECT_EQ(list.at(0).id, 1200361736u);
  EXPECT_EQ(list.at(0).feedUrl[0], '\0');
  EXPECT_FALSE(list.at(0).explicitShow);
  // Apple spells it "Explict" here.
  EXPECT_STREQ(list.at(3).name, "Pardon My Take");
  EXPECT_TRUE(list.at(3).explicitShow);
  EXPECT_STREQ(list.at(3).genre, "Sports");
}

TEST(PodcastFind, LookupGivesTheFeed) {
  dir::FoundList one(2);
  ASSERT_EQ(read(dir::Answer::Search, fixture("lookup-the-daily.json"), one), 1);
  EXPECT_STREQ(one.at(0).feedUrl, "https://feeds.simplecast.com/Sl5CSM3S");
  EXPECT_EQ(one.at(0).episodes, 2811);
}

TEST(PodcastFind, CategoryChartWithDescriptions) {
  dir::FoundList list;
  ASSERT_EQ(read(dir::Answer::Category, fixture("category-history.json"), list), 20);
  const dir::Found& f = list.at(0);
  EXPECT_STREQ(f.name, "The Rest Is History");
  EXPECT_STREQ(f.author, "Goalhanger");
  EXPECT_STREQ(f.genre, "History");
  EXPECT_EQ(f.id, 1537788786u);
  // The largest of its pictures.
  EXPECT_NE(strstr(f.artwork, "/170x170bb.png"), nullptr);
  // ’ read as UTF-8, the line ends as spaces, the runs of them one.
  EXPECT_EQ(strncmp(list.about(0), "Take a deep dive into History\xE2\x80\x99s biggest moments", 49), 0);
  EXPECT_EQ(strstr(list.about(0), "  "), nullptr);
  EXPECT_TRUE(validUtf8(list.about(0)));
  EXPECT_LT(strlen(list.about(0)), dir::kAboutBytes);
}

TEST(PodcastFind, AnswersCutShortOrNotJson) {
  dir::FoundList list;
  const std::string search = fixture("search-history.json");
  // Cut in the middle: the shows before the cut are kept.
  const int part = read(dir::Answer::Search, search.substr(0, search.size() / 2), list);
  EXPECT_GT(part, 3);
  EXPECT_LT(part, 18);
  for (int i = 0; i < list.count(); i++) EXPECT_TRUE(validUtf8(list.at(i).name));
  // Cut before the list began, an error page, nothing, an object of another kind.
  list.clear();
  EXPECT_EQ(read(dir::Answer::Search, search.substr(0, 20), list), -1);
  EXPECT_EQ(read(dir::Answer::Search, "<html><body>Too many requests</body></html>", list), -1);
  EXPECT_EQ(read(dir::Answer::Search, "", list), -1);
  EXPECT_EQ(read(dir::Answer::Top, "{\"errors\":[{\"status\":\"404\"}]}", list), -1);
  EXPECT_EQ(read(dir::Answer::Category, "\x01\x02garbage{{{[[[\"", list), -1);
  // A valid answer with no shows.
  EXPECT_EQ(read(dir::Answer::Search, "{\"resultCount\":0,\"results\":[]}", list), 0);
  EXPECT_EQ(read(dir::Answer::Category, "{\"feed\":{\"author\":{\"name\":{\"label\":\"iTunes Store\"}}}}", list), 0);
  EXPECT_EQ(list.count(), 0);
  // Each kind on every cut of a real answer: never more than it holds, never a crash (ASan).
  const std::string top = fixture("top-us.json");
  const std::string cat = fixture("category-history.json");
  for (size_t n = 0; n < cat.size(); n += 997) {
    dir::FoundList l;
    EXPECT_LE(read(dir::Answer::Category, cat.substr(0, n), l), 20);
    dir::FoundList t;
    EXPECT_LE(read(dir::Answer::Top, top.substr(0, std::min(n, top.size())), t), 20);
  }
}

TEST(PodcastFind, ExplicitFromTheEpisodesMarkAndOnlyPodcasts) {
  // Apple marks a show itself "notExplicit" even when it is: its episodes' mark and its rating say it.
  const std::string body =
      R"({"resultCount":4,"results":[)"
      R"({"kind":"podcast","collectionName":"A","feedUrl":"https://a.example/f","collectionExplicitness":"notExplicit","trackExplicitness":"explicit"},)"
      R"({"kind":"podcast","collectionName":"B","feedUrl":"https://b.example/f","contentAdvisoryRating":"Explicit"},)"
      R"({"kind":"podcast-episode","collectionName":"C","feedUrl":"https://c.example/f"},)"
      R"({"kind":"podcast","collectionName":"D","feedUrl":"ftp://d.example/f"},)"
      R"({"kind":"podcast","collectionName":"","feedUrl":"https://e.example/f"},)"
      R"({"kind":"podcast","collectionName":"F","feedUrl":"https://f.example/f","trackExplicitness":"cleaned","contentAdvisoryRating":"Clean"}]})";
  dir::FoundList list;
  ASSERT_EQ(read(dir::Answer::Search, body, list), 3);
  EXPECT_STREQ(list.at(0).name, "A");
  EXPECT_TRUE(list.at(0).explicitShow);
  EXPECT_TRUE(list.at(1).explicitShow);
  EXPECT_STREQ(list.at(2).name, "F");
  EXPECT_FALSE(list.at(2).explicitShow);
}

TEST(PodcastFind, ListIsFullAtItsCapacity) {
  dir::FoundList two(2);
  EXPECT_EQ(read(dir::Answer::Search, fixture("search-history.json"), two), 2);
  EXPECT_EQ(two.count(), 2);
}

// --- The JSON field reader -----------------------------------------------------------------------------------------

// JSON written with '~' for its backslashes (the escapes stay escapes in this file, whatever edits it).
std::string esc(std::string s) {
  for (char& c : s) {
    if (c == '~') c = '\\';
  }
  return s;
}

TEST(PodcastFind, JsonEscapesAndUnicode) {
  const std::string text = esc(
      R"({"a":"Caf~u00e9 ~"Noir~" a~/b ~~ x","b":"~ud83c~udfa7 Live","c":"half ~ud800 alone","d":"tab~there~nnew~bline~fend",)"
      R"("e":"nul~u0000x","n":1234,"t":true})");
  const char* obj = text.c_str();
  const char* end = obj + text.size();
  char out[80];
  ASSERT_TRUE(radio::json::field(obj, end, "a", out, sizeof(out)));
  EXPECT_STREQ(out, "Caf\xC3\xA9 \"Noir\" a/b \\ x");
  ASSERT_TRUE(radio::json::field(obj, end, "b", out, sizeof(out)));
  EXPECT_STREQ(out, "\xF0\x9F\x8E\xA7 Live");  // a pair of halves: one character
  ASSERT_TRUE(radio::json::field(obj, end, "c", out, sizeof(out)));
  EXPECT_STREQ(out, "half  alone");  // half of a pair alone: dropped
  ASSERT_TRUE(radio::json::field(obj, end, "d", out, sizeof(out)));
  EXPECT_STREQ(out, "tab here new line end");
  ASSERT_TRUE(radio::json::field(obj, end, "e", out, sizeof(out)));
  EXPECT_STREQ(out, "nul x");
  ASSERT_TRUE(radio::json::field(obj, end, "n", out, sizeof(out)));
  EXPECT_STREQ(out, "1234");
  EXPECT_FALSE(radio::json::field(obj, end, "missing", out, sizeof(out)));
  EXPECT_STREQ(out, "");
}

TEST(PodcastFind, JsonCutsOnACharactersBoundary) {
  // Raw UTF-8 and escaped: a value longer than the room is cut before the character that does not fit.
  const char* raw = "{\"k\":\"ab\xC3\xA9\xC3\xA9\xE2\x80\x99z\"}";
  char out[6];
  ASSERT_TRUE(radio::json::field(raw, raw + strlen(raw), "k", out, sizeof(out)));
  EXPECT_STREQ(out, "ab\xC3\xA9");
  const std::string escaped = esc(R"({"k":"abc~u00e9~u00e9"})");
  ASSERT_TRUE(radio::json::field(escaped.c_str(), escaped.c_str() + escaped.size(), "k", out, sizeof(out)));
  EXPECT_STREQ(out, "abc\xC3\xA9");  // the first fits whole, the second does not
  char tiny[3];
  const char* emoji = "{\"k\":\"\xF0\x9F\x8E\xA7\"}";
  ASSERT_TRUE(radio::json::field(emoji, emoji + strlen(emoji), "k", tiny, sizeof(tiny)));
  EXPECT_STREQ(tiny, "");
  // A show's name longer than the record keeps: cut whole, still UTF-8.
  std::string longName =
      R"({"resultCount":1,"results":[{"kind":"podcast","feedUrl":"https://x.example/f","collectionName":")";
  for (int i = 0; i < 60; i++) longName += "\xC3\xA9";
  longName += R"("}]})";
  dir::FoundList list;
  ASSERT_EQ(read(dir::Answer::Search, longName, list), 1);
  EXPECT_TRUE(validUtf8(list.at(0).name));
  EXPECT_LT(strlen(list.at(0).name), sizeof(list.at(0).name));
  EXPECT_GE(strlen(list.at(0).name), sizeof(list.at(0).name) - 2);
}

// --- Addresses -----------------------------------------------------------------------------------------------------

TEST(PodcastFind, PictureAddresses) {
  char out[300];
  ASSERT_TRUE(
      dir::artworkAt("https://is1-ssl.mzstatic.com/image/thumb/Podcasts221/v4/ab/64/x/mza_1508.jpg/100x100bb.png", 64,
                     out, sizeof(out)));
  EXPECT_STREQ(out, "http://is1-ssl.mzstatic.com/image/thumb/Podcasts221/v4/ab/64/x/mza_1508.jpg/64x64bb.jpg");
  ASSERT_TRUE(
      dir::artworkAt("https://is3-ssl.mzstatic.com/image/thumb/P/v4/a/mza_9.png/170x170bb.png", 120, out, sizeof(out)));
  EXPECT_STREQ(out, "http://is3-ssl.mzstatic.com/image/thumb/P/v4/a/mza_9.png/120x120bb.jpg");
  // Not Apple's picture server, or no size part: as it is.
  ASSERT_TRUE(dir::artworkAt("https://example.com/art/100x100bb.jpg", 64, out, sizeof(out)));
  EXPECT_STREQ(out, "https://example.com/art/100x100bb.jpg");
  ASSERT_TRUE(dir::artworkAt("https://a1.mzstatic.com/us/r30/cover.jpg", 64, out, sizeof(out)));
  EXPECT_STREQ(out, "https://a1.mzstatic.com/us/r30/cover.jpg");
  EXPECT_FALSE(dir::artworkAt("", 64, out, sizeof(out)));
  EXPECT_FALSE(dir::artworkAt("ftp://x/y.jpg", 64, out, sizeof(out)));
  char small[20];
  EXPECT_FALSE(dir::artworkAt("https://is1-ssl.mzstatic.com/image/thumb/a/100x100bb.jpg", 64, small, sizeof(small)));
  EXPECT_STREQ(small, "");
}

TEST(PodcastFind, QuestionsAddresses) {
  const dir::Source& apple = dir::apple();
  char out[400];
  ASSERT_TRUE(apple.search("caf\xC3\xA9 & tea", "DE", 20, out, sizeof(out)));
  EXPECT_STREQ(
      out,
      "https://itunes.apple.com/search?media=podcast&entity=podcast&limit=20&country=de&term=caf%C3%A9%20%26%20tea");
  EXPECT_FALSE(apple.search("", "us", 20, out, sizeof(out)));
  ASSERT_TRUE(apple.top("gb", 20, out, sizeof(out)));
  EXPECT_STREQ(out, "https://rss.marketingtools.apple.com/api/v2/gb/podcasts/top/20/podcasts.json");
  ASSERT_TRUE(apple.categoryTop("us", 1488, 20, out, sizeof(out)));
  EXPECT_STREQ(out, "https://itunes.apple.com/us/rss/toppodcasts/limit=20/genre=1488/json");
  ASSERT_TRUE(apple.lookup(6801242598ull, "fr", out, sizeof(out)));
  EXPECT_STREQ(out, "https://itunes.apple.com/lookup?id=6801242598&entity=podcast&country=fr");
  EXPECT_FALSE(apple.lookup(0, "fr", out, sizeof(out)));
  // A country that is not two letters: the United States.
  ASSERT_TRUE(apple.top("", 10, out, sizeof(out)));
  EXPECT_NE(strstr(out, "/v2/us/"), nullptr);
}

TEST(PodcastFind, SameFeedAndSameName) {
  EXPECT_TRUE(dir::sameFeed("https://feeds.megaphone.fm/GLT4787413333", "http://feeds.megaphone.fm/GLT4787413333/"));
  EXPECT_TRUE(dir::sameFeed("https://www.Example.com/rss", "https://example.com/rss"));
  EXPECT_FALSE(dir::sameFeed("https://example.com/RSS", "https://example.com/rss"));  // the path's case counts
  EXPECT_FALSE(dir::sameFeed("https://example.com/a", "https://example.com/b"));
  EXPECT_FALSE(dir::sameFeed("", ""));
  EXPECT_TRUE(dir::sameName(" The Daily ", "the daily"));
  EXPECT_FALSE(dir::sameName("The Daily", "The Daily Show"));
  EXPECT_FALSE(dir::sameName("", ""));
}

// --- Tables and text -----------------------------------------------------------------------------------------------

TEST(PodcastFind, CountryFromTheLanguage) {
  EXPECT_STREQ(dir::countryForLanguage("EN"), "us");
  EXPECT_STREQ(dir::countryForLanguage("DE"), "de");
  EXPECT_STREQ(dir::countryForLanguage("PT"), "br");
  EXPECT_STREQ(dir::countryForLanguage("P2"), "pt");
  EXPECT_STREQ(dir::countryForLanguage("SV"), "se");
  EXPECT_STREQ(dir::countryForLanguage("UK"), "ua");
  EXPECT_STREQ(dir::countryForLanguage("CAV"), "es");
  EXPECT_STREQ(dir::countryForLanguage("FA"), "us");  // no Apple country
  EXPECT_STREQ(dir::countryForLanguage("XX"), "us");
  EXPECT_STREQ(dir::countryForLanguage(nullptr), "us");
}

TEST(PodcastFind, CountriesAndCategories) {
  ASSERT_EQ(dir::countryCount(), 170);
  EXPECT_STREQ(dir::country(0).name, "Albania");
  EXPECT_STREQ(dir::country(dir::countryCount() - 1).name, "Zimbabwe");
  EXPECT_GE(dir::countryIndex("us"), 0);
  EXPECT_EQ(dir::countryIndex("me"), -1);  // the chart server did not answer for it
  EXPECT_EQ(dir::countryIndex(""), -1);
  for (int i = 0; i < dir::countryCount(); i++) {
    EXPECT_EQ(strlen(dir::country(i).code), 2u);
    EXPECT_EQ(dir::countryIndex(dir::country(i).code), i);  // no country twice
  }
  ASSERT_EQ(dir::categoryCount(), 19);
  EXPECT_EQ(dir::category(0).id, 1301);
  EXPECT_STREQ(dir::category(17).name, "True Crime");
  EXPECT_EQ(dir::category(17).id, 1488);
}

TEST(PodcastFind, CleanTextAndEncoding) {
  char out[15];
  dir::cleanText("  a\tb\n\n  c  ", out, sizeof(out));
  EXPECT_STREQ(out, "a b c");
  dir::cleanText("abcdefghijkl\xE2\x80\x99xyz", out, sizeof(out));  // the ’ would end past the room: left out
  EXPECT_STREQ(out, "abcdefghijkl");
  char enc[8];
  EXPECT_FALSE(dir::urlEncode("\xC3\xA9\xC3\xA9", enc, sizeof(enc)));  // does not fit: false
  EXPECT_FALSE(dir::urlEncode("a-b_c.d~", enc, sizeof(enc)));
  char nine[9];
  ASSERT_TRUE(dir::urlEncode("a-b_c.d~", nine, sizeof(nine)));
  EXPECT_STREQ(nine, "a-b_c.d~");
  char wide[32];
  ASSERT_TRUE(dir::urlEncode("a b+c", wide, sizeof(wide)));
  EXPECT_STREQ(wide, "a%20b%2Bc");
  EXPECT_EQ(dir::hashText("a"), 0xE40C292Cu);  // FNV-1a
}
