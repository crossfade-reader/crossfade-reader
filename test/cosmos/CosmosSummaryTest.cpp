#include <CosmosHoroscope.h>
#include <CosmosSummary.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace cosmos;

// The tree's googletest stand-in (test/audio_core/gtest_shim) has no SCOPED_TRACE: name the case on stderr instead,
// so a failure below it can be placed.
#ifndef SCOPED_TRACE
#define SCOPED_TRACE(m) std::fprintf(stderr, "  case: %s\n", std::string(m).c_str())
#endif

namespace {

std::string here(const char* name) {
  std::string path = __FILE__;
  return path.substr(0, path.find_last_of('/') + 1) + name;
}

std::string readFile(const std::string& path) {
  std::ifstream file(path);
  EXPECT_TRUE(file.good()) << path;
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

std::unique_ptr<horoscope::Reading> parse(const std::string& text) {
  auto parser = std::make_unique<horoscope::Parser>();
  // Fed in pieces, as from the network.
  for (size_t at = 0; at < text.size(); at += 700) parser->feed(text.data() + at, std::min<size_t>(700, text.size() - at));
  EXPECT_FALSE(parser->hasError());
  return std::make_unique<horoscope::Reading>(parser->result());
}

// summary-expected.txt: "day=<name>" then key=value lines for that day, written
// by scripts/cosmos_summary.py (the reference).
std::vector<std::pair<std::string, std::map<std::string, std::string>>> expected() {
  std::vector<std::pair<std::string, std::map<std::string, std::string>>> days;
  std::istringstream lines(readFile(here("summary-expected.txt")));
  std::string line;
  while (std::getline(lines, line)) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq);
    const std::string value = line.substr(eq + 1);
    if (key == "day") {
      days.push_back({value, {}});
    } else if (!days.empty()) {
      days.back().second[key] = value;
    }
  }
  return days;
}

std::string topicList(const summary::Summary& s) {
  std::string out;
  for (int i = 0; i < s.topicCount; ++i) out += std::string(i ? "," : "") + summary::topicName(s.topics[i]);
  return out;
}

}  // namespace

TEST(CosmosSummary, Md5Seed) {
  EXPECT_EQ(summary::seedOf(""), 0xd41d8cd9u);
  EXPECT_EQ(summary::seedOf("abc"), 0x90015098u);
  EXPECT_EQ(summary::seedOf("The quick brown fox jumps over the lazy dog"), 0x9e107d9du);
}

// Every sample day reads exactly as the reference's output.
TEST(CosmosSummary, MatchesTheReference) {
  const auto days = expected();
  ASSERT_EQ(days.size(), 6u);
  for (const auto& [name, want] : days) {
    SCOPED_TRACE(name);
    const std::string file = name == "sample" ? "freeastro-daily-sample.json" : "summary-day-" + name + ".json";
    const auto reading = parse(readFile(here(file.c_str())));
    ASSERT_TRUE(reading->valid());
    auto s = std::make_unique<summary::Summary>();
    summary::summarize(*reading, *s);
    int blurbs = 0;
    while (want.count("blurb" + std::to_string(blurbs))) ++blurbs;
    ASSERT_EQ(s->blurbCount, blurbs);
    for (int i = 0; i < blurbs; ++i) EXPECT_EQ(s->blurbs[i], want.at("blurb" + std::to_string(i))) << i;
    EXPECT_EQ(s->paragraph, want.at("paragraph"));
    EXPECT_EQ(s->tip, want.at("tip"));
    EXPECT_EQ(summary::topicName(s->mainTopic), want.at("main"));
    EXPECT_EQ(summary::toneName(s->tone), want.at("tone"));
    EXPECT_EQ(topicList(*s), want.at("topics"));
    for (int i = 0; i < reading->transitCount; ++i) {
      char condensed[448];
      summary::condense(reading->transits[i].main, condensed, sizeof(condensed));
      EXPECT_EQ(condensed, want.at("condensed" + std::to_string(i))) << i;
    }
  }
}

TEST(CosmosSummary, CondenseStripsOpenersAndCuts) {
  char out[64];
  summary::condense("During this period, things move. More text.", out, sizeof(out));
  EXPECT_STREQ(out, "Things move.");
  summary::condense("WHEN THIS TRANSIT IS ACTIVE,   go slow! Then fast.", out, sizeof(out));
  EXPECT_STREQ(out, "Go slow!");
  summary::condense("No opener and no stop", out, sizeof(out));
  EXPECT_STREQ(out, "No opener and no stop");
  summary::condense("", out, sizeof(out));
  EXPECT_STREQ(out, "");
  char tiny[6];
  summary::condense("Long sentence here.", tiny, sizeof(tiny));
  EXPECT_STREQ(tiny, "Long ");
}

TEST(CosmosSummary, EmptyReadingFallsBack) {
  horoscope::Reading r;
  std::strcpy(r.date, "2026-11-07");
  std::strcpy(r.theme, "Calm");
  summary::Summary s;
  summary::summarize(r, s);
  EXPECT_EQ(s.mainTopic, -1);
  EXPECT_EQ(s.blurbCount, 2);
  EXPECT_NE(std::strstr(s.blurbs[0], "alm"), nullptr) << s.blurbs[0];
  EXPECT_STREQ(s.tip, "");
  EXPECT_NE(s.paragraph[0], '\0');
}

TEST(CosmosSummary, PointsHaveTopics) {
  EXPECT_STREQ(summary::topicName(summary::topicForPoint("true_node")), "path");
  EXPECT_STREQ(summary::topicName(summary::topicForPoint("North_Node")), "path");
  EXPECT_STREQ(summary::topicName(summary::topicForPoint("some_node")), "path");
  EXPECT_STREQ(summary::topicName(summary::topicForPoint("midheaven")), "work");
  EXPECT_STREQ(summary::topicName(summary::topicForPoint("jupiter")), "growth");
  EXPECT_EQ(summary::topicForPoint("vertex"), -1);
  EXPECT_EQ(summary::topicForPoint(""), -1);
  EXPECT_EQ(summary::topicForTag("not-a-tag", 9), -1);
}

// Transits with no known tags still read from their planets, and a day with
// two tense transits keeps its caution however high the scores.
TEST(CosmosSummary, TenseDayWithoutTagsKeepsItsCaution) {
  const auto reading = parse(readFile(here("summary-day-real-nov-7.json")));
  auto s = std::make_unique<summary::Summary>();
  summary::summarize(*reading, *s);
  EXPECT_STREQ(summary::topicName(s->mainTopic), "path");
  EXPECT_STREQ(summary::toneName(s->tone), "tension");
  EXPECT_EQ(std::strstr(s->paragraph, "enjoy it"), nullptr) << s->paragraph;
  EXPECT_NE(std::strstr(s->paragraph, "pace yourself"), nullptr) << s->paragraph;
  EXPECT_NE(std::strstr(s->blurbs[0], "Work"), nullptr) << s->blurbs[0];
}

// A reading as the first fetch-mode build cached it: one tip per transit, no
// tags, no exact time. The tip still makes the short page's TRY line.
TEST(CosmosSummary, TipWithoutTagsOrExactTime) {
  auto r = std::make_unique<horoscope::Reading>();
  r->transitCount = 2;
  std::snprintf(r->transits[0].label, sizeof(r->transits[0].label), "Sun Opposition Natal True Node");
  std::snprintf(r->transits[0].planet, sizeof(r->transits[0].planet), "sun");
  std::snprintf(r->transits[0].natal, sizeof(r->transits[0].natal), "true_node");
  std::snprintf(r->transits[0].aspect, sizeof(r->transits[0].aspect), "opposition");
  std::snprintf(r->transits[0].support[0], sizeof(r->transits[0].support[0]),
                "Notice who draws your attention repeatedly; their needs may highlight yours.");
  std::snprintf(r->transits[1].label, sizeof(r->transits[1].label), "Mars Opposition Natal Jupiter");
  std::snprintf(r->transits[1].planet, sizeof(r->transits[1].planet), "mars");
  std::snprintf(r->transits[1].natal, sizeof(r->transits[1].natal), "jupiter");
  std::snprintf(r->transits[1].aspect, sizeof(r->transits[1].aspect), "opposition");
  std::snprintf(r->transits[1].support[0], sizeof(r->transits[1].support[0]),
                "Watch for risk-taking through money, travel or big promises.");
  auto s = std::make_unique<summary::Summary>();
  summary::summarize(*r, *s);
  EXPECT_STREQ(s->tip, "Notice who draws your attention repeatedly.") << s->tip;
  EXPECT_STREQ(summary::topicName(s->mainTopic), "path");
}
