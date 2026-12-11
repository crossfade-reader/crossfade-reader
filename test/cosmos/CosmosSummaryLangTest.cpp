#include <CosmosCase.h>
#include <CosmosHoroscope.h>
#include <CosmosSummary.h>
#include <CosmosSummaryPhrases.h>
#include <I18n.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "crossfade/cosmos/CosmosVocab.h"

// The summary in every language with phrases (lib/Cosmos/summary/*.yaml, CosmosSummaryPhrases.h): each matches the
// reference's output (scripts/cosmos_summary.py writes test/cosmos/summary-expected-<code>.txt), has every phrase
// with English's pieces, and stitches readings with nothing left unfilled, no doubled punctuation and no sentence
// starting in lower case.

#ifndef SCOPED_TRACE
#define SCOPED_TRACE(m) std::fprintf(stderr, "  case: %s\n", std::string(m).c_str())
#endif

using namespace cosmos;
namespace ph = cosmos::summary::phrases;

namespace {

std::string here(const std::string& name) {
  std::string path = __FILE__;
  return path.substr(0, path.find_last_of('/') + 1) + name;
}

std::string readFile(const std::string& path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

std::unique_ptr<horoscope::Reading> parse(const std::string& text) {
  auto parser = std::make_unique<horoscope::Parser>();
  parser->feed(text.data(), text.size());
  EXPECT_FALSE(parser->hasError());
  return std::make_unique<horoscope::Reading>(parser->result());
}

using Days = std::vector<std::pair<std::string, std::map<std::string, std::string>>>;

Days expected(const std::string& file) {
  Days days;
  std::istringstream lines(readFile(here(file)));
  std::string line;
  while (std::getline(lines, line)) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq);
    if (key == "day") {
      days.push_back({line.substr(eq + 1), {}});
    } else if (!days.empty()) {
      days.back().second[key] = line.substr(eq + 1);
    }
  }
  return days;
}

const char* const kDays[] = {"sample",     "love-ease",      "work-friction",   "growth-travel",
                             "real-nov-7", "unknown-tags",   "fallback-known",  "fallback-unknown"};

std::string dayFile(const std::string& day) {
  return day == "sample" ? "freeastro-daily-sample.json" : "summary-day-" + day + ".json";
}

struct LanguageGuard {
  ~LanguageGuard() { I18N.setLanguage(Language::EN); }
};

bool isEnglish(const ph::Table& table) { return std::strcmp(table.code, "EN") == 0; }

// The summary as the device writes it in that language: the UI set to it, the theme in its words. (This file's
// copy of the tables is for reading them; the summary is given the library's own, by code.)
void summarizeIn(const ph::Table& table, const horoscope::Reading& reading, summary::Summary& out) {
  I18N.setLanguage(I18n::languageFromCode(table.code));
  const summary::Lang* lang = summary::langFor(table.code);
  if (isEnglish(table)) {
    summary::summarize(reading, out, lang);
    return;
  }
  char theme[96];
  cf::cosmos::vocab::word(reading.theme[0] ? reading.theme : "balance", theme, sizeof(theme));
  summary::summarize(reading, out, lang, theme);
}

std::multiset<std::string> pieces(const char* text) {
  std::multiset<std::string> out;
  static const std::regex kPiece("\\{[a-z]+\\}");
  const std::string s = text;
  for (auto it = std::sregex_iterator(s.begin(), s.end(), kPiece); it != std::sregex_iterator(); ++it) {
    out.insert(it->str());
  }
  return out;
}

// The first code point of s from byte `at`.
unsigned codePoint(const std::string& s, size_t at) {
  const auto u = [&](size_t i) { return static_cast<unsigned char>(s[i]); };
  if (u(at) < 0x80) return u(at);
  if ((u(at) & 0xE0) == 0xC0 && at + 1 < s.size()) return ((u(at) & 0x1Fu) << 6) | (u(at + 1) & 0x3Fu);
  if ((u(at) & 0xF0) == 0xE0 && at + 2 < s.size()) {
    return ((u(at) & 0x0Fu) << 12) | ((u(at + 1) & 0x3Fu) << 6) | (u(at + 2) & 0x3Fu);
  }
  return 0;
}

// A letter that has an upper case it is not in.
bool lowerCaseLetter(const unsigned cp, const bool turkic) { return casing::upper(cp, turkic) != cp; }

// What a stitched line must never have.
void checkStitched(const std::string& text, const bool turkic, const std::string& what) {
  SCOPED_TRACE(what + ": " + text);
  EXPECT_FALSE(text.empty());
  EXPECT_EQ(text.find('{'), std::string::npos);
  EXPECT_EQ(text.find('}'), std::string::npos);
  for (const char* bad : {"  ", " .", " ,", "..", ",,", ".,", ",.", ". .", "!.", "?.", ";.", ":."}) {
    EXPECT_EQ(text.find(bad), std::string::npos) << "\"" << bad << "\"";
  }
  EXPECT_NE(text.back(), ' ');
  EXPECT_FALSE(lowerCaseLetter(codePoint(text, 0), turkic)) << "starts in lower case";
  for (size_t at = text.find(". "); at != std::string::npos; at = text.find(". ", at + 1)) {
    EXPECT_FALSE(lowerCaseLetter(codePoint(text, at + 2), turkic)) << "a sentence starts in lower case at " << at;
  }
}

}  // namespace

// Every language's readings are the reference's, byte for byte.
TEST(SummaryLanguages, MatchTheReference) {
  LanguageGuard guard;
  int languages = 0;
  for (const auto& table : ph::kTables) {
    if (isEnglish(table)) continue;  // CosmosSummary.MatchesTheReference
    ASSERT_STREQ(summary::langCode(summary::langFor(table.code)), table.code);
    ++languages;
    const Days days = expected(std::string("summary-expected-") + table.code + ".txt");
    ASSERT_EQ(days.size(), sizeof(kDays) / sizeof(kDays[0])) << table.code;
    for (const auto& [day, want] : days) {
      SCOPED_TRACE(std::string(table.code) + " " + day);
      const auto reading = parse(readFile(here(dayFile(day))));
      auto s = std::make_unique<summary::Summary>();
      summarizeIn(table, *reading, *s);
      EXPECT_EQ(s->lang, summary::langFor(table.code));
      int blurbs = 0;
      while (want.count("blurb" + std::to_string(blurbs))) ++blurbs;
      ASSERT_EQ(s->blurbCount, blurbs);
      for (int i = 0; i < blurbs; ++i) EXPECT_EQ(s->blurbs[i], want.at("blurb" + std::to_string(i))) << i;
      EXPECT_EQ(s->paragraph, want.at("paragraph"));
      EXPECT_EQ(s->tip, want.at("tip"));
    }
  }
  std::fprintf(stderr, "  languages with the summary's phrases besides English: %d\n", languages);
}

// Every phrase of every language is there and holds English's pieces (in any order).
TEST(SummaryLanguages, EveryPhraseHasEnglishPieces) {
  const ph::Table& en = ph::kTables[0];
  EXPECT_STREQ(en.code, "EN");
  for (const auto& table : ph::kTables) {
    const bool whole = std::strstr(table.text + table.at[ph::kRuleLineAdvice], "{advice}") == nullptr;
    for (int id = 0; id < ph::kCount; ++id) {
      const char* text = table.text + table.at[id];
      const char* english = en.text + en.at[id];
      EXPECT_EQ(pieces(text), pieces(english)) << table.code << " phrase " << id << ": " << text;
      const bool mayBeEmpty = id == ph::kRuleToday || (whole && id >= ph::kHomeAdvice && id < ph::kPara);
      if (!mayBeEmpty) EXPECT_NE(text[0], '\0') << table.code << " phrase " << id;
    }
  }
}

// Every blurb and paragraph of the sample days, in every language, is stitched cleanly.
TEST(SummaryLanguages, StitchedCleanly) {
  LanguageGuard guard;
  for (const auto& table : ph::kTables) {
    const bool turkic = (table.flags & ph::kTurkicI) != 0;
    for (const char* day : kDays) {
      const auto reading = parse(readFile(here(dayFile(day))));
      auto s = std::make_unique<summary::Summary>();
      summarizeIn(table, *reading, *s);
      const std::string where = std::string(table.code) + " " + day;
      ASSERT_GE(s->blurbCount, 1) << where;
      for (int i = 0; i < s->blurbCount; ++i) checkStitched(s->blurbs[i], turkic, where + " blurb");
      checkStitched(s->paragraph, turkic, where + " paragraph");
      // Nothing was cut: the last character is the end of a sentence.
      const char last = s->paragraph[std::strlen(s->paragraph) - 1];
      EXPECT_TRUE(last == '.' || last == '!' || last == '?') << where << ": " << s->paragraph;
    }
  }
}

// A language without phrases reads in English as a whole.
TEST(SummaryLanguages, ALanguageWithoutPhrasesReadsInEnglish) {
  EXPECT_EQ(summary::langFor("OOK"), summary::english());
  EXPECT_EQ(summary::langFor(nullptr), summary::english());
  EXPECT_EQ(summary::langFor("EN"), summary::english());
  const auto reading = parse(readFile(here("freeastro-daily-sample.json")));
  auto en = std::make_unique<summary::Summary>();
  auto other = std::make_unique<summary::Summary>();
  summary::summarize(*reading, *en);
  summary::summarize(*reading, *other, summary::langFor("OOK"), nullptr);
  EXPECT_STREQ(en->paragraph, other->paragraph);
  EXPECT_STREQ(en->blurbs[0], other->blurbs[0]);
}
