#pragma once

#include <cstddef>
#include <cstdint>

// Podcasts' Find (7a-14): a podcast directory's lists, read from its answers. Apple's directory is the one in this
// build (keyless: search, the top charts of a country and of a category, a show by its id); the questions are built
// and the answers read here, so another directory (gpodder.net as a fallback) would be a second Source beside it.
// What is kept of a show is what the Find screens draw and what Subscribe saves. The answers are read where they lie
// (radio/RadioJson.h): no tree is built. Pure: no Arduino, host-tested in test/podcast_find.
namespace audio::podcast::dir {

// A show as a directory lists it.
struct Found {
  uint64_t id = 0;        // the directory's own number for it (Apple's collection id), 0 unknown
  uint16_t episodes = 0;  // 0 unknown
  bool explicitShow = false;
  char name[96] = {};
  char author[64] = {};
  char genre[40] = {};
  char feedUrl[512] = {};  // "" when the list did not give it (the charts): a lookup by id gives it
  char artwork[256] = {};  // the picture's address as the directory gave it (artworkAt() makes the size wanted)
};

// What is kept of a show's description from a list that gives one (Apple's category charts).
constexpr size_t kAboutBytes = 1000;
constexpr int kMaxFound = 25;

// The shows of one answer, in its order. Its memory is taken once, PSRAM first (psram::alloc), and kept.
class FoundList {
 public:
  explicit FoundList(const int capacity = kMaxFound) : capacity_(capacity) {}
  ~FoundList();
  FoundList(const FoundList&) = delete;
  FoundList& operator=(const FoundList&) = delete;
  bool reserve();
  void clear() { count_ = 0; }
  int count() const { return count_; }
  const Found& at(const int i) const { return items_[i]; }
  Found& at(const int i) { return items_[i]; }
  // A new show at the end; nullptr when the list is full or has no memory. pop(): the last one taken back.
  Found* add();
  void pop();
  // The show's description from the list ("" when it gave none).
  const char* about(int i) const;
  void setAbout(int i, const char* text);

 private:
  Found* items_ = nullptr;
  char (*about_)[kAboutBytes] = nullptr;  // taken with the first description
  int capacity_;
  int count_ = 0;
};

// One of the directory's categories (Apple's 19 for podcasts). The names are the directory's own, in English (the
// screens show their own words for them).
struct Category {
  int id;
  const char* name;
};
int categoryCount();
const Category& category(int i);

// A country whose charts the directory has: its two letters (lower case, as the addresses want them) and its name in
// English. Sorted by name.
struct Country {
  const char* code;
  const char* name;
};
int countryCount();
const Country& country(int i);
// -1: not one of them.
int countryIndex(const char* code);
// The country the charts start from: the one the reader's language is mostly spoken in (code: I18n's language code,
// "EN", "DE", "PT" for Brazilian Portuguese, "P2" for European); "us" for a language with no country of its own here.
const char* countryForLanguage(const char* languageCode);

// What kind of answer is read.
enum class Answer : uint8_t {
  Search,    // a search, or a lookup by id: shows with their feed's address
  Top,       // a country's top shows (no feed address: looked up by id when one is opened)
  Category,  // a category's top shows (no feed address; a description each)
};

// A directory: how to ask it and how to read what it answers. Every address is built into out (cap bytes); false when
// it does not fit.
struct Source {
  const char* name;
  bool (*search)(const char* text, const char* country, int limit, char* out, size_t cap);
  bool (*top)(const char* country, int limit, char* out, size_t cap);
  bool (*categoryTop)(const char* country, int category, int limit, char* out, size_t cap);
  bool (*lookup)(uint64_t id, const char* country, char* out, size_t cap);
  // The shows in an answer, added to `out`. -1: not an answer of this kind at all (cut short before its list began,
  // an error page, garbage); else how many were added. Shows with no name, and (Search) with no feed address, are
  // left out. An answer cut short keeps the shows before the cut.
  int (*read)(Answer kind, const char* body, size_t length, FoundList& out);
};
const Source& apple();

// The picture's address at size x size pixels, JPEG, over plain http (Apple's picture server answers it, and a picture
// is not worth a secure connection's two seconds beside the earbuds). An address that does not end in Apple's size
// part ("/100x100bb.png") is given as it is. False: none, or it does not fit.
bool artworkAt(const char* artwork, int size, char* out, size_t cap);

// The same feed: the two addresses differ at most in http / https, the host's case, a leading "www." and a trailing
// '/'.
bool sameFeed(const char* a, const char* b);
// The same show's name: case and the spaces around it aside (ASCII letters only; other letters as they are).
bool sameName(const char* a, const char* b);

// `text` as it goes in an address's query (UTF-8 bytes as %XX; letters, digits and - _ . ~ as they are).
bool urlEncode(const char* text, char* out, size_t cap);
// A line for the screens: tabs and line ends become spaces, runs of spaces one, none at the ends; cut to cap on a
// UTF-8 boundary.
void cleanText(const char* in, char* out, size_t cap);
// A 32-bit hash of the text (FNV-1a), for file names.
uint32_t hashText(const char* s);

}  // namespace audio::podcast::dir
