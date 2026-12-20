#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <gtest/gtest.h>

#include "src/util/DictHtmlPages.h"
#include "test/ScopedTempDir.h"

namespace {

std::string paragraphs(const int count) {
  std::string definition;
  for (int i = 0; i < count; ++i) definition += "<p>one two three four five six seven eight</p>";
  return definition;
}

class DictionaryHtmlPagesTest : public ::testing::Test {
 protected:
  ScopedTempDir tempDir;
  GfxRenderer renderer;
  DictionaryPages pages;

  void SetUp() override {
    ESP = {};
    renderer.sdFont = true;
    Storage.dictionaryTempPath = (tempDir.path() / "dicthtml.tmp").string();
    Storage.dictionaryPagesPath = (tempDir.path() / "dictpages.tmp").string();
  }
  void TearDown() override {
    pages.clear();
    Storage.dictionaryTempPath.clear();
    Storage.dictionaryPagesPath.clear();
    ESP = {};
  }

  bool pageFileExists() const { return Storage.exists(Storage.dictionaryPagesPath.c_str()); }

  // Every word drawn by pages [0, size), read back from the card in order.
  std::vector<std::string> wordsOnCard() {
    renderer.textDraws.clear();
    for (size_t i = 0; i < pages.size(); ++i) {
      auto page = pages.load(i);
      EXPECT_TRUE(page) << "page " << i;
      if (page) page->render(renderer, 0, 0, 0);
    }
    std::vector<std::string> words;
    for (const auto& draw : renderer.textDraws) words.push_back(draw.text);
    return words;
  }

  void expectEarlyStop(uint32_t freeHeap, uint32_t maxAllocHeap) {
    renderer.onFontPrepare = [=] {
      ESP.freeHeap = freeHeap;
      ESP.maxAllocHeap = maxAllocHeap;
    };
    EXPECT_FALSE(buildDictionaryHtmlPages(renderer, paragraphs(100), 160, 16, pages));
    EXPECT_TRUE(pages.empty());
    EXPECT_EQ(renderer.fontPreparations, 1u);
    EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
    EXPECT_FALSE(pageFileExists());
  }
};

TEST_F(DictionaryHtmlPagesTest, SmallDefinitionKeepsStyledPages) {
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, "<p>one <b>two</b> three</p>", 160, 64, pages));
  ASSERT_EQ(pages.size(), 1u);
  auto page = pages.load(0);
  ASSERT_TRUE(page);
  EXPECT_FALSE(page->elements.empty());
  EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
  EXPECT_TRUE(pageFileExists());
}

TEST_F(DictionaryHtmlPagesTest, PagesComeBackFromTheCardInOrder) {
  // Several pages of 16 px: each one is on the card at its own offset, and reading them back gives every word once,
  // in the definition's order.
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, paragraphs(6), 160, 32, pages));
  ASSERT_GT(pages.size(), 2u);
  const auto words = wordsOnCard();
  const std::vector<std::string> line = {"one", "two", "three", "four", "five", "six", "seven", "eight"};
  ASSERT_EQ(words.size(), 6 * line.size());
  for (size_t i = 0; i < words.size(); ++i) EXPECT_EQ(words[i], line[i % line.size()]) << "word " << i;
  EXPECT_FALSE(pages.load(pages.size()));
}

TEST_F(DictionaryHtmlPagesTest, NextLayoutReplacesThePageFile) {
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, paragraphs(6), 160, 32, pages));
  ASSERT_GT(pages.size(), 1u);
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, "<p>alpha beta</p>", 160, 64, pages));
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_EQ(wordsOnCard(), (std::vector<std::string>{"alpha", "beta"}));
}

TEST_F(DictionaryHtmlPagesTest, ClearRemovesThePageFile) {
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, paragraphs(6), 160, 32, pages));
  ASSERT_TRUE(pageFileExists());
  pages.clear();
  EXPECT_TRUE(pages.empty());
  EXPECT_FALSE(pageFileExists());
  EXPECT_FALSE(pages.load(0));
}

TEST_F(DictionaryHtmlPagesTest, CardThatCannotTakeThePagesFallsBack) {
  Storage.dictionaryPagesPath = (tempDir.path() / "missing-folder" / "dictpages.tmp").string();
  EXPECT_FALSE(buildDictionaryHtmlPages(renderer, "<p>one two three</p>", 160, 64, pages));
  EXPECT_TRUE(pages.empty());
  EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
  EXPECT_FALSE(pageFileExists());
}

TEST_F(DictionaryHtmlPagesTest, LowHeadroomStopsBeforePreparingAnotherParagraph) {
  expectEarlyStop(30 * 1024, UINT32_MAX);
}

TEST_F(DictionaryHtmlPagesTest, FragmentationStopsBeforePreparingAnotherParagraph) {
  expectEarlyStop(UINT32_MAX, 24 * 1024);
}

TEST_F(DictionaryHtmlPagesTest, LowEntryHeapAvoidsStartingParser) {
  ESP.freeHeap = 60 * 1024;
  EXPECT_FALSE(buildDictionaryHtmlPages(renderer, "<p>one two three</p>", 160, 16, pages));
  EXPECT_TRUE(pages.empty());
  EXPECT_EQ(renderer.fontPreparations, 0u);
  EXPECT_FALSE(pageFileExists());
}

// A definition longer than the old 16 KB limit, and one at the dictionary's 64 KB ceiling, lay out whole: every
// page is on the card and every word comes back once, in order.
TEST_F(DictionaryHtmlPagesTest, LongDefinitionsLayOutWhole) {
  const std::vector<std::string> line = {"one", "two", "three", "four", "five", "six", "seven", "eight"};
  for (const size_t bytes : {size_t{23} * 1024, size_t{64} * 1024}) {
    const int count = static_cast<int>(bytes / paragraphs(1).size());
    const std::string definition = paragraphs(count);
    ASSERT_LE(definition.size(), size_t{64} * 1024);
    ASSERT_TRUE(buildDictionaryHtmlPages(renderer, definition, 480, 640, pages)) << bytes;
    EXPECT_GT(pages.size(), 2u);
    const auto words = wordsOnCard();
    ASSERT_EQ(words.size(), count * line.size()) << bytes;
    for (size_t i = 0; i < words.size(); i += 97) EXPECT_EQ(words[i], line[i % line.size()]) << "word " << i;
    EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
    pages.clear();
    EXPECT_FALSE(pageFileExists());
  }
}

TEST_F(DictionaryHtmlPagesTest, FirstPagesOnlyStopsEarlyAndSucceeds) {
  ASSERT_TRUE(buildDictionaryHtmlPages(renderer, paragraphs(100), 160, 32, pages, /*firstPages=*/1));
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_LT(renderer.fontPreparations, 10u);
  EXPECT_EQ(wordsOnCard().front(), "one");
  EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
}

TEST_F(DictionaryHtmlPagesTest, PageCountLimitAlsoStopsParsing) {
  // One line per page: thousands of pages, past the offset table's bound.
  EXPECT_FALSE(buildDictionaryHtmlPages(renderer, paragraphs(800), 160, 16, pages));
  EXPECT_TRUE(pages.empty());
  EXPECT_LT(renderer.fontPreparations, 800u);
  EXPECT_FALSE(Storage.exists(Storage.dictionaryTempPath.c_str()));
  EXPECT_FALSE(pageFileExists());
}

}  // namespace
