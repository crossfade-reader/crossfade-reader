// What the library keeps of a book on the card (src/audio/BookLibrary.cpp, 7a Audiobooks): the .meta cache
// from before (version 2) still loads and learns the reader when asked; version 3 keeps the reader and the chapters
// a download's list names that are not on the card yet; the list of books marks such books; Delete takes a book's
// files and saved place away and nothing else.
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "BookChapterList.h"
#include "BookLibrary.h"
#include "EngineTestUtil.h"

using namespace enginetest;
using audio::BookMeta;

namespace {

using Bytes = std::vector<uint8_t>;

void be32(Bytes& b, const uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}
Bytes syncsafe(const uint32_t v) {
  return {static_cast<uint8_t>((v >> 21) & 0x7F), static_cast<uint8_t>((v >> 14) & 0x7F),
          static_cast<uint8_t>((v >> 7) & 0x7F), static_cast<uint8_t>(v & 0x7F)};
}
// An ID3v2.3 text frame, Latin-1.
Bytes textFrame(const char* id, const Bytes& payload) {
  Bytes b(id, id + 4);
  be32(b, static_cast<uint32_t>(payload.size()));
  b.push_back(0);
  b.push_back(0);
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}
Bytes latin(const char* s) {
  Bytes b{0};
  b.insert(b.end(), s, s + strlen(s));
  return b;
}
// A user text frame (TXXX): description, NUL, value.
Bytes userText(const char* desc, const char* value) {
  Bytes b{0};
  b.insert(b.end(), desc, desc + strlen(desc));
  b.push_back(0);
  b.insert(b.end(), value, value + strlen(value));
  return b;
}
// `seconds` of MP3 behind an ID3v2.3 tag with these frames.
Bytes taggedMp3(const std::vector<Bytes>& frames, const int seconds = 4) {
  Bytes body;
  for (const Bytes& f : frames) body.insert(body.end(), f.begin(), f.end());
  Bytes out = {'I', 'D', '3', 3, 0, 0};
  const Bytes size = syncsafe(static_cast<uint32_t>(body.size()));
  out.insert(out.end(), size.begin(), size.end());
  out.insert(out.end(), body.begin(), body.end());
  const Bytes audio = longMp3(seconds);
  out.insert(out.end(), audio.begin(), audio.end());
  return out;
}

uint32_t fnv(const std::string& s, uint32_t h = 2166136261u) {
  for (const unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

std::string metaPath(const char* book) {
  char id[9];
  audio::bookId(book, id);
  return std::string(audio::kBookStateDir) + "/" + id + ".meta";
}

// A version 2 cache as the firmware before 7a wrote it, for a folder book whose files are `names` with `sizes`.
void putVersion2Cache(const char* book, const std::vector<std::string>& names, const std::vector<size_t>& sizes,
                      const char* title, const char* author, const uint32_t fileMs) {
  uint32_t sig = 2166136261u;
  for (size_t i = 0; i < names.size(); i++) {
    sig = fnv(names[i], sig);
    sig = fnv(":" + std::to_string(sizes[i]), sig);
  }
  struct Header {
    uint32_t magic, version, signature;
    char title[96];
    char author[64];
    uint8_t folder, format, coverType, pad;
    uint32_t totalMs;
    uint16_t fileCount, chapterCount;
    uint32_t namesSize;
    char coverPath[256];
    uint64_t coverOffset;
    uint32_t coverLength;
  } h{};
  static_assert(sizeof(Header) == 464, "the version 2 header's size on the card");
  h.magic = 0x314D4250;
  h.version = 2;
  h.signature = sig;
  snprintf(h.title, sizeof(h.title), "%s", title);
  snprintf(h.author, sizeof(h.author), "%s", author);
  h.folder = 1;
  h.format = 1;  // MP3
  h.totalMs = fileMs * static_cast<uint32_t>(names.size());
  h.fileCount = static_cast<uint16_t>(names.size());
  h.chapterCount = static_cast<uint16_t>(names.size());
  std::string pool;
  struct File {
    uint32_t durationMs, bookStartMs;
    uint16_t nameOffset;
  };
  std::vector<File> files;
  std::vector<audio::BookChapter> chapters;
  for (size_t i = 0; i < names.size(); i++) {
    files.push_back(File{fileMs, static_cast<uint32_t>(i) * fileMs, static_cast<uint16_t>(pool.size())});
    pool += names[i];
    pool.push_back('\0');
    audio::BookChapter c;
    c.file = static_cast<uint16_t>(i);
    c.durationMs = fileMs;
    c.bookStartMs = static_cast<uint32_t>(i) * fileMs;
    snprintf(c.title, sizeof(c.title), "Cached chapter %d", static_cast<int>(i + 1));
    chapters.push_back(c);
  }
  h.namesSize = static_cast<uint32_t>(pool.size());
  Bytes out(reinterpret_cast<const uint8_t*>(&h), reinterpret_cast<const uint8_t*>(&h) + sizeof(h));
  const auto add = [&](const void* p, size_t n) {
    out.insert(out.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  };
  add(files.data(), files.size() * sizeof(File));
  add(chapters.data(), chapters.size() * sizeof(audio::BookChapter));
  add(pool.data(), pool.size());
  Storage.put(metaPath(book), out);
}

uint32_t cacheVersion(const char* book) {
  Bytes b;
  if (!Storage.get(metaPath(book), b) || b.size() < 8) return 0;
  uint32_t v;
  memcpy(&v, b.data() + 4, 4);
  return v;
}

}  // namespace

TEST(BookMeta, AVersion2CacheStillLoadsWithoutReadingTheBook) {
  resetWorld();
  constexpr const char* kBook = "/audiobooks/Old Cache";
  // Not audio at all: a rebuild would name the book after its folder and its chapters after the files.
  Storage.put(std::string(kBook) + "/01.mp3", Bytes(300, 7));
  Storage.put(std::string(kBook) + "/02.mp3", Bytes(500, 7));
  putVersion2Cache(kBook, {"01.mp3", "02.mp3"}, {300, 500}, "Cached Title", "Cached Author", 60000);
  BookMeta m;
  ASSERT_TRUE(m.load(kBook));
  EXPECT_STREQ(m.title(), "Cached Title");
  EXPECT_STREQ(m.author(), "Cached Author");
  EXPECT_STREQ(m.chapter(1).title, "Cached chapter 2");
  EXPECT_EQ(m.totalMs(), 120000u);
  EXPECT_EQ(m.chapterCount(), 2);
  EXPECT_EQ(m.chaptersOnCard(), 2);  // every chapter of a version 2 cache is on the card
  EXPECT_TRUE(m.onCard(0));
  EXPECT_TRUE(m.onCard(1));
  EXPECT_FALSE(m.narratorKnown());
  EXPECT_EQ(cacheVersion(kBook), 2u);  // loading writes nothing
  // A changed folder (a file added) is read again, as before.
  Storage.put(std::string(kBook) + "/03.mp3", Bytes(100, 7));
  BookMeta again;
  ASSERT_TRUE(again.load(kBook));
  EXPECT_STREQ(again.title(), "Old Cache");
  EXPECT_EQ(cacheVersion(kBook), 3u);
}

TEST(BookMeta, LearnsTheReaderOfAVersion2BookOnce) {
  resetWorld();
  constexpr const char* kBook = "/audiobooks/Reader Book";
  const Bytes f = taggedMp3({textFrame("TALB", latin("Reader Book")), textFrame("TCOM", latin("Karen Savage"))});
  Storage.put(std::string(kBook) + "/01.mp3", f);
  putVersion2Cache(kBook, {"01.mp3"}, {f.size()}, "Cached Title", "Jane Austen", 4000);
  BookMeta m;
  ASSERT_TRUE(m.load(kBook));
  EXPECT_FALSE(m.narratorKnown());
  EXPECT_STREQ(m.narrator(), "");
  m.learnNarrator();
  EXPECT_TRUE(m.narratorKnown());
  EXPECT_STREQ(m.narrator(), "Karen Savage");
  EXPECT_EQ(cacheVersion(kBook), 3u);
  BookMeta again;
  ASSERT_TRUE(again.load(kBook));
  EXPECT_TRUE(again.narratorKnown());
  EXPECT_STREQ(again.narrator(), "Karen Savage");
  EXPECT_STREQ(again.title(), "Cached Title");  // the cache, not a rebuild
}

TEST(BookMeta, ReaderFromTheTagsANarratorTagBeforeTheComposer) {
  resetWorld();
  // TXXX NARRATOR wins over TCOM in either order; TCOM alone is the reader (audiobook tools put it there).
  const Bytes a =
      taggedMp3({textFrame("TCOM", latin("Composer Name")), textFrame("TXXX", userText("NARRATOR", "Kristin Hughes"))});
  const Bytes b =
      taggedMp3({textFrame("TXXX", userText("narrator", "Kristin Hughes")), textFrame("TCOM", latin("Composer Name"))});
  const Bytes c =
      taggedMp3({textFrame("TXXX", userText("SOMETHING", "Else")), textFrame("TCOM", latin("Composer Name"))});
  Storage.put("/audiobooks/A/01.mp3", a);
  Storage.put("/audiobooks/B/01.mp3", b);
  Storage.put("/audiobooks/C/01.mp3", c);
  Storage.put("/audiobooks/D/01.mp3", longMp3(4));
  BookMeta m;
  ASSERT_TRUE(m.load("/audiobooks/A"));
  EXPECT_STREQ(m.narrator(), "Kristin Hughes");
  ASSERT_TRUE(m.load("/audiobooks/B"));
  EXPECT_STREQ(m.narrator(), "Kristin Hughes");
  ASSERT_TRUE(m.load("/audiobooks/C"));
  EXPECT_STREQ(m.narrator(), "Composer Name");
  ASSERT_TRUE(m.load("/audiobooks/D"));
  EXPECT_TRUE(m.narratorKnown());
  EXPECT_STREQ(m.narrator(), "");
}

TEST(BookMeta, AChapterListMakesABookPartlyOnTheCard) {
  resetWorld();
  constexpr const char* kBook = "/audiobooks/Red House";
  Storage.put(std::string(kBook) + "/01_redhouse.mp3", longMp3(4));
  Storage.put(std::string(kBook) + "/02_redhouse.mp3", longMp3(4));
  const std::string list =
      "CrossFade book 1\r\n"
      "title\tThe Red House Mystery\r\n"
      "author\tA. A. Milne\r\n"
      "narrator\tKristin Hughes\r\n"
      "genre\tDetective Fiction\r\n"  // not read: skipped
      "chapter\t01_redhouse.mp3\t1020000\tMrs. Stevens is Frightened\r\n"
      "chapter\t02_redhouse.mp3\t1200000\tMr. Gillingham Gets Out at the Wrong Station\r\n"
      "chapter\t03_redhouse.mp3\t1140000\tTwo Men and a Body\r\n"
      "chapter\t04_redhouse.mp3\t1150000\r\n";
  Storage.put(std::string(kBook) + "/" + audio::kBookChapterList, Bytes(list.begin(), list.end()));
  for (int pass = 0; pass < 2; pass++) {  // read from the files, then from the cache (version 3)
    BookMeta m;
    ASSERT_TRUE(m.load(kBook)) << "pass " << pass;
    EXPECT_STREQ(m.title(), "The Red House Mystery");
    EXPECT_STREQ(m.author(), "A. A. Milne");
    EXPECT_STREQ(m.narrator(), "Kristin Hughes");
    EXPECT_EQ(m.fileCount(), 2);
    ASSERT_EQ(m.chapterCount(), 4);
    EXPECT_EQ(m.chaptersOnCard(), 2);
    EXPECT_TRUE(m.onCard(0));
    EXPECT_TRUE(m.onCard(1));
    EXPECT_FALSE(m.onCard(2));
    EXPECT_FALSE(m.onCard(3));
    EXPECT_FALSE(m.onCard(4));
    EXPECT_STREQ(m.chapter(0).title, "Mrs. Stevens is Frightened");  // the list's titles
    EXPECT_STREQ(m.chapter(2).title, "Two Men and a Body");
    EXPECT_STREQ(m.chapter(3).title, "04_redhouse.mp3");
    EXPECT_EQ(m.chapter(2).file, audio::kChapterNotOnCard);
    const uint32_t onCardMs = m.fileStartMs(1) + m.fileDurationMs(1);
    EXPECT_EQ(m.chapter(2).bookStartMs, onCardMs);
    EXPECT_EQ(m.chapter(3).bookStartMs, onCardMs + 1140000u);
    EXPECT_EQ(m.totalMs(), onCardMs + 1140000u + 1150000u);
    // The place in a file never falls in a chapter that is not on the card.
    EXPECT_EQ(m.chapterAt(1, 3000), 1);
    EXPECT_EQ(cacheVersion(kBook), 3u);
  }
  audio::BookList books;
  Storage.put("/audiobooks/Whole/01.mp3", longMp3(4));
  ASSERT_TRUE(audio::scanBooks(books));
  ASSERT_EQ(books.size(), 2u);
  for (const audio::BookEntry& b : books) {
    if (strcmp(b.path, kBook) == 0) {
      EXPECT_TRUE(b.partial());
      EXPECT_EQ(b.chapterCount, 4);
      EXPECT_EQ(b.chaptersOnCard, 2);
    } else {
      EXPECT_FALSE(b.partial());
    }
  }
}

TEST(BookMeta, ABookWithoutAListKeepsItsSignature) {
  // 7a mixes the chapter list into a folder's signature only when there is one: every cache written before stays good.
  resetWorld();
  constexpr const char* kBook = "/audiobooks/Plain";
  Storage.put(std::string(kBook) + "/01.mp3", Bytes(300, 7));
  putVersion2Cache(kBook, {"01.mp3"}, {300}, "Plain Cached", "", 1000);
  BookMeta m;
  ASSERT_TRUE(m.load(kBook));
  EXPECT_STREQ(m.title(), "Plain Cached");
}

TEST(BookLibrary, ScanGivesEachBookItsDateOnTheCard) {
  resetWorld();
  Storage.put("/audiobooks/One.mp3", longMp3(4));
  Storage.put("/audiobooks/Two.mp3", longMp3(4));
  audio::BookList books;
  ASSERT_TRUE(audio::scanBooks(books));
  ASSERT_EQ(books.size(), 2u);
  const audio::BookEntry& one = strcmp(books[0].path, "/audiobooks/One.mp3") == 0 ? books[0] : books[1];
  const audio::BookEntry& two = &one == &books[0] ? books[1] : books[0];
  EXPECT_GT(one.arrival, 0u);
  EXPECT_GT(two.arrival, one.arrival);  // put later
  EXPECT_FALSE(one.partial());
}

TEST(BookLibrary, DeleteTakesTheFolderItsCacheAndItsPlace) {
  resetWorld();
  constexpr const char* kBook = "/audiobooks/Doomed";
  Storage.put(std::string(kBook) + "/01.mp3", longMp3(4));
  Storage.put(std::string(kBook) + "/CD 2/02.mp3", longMp3(4));
  Storage.put(std::string(kBook) + "/cover.jpg", Bytes(10, 1));
  Storage.put("/audiobooks/Kept/01.mp3", longMp3(4));
  BookMeta m;
  ASSERT_TRUE(m.load(kBook));
  ASSERT_TRUE(m.load("/audiobooks/Kept"));
  audio::BookState st;
  st.positionMs = 1234;
  ASSERT_TRUE(audio::saveBookState(kBook, st));
  ASSERT_TRUE(audio::saveBookState(kBook, st));  // a .bak too
  ASSERT_TRUE(audio::saveBookState("/audiobooks/Kept", st));
  audio::setLastBook(kBook);
  ASSERT_TRUE(audio::deleteBook(kBook));
  EXPECT_FALSE(Storage.exists(kBook));
  EXPECT_FALSE(Storage.exists((std::string(kBook) + "/CD 2/02.mp3").c_str()));
  EXPECT_FALSE(Storage.exists(metaPath(kBook).c_str()));
  audio::BookState gone;
  EXPECT_FALSE(audio::loadBookState(kBook, gone));
  char last[256];
  EXPECT_FALSE(audio::lastBook(last, sizeof(last)));
  EXPECT_FALSE(Storage.exists((std::string(audio::kBookStateDir) + "/last.txt").c_str()));
  // The other book is untouched.
  EXPECT_TRUE(Storage.exists("/audiobooks/Kept/01.mp3"));
  EXPECT_TRUE(Storage.exists(metaPath("/audiobooks/Kept").c_str()));
  EXPECT_TRUE(audio::loadBookState("/audiobooks/Kept", gone));
}

TEST(BookLibrary, DeleteASingleFileBookAndThePictureBesideIt) {
  resetWorld();
  Storage.put("/audiobooks/Alice.m4b", Bytes(100, 1));
  Storage.put("/audiobooks/Alice.jpg", Bytes(10, 1));
  Storage.put("/audiobooks/Alice Two.m4b", Bytes(100, 1));
  Storage.put("/audiobooks/Bob.jpg", Bytes(10, 1));
  audio::setLastBook("/audiobooks/Alice Two.m4b");
  ASSERT_TRUE(audio::deleteBook("/audiobooks/Alice.m4b"));
  EXPECT_FALSE(Storage.exists("/audiobooks/Alice.m4b"));
  EXPECT_FALSE(Storage.exists("/audiobooks/Alice.jpg"));
  EXPECT_TRUE(Storage.exists("/audiobooks/Alice Two.m4b"));
  EXPECT_TRUE(Storage.exists("/audiobooks/Bob.jpg"));
  char last[256];
  EXPECT_TRUE(audio::lastBook(last, sizeof(last)));  // another book was the last one: kept
}

TEST(BookLibrary, DeleteOnlyEverABookInTheBooksFolder) {
  resetWorld();
  Storage.put("/books/x.epub", Bytes(10, 1));
  Storage.put("/audiobooks/Real/01.mp3", Bytes(10, 1));
  EXPECT_FALSE(audio::deleteBook("/audiobooks"));
  EXPECT_FALSE(audio::deleteBook("/audiobooks/"));
  EXPECT_FALSE(audio::deleteBook("/books/x.epub"));
  EXPECT_FALSE(audio::deleteBook("/audiobooks/../books/x.epub"));
  EXPECT_FALSE(audio::deleteBook("/audiobooksX/y"));
  EXPECT_FALSE(audio::deleteBook(nullptr));
  EXPECT_FALSE(audio::deleteBook("/audiobooks/Missing"));
  EXPECT_TRUE(Storage.exists("/books/x.epub"));
  EXPECT_TRUE(Storage.exists("/audiobooks/Real/01.mp3"));
}

TEST(BookChapterList, ReadsWhatItKnowsAndSkipsTheRest) {
  audio::ListedBook b;
  EXPECT_FALSE(audio::parseChapterList("", b));
  EXPECT_FALSE(audio::parseChapterList("not a list\nchapter\ta.mp3\t1\tA\n", b));
  EXPECT_FALSE(b.valid);
  ASSERT_TRUE(audio::parseChapterList(
      "\xEF\xBB\xBF"
      "CrossFade book 1\ntitle\tT\nauthor\tA\nnarrator\tN\nsomething\tnew\nchapter\t\t5\tno file\n"
      "chapter\ta.mp3\t1500\tOne\tlater field\nchapter\tb.mp3\nchapter\tc.mp3\tx\n",
      b));
  EXPECT_EQ(b.title, "T");
  EXPECT_EQ(b.author, "A");
  EXPECT_EQ(b.narrator, "N");
  ASSERT_EQ(b.chapters.size(), 2u);  // a chapter needs a file and a length field
  EXPECT_EQ(b.chapters[0].file, "a.mp3");
  EXPECT_EQ(b.chapters[0].lengthMs, 1500u);
  EXPECT_EQ(b.chapters[0].title, "One");
  EXPECT_EQ(b.chapters[1].file, "c.mp3");
  EXPECT_EQ(b.chapters[1].lengthMs, 0u);
  EXPECT_EQ(b.chapters[1].title, "");
}
