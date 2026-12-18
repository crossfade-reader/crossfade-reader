// Audiobooks' Find (7a-17): LibriVox's catalogue read and asked (src/apps/audiobooks/LibriVox.cpp) against the
// catalogue's real answers in fixtures/ (saved 2026-12-15 from the addresses the device asks), what a download writes
// on the card, and the download queue's rules (src/apps/audiobooks/DownloadQueue.h).
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "DownloadQueue.h"
#include "LibriVox.h"
#include "audio/BookChapterList.h"

using namespace apps::audiobooks;
namespace lv = apps::audiobooks::librivox;

namespace {

std::string readFixture(const char* name) {
  const std::string path = std::string(FIXTURE_DIR) + "/" + name;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string out;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  fclose(f);
  return out;
}

// Fed as the network hands it over: `piece` bytes at a time.
bool feedAll(lv::Reader& r, const std::string& body, const size_t piece = 1460) {
  for (size_t at = 0; at < body.size(); at += piece) {
    const size_t n = std::min(piece, body.size() - at);
    if (!r.feed(body.data() + at, n)) return false;
  }
  return r.finish();
}

int findTitle(const lv::BookList& list, const char* title) {
  for (int i = 0; i < list.count(); i++) {
    if (strcmp(list.at(i).title, title) == 0) return i;
  }
  return -1;
}

}  // namespace

// --- Lists -----------------------------------------------------------------------------------------------------------

TEST(LibriVoxList, TitleSearchKeepsFinishedBooksInTheLanguageWithTheirArticle) {
  lv::BookList list;
  lv::Reader r(&list, "English");
  ASSERT_TRUE(feedAll(r, readFixture("title-pride.json")));
  EXPECT_EQ(r.seen(), 10);
  EXPECT_EQ(list.count(), 9);  // one project not finished: no length, no audio
  EXPECT_EQ(r.added(), 9);
  EXPECT_STREQ(list.at(0).title, "Pride and Prejudice");
  EXPECT_STREQ(list.at(0).author, "Jane Austen");
  EXPECT_EQ(list.at(0).id, 253u);
  EXPECT_EQ(list.at(0).seconds, 47204u);
  EXPECT_FALSE(list.at(0).onCard);
  for (int i = 0; i < list.count(); i++) EXPECT_GT(list.at(i).seconds, 0u);
  // "Pride That Comes After" is "The Pride That Comes After" (its address says so).
  EXPECT_GE(findTitle(list, "The Pride That Comes After"), 0);
  EXPECT_FALSE(r.notFound());
}

TEST(LibriVoxList, TheArticleComesBackFromTheAddressOnlyWhenTheFirstWordMatches) {
  lv::BookList list;
  lv::Reader r(&list, "English");
  ASSERT_TRUE(feedAll(r, readFixture("author-dickens.json")));
  EXPECT_EQ(r.seen(), 50);
  EXPECT_EQ(list.count(), 37);  // the Dutch, German... readings left out
  EXPECT_GE(findTitle(list, "A Christmas Carol"), 0);
  EXPECT_GE(findTitle(list, "A Tale of Two Cities"), 0);
  EXPECT_GE(findTitle(list, "Bleak House"), 0);
  EXPECT_GE(findTitle(list, "A Christmas Carol (version 02)"), 0);
  EXPECT_LT(findTitle(list, "Christmas Carol"), 0);
  // The author asked for, or the first of a book's several ("No Thoroughfare": Wilkie Collins and Charles Dickens).
  int dickens = 0;
  for (int i = 0; i < list.count(); i++) dickens += strstr(list.at(i).author, "Dickens") != nullptr;
  EXPECT_EQ(dickens, list.count() - 2);
  EXPECT_STREQ(list.at(findTitle(list, "No Thoroughfare")).author, "Wilkie Collins");
}

TEST(LibriVoxList, EveryLanguageWhenNoneIsChosen) {
  lv::BookList list;
  lv::Reader r(&list, "");
  ASSERT_TRUE(feedAll(r, readFixture("author-dickens.json")));
  EXPECT_EQ(list.count(), 50);
}

TEST(LibriVoxList, PagesFollowEachOtherAndSayWhenMoreMayFollow) {
  lv::BookList list;
  {
    lv::Reader r(&list, "English");
    ASSERT_TRUE(feedAll(r, readFixture("author-dickens.json")));
    list.pageRead(0, r.seen());
  }
  EXPECT_TRUE(list.more());
  EXPECT_EQ(list.nextOffset(), 50);
  const int first = list.count();
  {
    lv::Reader r(&list, "English");
    ASSERT_TRUE(feedAll(r, readFixture("author-dickens-50.json")));
    list.pageRead(50, r.seen());
    EXPECT_EQ(list.count(), first + r.added());
  }
  EXPECT_EQ(list.nextOffset(), 100);
  // A short page: nothing more.
  lv::BookList pride;
  lv::Reader r(&pride, "English");
  ASSERT_TRUE(feedAll(r, readFixture("title-pride.json")));
  pride.pageRead(0, r.seen());
  EXPECT_FALSE(pride.more());
}

TEST(LibriVoxList, NothingFoundIsAnEmptyListNotAFailure) {
  lv::BookList list;
  lv::Reader r(&list, "English");
  EXPECT_TRUE(feedAll(r, readFixture("title-zzyzx.json")));
  EXPECT_TRUE(r.notFound());
  EXPECT_EQ(list.count(), 0);
}

TEST(LibriVoxList, GenreAndLatest) {
  lv::BookList genre;
  lv::Reader g(&genre, "English");
  ASSERT_TRUE(feedAll(g, readFixture("genre-detective.json")));
  EXPECT_EQ(genre.count(), 50);
  EXPECT_GE(findTitle(genre, "The Red House Mystery"), 0);
  EXPECT_GE(findTitle(genre, "The Innocence of Father Brown"), 0);
  lv::BookList latest;
  lv::Reader l(&latest, "English");
  ASSERT_TRUE(feedAll(l, readFixture("latest.json")));
  EXPECT_EQ(latest.count(), 43);
  EXPECT_STREQ(latest.at(0).title, "The Cherry");  // newest first
}

TEST(LibriVoxList, PopularIsArchiveOrgsMostDownloadedBooks) {
  lv::BookList list;
  lv::Reader r(&list, lv::Reader::Answer::Popular);
  ASSERT_TRUE(feedAll(r, readFixture("popular-en.json")));
  EXPECT_EQ(list.count(), 50);
  EXPECT_STREQ(list.at(0).title, "The Art of War");
  EXPECT_STREQ(list.at(0).author, "Sun Tzu");
  EXPECT_STREQ(list.at(0).item, "art_of_war_librivox");
  EXPECT_EQ(list.at(0).seconds, 1u * 3600 + 12 * 60 + 14);
  EXPECT_EQ(list.at(0).id, 0u);  // found when its page is opened
  // ", by Lewis Carroll" is the item's, not the book's.
  EXPECT_STREQ(list.at(1).title, "Alice's Adventures in Wonderland");
  for (int i = 0; i < list.count(); i++) {
    EXPECT_GT(list.at(i).seconds, 0u);
    EXPECT_TRUE(list.at(i).item[0] != '\0');
  }
  lv::BookList fr;
  lv::Reader f(&fr, lv::Reader::Answer::Popular);
  ASSERT_TRUE(feedAll(f, readFixture("popular-fr.json")));
  EXPECT_EQ(fr.count(), 50);
  EXPECT_STREQ(fr.at(0).item, "fables_lafontaine_01_librivox");
  EXPECT_EQ(fr.at(0).seconds, 43u * 60 + 45);
}

TEST(LibriVoxList, APopularRowsPageIsFoundByItsItem) {
  lv::Reader alice("alice_in_wonderland_librivox");
  ASSERT_TRUE(feedAll(alice, readFixture("lookup-alice.json")));
  EXPECT_EQ(alice.foundId(), 200u);
  lv::Reader version("alices_adventures_1003");
  ASSERT_TRUE(feedAll(version, readFixture("lookup-alice.json")));
  EXPECT_EQ(version.foundId(), 4139u);
  lv::Reader moby("moby_dick_librivox");
  ASSERT_TRUE(feedAll(moby, readFixture("lookup-moby.json")));
  EXPECT_EQ(moby.foundId(), 753u);
  lv::Reader none("not_there_librivox");
  ASSERT_TRUE(feedAll(none, readFixture("lookup-moby.json")));
  EXPECT_EQ(none.foundId(), 0u);
}

// --- A book ----------------------------------------------------------------------------------------------------------

TEST(LibriVoxBook, ABookWithOneReader) {
  lv::Book b;
  lv::Reader r(&b);
  ASSERT_TRUE(feedAll(r, readFixture("book-308.json")));
  EXPECT_EQ(b.id, 308u);
  EXPECT_STREQ(b.title, "The Red House Mystery");
  EXPECT_STREQ(b.author, "A. A. Milne");
  EXPECT_STREQ(b.narrator, "Kristin Hughes");  // "(1974-2021)" left out
  EXPECT_EQ(b.readers, 1);
  EXPECT_STREQ(b.genre, "Detective Fiction");
  EXPECT_STREQ(b.language, "English");
  EXPECT_STREQ(b.item, "red_house_mystery_librivox");
  EXPECT_EQ(b.seconds, 24946u);
  EXPECT_EQ(b.chapterCount(), 22);
  EXPECT_TRUE(b.downloadable());
  EXPECT_STREQ(b.chapter(0).title, "Mrs. Stevens is Frightened");
  EXPECT_TRUE(strstr(b.chapter(0).url, "archive.org/download/red_house_mystery_librivox/") != nullptr);
  EXPECT_TRUE(strstr(b.chapter(0).url, "_64kb.mp3") != nullptr);
  uint32_t sum = 0;
  for (int i = 0; i < b.chapterCount(); i++) sum += b.chapter(i).seconds;
  EXPECT_NEAR(static_cast<double>(sum), 24946.0, 30.0);
  EXPECT_TRUE(strstr(b.about, "Antony Gillingham arrives at the Red House") == b.about);
  EXPECT_TRUE(strstr(b.about, "(Summary by Kristin Hughes)") != nullptr);
  EXPECT_TRUE(strstr(b.about, "  ") == nullptr);
  EXPECT_EQ(b.bytes(), 24946ull * 8000);
}

TEST(LibriVoxBook, AGroupReadingAndItsHtml) {
  lv::Book b;
  lv::Reader r(&b);
  ASSERT_TRUE(feedAll(r, readFixture("book-253.json"), 7));
  EXPECT_EQ(b.chapterCount(), 37);
  EXPECT_EQ(b.readers, 13);
  EXPECT_STREQ(b.narrator, "");
  EXPECT_STREQ(b.chapter(0).title, "Chapters 1-3");
  EXPECT_TRUE(strstr(b.about, "<em>") == nullptr);
  EXPECT_TRUE(strstr(b.about, "Pride and Prejudice is the most famous of Jane Austen") == b.about);
}

TEST(LibriVoxBook, ALongBookAndALongDescription) {
  lv::Book b;
  lv::Reader r(&b);
  ASSERT_TRUE(feedAll(r, readFixture("book-9845.json"), 333));
  EXPECT_EQ(b.chapterCount(), 119);
  EXPECT_GT(b.readers, 40);
  EXPECT_LT(strlen(b.about), lv::kAboutBytes);
  EXPECT_TRUE(strstr(b.about, "<a ") == nullptr);
  EXPECT_TRUE(strstr(b.about, "\r") == nullptr);
  EXPECT_STREQ(b.chapter(0).title, "Cast list");
  EXPECT_STREQ(b.item, "montecristo_2611_librivox");
}

TEST(LibriVoxBook, CutShortOrBrokenAnswers) {
  const std::string whole = readFixture("book-308.json");
  {
    lv::Book b;
    lv::Reader r(&b);
    const std::string half = whole.substr(0, whole.size() / 2);
    EXPECT_FALSE(feedAll(r, half));
    EXPECT_STREQ(r.error(), "cut short");
  }
  {
    lv::Book b;
    lv::Reader r(&b);
    EXPECT_FALSE(feedAll(r, "<html><body>Bad gateway</body></html>"));
  }
  {
    lv::Book b;
    lv::Reader r(&b);
    EXPECT_FALSE(feedAll(r, ""));
  }
  {
    lv::BookList list;
    lv::Reader r(&list, "English");
    EXPECT_FALSE(feedAll(r, "{\"books\":[{\"id\":\"1\",\"title\":\"A\"]]}"));
  }
  {
    // Not the answer looked for: JSON without a list.
    lv::BookList list;
    lv::Reader r(&list, "English");
    EXPECT_FALSE(feedAll(r, "{\"something\":1}"));
  }
  {
    // A section without audio: the book is not offered.
    lv::Book b;
    lv::Reader r(&b);
    EXPECT_TRUE(feedAll(r,
                        "{\"books\":[{\"id\":\"9\",\"title\":\"T\",\"sections\":[{\"title\":\"One\","
                        "\"listen_url\":\"\",\"playtime\":\"10\",\"readers\":[]}]}]}"));
    EXPECT_EQ(b.chapterCount(), 1);
    EXPECT_FALSE(b.downloadable());
  }
}

// --- Asking --------------------------------------------------------------------------------------------------------

TEST(LibriVoxAsk, WhatWasTypedAsTheApiTakesIt) {
  char out[160];
  lv::titlePrefix("  The Count of   Monte ", out, sizeof(out));
  EXPECT_STREQ(out, "count of monte");
  lv::titlePrefix("A", out, sizeof(out));  // an article alone stays
  EXPECT_STREQ(out, "a");
  lv::titlePrefix("Anna Karenina", out, sizeof(out));
  EXPECT_STREQ(out, "anna karenina");
  lv::surname("Charles Dickens.", out, sizeof(out));
  EXPECT_STREQ(out, "dickens");
  lv::surname("austen", out, sizeof(out));
  EXPECT_STREQ(out, "austen");
  EXPECT_TRUE(lv::urlEncode("a b&c^d/é", out, sizeof(out)));
  EXPECT_STREQ(out, "a%20b%26c%5Ed%2F%C3%A9");
  EXPECT_FALSE(lv::urlEncode("abcdef", out, 4));
}

TEST(LibriVoxAsk, TheAddresses) {
  char url[600];
  lv::Ask a;
  a.kind = lv::Kind::Title;
  a.text = "The Count of Monte";
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "https://librivox.org/api/feed/audiobooks/?format=json&extended=1&fields=%7Bid,title,") ==
              url);
  EXPECT_TRUE(strstr(url, ",url_iarchive%7D") != nullptr);  // 7a-19: the rows' covers
  EXPECT_TRUE(strstr(url, "&limit=50&offset=0&title=%5Ecount%20of%20monte") != nullptr);
  a.text = "Pride & Prejudice";
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "title=%5Epride%20%26%20prejudice") != nullptr);
  a.kind = lv::Kind::Author;
  a.text = "Charles Dickens";
  a.offset = 100;
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "&offset=100&author=dickens") != nullptr);
  a.kind = lv::Kind::Genre;
  a.genre = "Crime & Mystery Fiction";
  a.offset = 0;
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "genre=Crime%20%26%20Mystery%20Fiction") != nullptr);
  a.kind = lv::Kind::Latest;
  a.since = lv::latestSince(1797312000, 0);
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "since=1794720000&sort_order=desc") != nullptr);
  a.kind = lv::Kind::Popular;
  a.language = "English";
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "https://archive.org/advancedsearch.php?q=collection%3Alibrivoxaudio") == url);
  EXPECT_TRUE(strstr(url, "language%3A%28eng%20OR%20%22English%22%29") != nullptr);
  EXPECT_TRUE(strstr(url, "sort%5B%5D=downloads+desc&rows=50") != nullptr);
  a.language = "Aleut";  // no code known: the name alone
  ASSERT_TRUE(lv::listUrl(a, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "language%3A%28%22Aleut%22%29") != nullptr);
  // Nothing to ask, or no room for it.
  a.kind = lv::Kind::Title;
  a.text = "   ";
  EXPECT_FALSE(lv::listUrl(a, url, sizeof(url)));
  a.text = "pride";
  EXPECT_FALSE(lv::listUrl(a, url, 40));
  EXPECT_STREQ(url, "");
  ASSERT_TRUE(lv::bookUrl(308, url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "extended=1") != nullptr && strstr(url, "&id=308") != nullptr);
  EXPECT_FALSE(lv::bookUrl(0, url, sizeof(url)));
  ASSERT_TRUE(lv::lookupUrl("Moby Dick, or the Whale", url, sizeof(url)));
  EXPECT_TRUE(strstr(url, "fields=%7Bid,url_zip_file%7D&limit=50&title=%5Emoby%20dick") != nullptr);
  ASSERT_TRUE(lv::coverUrl("red_house_mystery_librivox", url, sizeof(url)));
  EXPECT_STREQ(url, "https://archive.org/services/img/red_house_mystery_librivox");
  EXPECT_FALSE(lv::coverUrl("", url, sizeof(url)));
  // Without a clock: 30 days before the floor given.
  EXPECT_EQ(lv::latestSince(0, 1797312000), 1794720000);
}

// --- Text ----------------------------------------------------------------------------------------------------------

TEST(LibriVoxText, SizesLengthsAndNames) {
  char out[96];
  lv::sizeText(24946ull * 8000, out, sizeof(out));
  EXPECT_STREQ(out, "200 MB");
  lv::sizeText(47204ull * 8000, out, sizeof(out));
  EXPECT_STREQ(out, "378 MB");
  lv::sizeText(178995ull * 8000, out, sizeof(out));
  EXPECT_STREQ(out, "1.4 GB");
  lv::sizeText(1000, out, sizeof(out));
  EXPECT_STREQ(out, "1 MB");
  EXPECT_EQ(lv::runtimeSeconds("1:12:14"), 4334u);
  EXPECT_EQ(lv::runtimeSeconds("43:45"), 2625u);
  EXPECT_EQ(lv::runtimeSeconds("16:31.09"), 16u * 3600 + 31 * 60 + 9);
  EXPECT_EQ(lv::runtimeSeconds("about an hour"), 0u);
  EXPECT_EQ(lv::runtimeSeconds(""), 0u);
  lv::readerName("Kristin Hughes (1974-2021)", out, sizeof(out));
  EXPECT_STREQ(out, "Kristin Hughes");
  lv::readerName("Algy Pug", out, sizeof(out));
  EXPECT_STREQ(out, "Algy Pug");
  lv::readerName("Reader (Fr)", out, sizeof(out));
  EXPECT_STREQ(out, "Reader (Fr)");
  lv::plainText("<p>One &amp; <em>two</em><br />three&#8217;s &nbsp; four</p>", out, sizeof(out));
  EXPECT_STREQ(out, "One & two three\xE2\x80\x99s four");
  lv::plainText("was <em>First Impressions</em>, but<br>never", out, sizeof(out));
  EXPECT_STREQ(out, "was First Impressions, but never");
  lv::plainText("cut <a href=", out, sizeof(out));
  EXPECT_STREQ(out, "cut");
  lv::itemTitle("Alice's Adventures in Wonderland, by Lewis Carroll", "Lewis Carroll", out, sizeof(out));
  EXPECT_STREQ(out, "Alice's Adventures in Wonderland");
  lv::restoreArticle("Red House Mystery", "https://librivox.org/the-red-house-mystery-by-a-a-milne/", out, sizeof(out));
  EXPECT_STREQ(out, "The Red House Mystery");
  lv::restoreArticle("Pickwick Papers (Version 2)", "https://librivox.org/pickwick-papers-the-version-2-by/", out,
                     sizeof(out));
  EXPECT_STREQ(out, "Pickwick Papers (Version 2)");
  lv::restoreArticle("Anne of Green Gables", "https://librivox.org/a-different-slug/", out, sizeof(out));
  EXPECT_STREQ(out, "Anne of Green Gables");
  lv::restoreArticle("The Secret Garden", "https://librivox.org/the-secret-garden/", out, sizeof(out));
  EXPECT_STREQ(out, "The Secret Garden");
}

// --- On the card ---------------------------------------------------------------------------------------------------

TEST(LibriVoxCard, FolderNames) {
  char out[160];
  lv::folderName("A. A. Milne", "The Red House Mystery", 308, 1, out, sizeof(out));
  EXPECT_STREQ(out, "A. A. Milne - The Red House Mystery");
  lv::folderName("", "Poems: Selected / Collected?", 5, 1, out, sizeof(out));
  EXPECT_STREQ(out, "Poems Selected Collected");
  lv::folderName("Various", "...Dots and spaces...  ", 5, 1, out, sizeof(out));
  EXPECT_STREQ(out, "Various - Dots and spaces");  // a leading dot would hide the folder
  lv::folderName("", "\"<>|*", 42, 1, out, sizeof(out));
  EXPECT_STREQ(out, "LibriVox 42");
  lv::folderName("Jane Austen", "Emma", 1, 2, out, sizeof(out));
  EXPECT_STREQ(out, "Jane Austen - Emma (2)");
  // A long name stops on a character's edge, within the limit, with its "(n)" kept.
  std::string longTitle;
  for (int i = 0; i < 40; i++) longTitle += "\xC3\xA9t\xC3\xA9 ";
  lv::folderName("Author", longTitle.c_str(), 1, 3, out, sizeof(out));
  EXPECT_LE(strlen(out), lv::kFolderBytes);
  EXPECT_TRUE(strstr(out, " (3)") == out + strlen(out) - 4);
  for (const char* p = out; *p; p++) EXPECT_NE(*p, '/');
}

TEST(LibriVoxCard, ChapterFilesSortInTheBooksOrder) {
  char a[96];
  char b[96];
  lv::chapterFile(0, 22, "Mrs. Stevens is Frightened", a, sizeof(a));
  EXPECT_STREQ(a, "01 - Mrs. Stevens is Frightened.mp3");
  lv::chapterFile(9, 22, "Outside or Inside?", b, sizeof(b));
  EXPECT_STREQ(b, "10 - Outside or Inside.mp3");
  EXPECT_LT(strcmp(a, b), 0);
  lv::chapterFile(0, 119, "Cast list", a, sizeof(a));
  EXPECT_STREQ(a, "001 - Cast list.mp3");
  lv::chapterFile(99, 119, "", b, sizeof(b));
  EXPECT_STREQ(b, "100.mp3");
  // Plain byte order is the book's order too (every number the same width).
  std::vector<std::string> names;
  for (int i = 0; i < 119; i++) {
    lv::chapterFile(i, 119, "x", a, sizeof(a));
    names.push_back(a);
  }
  for (size_t i = 1; i < names.size(); i++) EXPECT_LT(names[i - 1], names[i]);
  std::string longTitle(300, 'w');
  lv::chapterFile(4, 22, longTitle.c_str(), a, sizeof(a));
  EXPECT_LE(strlen(a), lv::kFileBytes);
  EXPECT_TRUE(strstr(a, ".mp3") == a + strlen(a) - 4);
}

TEST(LibriVoxCard, TheChapterListReadsBackWithItsAddresses) {
  lv::Book b;
  lv::Reader r(&b);
  ASSERT_TRUE(feedAll(r, readFixture("book-308.json")));
  const std::string text = lv::chapterList(b);
  audio::ListedBook listed;
  ASSERT_TRUE(audio::parseChapterList(text.c_str(), listed));
  EXPECT_EQ(listed.title, "The Red House Mystery");
  EXPECT_EQ(listed.author, "A. A. Milne");
  EXPECT_EQ(listed.narrator, "Kristin Hughes");
  EXPECT_EQ(listed.librivox, 308u);
  EXPECT_EQ(listed.cover, "https://archive.org/services/img/red_house_mystery_librivox");
  ASSERT_EQ(static_cast<int>(listed.chapters.size()), 22);
  EXPECT_EQ(listed.chapters[0].file, "01 - Mrs. Stevens is Frightened.mp3");
  EXPECT_EQ(listed.chapters[0].title, "Mrs. Stevens is Frightened");
  EXPECT_EQ(listed.chapters[0].lengthMs, b.chapter(0).seconds * 1000);
  EXPECT_EQ(listed.chapters[21].url, std::string(b.chapter(21).url));
  // A tab in a title does not split its line.
  lv::Book t;
  lv::Reader tr(&t);
  ASSERT_TRUE(feedAll(tr,
                      "{\"books\":[{\"id\":\"7\",\"title\":\"Tab\\there\",\"sections\":[{\"title\":\"A\\tB\","
                      "\"listen_url\":\"https://x/1.mp3\",\"playtime\":\"5\",\"readers\":[]}]}]}"));
  audio::ListedBook back;
  ASSERT_TRUE(audio::parseChapterList(lv::chapterList(t).c_str(), back));
  ASSERT_EQ(back.chapters.size(), 1u);
  EXPECT_EQ(back.chapters[0].title, "A B");
  EXPECT_EQ(back.chapters[0].url, "https://x/1.mp3");
  // A list from before 7a-17 still reads (no id, no addresses).
  audio::ListedBook old;
  ASSERT_TRUE(audio::parseChapterList("CrossFade book 1\ntitle\tX\nchapter\ta.mp3\t1000\tOne\n", old));
  EXPECT_EQ(old.librivox, 0u);
  EXPECT_EQ(old.chapters[0].url, "");
}

TEST(LibriVoxCard, AlreadyOnTheCard) {
  EXPECT_EQ(lv::ownedKey("The Red House Mystery", "A. A. Milne"), lv::ownedKey("Red House Mystery", "A A Milne"));
  EXPECT_EQ(lv::ownedKey("Alice\xE2\x80\x99s Adventures in Wonderland", "Lewis Carroll"),
            lv::ownedKey("Alice's Adventures in Wonderland", "Lewis Carroll"));
  EXPECT_NE(lv::ownedKey("Pride and Prejudice", "Jane Austen"),
            lv::ownedKey("Pride and Prejudice (version 2)", "Jane Austen"));
  EXPECT_NE(lv::ownedKey("Emma", "Jane Austen"), lv::ownedKey("Emma", "Someone Else"));
  EXPECT_EQ(lv::ownedKey("", "Jane Austen"), 0u);
}

// --- Built-in lists --------------------------------------------------------------------------------------------------

TEST(LibriVoxLists, GenresAndLanguages) {
  EXPECT_EQ(lv::genreCount(), 146);
  EXPECT_EQ(lv::topGenreCount(), 32);
  EXPECT_STREQ(lv::genreShown(lv::topGenre(0)), "Action & Adventure Fiction");
  EXPECT_STREQ(lv::genreShown(lv::topGenre(1)), "Asian Antiquity");
  for (int k = 1; k < lv::topGenreCount(); k++) {
    EXPECT_EQ(lv::genreParent(lv::topGenre(k)), -1);
    EXPECT_STRNE(lv::genreName(lv::topGenre(k)), "Erotica");
  }
  int crime = -1;
  int nonFiction = -1;
  for (int k = 0; k < lv::topGenreCount(); k++) {
    if (strcmp(lv::genreName(lv::topGenre(k)), "Crime & Mystery Fiction") == 0) crime = lv::topGenre(k);
    if (strcmp(lv::genreName(lv::topGenre(k)), "*Non-fiction") == 0) nonFiction = lv::topGenre(k);
  }
  ASSERT_GE(crime, 0);
  ASSERT_EQ(lv::familyCount(crime), 2);
  EXPECT_EQ(lv::familyMember(crime, 0), crime);
  EXPECT_STREQ(lv::genreName(lv::familyMember(crime, 1)), "Detective Fiction");
  ASSERT_GE(nonFiction, 0);
  EXPECT_STREQ(lv::genreShown(nonFiction), "Non-fiction");
  EXPECT_GT(lv::familyCount(nonFiction), 40);  // with the Bibles' versions under Bibles
  EXPECT_EQ(lv::languageCount(), 107);
  EXPECT_STREQ(lv::language(0), "English");
  EXPECT_STREQ(lv::language(4), "Spanish");
  EXPECT_STREQ(lv::language(5), "Acehnese");
  EXPECT_EQ(lv::languageIndex("French"), 1);
  EXPECT_EQ(lv::languageIndex("Klingon"), -1);
  EXPECT_STREQ(lv::languageForUi("FR"), "French");
  EXPECT_STREQ(lv::languageForUi("KK"), "English");
  EXPECT_STREQ(lv::languageForUi("P2"), "Portuguese");
}

// --- The queue -------------------------------------------------------------------------------------------------------

namespace {
using dlq::Queue;
using dlq::State;
}  // namespace

TEST(DownloadQueue, BooksComeInOrderOneAtATime) {
  Queue q;
  EXPECT_EQ(q.add(308, "A. A. Milne - The Red House Mystery", "The Red House Mystery", 0, 22, false),
            Queue::Add::Starts);
  EXPECT_EQ(q.add(424, "G. K. Chesterton - The Innocence of Father Brown", "Father Brown", 0, 12, false),
            Queue::Add::Starts);
  EXPECT_EQ(q.add(308, "x", "x", 0, 1, false), Queue::Add::Already);
  EXPECT_EQ(q.next(), 0);
  EXPECT_TRUE(q.began(308));
  EXPECT_EQ(q.stateAt(0), State::Running);
  EXPECT_EQ(q.next(), 1);  // the one queued after it
  q.chapterDone(308, 4);
  EXPECT_EQ(q.at(0).done, 4);
  EXPECT_EQ(Queue::permille(q.at(0), 500), (4 * 1000 + 500) / 22);
  q.finished(308, dlq::Outcome::Done);
  EXPECT_EQ(q.count(), 1);
  EXPECT_EQ(q.find(308), -1);
  EXPECT_EQ(q.next(), 0);
}

TEST(DownloadQueue, NothingDownloadsWhileAudioPlays) {
  Queue q;
  EXPECT_EQ(q.add(1, "a", "A", 0, 3, /*audioPlaying=*/true), Queue::Add::Waits);
  EXPECT_EQ(q.stateAt(0), State::Waiting);
  EXPECT_EQ(q.next(), -1);
  // The audio pauses: it starts.
  EXPECT_TRUE(q.audioPaused());
  EXPECT_EQ(q.stateAt(0), State::Queued);
  EXPECT_FALSE(q.audioPaused());  // nothing waits any more
  // Playing the first chapter while the rest comes in: audio wins, the book waits for it at once.
  q.began(1);
  q.chapterDone(1, 1);
  q.finished(1, dlq::Outcome::ForAudio);
  EXPECT_EQ(q.stateAt(0), State::Waiting);
  EXPECT_EQ(q.at(0).done, 1);
  EXPECT_TRUE(q.audioPaused());
  EXPECT_EQ(q.next(), 0);
}

// 7a-20: a run that stopped short (no network, Pause downloads) pauses; nothing starts it again but the user.
TEST(DownloadQueue, AStoppedRunStaysPausedUntilDownloadNow) {
  Queue q;
  q.add(1, "a", "A", 0, 3, false);
  q.add(2, "b", "B", 0, 3, false);
  q.began(1);
  q.finished(1, dlq::Outcome::Stopped);
  q.sessionEnded(false);
  EXPECT_EQ(q.stateAt(0), State::Paused);
  EXPECT_EQ(q.stateAt(1), State::Paused);
  EXPECT_FALSE(q.audioPaused());  // the audio pausing does not start paused books
  EXPECT_EQ(q.next(), -1);
  EXPECT_EQ(q.startAll(false), 2);  // Download now
  EXPECT_EQ(q.next(), 0);
  q.pauseAll();
  EXPECT_FALSE(q.any(State::Queued));
  EXPECT_EQ(q.startAll(false), 2);
  EXPECT_EQ(q.next(), 0);
  Queue empty;
  EXPECT_EQ(empty.startAll(false), 0);
}

TEST(DownloadQueue, CancelAndDelete) {
  Queue q;
  q.add(1, "a", "A", 0, 3, false);
  q.add(2, "b", "B", 0, 3, false);
  q.began(2);
  EXPECT_EQ(q.cancel(1), Queue::Cancel::Removed);
  EXPECT_EQ(q.cancel(1), Queue::Cancel::None);
  EXPECT_EQ(q.cancelFolder("b"), Queue::Cancel::StopRunning);
  EXPECT_TRUE(q.empty());
  // A book cancelled while the session is between books: not begun.
  q.add(3, "c", "C", 0, 3, false);
  q.cancel(3);
  EXPECT_FALSE(q.began(3));
}

TEST(DownloadQueue, FailuresAndNoRoomPauseTheBook) {
  Queue q;
  q.add(1, "a", "A", 2, 9, false);
  q.add(2, "b", "B", 0, 9, false);
  q.began(1);
  q.finished(1, dlq::Outcome::NoRoom);
  EXPECT_EQ(q.stateAt(0), State::Paused);
  EXPECT_EQ(q.whyAt(0), dlq::Why::NoRoom);
  EXPECT_EQ(q.next(), 1);  // the next book is tried
  q.began(2);
  q.finished(2, dlq::Outcome::Failed);
  EXPECT_EQ(q.whyAt(1), dlq::Why::Failed);
  EXPECT_EQ(q.next(), -1);  // each is tried once a session
  EXPECT_EQ(q.startAll(false), 2);  // both: Download now starts what failed and what had no room
  EXPECT_EQ(q.whyAt(0), dlq::Why::None);
  EXPECT_EQ(q.next(), 0);
}

TEST(DownloadQueue, FullQueue) {
  Queue q;
  for (int i = 0; i < dlq::kMax; i++) EXPECT_EQ(q.add(100 + i, "f", "t", 0, 1, false), Queue::Add::Starts);
  EXPECT_EQ(q.add(999, "f", "t", 0, 1, false), Queue::Add::Full);
  EXPECT_EQ(q.count(), dlq::kMax);
}

TEST(DownloadQueue, ARestartKeepsTheQueuePaused) {
  Queue q;
  q.add(1, "A. A. Milne - The Red House Mystery", "The Red House Mystery", 4, 22, false);
  q.add(2, "b", "B", 0, 3, true);
  q.began(1);
  q.finished(2, dlq::Outcome::NoRoom);
  Queue::Saved saved;
  q.save(saved);
  Queue back;
  ASSERT_TRUE(back.restore(saved));
  back.interrupted();
  ASSERT_EQ(back.count(), 2);
  EXPECT_EQ(back.stateAt(0), State::Paused);  // it was coming in
  EXPECT_EQ(back.at(0).done, 4);
  EXPECT_STREQ(back.at(0).folder, "A. A. Milne - The Red House Mystery");
  EXPECT_EQ(back.whyAt(1), dlq::Why::NoRoom);
  // Anything else read back is an empty queue.
  Queue::Saved bad = saved;
  bad.entries[0].title[3] ^= 1;
  EXPECT_FALSE(back.restore(bad));
  EXPECT_TRUE(back.empty());
  bad = saved;
  snprintf(bad.entries[0].folder, sizeof(bad.entries[0].folder), "../books");
  bad.sum = Queue::checksum(bad);
  EXPECT_FALSE(back.restore(bad));
  bad = saved;
  bad.version = 9;
  bad.sum = Queue::checksum(bad);
  EXPECT_FALSE(back.restore(bad));
}

// --- 7a-18: the queue in the background ------------------------------------------------------------------------------

// The queue works on the download task: leaving the app calls nothing on it any more, so nothing changes.
TEST(DownloadQueueBackground, LeavingTheAppChangesNothing) {
  Queue q;
  q.add(1, "a", "A", 0, 3, false);
  q.add(2, "b", "B", 0, 3, false);
  q.began(1);
  Queue::Saved before;
  q.save(before);
  // (The app is left: no call.) The book coming in and the one queued are as they were.
  Queue::Saved after;
  q.save(after);
  EXPECT_EQ(memcmp(&before, &after, sizeof(before)), 0);
  EXPECT_EQ(q.stateAt(0), State::Running);
  EXPECT_EQ(q.stateAt(1), State::Queued);
}

// Cancel (its X) and delete of the book coming in: it leaves the queue at once (its row goes) and the download task
// is told to stop it (StopRunning); the next book goes on.
TEST(DownloadQueueBackground, CancelAndDeleteAnswerAtOnce) {
  Queue q;
  q.add(1, "a", "A", 0, 9, false);
  q.add(2, "b", "B", 0, 9, false);
  q.began(1);
  EXPECT_EQ(q.cancel(1), Queue::Cancel::StopRunning);
  EXPECT_EQ(q.find(1), -1);
  q.finished(1, dlq::Outcome::Done);  // the task's own end for it changes nothing more
  EXPECT_EQ(q.next(), 0);
  q.began(2);
  EXPECT_EQ(q.cancelFolder("b"), Queue::Cancel::StopRunning);
  EXPECT_TRUE(q.empty());
}

// A play anywhere wins: the book coming in waits for the audio there and then, and the run's end makes the rest wait;
// the audio's pause (seen anywhere, no screen opened) starts them again, the one that was coming in first.
TEST(DownloadQueueBackground, APlayWinsAndThePauseGoesOn) {
  Queue q;
  q.add(1, "a", "A", 0, 9, false);
  q.add(2, "b", "B", 0, 9, false);
  q.began(1);
  q.chapterDone(1, 3);
  q.finished(1, dlq::Outcome::ForAudio);
  q.sessionEnded(/*audioWon=*/true);
  EXPECT_EQ(q.stateAt(0), State::Waiting);
  EXPECT_EQ(q.stateAt(1), State::Waiting);
  EXPECT_EQ(q.next(), -1);
  EXPECT_TRUE(q.audioPaused());
  EXPECT_EQ(q.next(), 0);
  EXPECT_EQ(q.at(0).done, 3);
  // A book added while audio plays waits too.
  EXPECT_EQ(q.add(3, "c", "C", 0, 2, true), Queue::Add::Waits);
}

// --- 7a-20: one paused state; nothing goes on by itself ----------------------------------------------------------------

// Sleep, a restart, a crash or USB drive while it works: what was coming in, queued or waiting is paused, and stays so
// at the next start-up (no "slept" mark any more) until Download now.
TEST(DownloadQueueInterrupted, NothingGoesOnByItselfAfterARestart) {
  Queue q;
  q.add(1, "a", "A", 2, 9, false);
  q.add(2, "b", "B", 0, 9, false);
  q.add(3, "c", "C", 0, 9, false);
  q.add(4, "d", "D", 0, 9, true);  // waiting for the audio
  q.began(3);
  q.finished(3, dlq::Outcome::Failed);
  q.began(1);
  q.interrupted();  // sleep (sleepingJob)
  for (int i = 0; i < 4; i++) EXPECT_EQ(q.stateAt(i), State::Paused);
  EXPECT_EQ(q.whyAt(2), dlq::Why::Failed);
  Queue::Saved saved;
  q.save(saved);
  Queue back;
  ASSERT_TRUE(back.restore(saved));
  back.interrupted();  // load() at the start-up
  EXPECT_EQ(back.next(), -1);
  EXPECT_FALSE(back.audioPaused());
  EXPECT_EQ(back.stateAt(0), State::Paused);
  EXPECT_EQ(back.at(0).done, 2);
}

// A queue saved by 7a-18 or 7a-19 reads back: "slept" (why 3) and "held" (the reserved byte) were marks of a pause;
// each is simply paused now, and a Download now starts them all.
TEST(DownloadQueueInterrupted, OlderQueuesReadBackPaused) {
  Queue q;
  q.add(1, "a", "A", 1, 5, false);
  q.add(2, "b", "B", 0, 5, false);
  q.pauseAll();
  Queue::Saved saved;
  q.save(saved);
  saved.entries[0].why = dlq::kOldWhySlept;  // 7a-18's sleep
  saved.entries[1].reserved0 = 1;             // 7a-19's held
  saved.sum = Queue::checksum(saved);
  Queue back;
  ASSERT_TRUE(back.restore(saved));
  back.interrupted();
  EXPECT_EQ(back.stateAt(0), State::Paused);
  EXPECT_EQ(back.whyAt(0), dlq::Why::None);
  EXPECT_EQ(back.at(1).reserved0, 0);
  EXPECT_EQ(back.startAll(false), 2);
  EXPECT_EQ(back.next(), 0);
  // A why beyond the old ones is still refused.
  saved.entries[0].why = 4;
  saved.sum = Queue::checksum(saved);
  EXPECT_FALSE(back.restore(saved));
}

// --- 7a-20 journeys (the owner's test of 7a-19) ------------------------------------------------------------------------

// (a) 481-486 s of the 7a-19 log: a book comes in; play is pressed; the run stops it for the play and the play fails at
// once ("no output"). 7a-19 left the book Running with no run ("the queue stops (1 books taken, nothing left to do)"),
// Bluetooth off did not start it, and Download now passed it over without a word. Now the book waits for the audio the
// moment the run stops it; with nothing playing it goes on; paused later (Pause downloads), Download now starts it.
TEST(DownloadQueueJourney, APlayThatFailsAtOnceDoesNotLoseTheBook) {
  Queue q;
  q.add(9, "Richard Allison - The Cherry", "The Cherry", 2, 9, false);
  q.add(10, "b", "B", 0, 4, false);
  q.began(9);
  q.chapterDone(9, 2);
  q.finished(9, dlq::Outcome::ForAudio);  // runBook() saw the play
  q.sessionEnded(true);                   // the run's end acts on what runBook() saw, not on a second look
  EXPECT_EQ(q.stateAt(0), State::Waiting);
  EXPECT_EQ(q.stateAt(1), State::Waiting);
  EXPECT_FALSE(q.any(State::Running));
  // Nothing played for a moment (the play failed, or the audio paused): both go on, the interrupted one first.
  EXPECT_TRUE(q.audioPaused());
  EXPECT_EQ(q.next(), 0);
  EXPECT_EQ(q.at(0).done, 2);
  // Pause downloads, then Download now on the Downloads page: every book is queued again.
  q.began(9);
  q.pauseAll();
  EXPECT_EQ(q.next(), -1);
  EXPECT_EQ(q.startAll(/*runOn=*/false), 2);
  EXPECT_EQ(q.next(), 0);
}

// A book marked Running with no run on (a run that ended any other way): Download now (or its page) queues it too.
TEST(DownloadQueueJourney, DownloadNowNeverPassesABookOver) {
  Queue q;
  q.add(1, "a", "A", 3, 9, false);
  q.began(1);  // ... and the run ended without a word for it
  EXPECT_EQ(q.next(), -1);
  EXPECT_EQ(q.startAll(/*runOn=*/false), 1);
  EXPECT_EQ(q.next(), 0);
  // With the run on, the one coming in stays as it is and the others are queued behind it.
  q.add(2, "b", "B", 0, 9, false);
  q.began(1);
  q.pauseAll();
  q.began(1);
  EXPECT_EQ(q.startAll(/*runOn=*/true), 1);
  EXPECT_EQ(q.stateAt(0), State::Running);
  EXPECT_EQ(q.stateAt(1), State::Queued);
}

// (c) A restart with a book half downloaded: it stays paused at start-up (nothing starts by itself), one tap resumes it
// from where it was.
TEST(DownloadQueueJourney, ARestartHalfwayStaysPausedAndOneTapResumes) {
  Queue q;
  q.add(1, "A. A. Milne - The Red House Mystery", "The Red House Mystery", 0, 22, false);
  q.began(1);
  q.chapterDone(1, 11);
  Queue::Saved saved;
  q.save(saved);  // the device goes down here (a restart, a crash)
  Queue back;
  ASSERT_TRUE(back.restore(saved));
  back.interrupted();
  EXPECT_EQ(back.stateAt(0), State::Paused);
  EXPECT_EQ(back.next(), -1);
  EXPECT_FALSE(back.audioPaused());  // a pause of the audio does not start it either
  EXPECT_EQ(back.startAll(false), 1);  // one tap: Download now, or the book's page
  EXPECT_EQ(back.next(), 0);
  EXPECT_EQ(back.at(0).done, 11);
}

// 7a-19: a list's rows carry their archive.org item (url_iarchive, asked for with extended=1): the rows' covers.
// The answer saved from librivox.org on 2026-12-15.
TEST(LibriVoxList, RowsCarryTheirArchiveItemForTheCover) {
  lv::BookList list;
  lv::Reader r(&list, "English");
  ASSERT_TRUE(feedAll(r, readFixture("title-red-house-items.json")));
  ASSERT_EQ(list.count(), 2);
  EXPECT_STREQ(list.at(0).item, "red_house_mystery_librivox");
  EXPECT_STREQ(list.at(1).item, "red_house_mystery_ver2_2109_librivox");
  char url[200];
  ASSERT_TRUE(lv::coverUrl(list.at(0).item, url, sizeof(url)));
  EXPECT_STREQ(url, "https://archive.org/services/img/red_house_mystery_librivox");
  // 7a-21: www.archive.org only redirects to archive.org: the address skips that hop (one secure connection less).
  char direct[200];
  ASSERT_TRUE(lv::directUrl("https://www.archive.org/download/red_house_mystery_librivox/redhouse_01_milne_64kb.mp3",
                            direct, sizeof(direct)));
  EXPECT_STREQ(direct, "https://archive.org/download/red_house_mystery_librivox/redhouse_01_milne_64kb.mp3");
  ASSERT_TRUE(lv::directUrl("http://www.archive.org/download/x/y.mp3", direct, sizeof(direct)));
  EXPECT_STREQ(direct, "https://archive.org/download/x/y.mp3");
  ASSERT_TRUE(lv::directUrl("https://archive.org/services/img/x", direct, sizeof(direct)));
  EXPECT_STREQ(direct, "https://archive.org/services/img/x");  // left as it is
  EXPECT_FALSE(lv::directUrl("https://www.archive.org/download/x/y.mp3", direct, 10));
  // An older answer without it: no item, no cover asked for.
  lv::BookList older;
  lv::Reader r2(&older, "English");
  ASSERT_TRUE(feedAll(r2, readFixture("title-pride.json")));
  EXPECT_STREQ(older.at(0).item, "");
}
