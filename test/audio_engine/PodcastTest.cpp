// Podcasts: the RSS feed parser (src/audio/PodcastFeed.cpp), the episode store on the card
// (src/audio/PodcastLibrary.cpp), playing an episode (AudioPlayer) and the recent-listening list for Home
// (src/audio/RecentAudio.cpp).
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "EngineTestUtil.h"
#include "ListenRules.h"
#include "PodcastFeed.h"
#include "PodcastLibrary.h"
#include "RecentAudio.h"

using namespace enginetest;
using audio::podcast::Episode;
using audio::podcast::FeedParser;
using audio::podcast::Format;
using audio::podcast::Library;
using audio::podcast::Row;
using audio::podcast::Show;

namespace {

struct Parsed {
  std::vector<Episode> slots;
  Show show;
  int count = 0;
  int seen = 0;
  int unplayable = 0;
  bool ok = false;
  std::string error;
};

// Feeds `xml` in pieces of `chunk` bytes.
Parsed parse(const std::string& xml, const int capacity = 50, const size_t chunk = 1 << 20) {
  Parsed r;
  r.slots.resize(static_cast<size_t>(capacity));
  FeedParser p(r.slots.data(), capacity);
  bool fed = true;
  for (size_t at = 0; at < xml.size() && fed; at += chunk) {
    fed = p.feed(xml.data() + at, std::min(chunk, xml.size() - at));
  }
  r.ok = fed && p.finish();
  r.show = p.show();
  r.count = p.count();
  r.seen = p.itemsSeen();
  r.unplayable = p.itemsUnplayable();
  r.error = p.error();
  r.slots.resize(static_cast<size_t>(r.count));
  return r;
}

std::string fixtureText(const char* name) {
  const std::vector<uint8_t> b = audiotest::readFile(audiotest::fixture(name));
  return std::string(b.begin(), b.end());
}

std::string item(const char* guid, const char* title, const char* date, const char* url,
                 const char* type = "audio/mpeg", const char* extra = "") {
  std::string s = "<item>";
  if (guid) s += std::string("<guid>") + guid + "</guid>";
  s += std::string("<title>") + title + "</title>";
  if (date) s += std::string("<pubDate>") + date + "</pubDate>";
  s += extra;
  if (url) s += std::string("<enclosure url=\"") + url + "\" type=\"" + type + "\" length=\"1000\"/>";
  return s + "</item>";
}

std::string rss(const std::string& items, const char* channelExtra = "") {
  return std::string(
             "<?xml version=\"1.0\"?><rss version=\"2.0\" "
             "xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel><title>Test Show</title>") +
         channelExtra + items + "</channel></rss>";
}

const char* kDay = "Mon, 2 Nov 2026 08:00:00 +0000";

}  // namespace

TEST(PodcastDates, Rfc822AndTheVariantsFeedsUse) {
  int64_t t = 0;
  ASSERT_TRUE(audio::podcast::parseRfc822("Tue, 1 Dec 2026 10:45:00 +0000", t));
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("Wed, 25 Nov 2026 11:00:00 -0000", t));
  EXPECT_EQ(t, 1795604400);
  ASSERT_TRUE(audio::podcast::parseRfc822("Tue, 01 Dec 2026 05:45:00 -0500", t));
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("1 Dec 2026 10:45 GMT", t));  // no day name, no seconds
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("Tue, 01 Dec 2026 02:45:00 PST", t));
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("2026-12-01T10:45:00Z", t));  // ISO 8601 in <pubDate>
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("2026-12-01T11:45:00+01:00", t));
  EXPECT_EQ(t, 1796121900);
  ASSERT_TRUE(audio::podcast::parseRfc822("Tuesday, 1 December 2026 10:45:00 +0000", t));
  EXPECT_EQ(t, 1796121900);
  EXPECT_FALSE(audio::podcast::parseRfc822("yesterday", t));
  EXPECT_FALSE(audio::podcast::parseRfc822("", t));
  EXPECT_FALSE(audio::podcast::parseRfc822("Tue, 41 Dec 2026", t));
}

TEST(PodcastDurations, ClockAndSecondsForms) {
  EXPECT_EQ(audio::podcast::parseDuration("00:35:53"), 2153u);
  EXPECT_EQ(audio::podcast::parseDuration("1:39:39"), 5979u);
  EXPECT_EQ(audio::podcast::parseDuration("62:03"), 3723u);
  EXPECT_EQ(audio::podcast::parseDuration("4123"), 4123u);
  EXPECT_EQ(audio::podcast::parseDuration("4123.75"), 4123u);
  EXPECT_EQ(audio::podcast::parseDuration(" 12:00 "), 720u);
  EXPECT_EQ(audio::podcast::parseDuration("about an hour"), 0u);
  EXPECT_EQ(audio::podcast::parseDuration(""), 0u);
  EXPECT_EQ(audio::podcast::parseDuration("1:2:3:4"), 0u);
}

TEST(PodcastFormats, FromTypeElseTheAddress) {
  using audio::podcast::formatOf;
  EXPECT_EQ(formatOf("audio/mpeg", "https://x/a"), Format::Mp3);
  EXPECT_EQ(formatOf("audio/mp3", ""), Format::Mp3);
  EXPECT_EQ(formatOf("audio/x-m4a", ""), Format::M4a);
  EXPECT_EQ(formatOf("audio/mp4", ""), Format::M4a);
  EXPECT_EQ(formatOf("video/mp4", "https://x/a.mp4"), Format::Unknown);
  EXPECT_EQ(formatOf("audio/aac", "https://x/a.aac"), Format::Unknown);  // ADTS is not played
  EXPECT_EQ(formatOf("", "https://x/default.mp3?aid=rss&x=1"), Format::Mp3);
  EXPECT_EQ(formatOf("application/octet-stream", "https://x/a.M4A"), Format::M4a);
  EXPECT_EQ(formatOf(nullptr, nullptr), Format::Unknown);
}

TEST(PodcastFeed, ReadsShowAndEpisodes) {
  const Parsed r = parse(rss(
      item("g1", "First &amp; Best", kDay, "https://x/1.mp3", "audio/mpeg", "<itunes:duration>12:00</itunes:duration>"),
      "<itunes:author>Someone</itunes:author><itunes:image href=\"https://x/art.jpg\"/>"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_STREQ(r.show.title, "Test Show");
  EXPECT_STREQ(r.show.author, "Someone");
  EXPECT_STREQ(r.show.artwork, "https://x/art.jpg");
  ASSERT_EQ(r.count, 1);
  EXPECT_STREQ(r.slots[0].title, "First & Best");
  EXPECT_EQ(r.slots[0].durationS, 720u);
  EXPECT_EQ(r.slots[0].format, Format::Mp3);
  EXPECT_EQ(r.slots[0].sizeBytes, 1000u);
  EXPECT_EQ(r.slots[0].id, audio::rules::hashText("g1"));
}

TEST(PodcastFeed, TheSameInAnyChunking) {
  const std::string xml = fixtureText("podcasts/simplecast_shaped.xml");
  const Parsed whole = parse(xml);
  for (const size_t chunk : {1u, 7u, 512u}) {
    const Parsed bits = parse(xml, 50, chunk);
    ASSERT_TRUE(bits.ok) << chunk;
    ASSERT_EQ(bits.count, whole.count);
    for (int i = 0; i < whole.count; i++) {
      EXPECT_STREQ(bits.slots[i].title, whole.slots[i].title);
      EXPECT_STREQ(bits.slots[i].url, whole.slots[i].url);
      EXPECT_EQ(bits.slots[i].published, whole.slots[i].published);
    }
  }
}

TEST(PodcastFeed, SimplecastShapedFeed) {
  const Parsed r = parse(fixtureText("podcasts/simplecast_shaped.xml"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_STREQ(r.show.title, "The Morning Report");
  EXPECT_STREQ(r.show.author, "Example News Company");
  // <itunes:image> wins over the channel's <image><url>.
  EXPECT_STREQ(r.show.artwork,
               "https://image.example-cdn.com/images/aaaa/bbbb/3000x3000/show-art-original.jpg?aid=rss_feed");
  EXPECT_EQ(r.seen, 3);
  EXPECT_EQ(r.unplayable, 1);  // the item without audio
  ASSERT_EQ(r.count, 2);
  EXPECT_STREQ(r.slots[0].title, "A Senator on Shaking Up Washington, and His Own Party");
  EXPECT_EQ(r.slots[0].durationS, 2153u);
  EXPECT_EQ(r.slots[0].sizeBytes, 34450868u);
  EXPECT_EQ(r.slots[0].published, 1796121900);
  // Entities in the address are decoded.
  EXPECT_NE(strstr(r.slots[0].url, "aid=rss_feed&awCollectionId=03d8b493&awEpisodeId"), nullptr);
  EXPECT_EQ(strncmp(r.slots[0].url, "https://dts.podtrac.com/redirect.mp3/", 37), 0);
  EXPECT_STREQ(r.slots[1].title,
               "The Sunday Read: \xE2\x80\x98"
               "A Story in Two Parts\xE2\x80\x99");
  EXPECT_EQ(r.slots[1].durationS, 3821u);
}

TEST(PodcastFeed, Art19ShapedFeed) {
  const Parsed r = parse(fixtureText("podcasts/art19_shaped.xml"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_STREQ(r.show.title, "Advice With Two Siblings");
  EXPECT_STREQ(r.show.artwork, "https://content.production.cdn.example.com/images/ae/b7/ee/00/show-art.jpeg");
  EXPECT_EQ(r.seen, 3);
  EXPECT_EQ(r.unplayable, 1);  // the video
  ASSERT_EQ(r.count, 2);
  EXPECT_STREQ(r.slots[0].title, "Hoard Memories with Loved Ones with a Guest");  // trailing space trimmed
  EXPECT_EQ(r.slots[0].durationS, 5979u);
  EXPECT_EQ(r.slots[0].published, 1795604400);
  EXPECT_EQ(r.slots[0].format, Format::Mp3);
  EXPECT_EQ(r.slots[1].format, Format::M4a);
  EXPECT_EQ(r.slots[1].durationS, 4123u);
}

TEST(PodcastFeed, KeepsOnlyTheNewestAndSortsByDate) {
  std::string items;
  // 80 episodes, a day apart, written oldest first (some feeds do).
  for (int d = 1; d <= 80; d++) {
    char guid[16], title[32], date[48], url[48];
    snprintf(guid, sizeof(guid), "g%d", d);
    snprintf(title, sizeof(title), "Day %d", d);
    const int64_t when = 1700000000 + d * 86400;
    snprintf(date, sizeof(date), "%s", "");
    // Build an RFC 822 date for `when` by hand: offset in seconds from a known Monday, written as +0000 with the
    // hours rolled into the day count via ISO form (the parser takes both).
    const int64_t days = when / 86400;
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    const unsigned mm = mp < 10 ? mp + 3 : mp - 9;
    const int yy = static_cast<int>(yoe + era * 400 + (mm <= 2));
    snprintf(date, sizeof(date), "%04d-%02u-%02uT00:00:00Z", yy, mm, dd);
    snprintf(url, sizeof(url), "https://x/%d.mp3", d);
    items += item(guid, title, date, url);
  }
  const Parsed r = parse(rss(items), 50);
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.seen, 80);
  ASSERT_EQ(r.count, 50);
  EXPECT_STREQ(r.slots[0].title, "Day 80");
  EXPECT_STREQ(r.slots[49].title, "Day 31");
  for (int i = 1; i < r.count; i++) EXPECT_GT(r.slots[i - 1].published, r.slots[i].published);
}

TEST(PodcastFeed, UndatedEpisodesKeepTheFeedsOrderAndDuplicatesCountOnce) {
  const Parsed r = parse(rss(
      item("a", "Newest", nullptr, "https://x/a.mp3") + item("b", "Middle", nullptr, "https://x/b.mp3") +
      item("a", "Newest again", nullptr, "https://x/a.mp3") + item(nullptr, "No guid", nullptr, "https://x/c.mp3")));
  ASSERT_TRUE(r.ok);
  ASSERT_EQ(r.count, 3);
  EXPECT_STREQ(r.slots[0].title, "Newest");
  EXPECT_STREQ(r.slots[1].title, "Middle");
  EXPECT_STREQ(r.slots[2].title, "No guid");
  EXPECT_EQ(r.slots[2].id, audio::rules::hashText("https://x/c.mp3"));  // without a guid: the address
}

TEST(PodcastFeed, TitleFallbacksAndLongTextIsCut) {
  const std::string longTitle(400, 'x');
  const Parsed r =
      parse(rss(item("a", "", kDay, "https://x/a.mp3", "audio/mpeg", "<itunes:title>From iTunes</itunes:title>") +
                item("b", ("<![CDATA[" + longTitle + "]]>").c_str(), kDay, "https://x/b.mp3")));
  ASSERT_TRUE(r.ok);
  ASSERT_EQ(r.count, 2);
  EXPECT_STREQ(r.slots[0].title, "From iTunes");
  EXPECT_EQ(strlen(r.slots[1].title), sizeof(Episode{}.title) - 1);
}

TEST(PodcastFeed, MediaContentWhenThereIsNoEnclosure) {
  const Parsed r =
      parse(std::string("<rss version=\"2.0\" xmlns:media=\"http://search.yahoo.com/mrss/\"><channel><title>S</title>"
                        "<item><guid>m</guid><title>M</title><media:content url=\"https://x/m.m4a\" "
                        "type=\"audio/mp4\" fileSize=\"77\"/></item></channel></rss>"));
  ASSERT_TRUE(r.ok);
  ASSERT_EQ(r.count, 1);
  EXPECT_EQ(r.slots[0].format, Format::M4a);
  EXPECT_EQ(r.slots[0].sizeBytes, 77u);
}

TEST(PodcastFeed, BrokenOrNotRss) {
  Parsed r = parse(rss(item("a", "A", kDay, "https://x/a.mp3")).substr(0, 200) + "<<<");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.error.empty());
  r = parse("<feed xmlns=\"http://www.w3.org/2005/Atom\"><title>Atom</title></feed>");
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error, "not an RSS feed");
  r = parse("<html><body>Not found</body></html>");
  EXPECT_FALSE(r.ok);
}

// --- The store on the card ------------------------------------------------------

namespace {

std::vector<Episode> episodes(const int n, const int firstDay, const char* prefix = "Ep") {
  std::vector<Episode> v(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    Episode& e = v[static_cast<size_t>(i)];
    const int day = firstDay - i;  // newest first
    e.id = static_cast<uint32_t>(1000 + day);
    e.published = 1700000000 + static_cast<int64_t>(day) * 86400;
    e.durationS = 600;
    e.format = Format::Mp3;
    snprintf(e.title, sizeof(e.title), "%s %d: A/B?", prefix, day);
    snprintf(e.url, sizeof(e.url), "https://x/%d.mp3", day);
  }
  return v;
}

int store(const char* feed, const char* title, const std::vector<Episode>& eps) {
  Show s;
  snprintf(s.title, sizeof(s.title), "%s", title);
  snprintf(s.artwork, sizeof(s.artwork), "https://x/art.jpg");
  std::vector<Episode> scratch(audio::podcast::kKeepPerShow * 2);
  return Library::get().storeFeed(feed, s, eps.data(), static_cast<int>(eps.size()), scratch.data(),
                                  static_cast<int>(scratch.size()));
}

}  // namespace

TEST(PodcastLibrary, NamesAndDates) {
  char b[128];
  audio::podcast::safeName("The Daily: News/Views?", b, sizeof(b));
  EXPECT_STREQ(b, "The Daily News Views");
  audio::podcast::safeName("...", b, sizeof(b));
  EXPECT_STREQ(b, "Podcast");
  audio::podcast::safeName("Caf\xC3\xA9 au lait", b, 5);  // never cut inside a character
  EXPECT_STREQ(b, "Caf");
  audio::podcast::dateLabel(1795604400, b, sizeof(b));
  EXPECT_STREQ(b, "Nov 25, 2026");
  audio::podcast::dateLabel(0, b, sizeof(b));
  EXPECT_STREQ(b, "");
  Episode e;
  e.published = 1795604400;
  e.format = Format::M4a;
  snprintf(e.title, sizeof(e.title), "Hoard: Memories");
  audio::podcast::episodeFileName(e, b, sizeof(b));
  EXPECT_STREQ(b, "2026-11-25 Hoard Memories.m4a");
}

TEST(PodcastLibrary, SubscriptionsFileAndAddFeed) {
  Storage.reset();
  const std::string feeds =
      "# my shows\n  https://a.example/feed  \r\nnot a url\nhttps://b.example/rss\nhttps://a.example/feed\n";
  Storage.put(audio::podcast::kFeedsFile, std::vector<uint8_t>(feeds.begin(), feeds.end()));
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.feedCount(), 2);
  EXPECT_STREQ(lib.feedUrl(0), "https://a.example/feed");
  EXPECT_STREQ(lib.feedUrl(1), "https://b.example/rss");
  EXPECT_FALSE(lib.addFeed("https://a.example/feed"));  // already there
  EXPECT_FALSE(lib.addFeed("ftp://c.example/feed"));
  EXPECT_FALSE(lib.addFeed("https://c.example/my feed"));
  EXPECT_TRUE(lib.addFeed(" https://c.example/feed "));
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.feedCount(), 3);
  EXPECT_STREQ(lib.feedUrl(2), "https://c.example/feed");
  std::vector<uint8_t> raw;
  ASSERT_TRUE(Storage.get(audio::podcast::kFeedsFile, raw));
  const std::string text(raw.begin(), raw.end());
  EXPECT_NE(text.find("# my shows"), std::string::npos);  // the user's notes stay
}

// 7a-14: a show's name saved with its address (Find's Subscribe), as a note right above it that earlier builds skip.
TEST(PodcastLibrary, FeedNamesAboveTheirAddresses) {
  Storage.reset();
  const std::string feeds =
      "# my shows\nhttps://a.example/feed\n# name: The B Show\nhttps://b.example/rss\n# name: Lost\n\n"
      "https://c.example/rss\n#Name:  Spaced D \r\nhttps://d.example/rss\n";
  Storage.put(audio::podcast::kFeedsFile, std::vector<uint8_t>(feeds.begin(), feeds.end()));
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.feedCount(), 4);
  EXPECT_STREQ(lib.feedName(0), "");  // a note that is not a name
  EXPECT_STREQ(lib.feedName(1), "The B Show");
  EXPECT_STREQ(lib.feedName(2), "");  // a blank line between: not its name
  EXPECT_STREQ(lib.feedName(3), "Spaced D");
  // Added with a name: on the card above its address, and in the list at once.
  EXPECT_TRUE(lib.addFeed("https://e.example/rss", "The E Show\non two lines"));
  ASSERT_EQ(lib.feedCount(), 5);
  EXPECT_STREQ(lib.feedName(4), "The E Show on two lines");
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.feedCount(), 5);
  EXPECT_STREQ(lib.feedUrl(4), "https://e.example/rss");
  EXPECT_STREQ(lib.feedName(4), "The E Show on two lines");
  // Added without one: as before.
  EXPECT_TRUE(lib.addFeed("https://f.example/rss"));
  ASSERT_TRUE(lib.load());
  EXPECT_STREQ(lib.feedName(5), "");
  std::vector<uint8_t> raw;
  ASSERT_TRUE(Storage.get(audio::podcast::kFeedsFile, raw));
  std::string text(raw.begin(), raw.end());
  EXPECT_NE(text.find("# name: The E Show on two lines\nhttps://e.example/rss\n"), std::string::npos);
  // Removed: its name goes with it; the other notes stay.
  ASSERT_TRUE(lib.removeFeed("https://b.example/rss"));
  ASSERT_TRUE(Storage.get(audio::podcast::kFeedsFile, raw));
  text.assign(raw.begin(), raw.end());
  EXPECT_EQ(text.find("The B Show"), std::string::npos);
  EXPECT_NE(text.find("# my shows\nhttps://a.example/feed\n"), std::string::npos);
  EXPECT_NE(text.find("# name: Lost\n\nhttps://c.example/rss"), std::string::npos);
  EXPECT_NE(text.find("#Name:  Spaced D \r\nhttps://d.example/rss"), std::string::npos);
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.feedCount(), 5);
  EXPECT_STREQ(lib.feedName(0), "");
  EXPECT_STREQ(lib.feedName(2), "Spaced D");
  EXPECT_STREQ(lib.feedName(3), "The E Show on two lines");
  // A long name is cut on a character's boundary.
  std::string longName;
  for (int i = 0; i < 80; i++) longName += "\xC3\xA9";
  EXPECT_TRUE(lib.addFeed("https://g.example/rss", longName.c_str()));
  const char* kept = lib.feedName(lib.feedCount() - 1);
  EXPECT_EQ(strlen(kept), 94u);
  EXPECT_EQ(static_cast<unsigned char>(kept[92]), 0xC3);
}

// 7a-14: the show's own description, for Find's show page, read from the start of its feed.
TEST(PodcastFeedParser, ShowDescriptionWhenAsked) {
  const std::string head =
      "<?xml version=\"1.0\"?><rss xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel>"
      "<title>S</title><description><![CDATA[<p>The show&apos;s <b>plain</b> words</p>]]></description>"
      "<image><url>https://x.example/a.jpg</url><description>not this one</description></image>";
  const std::string items =
      "<item><title>E1</title><guid>1</guid><description>episode words</description>"
      "<enclosure url=\"https://x.example/e1.mp3\" type=\"audio/mpeg\" length=\"1\"/></item></channel></rss>";
  std::vector<Episode> slots(4);
  {
    char desc[audio::podcast::kDescriptionBytes];
    FeedParser p(slots.data(), 4);
    p.keepShowDescription(desc);
    ASSERT_TRUE(p.feed(head.data(), head.size()));
    EXPECT_STREQ(desc, "The show's plain words");
    EXPECT_FALSE(p.episodesBegun());
    ASSERT_TRUE(p.feed("<item>", 6));
    EXPECT_TRUE(p.episodesBegun());
  }
  {
    // <itunes:summary> is wanted over <description>, as for an episode; the episode keeps its own.
    const std::string withSummary = head + "<itunes:summary>Summary wins</itunes:summary>" + items;
    char desc[audio::podcast::kDescriptionBytes];
    FeedParser p(slots.data(), 4);
    p.keepShowDescription(desc);
    ASSERT_TRUE(p.feed(withSummary.data(), withSummary.size()));
    ASSERT_TRUE(p.finish());
    EXPECT_STREQ(desc, "Summary wins");
    ASSERT_EQ(p.count(), 1);
    EXPECT_STREQ(p.description(0), "episode words");
  }
  {
    // Not asked for: an update reads the feed as before.
    const std::string whole = head + items;
    FeedParser p(slots.data(), 4);
    ASSERT_TRUE(p.feed(whole.data(), whole.size()));
    ASSERT_TRUE(p.finish());
    ASSERT_EQ(p.count(), 1);
    EXPECT_STREQ(p.show().title, "S");
    EXPECT_STREQ(p.description(0), "episode words");
  }
}

TEST(PodcastLibrary, StoresMergesAndKeepsTheNewestFifty) {
  Storage.reset();
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(store("https://a.example/feed", "Show A", episodes(60, 100)), 0);
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.showCount(), 1);
  EXPECT_STREQ(lib.show(0).folder, "Show A");
  ASSERT_EQ(lib.rowCount(), audio::podcast::kKeepPerShow);
  EXPECT_EQ(lib.row(0).id, 1100u);  // newest first
  EXPECT_EQ(lib.row(49).id, 1051u);
  char path[256];
  ASSERT_TRUE(lib.audioPath(0, path, sizeof(path)));
  EXPECT_STREQ(path, "/podcasts/Show A/2024-02-22 Ep 100 A B.mp3");

  // Episode 52 (the 49th) is downloaded; a newer feed pushes it past the fifty: it stays because of its file.
  const int r52 = lib.findRow(0, 1052);
  ASSERT_GE(r52, 0);
  ASSERT_TRUE(lib.audioPath(r52, path, sizeof(path)));
  Storage.put(path, {1, 2, 3});
  ASSERT_EQ(store("https://a.example/feed", "Show A", episodes(10, 110, "New")), 0);
  ASSERT_TRUE(lib.load());
  EXPECT_EQ(lib.rowCount(), audio::podcast::kKeepPerShow + 1);
  const int again = lib.findRow(0, 1052);
  ASSERT_GE(again, 0);
  EXPECT_TRUE(lib.row(again).downloaded());
  char path2[256];
  ASSERT_TRUE(lib.audioPath(again, path2, sizeof(path2)));
  EXPECT_STREQ(path2, path);  // the file keeps its name
  EXPECT_EQ(lib.findRow(0, 1051), -1);
  EXPECT_EQ(lib.show(0).downloaded, 1);

  // A second show gets its own folder; the index mixes both, newest first.
  ASSERT_EQ(store("https://b.example/feed", "Show A", episodes(3, 200, "B")), 1);
  ASSERT_TRUE(lib.load());
  EXPECT_STREQ(lib.show(lib.row(0).show).folder, "Show A 2");
  EXPECT_EQ(lib.row(0).id, 1200u);
}

// --- Descriptions (PodcastText.h, FeedParser::description(), notes.bin) -------------------------------------------

std::string plain(const std::string& html, const size_t cap = audio::podcast::kDescriptionBytes) {
  std::vector<char> out(cap);
  audio::podcast::plainText(html.c_str(), out.data(), cap);
  return out.data();
}

TEST(PodcastText, TagsGoAndBlocksBecomeSpaces) {
  EXPECT_EQ(plain("<p>The demo was <b>recorded</b> on a phone.</p><p>Four years later</p>"),
            "The demo was recorded on a phone. Four years later");
  EXPECT_EQ(plain("one<br/>two<BR>three<li>four</li>"), "one two three four");
  EXPECT_EQ(plain("<a href=\"https://x/?a=1&b=2\" title='a > b'>the link</a> after"), "the link after");
  EXPECT_EQ(plain("before<script>var a = '<p>no</p>';</script><style>p { x: y }</style> after"), "before after");
  EXPECT_EQ(plain("<!-- note -->kept"), "kept");
  EXPECT_EQ(plain("3 < 4 and a<b"), "3 < 4 and a");  // "<b" opens a tag that never ends: what follows is dropped
  EXPECT_EQ(plain("ends with <"), "ends with <");
}

TEST(PodcastText, CharacterReferences) {
  EXPECT_EQ(plain("Tom &amp; Jerry &lt;3 &quot;q&quot; &apos;a&apos;"), "Tom & Jerry <3 \"q\" 'a'");
  EXPECT_EQ(plain("it&#8217;s &#x2014; fine&hellip;"), "it\xE2\x80\x99s \xE2\x80\x94 fine\xE2\x80\xA6");
  EXPECT_EQ(plain("a&nbsp;&nbsp;b&#160;c"), "a b c");
  EXPECT_EQ(plain("caf&eacute; &unknown; AT&T & co &#zz; &"), "caf\xC3\xA9 &unknown; AT&T & co &#zz; &");
  EXPECT_EQ(plain("&#0;x&#1114112;"), "x\xEF\xBF\xBD");
}

TEST(PodcastText, WhiteSpaceCollapses) {
  EXPECT_EQ(plain("  \n\t one \r\n\n two   three \n"), "one two three");
  EXPECT_EQ(plain(""), "");
  EXPECT_EQ(plain("<p> </p>\n<div></div>"), "");
}

TEST(PodcastText, CutAtTheCapOnACharacterBoundaryWithAnEllipsis) {
  // 16 bytes: 12 for text at most (3 for the ellipsis, 1 for the NUL).
  EXPECT_EQ(plain("abcdefghijklmnopqrstuvwxyz", 16), "abcdefghijkl\xE2\x80\xA6");
  EXPECT_EQ(plain("abcdefghijkl", 16), "abcdefghijkl");  // fits exactly: no ellipsis
  EXPECT_EQ(plain("abcdefghijk\xC3\xA9xyz", 16), "abcdefghijk\xE2\x80\xA6");  // the two-byte letter does not fit
  EXPECT_EQ(plain("abcdefghijk&eacute;xyz", 16), "abcdefghijk\xE2\x80\xA6");
  EXPECT_EQ(plain("abcdefghij kl mn", 16), "abcdefghij k\xE2\x80\xA6");
  EXPECT_EQ(plain("abcdefghijk   lmn", 16), "abcdefghijk\xE2\x80\xA6");  // no space left hanging before the cut
  std::string big;
  for (int i = 0; i < 400; i++) big += "<p>word&nbsp;\xE2\x80\x94 </p>";
  const std::string cut = plain(big);
  EXPECT_LT(cut.size(), audio::podcast::kDescriptionBytes);
  EXPECT_GT(cut.size(), audio::podcast::kDescriptionBytes - 12);
  EXPECT_EQ(cut.substr(cut.size() - 3), "\xE2\x80\xA6");
  EXPECT_EQ(cut.find('<'), std::string::npos);
  EXPECT_EQ(cut.find("  "), std::string::npos);
}

TEST(PodcastText, TheSameInAnyChunking) {
  const std::string html =
      "<p>The demo &amp; the <a href=\"x\">stems</a>.</p>\n<ul><li>one&#8217;s</li><li>two &lt; three</li></ul>";
  const std::string whole = plain(html);
  EXPECT_EQ(whole, "The demo & the stems. one\xE2\x80\x99s two < three");
  for (size_t chunk = 1; chunk < 9; chunk++) {
    char out[200];
    audio::podcast::PlainText p(out, sizeof(out));
    for (size_t at = 0; at < html.size(); at += chunk) p.push(html.data() + at, std::min(chunk, html.size() - at));
    p.finish();
    EXPECT_EQ(std::string(out), whole);
  }
}

namespace {

// Like parse(), keeping the descriptions too.
std::vector<std::string> parseDescriptions(const std::string& xml, const size_t chunk = 1 << 20) {
  std::vector<Episode> slots(50);
  FeedParser p(slots.data(), 50);
  bool fed = true;
  for (size_t at = 0; at < xml.size() && fed; at += chunk) {
    fed = p.feed(xml.data() + at, std::min(chunk, xml.size() - at));
  }
  EXPECT_TRUE(fed && p.finish());
  std::vector<std::string> out;
  for (int i = 0; i < p.count(); i++) out.push_back(p.description(i));
  return out;
}

}  // namespace

TEST(PodcastFeed, KeepsEachEpisodesDescriptionAsPlainText) {
  const std::string xml = rss(
      // The plain summary is wanted before the HTML description, wherever it stands; the subtitle last.
      item("g1", "One", "Wed, 4 Nov 2026 08:00:00 +0000", "https://x/1.mp3", "audio/mpeg",
           "<itunes:subtitle>Short line</itunes:subtitle><itunes:summary>The plain summary.</itunes:summary>"
           "<description><![CDATA[<p>The <b>HTML</b> one.</p>]]></description>") +
      item("g2", "Two", "Tue, 3 Nov 2026 08:00:00 +0000", "https://x/2.mp3", "audio/mpeg",
           "<description>&lt;p&gt;Escaped &amp;amp; tagged&lt;/p&gt;&lt;p&gt;second&lt;/p&gt;</description>"
           "<itunes:summary>   </itunes:summary>") +
      item("g3", "Three", "Mon, 2 Nov 2026 08:00:00 +0000", "https://x/3.mp3", "audio/mpeg",
           "<itunes:subtitle>Only a subtitle</itunes:subtitle>") +
      item("g4", "Four", "Sun, 1 Nov 2026 08:00:00 +0000", "https://x/4.mp3") +
      // XHTML written as elements, not CDATA.
      item("g5", "Five", "Sat, 31 Oct 2026 08:00:00 +0000", "https://x/5.mp3", "audio/mpeg",
           "<description><p>First part</p><p>second <i>part</i>.</p></description>"));
  for (const size_t chunk : {static_cast<size_t>(1 << 20), static_cast<size_t>(7), static_cast<size_t>(1)}) {
    const std::vector<std::string> d = parseDescriptions(xml, chunk);
    ASSERT_EQ(d.size(), 5u);
    EXPECT_EQ(d[0], "The plain summary.");
    EXPECT_EQ(d[1], "Escaped & tagged second");  // an empty summary replaces nothing
    EXPECT_EQ(d[2], "Only a subtitle");
    EXPECT_EQ(d[3], "");
    EXPECT_EQ(d[4], "First part second part.");
  }
}

TEST(PodcastFeed, DescriptionsFollowTheirEpisodesThroughTheSortAndTheCap) {
  // Oldest first in the feed, more than the parser keeps: the descriptions move with their episodes.
  std::string items;
  for (int day = 1; day <= 9; day++) {
    char guid[16], date[64], url[32], extra[96];
    snprintf(guid, sizeof(guid), "g%d", day);
    snprintf(date, sizeof(date), "%d Nov 2026 08:00:00 +0000", day);
    snprintf(url, sizeof(url), "https://x/%d.mp3", day);
    snprintf(extra, sizeof(extra), "<description>about day %d</description>", day);
    items += item(guid, guid, date, url, "audio/mpeg", extra);
  }
  std::vector<Episode> slots(4);
  FeedParser p(slots.data(), 4);
  const std::string xml = rss(items);
  ASSERT_TRUE(p.feed(xml.data(), xml.size()));
  ASSERT_TRUE(p.finish());
  ASSERT_EQ(p.count(), 4);
  EXPECT_STREQ(p.episode(0).title, "g9");
  EXPECT_STREQ(p.description(0), "about day 9");
  EXPECT_STREQ(p.description(1), "about day 8");
  EXPECT_STREQ(p.description(3), "about day 6");
  EXPECT_STREQ(p.description(4), "");  // past the count
}

TEST(PodcastFeed, ALongHtmlDescriptionIsCutNotDropped) {
  std::string body;
  for (int i = 0; i < 3000; i++) body += "<p>Sentence number " + std::to_string(i) + ".</p>";
  const std::string xml =
      rss(item("g1", "One", kDay, "https://x/1.mp3", "audio/mpeg", ("<description><![CDATA[" + body + "]]></description>").c_str()));
  const std::vector<std::string> d = parseDescriptions(xml, 4096);
  ASSERT_EQ(d.size(), 1u);
  EXPECT_LT(d[0].size(), audio::podcast::kDescriptionBytes);
  EXPECT_EQ(d[0].substr(0, 37), "Sentence number 0. Sentence number 1.");
  EXPECT_EQ(d[0].substr(d[0].size() - 3), "\xE2\x80\xA6");
}

TEST(PodcastLibrary, DescriptionsAreStoredBesideTheEpisodesAndOldDataHasNone) {
  Storage.reset();
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  // Data as an earlier build stored it: no notes.bin. Every description reads as empty.
  ASSERT_EQ(store("https://a.example/feed", "Show A", episodes(3, 100)), 0);
  ASSERT_TRUE(lib.load());
  EXPECT_FALSE(Storage.exists("/podcasts/Show A/notes.bin"));
  char text[audio::podcast::kDescriptionBytes];
  snprintf(text, sizeof(text), "stale");
  EXPECT_FALSE(lib.readDescription(0, text, sizeof(text)));
  EXPECT_STREQ(text, "");
  // Such a show is told apart from one whose feed gave an episode no description: an opened row says "Tap Update".
  EXPECT_FALSE(lib.showHasDescriptions(0));
  EXPECT_FALSE(lib.showHasDescriptions(-1));
  EXPECT_FALSE(lib.showHasDescriptions(99));

  // The next update brings them: day 100 and 99 have one, day 98 has none.
  const std::vector<Episode> eps = episodes(3, 100);
  std::vector<char> descs(eps.size() * audio::podcast::kDescriptionBytes, '\0');
  const auto at = [&](const size_t i) { return descs.data() + i * audio::podcast::kDescriptionBytes; };
  snprintf(at(0), audio::podcast::kDescriptionBytes, "About day 100 \xE2\x80\x94 the newest.");
  snprintf(at(1), audio::podcast::kDescriptionBytes, "About day 99.");
  Show s;
  snprintf(s.title, sizeof(s.title), "Show A");
  std::vector<Episode> scratch(audio::podcast::kKeepPerShow * 2);
  const auto* table = reinterpret_cast<const char (*)[audio::podcast::kDescriptionBytes]>(descs.data());
  ASSERT_EQ(lib.storeFeed("https://a.example/feed", s, eps.data(), 3, scratch.data(), static_cast<int>(scratch.size()),
                          table),
            0);
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.rowCount(), 3);
  EXPECT_TRUE(lib.readDescription(lib.findRow(0, 1100), text, sizeof(text)));
  EXPECT_STREQ(text, "About day 100 \xE2\x80\x94 the newest.");
  EXPECT_TRUE(lib.readDescription(lib.findRow(0, 1099), text, sizeof(text)));
  EXPECT_STREQ(text, "About day 99.");
  EXPECT_FALSE(lib.readDescription(lib.findRow(0, 1098), text, sizeof(text)));
  EXPECT_STREQ(text, "");
  // Day 98 has none, but its show has them now: no "Tap Update" for it (an update would not bring one).
  EXPECT_TRUE(lib.showHasDescriptions(lib.findRow(0, 1098)));
  EXPECT_FALSE(lib.readDescription(-1, text, sizeof(text)));
  EXPECT_FALSE(lib.readDescription(99, text, sizeof(text)));
  // A buffer smaller than the text: cut on a character boundary.
  char small[17];
  EXPECT_TRUE(lib.readDescription(lib.findRow(0, 1100), small, sizeof(small)));
  EXPECT_STREQ(small, "About day 100 ");

  // A later update where the feed gives day 100 a new text and day 99 none: 99 keeps what it had. An update with no
  // descriptions at all (no memory for them) keeps them all.
  snprintf(at(0), audio::podcast::kDescriptionBytes, "Rewritten.");
  at(1)[0] = '\0';
  ASSERT_EQ(lib.storeFeed("https://a.example/feed", s, eps.data(), 3, scratch.data(), static_cast<int>(scratch.size()),
                          table),
            0);
  ASSERT_EQ(store("https://a.example/feed", "Show A", episodes(3, 100)), 0);
  ASSERT_TRUE(lib.load());
  EXPECT_TRUE(lib.readDescription(lib.findRow(0, 1100), text, sizeof(text)));
  EXPECT_STREQ(text, "Rewritten.");
  EXPECT_TRUE(lib.readDescription(lib.findRow(0, 1099), text, sizeof(text)));
  EXPECT_STREQ(text, "About day 99.");
  // The episodes themselves are as before.
  EXPECT_EQ(lib.row(0).id, 1100u);
  char path[256];
  ASSERT_TRUE(lib.audioPath(0, path, sizeof(path)));
  EXPECT_STREQ(path, "/podcasts/Show A/2024-02-22 Ep 100 A B.mp3");
}

TEST(PodcastLibrary, PartialDownloadsAndDelete) {
  Storage.reset();
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(store("https://a.example/feed", "Show", episodes(3, 10)), 0);
  ASSERT_TRUE(lib.load());
  char path[256];
  ASSERT_TRUE(lib.audioPath(0, path, sizeof(path)));
  Storage.put(std::string(path) + ".part", std::vector<uint8_t>(500, 7));
  ASSERT_TRUE(lib.load());
  EXPECT_FALSE(lib.row(0).downloaded());
  EXPECT_TRUE(lib.row(0).flags & Row::kPartial);
  EXPECT_EQ(lib.row(0).partBytes, 500u);
  Storage.put(path, {1});
  lib.refreshDownload(0);
  EXPECT_TRUE(lib.row(0).downloaded());
  EXPECT_TRUE(lib.deleteDownload(0));
  EXPECT_FALSE(lib.row(0).downloaded());
  EXPECT_FALSE(Storage.exists(path));
  EXPECT_FALSE(Storage.exists((std::string(path) + ".part").c_str()));
}

TEST(PodcastLibrary, PositionsSurviveThePowerGoingDuringASave) {
  Storage.reset();
  Storage.mkdir("/podcasts/S");
  ASSERT_TRUE(Library::savePosition("S", 7, 1000, 600000, false));
  ASSERT_TRUE(Library::savePosition("S", 8, 5000, 600000, false));
  const int before = Storage.changes();
  ASSERT_TRUE(Library::savePosition("S", 7, 2000, 600000, false));
  const int steps = Storage.changes() - before;
  for (int cut = 0; cut <= steps; cut++) {
    Storage.reset();
    Storage.mkdir("/podcasts/S");
    ASSERT_TRUE(Library::savePosition("S", 7, 1000, 600000, false));
    ASSERT_TRUE(Library::savePosition("S", 8, 5000, 600000, false));
    Storage.powerCutAfter(cut);
    Library::savePosition("S", 7, 2000, 600000, false);
    Storage.powerCutAfter(-1);
    audio::podcast::EpisodeState st;
    ASSERT_TRUE(Library::loadPosition("S", 7, st)) << cut;
    EXPECT_TRUE(st.positionMs == 1000 || st.positionMs == 2000);
    ASSERT_TRUE(Library::loadPosition("S", 8, st));
    EXPECT_EQ(st.positionMs, 5000u);
  }
  ASSERT_TRUE(Library::savePosition("S", 7, 3000, 600000, true));
  audio::podcast::EpisodeState st;
  ASSERT_TRUE(Library::loadPosition("S", 7, st));
  EXPECT_EQ(st.played, 1);
  EXPECT_EQ(st.positionMs, 0u);  // played: from the top next time
}

// --- Playing an episode ----------------------------------------------------------

namespace {

audio::EpisodeToPlay episodeOnCard(const char* name, const int seconds) {
  audio::EpisodeToPlay e;
  snprintf(e.path, sizeof(e.path), "/podcasts/Show/%s.mp3", name);
  snprintf(e.title, sizeof(e.title), "%s", name);
  snprintf(e.show, sizeof(e.show), "Show");
  snprintf(e.folder, sizeof(e.folder), "Show");
  e.id = audio::rules::hashText(name);
  e.published = 1795604400;
  e.durationMs = static_cast<uint32_t>(seconds) * 1000;
  Storage.put(e.path, longMp3(seconds));
  return e;
}

audio::NowPlaying nowPlaying() {
  audio::NowPlaying np;
  Player::get().snapshot(np);
  return np;
}

}  // namespace

TEST(PlayerPodcast, ResumesWhereLeftAndSavesItsPlace) {
  resetWorld();
  Storage.mkdir("/podcasts/Show");
  const audio::EpisodeToPlay e = episodeOnCard("Resume", 64);
  ASSERT_TRUE(Library::savePosition("Show", e.id, 20000, 64000, false));
  ASSERT_TRUE(Player::get().playEpisode(e));
  run(16000, true);
  const audio::NowPlaying np = nowPlaying();
  EXPECT_EQ(np.source, audio::Source::Podcast);
  EXPECT_STREQ(np.album, "Nov 25, 2026");
  EXPECT_STREQ(np.artist, "Show");
  EXPECT_GE(np.positionMs, 35000u);
  audio::podcast::EpisodeState st;
  ASSERT_TRUE(Library::loadPosition("Show", e.id, st));  // the 15 s save
  EXPECT_GE(st.positionMs, 34000u);
  Player::get().jump(-15);
  run(500, true);
  EXPECT_NEAR(nowPlaying().positionMs, np.positionMs - 15000 + 500, 400);
  Player::get().pause();
  run(300, true);
  ASSERT_TRUE(Library::loadPosition("Show", e.id, st));
  EXPECT_NEAR(st.positionMs, nowPlaying().positionMs, 200);  // the audible place at the pause
}

TEST(PlayerPodcast, PlayedAtTheEndAndStartsOverNextTime) {
  resetWorld();
  Storage.mkdir("/podcasts/Show");
  const audio::EpisodeToPlay e = episodeOnCard("End", 8);
  ASSERT_TRUE(Library::savePosition("Show", e.id, 5000, 8000, false));
  ASSERT_TRUE(Player::get().playEpisode(e));
  for (int i = 0; i < 2000 && nowPlaying().state != audio::PlayState::Stopped; i++) run(5, true);
  ASSERT_EQ(nowPlaying().state, audio::PlayState::Stopped);
  EXPECT_TRUE(nowPlaying().played);
  audio::podcast::EpisodeState st;
  ASSERT_TRUE(Library::loadPosition("Show", e.id, st));
  EXPECT_EQ(st.played, 1);
  ASSERT_TRUE(Player::get().playEpisode(e));
  run(200, true);
  EXPECT_LT(nowPlaying().positionMs, 1000u);  // from the top
}

TEST(PlayerPodcast, SpeedIsRememberedApartFromAudiobooks) {
  resetWorld();
  Storage.mkdir("/podcasts/Show");
  audio::speeds().bookX100 = 100;
  audio::speeds().podcastX100 = 100;
  const audio::EpisodeToPlay e = episodeOnCard("Speed", 32);
  ASSERT_TRUE(Player::get().playEpisode(e));
  Player::get().setSpeed(1.5f);
  EXPECT_EQ(audio::speeds().podcastX100, 150);
  EXPECT_EQ(audio::speeds().bookX100, 100);
  Storage.put("/audiobooks/Speed Book/01.mp3", longMp3(8));
  ASSERT_TRUE(Player::get().playBook("/audiobooks/Speed Book"));
  EXPECT_NEAR(nowPlaying().speed, 1.0f, 0.001f);
  Player::get().setSpeed(1.2f);
  EXPECT_EQ(audio::speeds().bookX100, 120);
  EXPECT_EQ(audio::speeds().podcastX100, 150);
  ASSERT_TRUE(Player::get().playEpisode(e));
  EXPECT_NEAR(nowPlaying().speed, 1.5f, 0.001f);
  Player::get().stop();
}

// --- Recent listening for Home ------------------------------------------------------

TEST(RecentAudio, SubtitleLines) {
  char b[96];
  audio::recent::bookSubtitle(6, 11400000, b, sizeof(b));
  EXPECT_STREQ(b, "Ch. 7 \xC2\xB7 3 h 10 min left");
  audio::recent::episodeSubtitle(48 * 60000, 60 * 60000, false, b, sizeof(b));
  EXPECT_STREQ(b, "12 min left");
  audio::recent::episodeSubtitle(0, 60 * 60000, true, b, sizeof(b));
  EXPECT_STREQ(b, "Played");
  audio::recent::albumSubtitle(4, 12, b, sizeof(b));
  EXPECT_STREQ(b, "Track 4 of 12");
}

TEST(RecentAudio, NewestFirstOnePerThingAndTheLiveOneMarked) {
  resetWorld();
  Storage.mkdir("/podcasts/Show");
  Storage.put("/audiobooks/Recent Book/01.mp3", longMp3(8));
  ASSERT_TRUE(Player::get().playBook("/audiobooks/Recent Book"));
  run(1000, true);
  Player::get().pause();
  const audio::EpisodeToPlay a = episodeOnCard("Recent A", 16);
  ASSERT_TRUE(Player::get().playEpisode(a));
  run(1000, true);
  Player::get().pause();
  ASSERT_TRUE(Player::get().playEpisode(episodeOnCard("Recent B", 16)));
  run(1000, true);
  ASSERT_TRUE(Player::get().playEpisode(a));  // A again: one entry, at the front
  run(500, true);
  audio::recent::Item items[audio::recent::kMaxItems];
  const int n = audio::recent::list(items, audio::recent::kMaxItems);
  ASSERT_EQ(n, 3);
  EXPECT_EQ(items[0].kind, audio::recent::Kind::Podcast);
  EXPECT_STREQ(items[0].title, "Recent A");
  EXPECT_TRUE(items[0].current);
  EXPECT_TRUE(items[0].playing);
  EXPECT_STREQ(items[1].title, "Recent B");
  EXPECT_FALSE(items[1].current);
  EXPECT_EQ(items[2].kind, audio::recent::Kind::Audiobook);
  EXPECT_EQ(strncmp(items[2].subtitle, "Ch. 1", 5), 0);
  EXPECT_EQ(audio::recent::list(items, 5, audio::recent::Kind::Audiobook), 1);
  EXPECT_STREQ(audio::recent::appId(items[0].kind), "audiobooks");
  // Resume B from the list: it plays from where it was left.
  audio::recent::Item b[3];
  audio::recent::list(b, 3, audio::recent::Kind::Podcast);
  ASSERT_STREQ(b[1].title, "Recent B");
  ASSERT_TRUE(audio::recent::resume(b[1]));
  run(200, true);
  EXPECT_STREQ(nowPlaying().title, "Recent B");
  EXPECT_GE(nowPlaying().positionMs, 900u);
  Player::get().stop();
}

// --- rc3: an update reads only what is new (FeedParser::readNewOnly(), PodcastUpdate.h, Library::knownEpisodes(),
// feedVersion()) ---------------------------------------------------------------------------------------------------

#include "PodcastUpdate.h"

namespace {

namespace upd = audio::podcast::update;

// A feed shaped like the large ones in crossfade-rc2-b.log (feeds.npr.org: 500 items in 2 053 486 bytes, about 4 KB
// an item): a channel head with artwork and a long description, then items with a guid, a long CDATA description,
// itunes fields and a tracking-redirect enclosure. Item k (0 = the newest) is dated day `newestDay - k`.
std::string itemShaped(const int day, const char* guidPrefix = "a1b2c3d4-ep") {
  char date[64];
  const int64_t t = 1767225600 + static_cast<int64_t>(day) * 86400;  // 2026-01-01 + day
  struct tm tm {};
  const time_t tt = static_cast<time_t>(t);
  gmtime_r(&tt, &tm);
  strftime(date, sizeof(date), "%a, %d %b %Y 10:45:00 +0000", &tm);
  char buf[1024];
  snprintf(buf, sizeof(buf),
           "<item><title>Episode %d: The news of the day, and what it means</title>"
           "<guid isPermaLink=\"false\">%s-%05d</guid><pubDate>%s</pubDate>"
           "<itunes:duration>1734</itunes:duration><itunes:episodeType>full</itunes:episodeType>"
           "<enclosure url=\"https://prfx.byspotify.com/e/play.podtrac.com/npr-510318/traffic.megaphone.fm/"
           "NPR%05d.mp3?p=510318&amp;e=nx-s1-%d&amp;d=1734&amp;t=podcast&amp;size=27744000\" length=\"27744000\" "
           "type=\"audio/mpeg\"/><description><![CDATA[",
           day, guidPrefix, day, date, day, day);
  std::string s = buf;
  // Show notes as such feeds carry them: paragraphs, links and a sponsor block, about 3 KB.
  for (int p = 0; p < 12; p++) {
    s += "<p>A paragraph of the show notes with <a href=\"https://www.example.org/story/";
    s += std::to_string(day * 100 + p);
    s += "\">a link to the story</a> and enough words to make this item as long as the real ones are, which "
         "carry transcripts, credits and sponsor messages.</p>";
  }
  s += "]]></description><itunes:summary>Short summary of the episode.</itunes:summary></item>\n";
  return s;
}

std::string feedShaped(const int items, const int newestDay, const bool newestFirst = true, const int topNew = 0) {
  std::string s =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><rss version=\"2.0\" "
      "xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel><title>Up First</title>"
      "<itunes:author>NPR</itunes:author><itunes:image href=\"https://media.npr.org/assets/img/uf.jpg\"/>"
      "<description>The three biggest stories of the day, in ten minutes.</description>";
  std::vector<std::string> list;
  for (int k = 0; k < topNew; k++) list.push_back(itemShaped(newestDay + topNew - k));
  for (int k = 0; k < items; k++) list.push_back(itemShaped(newestDay - k));
  if (!newestFirst) std::reverse(list.begin(), list.end());
  for (const auto& i : list) s += i;
  return s + "</channel></rss>";
}

// The server: its feed and its version; a request that names the version gets 304 (unless it ignores them).
struct Server {
  std::string body;
  std::string etag = "\"v1\"";
  bool ignoresConditional = false;
  size_t cutAt = std::string::npos;  // the connection drops after this many bytes
};

struct Run {
  upd::ReadEnd end = upd::ReadEnd::Cut;
  upd::After after;
  int status = 0;
  size_t bytes = 0;  // body bytes handed to the parser
  int seen = 0;
  int kept = 0;
  int fresh = 0;
  bool stored = false;
  std::string conditional;
};

// One show's update, as PodcastSync.cpp runUpdate() does it on the device: what the show has and its feed's version
// (main task), the conditional request, the body in 4 KB pieces through the parser, then the rules above.
Run update(const char* url, const Server& server, const size_t piece = 4096) {
  Library& lib = Library::get();
  Run r;
  std::vector<Episode> scratch(audio::podcast::kKeepPerShow * 2);
  std::vector<audio::podcast::Known> known(scratch.size());
  const int knownCount = lib.knownEpisodes(url, known.data(), static_cast<int>(known.size()), scratch.data(),
                                           static_cast<int>(scratch.size()));
  char etag[72], modified[40], lines[160];
  lib.feedVersion(url, etag, sizeof(etag), modified, sizeof(modified));
  upd::conditionalLines(knownCount, etag, modified, lines, sizeof(lines));
  r.conditional = lines;
  std::vector<Episode> slots(audio::podcast::kKeepPerShow);
  FeedParser p(slots.data(), audio::podcast::kKeepPerShow);
  p.readNewOnly(known.data(), knownCount);
  bool done = false;
  std::string answerTag;
  if (!server.ignoresConditional && r.conditional.find("If-None-Match: " + server.etag + "\r\n") != std::string::npos) {
    r.status = 304;
  } else {
    r.status = 200;
    answerTag = server.etag;
    bool more = true;
    size_t at = 0;
    while (more && at < server.body.size()) {
      if (at >= server.cutAt) break;  // dropped
      const size_t n = std::min({piece, server.body.size() - at, server.cutAt - at});
      more = p.feed(server.body.data() + at, n);
      at += n;
      r.bytes = at;
    }
    done = more && at == server.body.size();
  }
  const bool stopped = p.stopped();
  const bool broken = p.error()[0] != '\0';
  const bool rss = (done || stopped) && !broken && p.finish();
  r.end = upd::readEnd(r.status, done, stopped, broken, rss);
  r.after = upd::after(r.end, p.count());
  r.seen = p.itemsSeen();
  r.kept = p.count();
  r.fresh = p.newCount();
  if (r.after.store) {
    r.stored = lib.storeFeed(url, p.show(), slots.data(), p.count(), scratch.data(), static_cast<int>(scratch.size()),
                             p.descriptions()) >= 0;
  }
  if (r.after.store && !r.stored) {
    lib.setFeedVersion(url, "", "");
  } else if (r.after.keepVersion) {
    lib.setFeedVersion(url, answerTag.c_str(), "");
  } else if (r.after.forgetVersion) {
    lib.setFeedVersion(url, "", "");
  }
  return r;
}

std::vector<uint8_t> savedList(const char* folder) {
  std::vector<uint8_t> b;
  Storage.get(std::string("/podcasts/") + folder + "/episodes.bin", b);
  return b;
}

constexpr const char* kUrl = "https://feeds.npr.org/510318/podcast.xml";

// Item `day`'s date as parsed (10:45 UTC that day).
constexpr int64_t dayT(const int day) { return 1767225600 + static_cast<int64_t>(day) * 86400 + 38700; }

}  // namespace

TEST(PodcastUpdate, AShowNeverFetchedGetsItsNewestFiftyAndTheRestIsNotRead) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(500, 400);
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.conditional, "");  // nothing known: no conditional request
  EXPECT_EQ(r.end, upd::ReadEnd::NewOnly);
  EXPECT_EQ(r.kept, 50);
  EXPECT_EQ(r.fresh, 50);
  EXPECT_EQ(r.seen, 50);
  EXPECT_TRUE(r.stored);
  // A tenth of the feed, give or take a piece.
  EXPECT_LT(r.bytes, s.body.size() / 9);
  printf("  [bytes] never fetched: %zu of %zu (500 items)\n", r.bytes, s.body.size());
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.rowCount(), 50);
  EXPECT_EQ(lib.row(0).published, dayT(400));  // the newest
  EXPECT_EQ(lib.row(49).published, dayT(351));
  char etag[72], modified[40];
  EXPECT_TRUE(lib.feedVersion(kUrl, etag, sizeof(etag), modified, sizeof(modified)));
  EXPECT_STREQ(etag, "\"v1\"");
}

TEST(PodcastUpdate, NothingNewIsA304AndNothingIsRead) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(500, 400);
  update(kUrl, s);
  ASSERT_TRUE(Library::get().load());
  const auto before = savedList("Up First");
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.conditional, "If-None-Match: \"v1\"\r\n");
  EXPECT_EQ(r.status, 304);
  EXPECT_EQ(r.end, upd::ReadEnd::NotModified);
  EXPECT_EQ(r.bytes, 0u);
  EXPECT_TRUE(r.after.ok);
  EXPECT_FALSE(r.after.store);
  EXPECT_EQ(savedList("Up First"), before);
}

TEST(PodcastUpdate, NothingNewFromAServerThatIgnoresTheVersionStopsAtTheFirstItem) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(500, 400);
  update(kUrl, s);
  ASSERT_TRUE(Library::get().load());
  const auto before = savedList("Up First");
  s.ignoresConditional = true;
  s.etag = "\"v2\"";
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.status, 200);
  EXPECT_EQ(r.end, upd::ReadEnd::NewOnly);
  EXPECT_EQ(r.seen, FeedParser::kOrderItems);  // the order judged on the first three, then the stop
  EXPECT_EQ(r.kept, 0);
  EXPECT_FALSE(r.after.store);
  EXPECT_LE(r.bytes, 16384u);
  printf("  [bytes] nothing new, 200: %zu\n", r.bytes);
  EXPECT_EQ(savedList("Up First"), before);
  char etag[72], modified[40];
  Library::get().feedVersion(kUrl, etag, sizeof(etag), modified, sizeof(modified));
  EXPECT_STREQ(etag, "\"v2\"");  // the new version kept: the next update can get its 304
}

TEST(PodcastUpdate, TwoNewEpisodesAreReadAndTheFeedClosesAfterThem) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(500, 400);
  update(kUrl, s);
  ASSERT_TRUE(Library::get().load());
  s.body = feedShaped(500, 400, true, 2);  // two new at the top
  s.etag = "\"v2\"";
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.conditional, "If-None-Match: \"v1\"\r\n");
  EXPECT_EQ(r.status, 200);
  EXPECT_EQ(r.end, upd::ReadEnd::NewOnly);
  EXPECT_EQ(r.seen, 3);  // the two, and the known one that stops it
  EXPECT_EQ(r.kept, 2);
  EXPECT_EQ(r.fresh, 2);
  EXPECT_TRUE(r.stored);
  EXPECT_LE(r.bytes, 20480u);
  printf("  [bytes] two new, 200: %zu\n", r.bytes);
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  ASSERT_EQ(lib.rowCount(), 50);  // still the newest fifty
  EXPECT_EQ(lib.row(0).published, dayT(402));
  EXPECT_EQ(lib.row(1).published, dayT(401));
  EXPECT_EQ(lib.row(2).published, dayT(400));
  // And the next one: 304.
  const Run again = update(kUrl, s);
  EXPECT_EQ(again.end, upd::ReadEnd::NotModified);
}

TEST(PodcastUpdate, AnOldestFirstFeedIsReadWhole) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(120, 400, false);
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.end, upd::ReadEnd::Whole);
  EXPECT_EQ(r.seen, 120);
  EXPECT_EQ(r.bytes, s.body.size());
  EXPECT_EQ(r.kept, 50);
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  EXPECT_EQ(lib.row(0).published, dayT(400));  // the newest fifty all the same
  // Two new ones at its end: read whole again, both found.
  s.body = feedShaped(120, 400, false, 2);
  s.etag = "\"v2\"";
  const Run r2 = update(kUrl, s);
  EXPECT_EQ(r2.end, upd::ReadEnd::Whole);
  EXPECT_EQ(r2.fresh, 2);
  ASSERT_TRUE(lib.load());
  EXPECT_EQ(lib.row(0).published, dayT(402));
}

TEST(PodcastUpdate, AnUndatedFeedIsReadWhole) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  std::string items;
  for (int i = 0; i < 8; i++) {
    const std::string g = "u" + std::to_string(i);
    const std::string u = "https://x/u" + std::to_string(i) + ".mp3";
    items += item(g.c_str(), "Undated", nullptr, u.c_str());
  }
  Server s;
  s.body = rss(items);
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.end, upd::ReadEnd::Whole);
  EXPECT_EQ(r.seen, 8);
  EXPECT_EQ(r.kept, 8);
}

TEST(PodcastUpdate, AReadCutMidFeedLeavesTheSavedListAndItsVersionAsTheyWere) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(500, 400);
  update(kUrl, s);
  ASSERT_TRUE(Library::get().load());
  const auto before = savedList("Up First");
  // Five new ones; the connection drops in the third (a station's borrow, a network error).
  s.body = feedShaped(500, 400, true, 5);
  s.etag = "\"v2\"";
  s.cutAt = s.body.find("<item>", s.body.find("<item>", s.body.find("<item>") + 1) + 1) + 300;
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.end, upd::ReadEnd::Cut);
  EXPECT_EQ(r.kept, 2);  // two whole items were read...
  EXPECT_FALSE(r.after.store);  // ...and none is stored: the next update must still find all five
  EXPECT_FALSE(r.after.ok);
  EXPECT_EQ(savedList("Up First"), before);
  char etag[72], modified[40];
  Library::get().feedVersion(kUrl, etag, sizeof(etag), modified, sizeof(modified));
  EXPECT_STREQ(etag, "\"v1\"");  // not the cut answer's
  // The next update reads all five.
  s.cutAt = std::string::npos;
  const Run next = update(kUrl, s);
  EXPECT_EQ(next.end, upd::ReadEnd::NewOnly);
  EXPECT_EQ(next.fresh, 5);
}

// A known episode republished (its guid kept, its date moved to today) sits at the top: it is not taken for the stop,
// so a new episode under it is still read; the next known one stops the read.
TEST(PodcastUpdate, AKnownEpisodeWithAnEditedDateIsNotTheStop) {
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(60, 400);
  update(kUrl, s);
  ASSERT_TRUE(Library::get().load());
  std::string edited = itemShaped(400);
  const std::string oldDate = edited.substr(edited.find("<pubDate>"), edited.find("</pubDate>") - edited.find("<pubDate>"));
  std::string bumped = itemShaped(403);
  const std::string newDate = bumped.substr(bumped.find("<pubDate>"), bumped.find("</pubDate>") - bumped.find("<pubDate>"));
  edited.replace(edited.find(oldDate), oldDate.size(), newDate);
  std::string body = feedShaped(60, 400);
  const size_t first = body.find("<item>");
  const size_t second = body.find("<item>", first + 1);
  // Top: the republished 400 (dated 403), then a new 401, then 399 onwards (known).
  body = body.substr(0, first) + edited + itemShaped(401) + body.substr(second);
  s.body = body;
  s.etag = "\"v2\"";
  const Run r = update(kUrl, s);
  EXPECT_EQ(r.end, upd::ReadEnd::NewOnly);
  EXPECT_EQ(r.seen, 3);
  EXPECT_EQ(r.kept, 2);   // the republished one (its date updated) and the new one
  EXPECT_EQ(r.fresh, 1);  // only one is new
  Library& lib = Library::get();
  ASSERT_TRUE(lib.load());
  EXPECT_EQ(lib.row(0).published, dayT(403));
  EXPECT_EQ(lib.row(1).published, dayT(401));
}

TEST(PodcastUpdate, TheRules) {
  char lines[160];
  upd::conditionalLines(3, "W/\"abc\"", "Tue, 01 Dec 2026 10:45:00 GMT", lines, sizeof(lines));
  EXPECT_STREQ(lines, "If-None-Match: W/\"abc\"\r\nIf-Modified-Since: Tue, 01 Dec 2026 10:45:00 GMT\r\n");
  upd::conditionalLines(0, "\"abc\"", "", lines, sizeof(lines));
  EXPECT_STREQ(lines, "");  // nothing saved: never a 304
  EXPECT_EQ(upd::readEnd(304, false, false, false, false), upd::ReadEnd::NotModified);
  EXPECT_EQ(upd::readEnd(404, false, false, false, false), upd::ReadEnd::Refused);
  EXPECT_EQ(upd::readEnd(200, false, true, false, true), upd::ReadEnd::NewOnly);
  EXPECT_EQ(upd::readEnd(200, true, false, false, true), upd::ReadEnd::Whole);
  EXPECT_EQ(upd::readEnd(200, false, false, true, false), upd::ReadEnd::Broken);
  EXPECT_EQ(upd::readEnd(200, false, false, false, false), upd::ReadEnd::Cut);
  EXPECT_EQ(upd::readEnd(0, false, false, false, false), upd::ReadEnd::Cut);
  EXPECT_FALSE(upd::after(upd::ReadEnd::Cut, 7).store);
  EXPECT_FALSE(upd::after(upd::ReadEnd::Cut, 7).keepVersion);
  EXPECT_TRUE(upd::after(upd::ReadEnd::Broken, 7).store);
  EXPECT_TRUE(upd::after(upd::ReadEnd::Broken, 7).forgetVersion);
  // A kept version that is not a header value is not sent back.
  Storage.reset();
  ASSERT_TRUE(Library::get().load());
  Server s;
  s.body = feedShaped(5, 400);
  update(kUrl, s);
  Library::get().setFeedVersion(kUrl, "\"a\"\r\nX-Evil: 1", "");
  char etag[72], modified[40];
  EXPECT_FALSE(Library::get().feedVersion(kUrl, etag, sizeof(etag), modified, sizeof(modified)));
}
