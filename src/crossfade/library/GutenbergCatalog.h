#pragma once

#include <cstddef>
#include <cstdint>

// 7a-16, the Library's Find (CfFindBooks.h): Project Gutenberg's catalogue, read from its own OPDS feed (Atom XML on
// www.gutenberg.org). The addresses are built and the answers read here; nothing else. Pure: no Arduino, no card,
// no network; host-tested in test/library_find against saved answers.
//
// What the catalogue answers (researched 2026-12-14):
//  - lists: /ebooks/search.opds/?query=<q>&sort_order=downloads|release_date, /ebooks/bookshelf/<id>.opds,
//    /ebooks/author/<id>.opds: 25 entries a page, a rel="next" link for the next 25 (start_index=26). An entry
//    carries only the book's number, its title and its author (in <content>). Each also carries its thumbnail as a
//    1.8 KB data: address (about 45 KB of a 56 KB page): a type icon, the same for every text, image or data item
//    and a loudspeaker for a sound recording (audiobooks, music). It is passed over as it is read and never kept;
//    the loudspeaker's entries are left out (checked 2026-12-20: nothing else in a list tells them apart, and a
//    list says nothing of rights or files). Searches begin with entries that are not books ("Authors",
//    "Subjects"), and an author's list with a "See also" link: left out (only /ebooks/<number>.opds entries are
//    books).
//  - a book: /ebooks/<id>.opds (2 to 14 KB), up to two entries, the edition without images first, then the one with
//    images: the summary (in the XHTML <content>, the paragraph that starts "Summary:"), the subjects (LCSH
//    categories), its type (DCMIType: Text, Sound, StillImage, Image, Dataset...), the language, <rights>, the EPUB
//    of each edition with its size in bytes (length), the cover, and related lists (the author's).
//  - the query words of their search: l.<language>, s.<subject>, a.<author>.
// Their terms for apps that use the feed: a user-agent with a contact address (cf::about::userAgent()), no more
// requests than a person browsing (one per action, nothing fetched ahead, no covers in lists), files downloaded as
// they are, and the source credited ("Source: Project Gutenberg").
namespace cf::library::gutenberg {

constexpr const char* kSite = "https://www.gutenberg.org";
constexpr int kPageEntries = 25;     // a list page
constexpr int kMaxEntries = 250;     // what one list keeps (ten pages); further pages are not fetched
constexpr size_t kTitleBytes = 200;  // the longest titles seen are about 180 bytes
constexpr size_t kAuthorBytes = 100;
constexpr size_t kSummaryBytes = 1600;
constexpr size_t kUrlBytes = 192;
constexpr uint64_t kMaxBookBytes = 64ull * 1024 * 1024;  // a larger EPUB is not downloaded
// A list page that showed nothing because every book on it was left out: the screens ask for the next one at once,
// this many times at most for one action (followOn()).
constexpr int kFollowPages = 3;

// The parsers' and lists' memory (device: PSRAM). Defaults to malloc / realloc / free.
void setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*));

// ---- Lists ----------------------------------------------------------------------------------------------------

struct Entry {
  uint32_t id = 0;               // the book's number
  bool inLibrary = false;        // the screens' own mark (the ✓); the reader leaves it false
  char title[kTitleBytes] = {};  // one line: runs of white space as one space
  char author[kAuthorBytes] = {};
};

// The books of a list, in the catalogue's order, page after page. Its memory grows a page at a time.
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
  // The entries with that number taken out, the rest moved up. The first one's index, -1 when there was none.
  int removeId(uint32_t id);
  // The next page's address ("" when the catalogue said there is none, or the list is full).
  const char* next() const { return more() ? next_ : ""; }
  void setNext(const char* url);
  bool more() const { return next_[0] != '\0' && count_ < kMaxEntries; }

 private:
  Entry* items_ = nullptr;
  int count_ = 0;
  int capacity_ = 0;
  char next_[kUrlBytes] = {};
};

// ---- A book's page --------------------------------------------------------------------------------------------

struct Edition {
  char url[kUrlBytes] = {};  // the EPUB, "" when the catalogue has none
  uint64_t bytes = 0;        // its size, 0 when not said
};

struct Book {
  uint32_t id = 0;
  char title[kTitleBytes] = {};
  char author[kAuthorBytes] = {};  // as the catalogue files it ("Shelley, Mary Wollstonecraft"); displayName()
  uint32_t authorId = 0;           // its list, /ebooks/author/<id>.opds; 0 none
  char language[8] = {};           // "en"
  char subjects[2][64] = {};       // the first two plain subjects ("Science fiction"; none with " -- ")
  char rights[96] = {};
  bool copyrighted = false;        // <rights> says so: nothing is offered for download
  char type[16] = {};              // DCMIType: "Text" when one of them says so, else the first; "" none given
  Edition text;                    // without images
  Edition images;                  // with images
  char cover[kUrlBytes] = {};      // the medium cover (about 200 x 300, 20 to 45 KB)
  char summary[kSummaryBytes] = {};
};

// ---- Reading an answer ----------------------------------------------------------------------------------------

// An answer read as it arrives, a piece at a time (never held whole). A list's books go into `list`, a book page into
// `book` (one of them).
class FeedReader {
 public:
  explicit FeedReader(BookList* list);
  explicit FeedReader(Book* book);
  ~FeedReader();
  FeedReader(const FeedReader&) = delete;
  FeedReader& operator=(const FeedReader&) = delete;

  // Body bytes in order. False once the XML is broken (what was read stays).
  bool feed(const char* data, size_t len);
  // The body has ended. False when the XML was broken or cut short, or it was not an Atom feed.
  bool finish();
  bool sawFeed() const { return sawFeed_; }
  int added() const { return added_; }      // books added to the list by this answer
  int skipped() const { return skipped_; }  // entries that are not books
  int leftOut() const { return leftOut_; }  // books left out: sound recordings, and the numbers hide() names
  const char* error() const { return error_; }
  // A list's books with these numbers are left out (books whose page said they cannot be downloaded). The array is
  // the caller's and must outlive the reading.
  void hide(const uint32_t* ids, int count) {
    hidden_ = ids;
    hiddenCount_ = count;
  }

 private:
  enum class Field : uint8_t { None, Id, Title, Content, Rights, Language, Name, Para };
  static void onStart(void* self, const char* name, const char** attrs);
  static void onEnd(void* self, const char* name);
  static void onText(void* self, const char* s, int len);
  void start(const char* name, const char** attrs);
  void end(const char* name);
  void text(const char* s, int len);
  void setup();
  void entryEnd();
  void link(const char** attrs);

  void* parser_ = nullptr;
  BookList* list_ = nullptr;
  Book* book_ = nullptr;
  int depth_ = 0;
  int entryDepth_ = -1;    // the open <entry>'s depth, -1 outside one
  int entries_ = 0;        // entries begun (a book page: its editions)
  int contentDepth_ = -1;  // the open <content>'s
  int authorDepth_ = -1;   // the entry's open <author>
  Field field_ = Field::None;
  int fieldDepth_ = 0;
  char buf_[kSummaryBytes] = {};
  size_t bufLen_ = 0;
  bool bufSpace_ = false;  // a space is owed before the next letter
  Entry cur_;
  uint32_t curLinkId_ = 0;
  bool curSound_ = false;  // the entry's thumbnail is the loudspeaker
  bool broken_ = false;
  bool sawFeed_ = false;
  int added_ = 0;
  int skipped_ = 0;
  int leftOut_ = 0;
  const uint32_t* hidden_ = nullptr;
  int hiddenCount_ = 0;
  const char* error_ = "";
};

// A list's answer, read whole, showed nothing although it had books (all left out) and names a next page: worth
// asking for that next page straight away (kFollowPages at most), so a list does not open on, or turn to, nothing.
bool followOn(const FeedReader& reader, const BookList& list);

// ---- Addresses ------------------------------------------------------------------------------------------------

enum class ListKind : uint8_t { Search, Popular, Latest, Category, Author };

struct ListAsk {
  ListKind kind = ListKind::Popular;
  const char* text = "";      // Search: what was typed
  const char* language = "";  // "en"; "" all languages (Search, Popular, Latest only)
  int category = 0;           // Category: categories()'s index
  uint32_t authorId = 0;      // Author
};
// The list's first page. False: it does not fit cap, or nothing to ask (an empty search, a category or author that
// is not there).
bool listUrl(const ListAsk& ask, char* out, size_t cap);
// A book's page.
bool bookUrl(uint32_t id, char* out, size_t cap);
// An address from the feed ("/ebooks/...", "//host/...", or whole) made whole on the catalogue's site. Only the
// catalogue's own host is followed: anything else is "" and false.
bool siteUrl(const char* href, char* out, size_t cap);
// The search text as their query wants it: letters, digits and - _ . ~ as they are, a space as '+', every other
// byte (UTF-8 too) as %XX. Leading and trailing spaces dropped.
bool queryEncode(const char* text, char* out, size_t cap);

// ---- Built-in tables ------------------------------------------------------------------------------------------

// The categories (frame 3i): the catalogue's bookshelves by number, or a subject word searched (most downloaded
// first) where no shelf was seen. Names in English (the screens show their own words for them).
struct Category {
  const char* name;
  int shelf;         // /ebooks/bookshelf/<shelf>.opds; 0: the word below
  const char* word;  // s.<word>
};
int categoryCount();
const Category& category(int i);

// A language the catalogue has books in: its code (l.<code>) and its name in English. The most books first.
struct Language {
  const char* code;
  const char* name;
};
int languageCount();
const Language& language(int i);
// -1: not one of them.
int languageIndex(const char* code);
// The language Find starts from: the reader's interface language (I18n's code: "EN", "DE", "PT" and "P2" for
// Portuguese, "NB" Norwegian, "CAV" Valencian...) when the catalogue has it; "" (all languages) when not.
const char* languageForInterface(const char* i18nCode);
// The English name of a code from a book page ("en" -> "English"); the code itself when it is not in the table.
const char* languageName(const char* code);

// ---- What the screens show ------------------------------------------------------------------------------------

// "Shelley, Mary Wollstonecraft" -> "Mary Wollstonecraft Shelley" (one comma: turned round; else as it is).
void displayName(const char* filed, char* out, size_t cap);
// "0.3 MB", "24.9 MB" (MB of a million bytes, one decimal; at least 0.1). sizeNumber(): the number alone ("0.3"),
// for the screens' own words around it.
void sizeLabel(uint64_t bytes, char* out, size_t cap);
void sizeNumber(uint64_t bytes, char* out, size_t cap);
// What has come of a download so far: "0.0" before the first 50 KB, as the number above after.
void progressNumber(uint64_t bytes, char* out, size_t cap);
// The edition a choice downloads: 0 text only, 1 with images. nullptr when there is none to download (copyrighted,
// not text, no EPUB, or over kMaxBookBytes).
const Edition* chosen(const Book& b, int choice);
bool downloadable(const Edition& e);
// A book to read: the catalogue's type is text (or not given).
bool isText(const Book& b);
// One of its editions can be downloaded (chosen() of either).
bool readable(const Book& b);
// The choice a page opens with: text only when there is one, else with images.
int firstChoice(const Book& b);
// The "1–5 / 25+" count of a list page.
void countLabel(char* out, size_t cap, int first, int perPage, int count, bool more);

// ---- The file on the card -------------------------------------------------------------------------------------

// "/books/Jane Austen - Pride and Prejudice.epub" (the OPDS browser's names: util/OpdsFilename.h, Author - Title),
// and with n > 1 the n-th name for the same book: "... Prejudice (2).epub". False: it does not fit cap.
bool bookPath(const char* folder, const char* author, const char* title, int n, char* out, size_t cap);

// ---- Already in the Library -----------------------------------------------------------------------------------

// A book as the Library's index keeps it, for the ✓: its title's fold and its author key (LibraryText.h), each
// hashed as the index holds them (the fold cut at CLIX_FOLD_BYTES on a UTF-8 boundary, the key at
// CLIX_AUTHOR_KEY_BYTES). Two books are the same when both hashes are (both authors unknown counts as the same).
struct Key {
  uint32_t title = 0;
  uint32_t author = 0;
};
uint32_t hashBytes(const char* s, size_t n);
Key keyOf(const char* title, const char* author);
Key keyOfIndexed(const char* fold, size_t foldLen, const char* authorKey, size_t authorKeyLen);
inline bool sameBook(const Key& a, const Key& b) { return a.title != 0 && a.title == b.title && a.author == b.author; }

}  // namespace cf::library::gutenberg
