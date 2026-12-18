#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// 7a-17, Audiobooks' Find (BookFind.h): LibriVox's catalogue. The addresses are built and the answers read here, and
// what a download writes on the card is named here; nothing else. Pure: no Arduino, no card, no network; host-tested
// in test/audiobooks_find against saved answers.
//
// What the catalogue answers (researched 2026-12-15, librivox.org/api/feed/audiobooks, keyless JSON):
//  - lists: title=^<prefix> (titles are stored without a leading The / A / An, so the prefix drops it and a row puts
//    it back from url_librivox, "the-red-house-mystery-by-..."), author=<surname> (one word, whole), genre=<exact
//    name> (a parent genre does not include its sub-genres), since=<unix time> (finished since then) with
//    sort_order=desc (newest first); limit / offset page through; fields={...} cuts an answer to what a row needs
//    (50 books: about 15 KB). No language filter and no total: the language is filtered here, and a list says "+"
//    while more may follow. Nothing found: HTTP 404 and {"error":"Audiobooks could not be found"}. Projects not
//    finished have no length (totaltimesecs 0) and are left out.
//  - a book: id=<n>&extended=1 with fields: its description (HTML), authors, length, genres, url_iarchive (the
//    archive.org item: its cover tile, archive.org/services/img/<item>, 180 x 180, about 23 KB) and its sections:
//    each a title, its length in seconds, its readers and listen_url, the 64 kbit/s MP3 on archive.org (two
//    redirects, Range honoured). 5 to 13 KB for most books, 80 KB for 119 sections.
//  - no popularity order: Popular is archive.org's advancedsearch over the librivoxaudio collection sorted by
//    downloads (keyless, 50 rows about 7 KB); its items carry no LibriVox id, so a Popular row's page is found by a
//    title search for the item (fields id and url_zip_file, which names the item; about 2 KB), then read by its id.
// Polite use: one request per action, nothing fetched ahead; LibriVox credited on the Find menu. 7a-19: the lists' rows
// carry their item (url_iarchive) and Find fetches the covers of the rows shown, one at a time (AudiobooksFind.cpp).
namespace apps::audiobooks::librivox {

constexpr const char* kApi = "https://librivox.org/api/feed/audiobooks/";
constexpr const char* kArchive = "https://archive.org/";
constexpr int kPage = 50;          // books asked for at a time
constexpr int kPopularRows = 50;   // Popular's one page
constexpr int kMaxEntries = 400;   // what one list keeps (eight pages)
constexpr int kMaxChapters = 600;  // audio::kBookMaxChapters: a longer book is not offered
constexpr size_t kTitleBytes = 160;
constexpr size_t kAuthorBytes = 72;
constexpr size_t kItemBytes = 72;  // an archive.org item's name
constexpr size_t kAboutBytes = 1600;
constexpr size_t kUrlBytes = 200;
constexpr size_t kChapterTitleBytes = 72;         // audio::BookChapter::title
constexpr uint32_t kBytesPerSecond = 8000;        // LibriVox's 64 kbit/s MP3s: the size before a download
constexpr uint64_t kMaxFileBytes = 256ull << 20;  // a larger chapter file is refused
constexpr size_t kFolderBytes = 96;               // a book's folder name under /audiobooks
constexpr size_t kFileBytes = 80;                 // a chapter's file name

// The lists' and books' memory (device: PSRAM). Defaults to malloc / realloc / free.
void setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*));

// ---- Lists ----------------------------------------------------------------------------------------------------

struct Entry {
  uint32_t id = 0;       // LibriVox's project number; 0 for a Popular row until its page is found
  uint32_t seconds = 0;  // the whole length
  bool onCard = false;   // the screens' mark (the ✓); the readers leave it false
  char title[kTitleBytes] = {};
  char author[kAuthorBytes] = {};
  char item[kItemBytes] = {};  // the archive.org item (Popular rows)
};

// A list's books in the catalogue's order, page after page. Its memory grows a page at a time.
class BookList {
 public:
  BookList() = default;
  ~BookList();
  BookList(const BookList&) = delete;
  BookList& operator=(const BookList&) = delete;
  void clear();
  int count() const { return count_; }
  const Entry& at(int i) const { return items_[i]; }
  Entry& at(int i) { return items_[i]; }
  // A new entry at the end; nullptr when the list is full (kMaxEntries) or there is no memory.
  Entry* add();
  void pop() {
    if (count_ > 0) count_--;
  }
  // More may follow (the last answer was a whole page): its offset.
  bool more() const { return more_ && count_ < kMaxEntries; }
  int nextOffset() const { return nextOffset_; }
  void setMore(bool more, int nextOffset) {
    more_ = more;
    nextOffset_ = nextOffset;
  }
  // A LibriVox page asked for from `offset` has been read, with `seen` books in it (before the language filter): a
  // whole page means more may follow, from where it ended.
  void pageRead(const int offset, const int seen) { setMore(seen >= kPage, offset + seen); }

 private:
  Entry* items_ = nullptr;
  int count_ = 0;
  int capacity_ = 0;
  bool more_ = false;
  int nextOffset_ = 0;
};

enum class Kind : uint8_t { Title, Author, Genre, Latest, Popular };

struct Ask {
  Kind kind = Kind::Title;
  const char* text = "";      // Title, Author: what was typed
  const char* genre = "";     // Genre: LibriVox's own name
  int64_t since = 0;          // Latest: unix time
  int offset = 0;             // LibriVox lists: the first book asked for
  const char* language = "";  // Popular: the language's name ("English"); "" every language
};
// False: it does not fit cap, or there is nothing to ask (no text).
bool listUrl(const Ask& a, char* out, size_t cap);
bool bookUrl(uint32_t id, char* out, size_t cap);
// A Popular row's LibriVox id: a title search for the item's title.
bool lookupUrl(const char* title, char* out, size_t cap);
// The archive.org item's cover tile.
bool coverUrl(const char* item, char* out, size_t cap);
// 7a-21: an address on www.archive.org (LibriVox's listen_url) as one on archive.org: www.archive.org only redirects
// there, a secure connection of its own before archive.org's own redirect to the storage server (three connections a
// chapter; checked 2026-12-15: www.archive.org/download/... and /services/img/... answer 302 to the same path on
// archive.org). Any other address is copied as it is. False: it does not fit.
bool directUrl(const char* in, char* out, size_t cap);
// Latest's "since": 30 days before now. now 0 (the clock is not known): floor (the firmware's build time).
int64_t latestSince(int64_t now, int64_t floor);

// What was typed, as the API takes it: a title from its first words without a leading article, lower case ("The
// Count of" -> "count of"); an author's surname, the last word ("Charles Dickens" -> "dickens").
void titlePrefix(const char* text, char* out, size_t cap);
void surname(const char* text, char* out, size_t cap);
// Every byte but A-Z a-z 0-9 - . _ ~ as %XX. False: it does not fit.
bool urlEncode(const char* s, char* out, size_t cap);

// ---- A book's page --------------------------------------------------------------------------------------------

struct Chapter {
  uint32_t seconds = 0;
  char title[kChapterTitleBytes] = {};
  char url[kUrlBytes] = {};
};

// One book with its chapters. The chapters' memory grows as they are read.
class Book {
 public:
  Book() = default;
  ~Book();
  Book(const Book&) = delete;
  Book& operator=(const Book&) = delete;
  void clear();

  uint32_t id = 0;
  uint32_t seconds = 0;
  char title[kTitleBytes] = {};
  char author[kAuthorBytes] = {};
  char narrator[kAuthorBytes] = {};  // the one reader, or "" when several read it (readers)
  int readers = 0;                   // distinct readers (up to kMaxReaders counted)
  char language[32] = {};
  char genre[64] = {};
  char item[kItemBytes] = {};  // the archive.org item
  char about[kAboutBytes] = {};

  int chapterCount() const { return count_; }
  const Chapter& chapter(int i) const { return chapters_[i]; }
  Chapter* addChapter();
  // A book the device can download: chapters with addresses, at most kMaxChapters.
  bool downloadable() const { return count_ > 0 && !tooMany_; }
  // The size before a download (length x kBytesPerSecond).
  uint64_t bytes() const { return static_cast<uint64_t>(seconds) * kBytesPerSecond; }
  static constexpr int kMaxReaders = 64;

 private:
  friend class Reader;
  Chapter* chapters_ = nullptr;
  int count_ = 0;
  int capacity_ = 0;
  bool tooMany_ = false;
  uint32_t readerIds_[kMaxReaders] = {};
};

// ---- Reading an answer ----------------------------------------------------------------------------------------

// An answer read as it arrives, a piece at a time (never held whole), with the SDK's streaming JSON parser. One of:
//  - a LibriVox list into `list`, keeping only books in `language` ("" every one);
//  - archive.org's Popular answer into `list` (its rows: item, title, creator, runtime);
//  - a LibriVox book (extended) into `book`;
//  - a lookup's answer: the id of the book whose archive.org item is `item`.
// About 2.2 KB (the parser's token buffer): made in PSRAM on the device.
class Reader {
 public:
  enum class Answer : uint8_t { List, Popular, Book, Lookup };
  Reader(BookList* list, const char* language);
  Reader(BookList* list, Answer popular);
  explicit Reader(Book* book);
  explicit Reader(const char* item);
  ~Reader();
  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  // Body bytes in order. False once the JSON is broken (what was read stays).
  bool feed(const char* data, size_t len);
  // The body has ended. False when it was broken or cut short, or it was not the answer looked for.
  bool finish();
  // Lists: the answer's own entries (before the language filter), and those added.
  int seen() const { return seen_; }
  int added() const { return added_; }
  // LibriVox's "could not be found": an empty list, not a failure.
  bool notFound() const { return notFound_; }
  uint32_t foundId() const { return foundId_; }
  const char* error() const { return error_; }

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  int seen_ = 0;
  int added_ = 0;
  bool notFound_ = false;
  uint32_t foundId_ = 0;
  char error_[48] = {};
  friend struct Impl;
};

// ---- Text -----------------------------------------------------------------------------------------------------

// "The Red House Mystery" from "Red House Mystery" and url_librivox ".../the-red-house-mystery-by-a-a-milne/".
void restoreArticle(const char* title, const char* urlLibrivox, char* out, size_t cap);
// A description's HTML as plain text: tags out (<br> and </p> as a space), entities decoded, white space as one space.
void plainText(const char* html, char* out, size_t cap);
// "Kristin Hughes (1974-2021)" -> "Kristin Hughes": a reader's dates after the name left out.
void readerName(const char* displayName, char* out, size_t cap);
// archive.org's runtime: "1:12:14", "43:45", "16:31.09" (seen) -> seconds; 0: not a length.
uint32_t runtimeSeconds(const char* s);
// archive.org's title of an item: "Alice's Adventures in Wonderland, by Lewis Carroll" -> without ", by <creator>".
void itemTitle(const char* title, const char* creator, char* out, size_t cap);
// "200 MB", "1.6 GB".
void sizeText(uint64_t bytes, char* out, size_t cap);

// ---- On the card ----------------------------------------------------------------------------------------------

// A book's folder under /audiobooks: "<Author> - <Title>" (or the title alone), with what a FAT card or a computer
// refuses (/ \ : * ? " < > | and control characters) as spaces, no leading or trailing dots or spaces, at most
// kFolderBytes on a UTF-8 boundary. n > 1: the n-th folder for another book of that name, "... (2)". Never empty.
void folderName(const char* author, const char* title, uint32_t id, int n, char* out, size_t cap);
// A chapter's file: "07 - Two Men and a Body.mp3", numbered to the chapter count's width (at least two digits) so
// the files sort in the book's order; at most kFileBytes.
void chapterFile(int index, int count, const char* title, char* out, size_t cap);
// The chapter list a download writes in the book's folder before its first file (audio/BookChapterList.h), with
// the chapter files named by chapterFile().
std::string chapterList(const Book& book);

// The ✓: a book on the card is the catalogue's when its title (a leading article, case, accents and punctuation
// aside) and its author (the Library's author key) are the same.
uint64_t ownedKey(const char* title, const char* author);

// ---- Built-in lists ---------------------------------------------------------------------------------------------

// LibriVox's genres, from its search form (the API has no list of them): 146 names under 33 top-level ones,
// "Erotica" left out. A genre's name is the one the API takes; shown() is what a row says ("*Non-fiction" as
// "Non-fiction").
int genreCount();
const char* genreName(int i);
const char* genreShown(int i);
int genreParent(int i);  // -1: top level
// The top-level genres A to Z: topGenre(k) for k < topGenreCount().
int topGenreCount();
int topGenre(int k);
// The genre and everything under it, in the site's order (the genre itself first): k < familyCount(top).
int familyCount(int top);
int familyMember(int top, int k);

// LibriVox's languages: its five main ones, then the others A to Z.
int languageCount();
const char* language(int i);
int languageIndex(const char* name);  // -1: not one of them
// The reader's interface language's LibriVox name ("FR" -> "French"), "English" when LibriVox has none in it.
const char* languageForUi(const char* uiCode);

}  // namespace apps::audiobooks::librivox
