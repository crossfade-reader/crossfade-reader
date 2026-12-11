#include <gtest/gtest.h>

#include <string>

#include "network/SetupFiles.h"

using namespace setupfiles;

namespace {
std::string noTitle(const std::string&) { return ""; }
const char* kSecret = "https://feeds.example.org/private/abc123token/rss";
const char* kCalSecret = "https://calendar.example.com/ical/SECRETKEY/basic.ics";

bool leaks(const std::vector<Entry>& entries, const char* secret) {
  for (const auto& e : entries) {
    if (e.name.find("SECRET") != std::string::npos || e.name.find("abc123token") != std::string::npos ||
        e.name.find(secret) != std::string::npos)
      return true;
  }
  return false;
}
}  // namespace

TEST(SetupFeeds, ListShowsNamesAndNeverTheAddress) {
  const std::string text = std::string("# notes\n\n") + kSecret + "\nhttps://rss.art19.com/show\n";
  const auto feeds = listFeeds(text, noTitle);
  ASSERT_EQ(feeds.size(), 2u);
  EXPECT_EQ(feeds[0].name, "feeds.example.org");
  EXPECT_EQ(feeds[1].name, "rss.art19.com");
  EXPECT_FALSE(leaks(feeds, kSecret));
}

TEST(SetupFeeds, ShowTitleIsUsedWhenKnown) {
  const auto feeds = listFeeds(std::string(kSecret) + "\n", [](const std::string&) { return std::string("Field Notes"); });
  ASSERT_EQ(feeds.size(), 1u);
  EXPECT_EQ(feeds[0].name, "Field Notes");
}

TEST(SetupFeeds, AddAppendsAndKeepsNotes) {
  std::string text = "# my feeds\nhttps://a.example.org/x\n";
  EXPECT_STREQ(addFeed(text, "  https://b.example.org/y \r"), "");
  EXPECT_EQ(text, "# my feeds\nhttps://a.example.org/x\nhttps://b.example.org/y\n");
}

TEST(SetupFeeds, AddToFileWithoutFinalNewlineOrEmpty) {
  std::string a = "https://a.example.org/x";
  EXPECT_STREQ(addFeed(a, "https://b.example.org/y"), "");
  EXPECT_EQ(a, "https://a.example.org/x\nhttps://b.example.org/y\n");
  std::string b;
  EXPECT_STREQ(addFeed(b, "http://b.example.org/y"), "");
  EXPECT_EQ(b, "http://b.example.org/y\n");
}

TEST(SetupFeeds, AddRefusesWhatIsNotAFeedAddress) {
  std::string text;
  EXPECT_STRNE(addFeed(text, ""), "");
  EXPECT_STRNE(addFeed(text, "feeds.example.org/x"), "");
  EXPECT_STRNE(addFeed(text, "ftp://example.org/x"), "");
  EXPECT_STRNE(addFeed(text, "webcal://example.org/x"), "");
  EXPECT_STRNE(addFeed(text, "https://"), "");
  EXPECT_STRNE(addFeed(text, "https://example.org/a b"), "");
  EXPECT_STRNE(addFeed(text, "https://example.org/a\nhttps://evil.example/"), "");
  EXPECT_STRNE(addFeed(text, ("https://example.org/" + std::string(600, 'a')).c_str()), "");
  EXPECT_EQ(text, "");
}

TEST(SetupFeeds, AddRefusesDuplicatesAndTooMany) {
  std::string text = "https://a.example.org/x\n";
  EXPECT_STREQ(addFeed(text, "https://a.example.org/x"), "Already added");
  std::string many;
  for (size_t i = 0; i < MAX_FEEDS; i++) many += "https://e.example.org/" + std::to_string(i) + "\n";
  EXPECT_STREQ(addFeed(many, "https://e.example.org/new"), "Too many feeds");
}

TEST(SetupFeeds, RemoveTakesOutOnlyThatLine) {
  std::string text = std::string("# keep\n") + kSecret + "\nhttps://rss.art19.com/show\n";
  const auto feeds = listFeeds(text, noTitle);
  ASSERT_TRUE(removeFeed(text, feeds[0].id));
  EXPECT_EQ(text, "# keep\nhttps://rss.art19.com/show\n");
  EXPECT_FALSE(removeFeed(text, feeds[0].id));
  ASSERT_TRUE(removeFeed(text, feeds[1].id));
  EXPECT_EQ(text, "# keep\n");
}

TEST(SetupFeeds, RemoveWorksOnTheLastLineWithoutANewline) {
  std::string text = "https://a.example.org/x\nhttps://b.example.org/y";
  const auto feeds = listFeeds(text, noTitle);
  ASSERT_TRUE(removeFeed(text, feeds[1].id));
  EXPECT_EQ(text, "https://a.example.org/x\n");
}

TEST(SetupFeeds, WindowsLineEndingsAreRead) {
  std::string text = "https://a.example.org/x\r\nhttps://b.example.org/y\r\n";
  const auto feeds = listFeeds(text, noTitle);
  ASSERT_EQ(feeds.size(), 2u);
  ASSERT_TRUE(removeFeed(text, feeds[0].id));
  EXPECT_EQ(text, "https://b.example.org/y\r\n");
}

TEST(SetupCalendars, ListShowsNamesAndNeverTheAddress) {
  const std::string text = std::string("# note\nHome = ") + kCalSecret + "\n" + "webcal://calendars.icloud.com/holidays/us_en.ics/\n";
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 2u);
  EXPECT_EQ(cals[0].name, "Home");
  EXPECT_EQ(cals[1].name, "calendars.icloud.com");
  EXPECT_FALSE(leaks(cals, kCalSecret));
}

TEST(SetupCalendars, AddWritesNameEqualsAddress) {
  std::string text;
  EXPECT_STREQ(addCalendar(text, " Work ", kCalSecret), "");
  EXPECT_EQ(text, std::string("Work = ") + kCalSecret + "\n");
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 1u);
  EXPECT_EQ(cals[0].name, "Work");
}

TEST(SetupCalendars, AddWithoutANameWritesTheBareAddress) {
  std::string text;
  EXPECT_STREQ(addCalendar(text, "", kCalSecret), "");
  EXPECT_EQ(text, std::string(kCalSecret) + "\n");
}

TEST(SetupCalendars, AWebcalAddressIsAccepted) {
  std::string text;
  EXPECT_STREQ(addCalendar(text, "Holidays", "webcal://calendars.example.org/h.ics"), "");
}

TEST(SetupCalendars, ANameCannotBreakTheLine) {
  std::string text;
  EXPECT_STREQ(addCalendar(text, "A=b\nC", kCalSecret), "");
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 1u);
  EXPECT_EQ(cals[0].name, "A b C");
  EXPECT_EQ(text.find('\n'), text.size() - 1);  // one line only
}

TEST(SetupCalendars, ALongNameIsCut) {
  std::string text;
  EXPECT_STREQ(addCalendar(text, std::string(40, 'n'), kCalSecret), "");
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 1u);
  EXPECT_EQ(cals[0].name.size(), MAX_NAME_LEN);
}

TEST(SetupCalendars, AddRefusesWhatIsNotACalendarAddress) {
  std::string text;
  EXPECT_STRNE(addCalendar(text, "x", ""), "");
  EXPECT_STRNE(addCalendar(text, "x", "calendar.example.com/a.ics"), "");
  EXPECT_STRNE(addCalendar(text, "x", "https://"), "");
  EXPECT_STRNE(addCalendar(text, "x", "https://exa mple.com/a.ics"), "");
  EXPECT_STRNE(addCalendar(text, "x", "file:///etc/passwd"), "");
  EXPECT_EQ(text, "");
}

TEST(SetupCalendars, AddRefusesDuplicatesAndASeventh) {
  std::string text;
  ASSERT_STREQ(addCalendar(text, "a", "https://c.example.org/1.ics"), "");
  EXPECT_STREQ(addCalendar(text, "b", "https://c.example.org/1.ics"), "Already added");
  for (int i = 2; i <= 6; i++) ASSERT_STREQ(addCalendar(text, "n", ("https://c.example.org/" + std::to_string(i) + ".ics").c_str()), "");
  EXPECT_STREQ(addCalendar(text, "n", "https://c.example.org/7.ics"), "Too many calendars");
}

TEST(SetupCalendars, RemoveTakesOutOnlyThatLine) {
  std::string text = "# keep me\nHome = https://c.example.org/1.ics\nWork = https://c.example.org/2.ics\n";
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 2u);
  ASSERT_TRUE(removeCalendar(text, cals[0].id));
  EXPECT_EQ(text, "# keep me\nWork = https://c.example.org/2.ics\n");
  EXPECT_FALSE(removeCalendar(text, cals[0].id));
}

TEST(SetupCalendars, LinesTheDeviceCannotReadAreLeftAlone) {
  std::string text = "not an address\nHome = https://c.example.org/1.ics\n";
  const auto cals = listCalendars(text);
  ASSERT_EQ(cals.size(), 1u);
  ASSERT_TRUE(removeCalendar(text, cals[0].id));
  EXPECT_EQ(text, "not an address\n");
}

TEST(SetupKey, SpacesAndLineBreaksAreDropped) {
  std::string out;
  ASSERT_TRUE(cleanKey("  abc 123\r\nXYZ ", out));
  EXPECT_EQ(out, "abc123XYZ");
}

TEST(SetupKey, EmptyTooLongAndOddCharactersAreRefused) {
  std::string out;
  EXPECT_FALSE(cleanKey("   ", out));
  EXPECT_FALSE(cleanKey(std::string(MAX_KEY_LEN + 1, 'a'), out));
  EXPECT_FALSE(cleanKey("abc\x01" "def", out));
  EXPECT_FALSE(cleanKey("caf\xc3\xa9", out));
  EXPECT_TRUE(out.empty());
}
