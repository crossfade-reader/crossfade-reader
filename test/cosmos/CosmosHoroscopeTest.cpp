#include <CosmosHoroscope.h>
#include <gtest/gtest.h>

// The tree's googletest stand-in (test/audio_core/gtest_shim) has no EXPECT_DOUBLE_EQ; the real googletest has.
#ifndef EXPECT_DOUBLE_EQ
#define EXPECT_DOUBLE_EQ(a, b) EXPECT_NEAR(a, b, 1e-9)
#endif

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace cosmos::horoscope;

namespace {

// FreeAstroAPI's documented V3 example (trimmed by them), plus a third and
// a fourth transit.
const char* kResponse = R"({
  "meta": {"request_id": "req_869e5b4f", "settings": {"date_resolved": "2026-04-20", "version": "v3"},
           "engine": {"name": "DailyHoroscopeEngine", "version": "3.0.0"}},
  "data": {
    "sign": "taurus",
    "date": "2026-04-20",
    "scores": {"overall": 72, "love": 86, "career": 58, "money": 92, "health": 53},
    "content": {"theme": "Sensuality",
                "keywords": ["Stability", "Practicality", "Sensuality", "Focus", "Growth"]},
    "personal": {
      "transits_top": [
        {"label": "Venus Trine Natal Moon", "score": 99.8, "exact_at": "2026-04-20T13:42:39Z",
         "transit_planet": {"key": "venus", "label": "Venus"},
         "natal_planet": {"key": "moon", "label": "Moon"},
         "aspect": {"key": "trine", "label": "Trine"},
         "explanation": {
           "main": "Emotional life tends to feel steadier and more nourished.",
           "supporting": ["Lean into simple rituals.", "Name feelings gently."],
           "tags": ["emotional-ease", "comfort"]}},
        {"label": "Mars Conjunction Natal Midheaven", "score": 98.5, "exact_at": "2026-04-20T15:01:24Z",
         "transit_planet": {"key": "mars", "label": "Mars"},
         "natal_planet": {"key": "midheaven", "label": "Midheaven"},
         "aspect": {"key": "conjunction", "label": "Conjunction"}},
        {"label": "Moon Square Natal Sun", "score": 80, "exact_at": null,
         "transit_planet": {"key": "moon"}, "natal_planet": {"key": "sun"}, "aspect": {"key": "square"},
         "explanation": {"main": "A small friction asks for patience.", "supporting": []}},
        {"label": "Moon Sextile Natal Mars", "score": 61.25,
         "explanation": {"main": "Kept.", "tags": ["drive", "has,comma", "energy"]}}
      ],
      "focus_areas": ["Background Themes"],
      "confidence_score": 95,
      "day_context": {"exact_hits": [{"timestamp": "2026-04-20T13:42:39Z", "label": "Venus Trine Natal Moon"}],
                      "supportive_vs_challenging": {"supportive": 12, "challenging": 12}},
      "insights_meta": {"timeline_enabled": true, "timeline_pass_count": 112}
    }
  }
})";

Reading parse(const char* text, const size_t piece) {
  Parser parser;
  const size_t length = std::strlen(text);
  for (size_t at = 0; at < length; at += piece) parser.feed(text + at, std::min(piece, length - at));
  EXPECT_FALSE(parser.hasError());
  return parser.result();
}

}  // namespace

TEST(CosmosHoroscope, ReadsTheDocumentedResponse) {
  for (size_t piece : {size_t{1}, size_t{5}, size_t{64}, std::strlen(kResponse)}) {
    const Reading r = parse(kResponse, piece);
    ASSERT_TRUE(r.valid());
    EXPECT_STREQ(r.date, "2026-04-20");
    EXPECT_STREQ(r.sign, "taurus");
    EXPECT_STREQ(r.theme, "Sensuality");
    EXPECT_STREQ(r.keywords[0], "Stability");
    EXPECT_STREQ(r.keywords[2], "Sensuality");
    EXPECT_EQ(r.scores[Reading::kOverall], 72);
    EXPECT_EQ(r.scores[Reading::kLove], 86);
    EXPECT_EQ(r.scores[Reading::kHealth], 53);
    ASSERT_EQ(r.transitCount, 4);
    const Transit& first = r.transits[0];
    EXPECT_STREQ(first.label, "Venus Trine Natal Moon");
    EXPECT_STREQ(first.planet, "venus");
    EXPECT_STREQ(first.natal, "moon");
    EXPECT_STREQ(first.aspect, "trine");
    EXPECT_EQ(first.exactAt, 1776692559);  // 2026-04-20 13:42:39 UTC
    EXPECT_STREQ(first.main, "Emotional life tends to feel steadier and more nourished.");
    EXPECT_STREQ(first.support[0], "Lean into simple rituals.");
    EXPECT_STREQ(first.support[1], "Name feelings gently.");
    EXPECT_STREQ(first.tags, "emotional-ease,comfort");
    EXPECT_DOUBLE_EQ(first.score, 99.8);
    EXPECT_STREQ(r.transits[1].natal, "midheaven");
    EXPECT_STREQ(r.transits[1].main, "");  // No explanation for this one.
    EXPECT_STREQ(r.transits[2].aspect, "square");
    EXPECT_EQ(r.transits[2].exactAt, 0);
    EXPECT_STREQ(r.transits[2].support[0], "");
    EXPECT_STREQ(r.transits[3].tags, "drive,energy");  // A tag holding a comma is left out.
    EXPECT_DOUBLE_EQ(r.transits[3].score, 61.25);
    EXPECT_STREQ(r.focus[0], "Background Themes");
  }
}

// A real V3 response (sample birth data: 15 May 1990 10:00, London), 24 KB.
TEST(CosmosHoroscope, ReadsARealResponse) {
  std::string path = __FILE__;
  path = path.substr(0, path.find_last_of('/') + 1) + "freeastro-daily-sample.json";
  std::ifstream file(path);
  ASSERT_TRUE(file.good()) << path;
  std::stringstream text;
  text << file.rdbuf();
  const Reading r = parse(text.str().c_str(), 1460);
  ASSERT_TRUE(r.valid());
  EXPECT_STREQ(r.date, "2026-11-07");
  EXPECT_STREQ(r.theme, "Stability");
  EXPECT_STREQ(r.keywords[1], "Sensuality");
  EXPECT_EQ(r.scores[Reading::kLove], 85);
  ASSERT_EQ(r.transitCount, Reading::kTransits);
  EXPECT_STREQ(r.transits[0].label, "Mercury Opposition Natal Mercury");
  EXPECT_STREQ(r.transits[0].aspect, "opposition");
  EXPECT_EQ(r.transits[0].exactAt, 1794099965);  // 2026-11-08 01:06:05 UTC
  EXPECT_EQ(std::strlen(r.transits[0].main), 388u);  // Whole, under the cap.
  EXPECT_STREQ(r.transits[0].support[0],
               "Ask for definitions and examples; vague words become the main source of conflict.");
  EXPECT_STREQ(r.transits[0].tags, "communication,misunderstandings,decision-making,mental-clarity,dialogue");
  EXPECT_DOUBLE_EQ(r.transits[0].score, 94.9);
  EXPECT_STREQ(r.focus[2], "Relationships & Bonds");
  EXPECT_STREQ(r.keywords[3], "Balance");
  EXPECT_EQ(r.transits[2].exactAt, 0);  // null in the response.
}

TEST(CosmosHoroscope, CapsLongStrings) {
  std::string longMain(3000, 'a');
  longMain += "\xC3\xA9";  // A two-byte character at the end, past the cap.
  const std::string body = R"({"data":{"date":"2026-11-07","content":{"theme":")" + std::string(200, 'T') +
                           R"("},"personal":{"transits_top":[{"label":"Moon Trine Natal Venus","explanation":{"main":")" +
                           longMain + R"("}}]}}})";
  const Reading r = parse(body.c_str(), 7);
  EXPECT_EQ(std::strlen(r.theme), sizeof(r.theme) - 1);
  EXPECT_EQ(std::strlen(r.transits[0].main), sizeof(r.transits[0].main) - 1);
  EXPECT_EQ(r.scores[Reading::kLove], -1);
}

TEST(CosmosHoroscope, KeepsFiveTransits) {
  std::string body = R"({"data":{"date":"2026-11-07","personal":{"transits_top":[)";
  for (int i = 0; i < 7; ++i) body += std::string(i ? "," : "") + R"({"label":"T)" + std::to_string(i) + R"("})";
  body += "]}}}";
  const Reading r = parse(body.c_str(), 9);
  ASSERT_EQ(r.transitCount, Reading::kTransits);
  EXPECT_STREQ(r.transits[4].label, "T4");
}

TEST(CosmosHoroscope, EmptyOrErrorBodiesAreNotValid) {
  EXPECT_FALSE(parse(R"({"error":"invalid api key"})", 3).valid());
  EXPECT_FALSE(parse(R"({"data":{"date":"2026-11-07"}})", 3).valid());
}

TEST(CosmosHoroscope, RequestBody) {
  Birth birth;
  birth.year = 1985;
  birth.month = 3;
  birth.day = 14;
  birth.hour = 12;
  birth.minute = 0;
  std::strcpy(birth.city, "New \"York\", NY");
  char body[320];
  ASSERT_TRUE(requestBody(birth, "2026-11-07", body, sizeof(body)));
  EXPECT_STREQ(body,
               R"({"birth":{"year":1985,"month":3,"day":14,"hour":12,"minute":0,"city":"New \"York\", NY",)"
               R"("tz_str":"AUTO","time_known":true},"date":"2026-11-07","include_interpretation_blocks":true})");

  birth.hour = -1;
  ASSERT_TRUE(requestBody(birth, "2026-11-07", body, sizeof(body)));
  EXPECT_NE(std::strstr(body, R"("hour":12,"minute":0)"), nullptr);
  EXPECT_NE(std::strstr(body, R"("time_known":false)"), nullptr);

  birth.city[0] = '\0';
  EXPECT_FALSE(requestBody(birth, "2026-11-07", body, sizeof(body)));
  char tiny[80];
  std::strcpy(birth.city, "New York");
  EXPECT_FALSE(requestBody(birth, "2026-11-07", tiny, sizeof(tiny)));
}

TEST(CosmosHoroscope, Glyphs) {
  EXPECT_STREQ(planetGlyph("venus"), "\xE2\x99\x80");
  EXPECT_STREQ(planetGlyph("midheaven"), "MC");
  EXPECT_STREQ(planetGlyph("chiron"), "");
  EXPECT_STREQ(aspectGlyph("trine"), "\xE2\x96\xB3");
  EXPECT_STREQ(aspectGlyph("quincunx"), "");
}
