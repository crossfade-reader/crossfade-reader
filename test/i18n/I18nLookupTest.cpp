// I18n::get over the tables scripts/gen_i18n.py generates (test/i18n/run_host_tests.sh builds this twice): with the
// real translations, every string of every language is the one its YAML file gives, or English's where the file
// leaves it out; with the made-up large set (I18N_LARGE_SET, make_large_set.py), strings that start past offset
// 0x7FFF (2-byte units) in German's and English's blobs, which the offset tables could not hold while bit 15 meant
// "use English".

#include <dirent.h>
#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "I18n.h"
#include "I18nStrings.h"

#ifndef I18N_TRANSLATIONS_DIR
#error "I18N_TRANSLATIONS_DIR: the translations the tables were generated from"
#endif

namespace {

using Pairs = std::vector<std::pair<std::string, std::string>>;

// KEY: "value" lines as gen_i18n.py's parse_yaml_file reads them: \\, \" and \n un-escaped; blank and # lines
// skipped. In file order (English's keys in its file's order are StrId's).
Pairs readYaml(const std::string& path) {
  Pairs out;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos || line[start] == '#') continue;
    const size_t colon = line.find(':');
    const size_t open = line.find('"', colon);
    const size_t close = line.rfind('"');
    if (colon == std::string::npos || open == std::string::npos || close <= open) continue;
    std::string key = line.substr(0, colon);
    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
    std::string value;
    for (size_t i = open + 1; i < close; ++i) {
      if (line[i] == '\\' && i + 1 < close) {
        const char next = line[++i];
        value.push_back(next == 'n' ? '\n' : next);
      } else {
        value.push_back(line[i]);
      }
    }
    out.emplace_back(key, value);
  }
  return out;
}

std::map<std::string, std::string> asMap(const Pairs& pairs) { return {pairs.begin(), pairs.end()}; }

std::vector<std::string> yamlFiles() {
  std::vector<std::string> out;
  if (DIR* d = opendir(I18N_TRANSLATIONS_DIR)) {
    while (const dirent* e = readdir(d)) {
      const std::string name = e->d_name;
      if (name.size() > 5 && name.compare(name.size() - 5, 5, ".yaml") == 0) {
        out.push_back(std::string(I18N_TRANSLATIONS_DIR) + "/" + name);
      }
    }
    closedir(d);
  }
  return out;
}

// gen_i18n.py takes English's string where a language has none or only white space.
bool blank(const std::string& s) { return s.find_first_not_of(" \t\n\r") == std::string::npos; }

struct LanguageGuard {
  ~LanguageGuard() { I18N.setLanguage(Language::EN); }
};

}  // namespace

TEST(I18nLookup, EveryStringOfEveryLanguageIsItsOwnOrEnglish) {
  LanguageGuard guard;
  Pairs english;
  std::vector<std::map<std::string, std::string>> others;
  for (const std::string& path : yamlFiles()) {
    const Pairs pairs = readYaml(path);
    const auto m = asMap(pairs);
    const auto code = m.find("_language_code");
    ASSERT_TRUE(code != m.end());
    if (code->second == "EN") {
      english = pairs;
    } else {
      others.push_back(m);
    }
  }
  std::vector<std::string> keys;
  std::map<std::string, std::string> en;
  for (const auto& kv : english) {
    if (kv.first.rfind('_', 0) == 0) continue;
    keys.push_back(kv.first);
    en[kv.first] = kv.second;
  }
  ASSERT_EQ(keys.size(), static_cast<size_t>(StrId::_COUNT));
  ASSERT_EQ(others.size() + 1, static_cast<size_t>(getLanguageCount()));

  // English: its own blob, every string.
  I18N.setLanguage(Language::EN);
  std::vector<const char*> enPointers;
  for (size_t i = 0; i < keys.size(); ++i) {
    const char* got = I18N.get(static_cast<StrId>(i));
    enPointers.push_back(got);
    EXPECT_STREQ(got, en[keys[i]].c_str());
  }

  int translated = 0;
  int asEnglish = 0;
  for (const auto& m : others) {
    const std::string code = m.at("_language_code");
    const Language lang = I18n::languageFromCode(code.c_str());
    ASSERT_STREQ(LANGUAGE_CODES[static_cast<size_t>(lang)], code.c_str());
    I18N.setLanguage(lang);
    for (size_t i = 0; i < keys.size(); ++i) {
      const auto own = m.find(keys[i]);
      const std::string& want = own != m.end() && !blank(own->second) ? own->second : en[keys[i]];
      const char* got = I18N.get(static_cast<StrId>(i));
      EXPECT_STREQ(got, want.c_str());
      if (want == en[keys[i]]) {
        // Kept once: the language's table sends it to English's copy.
        EXPECT_EQ(got, enPointers[i]);
        ++asEnglish;
      } else {
        ++translated;
      }
    }
  }
  std::fprintf(stderr, "  %zu languages x %zu strings: %d translated, %d as in English\n", others.size() + 1,
               keys.size(), translated, asEnglish);
  EXPECT_GT(translated, 0);
  EXPECT_GT(asEnglish, 0);
}

TEST(I18nLookup, OutOfRangeIdIsMarked) { EXPECT_STREQ(I18N.get(StrId::_COUNT), "???"); }

#ifdef I18N_LARGE_SET
namespace {
size_t at(const StrId id) { return static_cast<size_t>(id); }
}  // namespace

TEST(I18nLookup, LargeSetTranslatedStringsPastBit15) {
  using namespace i18n_strings;
  LanguageGuard guard;
  I18N.setLanguage(Language::DE);
  // Low in German's blob.
  EXPECT_LT(OFFSETS_DE[at(StrId::STR_FIRST)], 0x8000);
  EXPECT_STREQ(I18N.get(StrId::STR_FIRST), "Erste");
  // Past 65,534 bytes: offset above 32,767.
  EXPECT_GT(OFFSETS_DE[at(StrId::STR_LATE)], 0x7FFF);
  EXPECT_NE(OFFSETS_DE[at(StrId::STR_LATE)], OFFSET_USE_ENGLISH);
  EXPECT_STREQ(I18N.get(StrId::STR_LATE), "Sp\xC3\xA4t");
  // Near the top of the range (0xFFFE).
  EXPECT_GT(OFFSETS_DE[at(StrId::STR_LAST)], 0xF000);
  EXPECT_NE(OFFSETS_DE[at(StrId::STR_LAST)], OFFSET_USE_ENGLISH);
  EXPECT_STREQ(I18N.get(StrId::STR_LAST), "Letzte");
  // A string whose bytes and terminator come out odd (padded to an even size), and the string after it.
  EXPECT_STREQ(I18N.get(StrId::STR_ODD), "Ungerade \xC3\xBC \xE2\x9C\x93");
  EXPECT_EQ(std::strncmp(I18N.get(StrId::STR_PAD_000), "DE filler 000 ", 14), 0);
}

TEST(I18nLookup, LargeSetMissingStringsFallBackToEnglish) {
  using namespace i18n_strings;
  LanguageGuard guard;
  I18N.setLanguage(Language::DE);
  // Left out of German's file, and the same as English: both marked, both English's own copy.
  for (const StrId id : {StrId::STR_MISSING_EARLY, StrId::STR_SAME, StrId::STR_LATE_MISSING, StrId::STR_LATE_SAME}) {
    EXPECT_EQ(OFFSETS_DE[at(id)], OFFSET_USE_ENGLISH);
    EXPECT_EQ(I18N.get(id), STRINGS_EN_DATA + static_cast<size_t>(OFFSETS_EN[at(id)]) * 2);
  }
  EXPECT_STREQ(I18N.get(StrId::STR_MISSING_EARLY), "Missing early");
  EXPECT_STREQ(I18N.get(StrId::STR_SAME), "Same in both");
  // English's copy is itself past offset 0x7FFF: bit 15 could not have said "use English" for these.
  EXPECT_GT(OFFSETS_EN[at(StrId::STR_LATE_MISSING)], 0x7FFF);
  EXPECT_GT(OFFSETS_EN[at(StrId::STR_LATE_SAME)], 0x7FFF);
  EXPECT_STREQ(I18N.get(StrId::STR_LATE_MISSING), "Late missing");
  EXPECT_STREQ(I18N.get(StrId::STR_LATE_SAME), "Late same");
  // A language with no strings of its own: all English.
  I18N.setLanguage(Language::FR);
  EXPECT_EQ(OFFSETS_FR[at(StrId::STR_LAST)], OFFSET_USE_ENGLISH);
  EXPECT_STREQ(I18N.get(StrId::STR_LAST), "Last");
  EXPECT_STREQ(I18N.get(StrId::STR_FIRST), "First");
}

TEST(I18nLookup, LargeSetEnglishPastBit15) {
  using namespace i18n_strings;
  LanguageGuard guard;
  I18N.setLanguage(Language::EN);
  EXPECT_GT(OFFSETS_EN[at(StrId::STR_LATE)], 0x7FFF);
  EXPECT_STREQ(I18N.get(StrId::STR_LATE), "Late");
  EXPECT_GT(OFFSETS_EN[at(StrId::STR_LAST)], 0xF000);
  EXPECT_STREQ(I18N.get(StrId::STR_LAST), "Last");
}
#endif
