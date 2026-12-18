// Host tests for the Library's Find (7a-16): Project Gutenberg's catalogue as src/crossfade/library/GutenbergCatalog.cpp
// reads and asks it, against the catalogue's real answers saved on 2026-12-14 (fixtures/: the most downloaded books,
// in English and in French, a search for "dickens" that begins with two entries that are not books, Jane Austen's
// list that begins with a "See also" link, and the pages of books 84, 1342 (24.9 MB with images), 2701 and 5200
// (copyrighted)). Every list entry carries a 1.8 KB data: thumbnail that must be passed over. Also: answers fed a
// few bytes at a time, cut short or not XML at all, the addresses (search text, language, popularity and release
// order, categories, authors, the next page), the built-in tables, the names shown, the file's name on the card and
// the "already in the Library" key.
// test/library_find/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include "crossfade/library/GutenbergCatalog.h"

namespace pg = cf::library::gutenberg;

namespace {

std::string fixture(const char* name) {
  std::ifstream in(std::string(FIXTURE_DIR) + "/" + name, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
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

// The body in pieces of `piece` bytes, as the network hands it over.
bool readList(const std::string& body, pg::BookList& list, const size_t piece = 4096, pg::FeedReader** keep = nullptr) {
  auto* r = new pg::FeedReader(&list);
  bool ok = true;
  for (size_t at = 0; at < body.size() && ok; at += piece) {
    ok = r->feed(body.data() + at, std::min(piece, body.size() - at));
  }
  ok = ok && r->finish();
  if (keep) {
    *keep = r;
  } else {
    delete r;
  }
  return ok;
}

bool readBook(const std::string& body, pg::Book& book, const size_t piece = 4096) {
  pg::FeedReader r(&book);
  bool ok = true;
  for (size_t at = 0; at < body.size() && ok; at += piece) {
    ok = r.feed(body.data() + at, std::min(piece, body.size() - at));
  }
  return ok && r.finish();
}

}  // namespace

// ---- Lists ----------------------------------------------------------------------------------------------------

TEST(GutenbergList, PopularHasItsTwentyFiveBooksAndTheNextPage) {
  pg::BookList list;
  pg::FeedReader* r = nullptr;
  ASSERT_TRUE(readList(fixture("popular.xml"), list, 4096, &r));
  EXPECT_EQ(r->added(), 25);
  EXPECT_EQ(r->skipped(), 0);
  delete r;
  ASSERT_EQ(list.count(), 25);
  EXPECT_EQ(list.at(0).id, 1342u);
  EXPECT_STREQ(list.at(0).title, "Pride and Prejudice");
  EXPECT_STREQ(list.at(0).author, "Jane Austen");
  EXPECT_EQ(list.at(1).id, 11u);
  EXPECT_STREQ(list.at(1).title, "Alice's Adventures in Wonderland");
  EXPECT_STREQ(list.at(2).title, "Moby Dick; Or, The Whale");
  EXPECT_STREQ(list.at(24).title, "History of Tom Jones, a Foundling");
  // The next page's address, its &amp; read as &, made whole on the catalogue's site.
  EXPECT_STREQ(list.next(), "https://www.gutenberg.org/ebooks/search.opds/?sort_order=downloads&start_index=26");
  EXPECT_TRUE(list.more());
  for (int i = 0; i < list.count(); i++) {
    EXPECT_TRUE(validUtf8(list.at(i).title));
    EXPECT_TRUE(validUtf8(list.at(i).author));
    // Nothing of the thumbnails is kept anywhere.
    EXPECT_EQ(strstr(list.at(i).title, "data:"), nullptr);
  }
}

TEST(GutenbergList, AccentsComeThroughWhole) {
  pg::BookList list;
  ASSERT_TRUE(readList(fixture("popular.xml"), list));
  bool bronte = false;
  for (int i = 0; i < list.count(); i++) bronte |= strcmp(list.at(i).author, "Charlotte Bront\xC3\xAB") == 0;
  EXPECT_TRUE(bronte);
  pg::BookList fr;
  ASSERT_TRUE(readList(fixture("popular-fr.xml"), fr));
  ASSERT_EQ(fr.count(), 25);
  EXPECT_STREQ(fr.at(0).title, "Les mis\xC3\xA9rables Tome I: Fantine (French)");
  EXPECT_STREQ(fr.at(2).author, "Alexandre Dumas and Auguste Maquet");
  EXPECT_STREQ(fr.next(), "https://www.gutenberg.org/ebooks/search.opds/?query=l.fr&sort_order=downloads&start_index=26");
}

TEST(GutenbergList, SearchLeavesOutTheEntriesThatAreNotBooks) {
  pg::BookList list;
  pg::FeedReader* r = nullptr;
  ASSERT_TRUE(readList(fixture("search-dickens.xml"), list, 4096, &r));
  EXPECT_EQ(r->skipped(), 2);  // "Authors", "Subjects"
  delete r;
  ASSERT_EQ(list.count(), 25);
  EXPECT_EQ(list.at(0).id, 46u);
  EXPECT_STREQ(list.at(0).title, "A Christmas Carol in Prose; Being a Ghost Story of Christmas");
  EXPECT_STREQ(list.at(2).title, "Great Expectations");
  // A title that ended in a line break in the answer ("The Chimes\n").
  EXPECT_STREQ(list.at(24).title, "The Chimes");
  EXPECT_STREQ(list.next(), "https://www.gutenberg.org/ebooks/search.opds/?query=dickens&start_index=26");
}

TEST(GutenbergList, AnAuthorsListSkipsItsSeeAlsoLink) {
  pg::BookList list;
  pg::FeedReader* r = nullptr;
  ASSERT_TRUE(readList(fixture("author-68.xml"), list, 4096, &r));
  EXPECT_EQ(r->skipped(), 1);
  delete r;
  ASSERT_EQ(list.count(), 25);
  EXPECT_STREQ(list.at(0).title, "Pride and Prejudice");
  EXPECT_STREQ(list.at(1).title, "Emma");
  EXPECT_STREQ(list.at(24).author, "Jane Austen and L. Oulton");
  EXPECT_STREQ(list.next(), "https://www.gutenberg.org/ebooks/author/68.opds?start_index=26");
}

TEST(GutenbergList, ByteByByteReadsTheSame) {
  pg::BookList whole;
  pg::BookList bytes;
  ASSERT_TRUE(readList(fixture("search-dickens.xml"), whole));
  ASSERT_TRUE(readList(fixture("search-dickens.xml"), bytes, 1));
  ASSERT_EQ(whole.count(), bytes.count());
  for (int i = 0; i < whole.count(); i++) {
    EXPECT_EQ(whole.at(i).id, bytes.at(i).id);
    EXPECT_STREQ(whole.at(i).title, bytes.at(i).title);
    EXPECT_STREQ(whole.at(i).author, bytes.at(i).author);
  }
}

TEST(GutenbergList, TheNextPageAddsOnAndAFullListAsksForNoMore) {
  pg::BookList list;
  const std::string page = fixture("popular.xml");
  // Ten pages fill the list; the eleventh adds nothing and no next page is offered.
  for (int i = 0; i < 10; i++) ASSERT_TRUE(readList(page, list));
  EXPECT_EQ(list.count(), pg::kMaxEntries);
  EXPECT_FALSE(list.more());
  pg::FeedReader* r = nullptr;
  ASSERT_TRUE(readList(page, list, 4096, &r));
  EXPECT_EQ(r->added(), 0);
  delete r;
  EXPECT_EQ(list.count(), pg::kMaxEntries);
  EXPECT_FALSE(list.more());
}

TEST(GutenbergList, CutShortKeepsWhatCameAndSaysSo) {
  const std::string page = fixture("popular.xml");
  pg::BookList list;
  // Half the answer: the books before the cut are kept, the reader says it ended badly.
  ASSERT_FALSE(readList(page.substr(0, page.size() / 2), list));
  EXPECT_GT(list.count(), 5);
  EXPECT_LT(list.count(), 25);
  for (int i = 0; i < list.count(); i++) EXPECT_TRUE(list.at(i).title[0] != '\0');
}

TEST(GutenbergList, GarbageIsNoList) {
  pg::BookList list;
  EXPECT_FALSE(readList("<html><body>Service unavailable</body></html>", list));
  EXPECT_EQ(list.count(), 0);
  EXPECT_FALSE(readList("{\"error\": true}", list));
  EXPECT_FALSE(readList("", list));
  // An Atom feed with nothing in it is a list of none, not an error.
  EXPECT_TRUE(readList("<?xml version=\"1.0\"?><feed xmlns=\"http://www.w3.org/2005/Atom\"><title>x</title></feed>", list));
  EXPECT_EQ(list.count(), 0);
  EXPECT_FALSE(list.more());
}

TEST(GutenbergList, ANextLinkToAnotherHostIsNotFollowed) {
  pg::BookList list;
  EXPECT_TRUE(readList("<feed><link rel=\"next\" href=\"https://evil.example/x\"/></feed>", list));
  EXPECT_FALSE(list.more());
  EXPECT_TRUE(readList("<feed><link rel=\"next\" href=\"//www.gutenberg.org/ebooks/x.opds\"/></feed>", list));
  EXPECT_STREQ(list.next(), "https://www.gutenberg.org/ebooks/x.opds");
}

TEST(GutenbergList, LongTitlesAreCutOnACharacterBoundary) {
  std::string title;
  for (int i = 0; i < 150; i++) title += "\xC3\xA9";  // 300 bytes of é
  const std::string feed = "<feed><entry><id>https://www.gutenberg.org/ebooks/7.opds</id><title>" + title +
                           "</title><content type=\"text\">A</content></entry></feed>";
  pg::BookList list;
  ASSERT_TRUE(readList(feed, list));
  ASSERT_EQ(list.count(), 1);
  EXPECT_LT(strlen(list.at(0).title), pg::kTitleBytes);
  EXPECT_TRUE(validUtf8(list.at(0).title));
  EXPECT_EQ(list.at(0).id, 7u);
}

// ---- A book's page ------------------------------------------------------------------------------------------

TEST(GutenbergBook, FrankensteinHasBothEditionsAndItsSummary) {
  auto book = std::make_unique<pg::Book>();
  ASSERT_TRUE(readBook(fixture("book-84.xml"), *book));
  EXPECT_EQ(book->id, 84u);
  EXPECT_STREQ(book->title, "Frankenstein; or, The modern Prometheus");
  EXPECT_STREQ(book->author, "Shelley, Mary Wollstonecraft");
  EXPECT_EQ(book->authorId, 61u);
  EXPECT_STREQ(book->language, "en");
  EXPECT_STREQ(book->subjects[0], "Science fiction");
  EXPECT_STREQ(book->subjects[1], "Horror tales");
  EXPECT_FALSE(book->copyrighted);
  EXPECT_STREQ(book->rights, "Public domain in the USA.");
  EXPECT_STREQ(book->text.url, "https://www.gutenberg.org/ebooks/84.epub.noimages");
  EXPECT_EQ(book->text.bytes, 294175u);
  EXPECT_STREQ(book->images.url, "https://www.gutenberg.org/ebooks/84.epub3.images");
  EXPECT_EQ(book->images.bytes, 440131u);
  EXPECT_STREQ(book->cover, "https://www.gutenberg.org/cache/epub/84/pg84.cover.medium.jpg");
  EXPECT_EQ(strncmp(book->summary, "\"Frankenstein; Or, The Modern Prometheus\" by Mary Wollstonecraft Shelley", 72), 0);
  const size_t n = strlen(book->summary);
  ASSERT_GT(n, 40u);
  EXPECT_STREQ(book->summary + n - 45, "(This is an automatically generated summary.)");
  EXPECT_EQ(strchr(book->summary, '\n'), nullptr);
  EXPECT_EQ(strstr(book->summary, "  "), nullptr);
}

TEST(GutenbergBook, PrideAndPrejudiceWithImagesIsLarge) {
  auto book = std::make_unique<pg::Book>();
  ASSERT_TRUE(readBook(fixture("book-1342.xml"), *book, 7));
  EXPECT_EQ(book->id, 1342u);
  EXPECT_EQ(book->authorId, 68u);
  EXPECT_STREQ(book->subjects[0], "Love stories");
  EXPECT_STREQ(book->subjects[1], "Domestic fiction");
  EXPECT_EQ(book->text.bytes, 609138u);
  EXPECT_EQ(book->images.bytes, 24864457u);
  char a[16];
  char b[16];
  pg::sizeLabel(book->text.bytes, a, sizeof(a));
  pg::sizeLabel(book->images.bytes, b, sizeof(b));
  EXPECT_STREQ(a, "0.6 MB");
  EXPECT_STREQ(b, "24.9 MB");
  EXPECT_EQ(pg::firstChoice(*book), 0);
  ASSERT_NE(pg::chosen(*book, 0), nullptr);
  ASSERT_NE(pg::chosen(*book, 1), nullptr);
  EXPECT_EQ(pg::chosen(*book, 1)->bytes, 24864457u);
}

TEST(GutenbergBook, ACopyrightedBookOffersNothing) {
  auto book = std::make_unique<pg::Book>();
  ASSERT_TRUE(readBook(fixture("book-5200.xml"), *book));
  EXPECT_STREQ(book->title, "Metamorphosis");
  EXPECT_TRUE(book->copyrighted);
  EXPECT_STREQ(book->subjects[0], "Psychological fiction");
  EXPECT_STREQ(book->subjects[1], "");
  // The first author's list (Kafka), not the translator's.
  EXPECT_EQ(book->authorId, 1735u);
  EXPECT_TRUE(book->text.url[0]);  // the catalogue lists files...
  EXPECT_EQ(pg::chosen(*book, 0), nullptr);  // ...but none is offered
  EXPECT_EQ(pg::chosen(*book, 1), nullptr);
}

TEST(GutenbergBook, MobyDicksEditionsAreAsListed) {
  auto book = std::make_unique<pg::Book>();
  ASSERT_TRUE(readBook(fixture("book-2701.xml"), *book, 1));
  EXPECT_EQ(book->text.bytes, 722696u);
  EXPECT_EQ(book->images.bytes, 699614u);  // the EPUB3, the first EPUB of the edition with images
  EXPECT_STREQ(book->images.url, "https://www.gutenberg.org/ebooks/2701.epub3.images");
}

TEST(GutenbergBook, TooLargeAndMissingEditions) {
  pg::Book b;
  snprintf(b.text.url, sizeof(b.text.url), "https://www.gutenberg.org/ebooks/1.epub.noimages");
  b.text.bytes = pg::kMaxBookBytes + 1;
  EXPECT_FALSE(pg::downloadable(b.text));
  EXPECT_EQ(pg::chosen(b, 0), nullptr);
  b.text.bytes = 1000;
  EXPECT_NE(pg::chosen(b, 0), nullptr);
  EXPECT_EQ(pg::chosen(b, 1), nullptr);  // no edition with images
  pg::Book onlyImages;
  snprintf(onlyImages.images.url, sizeof(onlyImages.images.url), "https://www.gutenberg.org/ebooks/2.epub3.images");
  EXPECT_EQ(pg::firstChoice(onlyImages), 1);
}

TEST(GutenbergBook, AnswersCutShortOrBroken) {
  const std::string page = fixture("book-84.xml");
  auto book = std::make_unique<pg::Book>();
  EXPECT_FALSE(readBook(page.substr(0, page.size() / 3), *book));
  EXPECT_STREQ(book->title, "Frankenstein; or, The modern Prometheus");
  auto none = std::make_unique<pg::Book>();
  EXPECT_FALSE(readBook("<html>502 Bad Gateway</html>", *none));
  EXPECT_FALSE(readBook("not xml at all \x01\x02", *none));
  EXPECT_EQ(none->id, 0u);
  EXPECT_STREQ(none->text.url, "");
}

TEST(GutenbergBook, OnlyTheCatalogueHostIsTaken) {
  const std::string feed =
      "<feed><entry><id>urn:gutenberg:9:2</id><title>T</title>"
      "<link type=\"application/epub+zip\" rel=\"http://opds-spec.org/acquisition\" length=\"5\" "
      "href=\"https://elsewhere.example/9.epub\"/>"
      "<link type=\"image/jpeg\" rel=\"http://opds-spec.org/image\" href=\"http://www.gutenberg.org/c.jpg\"/>"
      "</entry></feed>";
  auto book = std::make_unique<pg::Book>();
  ASSERT_TRUE(readBook(feed, *book));
  EXPECT_EQ(book->id, 9u);
  EXPECT_STREQ(book->text.url, "");
  EXPECT_STREQ(book->cover, "https://www.gutenberg.org/c.jpg");
}

// ---- Addresses ----------------------------------------------------------------------------------------------

TEST(GutenbergUrls, SearchTextIsEscapedAndNarrowedByLanguage) {
  char url[300];
  pg::ListAsk a;
  a.kind = pg::ListKind::Search;
  a.text = "  moby dick ";
  a.language = "en";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=moby+dick+l.en");
  a.text = "Les Mis\xC3\xA9rables & co?";
  a.language = "";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=Les+Mis%C3%A9rables+%26+co%3F");
  a.text = "a.austen";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=a.austen");
  a.text = "   ";
  EXPECT_FALSE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "");
  a.text = "x";
  EXPECT_FALSE(pg::listUrl(a, url, 20));  // does not fit
}

TEST(GutenbergUrls, PopularAndLatest) {
  char url[300];
  pg::ListAsk a;
  a.kind = pg::ListKind::Popular;
  a.language = "fr";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=l.fr&sort_order=downloads");
  a.language = "";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?sort_order=downloads");
  a.kind = pg::ListKind::Latest;
  a.language = "en";
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=l.en&sort_order=release_date");
}

TEST(GutenbergUrls, CategoriesAuthorsAndBooks) {
  char url[300];
  pg::ListAsk a;
  a.kind = pg::ListKind::Category;
  a.category = 0;
  a.language = "fr";  // categories are not narrowed
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/bookshelf/13.opds");
  int poetry = -1;
  for (int i = 0; i < pg::categoryCount(); i++) {
    if (strcmp(pg::category(i).name, "Poetry") == 0) poetry = i;
  }
  ASSERT_GE(poetry, 0);
  a.category = poetry;
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/search.opds/?query=s.poetry&sort_order=downloads");
  a.category = pg::categoryCount();
  EXPECT_FALSE(pg::listUrl(a, url, sizeof(url)));
  a.kind = pg::ListKind::Author;
  a.authorId = 68;
  ASSERT_TRUE(pg::listUrl(a, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/author/68.opds");
  a.authorId = 0;
  EXPECT_FALSE(pg::listUrl(a, url, sizeof(url)));
  ASSERT_TRUE(pg::bookUrl(84, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/84.opds");
  EXPECT_FALSE(pg::bookUrl(0, url, sizeof(url)));
}

TEST(GutenbergUrls, SiteAddresses) {
  char url[200];
  EXPECT_TRUE(pg::siteUrl("/ebooks/1.opds", url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/ebooks/1.opds");
  EXPECT_TRUE(pg::siteUrl("http://www.gutenberg.org/a", url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/a");
  EXPECT_TRUE(pg::siteUrl("https://gutenberg.org/b", url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.gutenberg.org/b");
  EXPECT_FALSE(pg::siteUrl("https://www.gutenberg.org.evil.example/x", url, sizeof(url)));
  EXPECT_FALSE(pg::siteUrl("relative.opds", url, sizeof(url)));
  EXPECT_FALSE(pg::siteUrl("data:image/png;base64,AAAA", url, sizeof(url)));
  EXPECT_STREQ(url, "");
}

// ---- Tables -------------------------------------------------------------------------------------------------

TEST(GutenbergTables, SixteenCategoriesEachWithAShelfOrAWord) {
  EXPECT_EQ(pg::categoryCount(), 16);
  for (int i = 0; i < pg::categoryCount(); i++) {
    const pg::Category& c = pg::category(i);
    EXPECT_TRUE(c.name && c.name[0]);
    EXPECT_TRUE(c.shelf > 0 || (c.word && c.word[0]));
  }
  EXPECT_STREQ(pg::category(0).name, "Best Books Ever");
}

TEST(GutenbergTables, LanguagesAndTheInterfacesLanguage) {
  EXPECT_GE(pg::languageCount(), 30);
  EXPECT_STREQ(pg::language(0).code, "en");
  EXPECT_EQ(pg::languageIndex("fr"), 1);
  EXPECT_EQ(pg::languageIndex("FR"), 1);
  EXPECT_EQ(pg::languageIndex("xx"), -1);
  EXPECT_EQ(pg::languageIndex(""), -1);
  EXPECT_STREQ(pg::languageForInterface("EN"), "en");
  EXPECT_STREQ(pg::languageForInterface("DE"), "de");
  EXPECT_STREQ(pg::languageForInterface("P2"), "pt");
  EXPECT_STREQ(pg::languageForInterface("PT"), "pt");
  EXPECT_STREQ(pg::languageForInterface("NB"), "no");
  EXPECT_STREQ(pg::languageForInterface("CAV"), "ca");
  EXPECT_STREQ(pg::languageForInterface("SI"), "sl");
  EXPECT_STREQ(pg::languageForInterface("KK"), "");  // none in the catalogue to speak of: all languages
  EXPECT_STREQ(pg::languageForInterface(""), "");
  EXPECT_STREQ(pg::languageName("en"), "English");
  EXPECT_STREQ(pg::languageName("grc"), "grc");
  for (int i = 0; i < pg::languageCount(); i++) {
    for (int j = i + 1; j < pg::languageCount(); j++) EXPECT_STRNE(pg::language(i).code, pg::language(j).code);
  }
}

// ---- What the screens show ----------------------------------------------------------------------------------

TEST(GutenbergText, NamesSizesAndCounts) {
  char s[100];
  pg::displayName("Shelley, Mary Wollstonecraft", s, sizeof(s));
  EXPECT_STREQ(s, "Mary Wollstonecraft Shelley");
  pg::displayName("Twain, Mark", s, sizeof(s));
  EXPECT_STREQ(s, "Mark Twain");
  pg::displayName("Homer", s, sizeof(s));
  EXPECT_STREQ(s, "Homer");
  pg::displayName("Dumas, Alexandre, 1802-1870", s, sizeof(s));
  EXPECT_STREQ(s, "Dumas, Alexandre, 1802-1870");
  pg::displayName("Austen,", s, sizeof(s));
  EXPECT_STREQ(s, "Austen,");
  pg::sizeLabel(294175, s, sizeof(s));
  EXPECT_STREQ(s, "0.3 MB");
  pg::sizeLabel(16672845, s, sizeof(s));
  EXPECT_STREQ(s, "16.7 MB");
  pg::sizeLabel(10, s, sizeof(s));
  EXPECT_STREQ(s, "0.1 MB");
  pg::sizeNumber(194000, s, sizeof(s));
  EXPECT_STREQ(s, "0.2");
  pg::sizeNumber(24864457, s, sizeof(s));
  EXPECT_STREQ(s, "24.9");
  pg::progressNumber(0, s, sizeof(s));
  EXPECT_STREQ(s, "0.0");
  pg::progressNumber(194000, s, sizeof(s));
  EXPECT_STREQ(s, "0.2");
  pg::countLabel(s, sizeof(s), 20, 5, 25, true);
  EXPECT_STREQ(s, "21\xE2\x80\x93" "25 / 25+");
  pg::countLabel(s, sizeof(s), 0, 10, 16, false);
  EXPECT_STREQ(s, "1\xE2\x80\x93" "10 / 16");
  pg::countLabel(s, sizeof(s), 0, 5, 0, false);
  EXPECT_STREQ(s, "");
}

TEST(GutenbergFile, NamesOnTheCard) {
  char path[300];
  ASSERT_TRUE(pg::bookPath("/books", "Jane Austen", "Pride and Prejudice", 1, path, sizeof(path)));
  EXPECT_STREQ(path, "/books/Jane Austen - Pride and Prejudice.epub");
  ASSERT_TRUE(pg::bookPath("/books", "Jane Austen", "Pride and Prejudice", 2, path, sizeof(path)));
  EXPECT_STREQ(path, "/books/Jane Austen - Pride and Prejudice (2).epub");
  // Characters a card's file names cannot hold are replaced (the OPDS browser's rule).
  ASSERT_TRUE(pg::bookPath("/books", "Mary Shelley", "Frankenstein; or: The \"modern\" Prometheus?", 1, path,
                           sizeof(path)));
  EXPECT_EQ(strpbrk(path + 7, ":\"?*<>|\\"), nullptr);
  EXPECT_EQ(strncmp(path, "/books/Mary Shelley - Frankenstein", 34), 0);
  EXPECT_EQ(strcmp(path + strlen(path) - 5, ".epub"), 0);
  // No author: the title alone. A very long title keeps its ".epub".
  ASSERT_TRUE(pg::bookPath("/books", "", "Beowulf", 1, path, sizeof(path)));
  EXPECT_STREQ(path, "/books/Beowulf.epub");
  std::string longTitle(400, 'x');
  ASSERT_TRUE(pg::bookPath("/books", "A", longTitle.c_str(), 3, path, sizeof(path)));
  EXPECT_LT(strlen(path), 130u);
  EXPECT_EQ(strcmp(path + strlen(path) - 9, " (3).epub"), 0);
  EXPECT_FALSE(pg::bookPath("/books", "A", "B", 1, path, 10));
}

// ---- Already in the Library ---------------------------------------------------------------------------------

TEST(GutenbergOwned, TheCataloguesNamesMatchTheBooksOwn) {
  // The EPUB's own title and author, as the index keeps them, against the list's.
  const pg::Key list = pg::keyOf("Frankenstein; or, The modern Prometheus", "Mary Wollstonecraft Shelley");
  const pg::Key own = pg::keyOf("Frankenstein; Or, The Modern Prometheus", "Mary Wollstonecraft Shelley");
  EXPECT_TRUE(pg::sameBook(list, own));
  // The catalogue's filed form of the name is the same person (the key sorts the words).
  EXPECT_TRUE(pg::sameBook(pg::keyOf("Emma", "Jane Austen"), pg::keyOf("Emma", "Austen, Jane")));
  // Conservative: another title, another author, or an author against none is not the same book.
  EXPECT_FALSE(pg::sameBook(pg::keyOf("Emma", "Jane Austen"), pg::keyOf("Persuasion", "Jane Austen")));
  EXPECT_FALSE(pg::sameBook(pg::keyOf("Emma", "Jane Austen"), pg::keyOf("Emma", "Someone Else")));
  EXPECT_FALSE(pg::sameBook(pg::keyOf("Emma", "Jane Austen"), pg::keyOf("Emma", "")));
  EXPECT_TRUE(pg::sameBook(pg::keyOf("Beowulf", ""), pg::keyOf("Beowulf", "Unknown")));
  EXPECT_FALSE(pg::sameBook(pg::keyOf("", ""), pg::keyOf("", "")));
  // Accents folded as the index folds them.
  EXPECT_TRUE(pg::sameBook(pg::keyOf("Les Mis\xC3\xA9rables", "Victor Hugo"), pg::keyOf("les miserables", "Hugo, Victor")));
}

TEST(GutenbergOwned, KeysOfTheIndexsOwnBytes) {
  // A record holds the fold (cut at 96 bytes) and the author key (12 bytes): the same key from those bytes.
  const std::string title(150, 'a');
  const pg::Key fromText = pg::keyOf(title.c_str(), "Jane Austen");
  const pg::Key fromRecord = pg::keyOfIndexed(title.data(), 96, "austen jane", 11);
  EXPECT_TRUE(pg::sameBook(fromText, fromRecord));
}
