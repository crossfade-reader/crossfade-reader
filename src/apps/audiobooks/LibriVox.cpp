#include "LibriVox.h"

#include <LibraryText.h>
#include <StreamingJsonParser.h>
#include <Utf8.h>
#include <strings.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace apps::audiobooks::librivox {

namespace {

void* (*g_alloc)(size_t) = &malloc;
void* (*g_grow)(void*, size_t) = &realloc;
void (*g_release)(void*) = &free;

// 7a-19: url_iarchive too (its archive.org item: the list's covers); LibriVox says it only with extended=1, which
// fields still cuts to these (about 80 bytes more a book).
constexpr const char* kListFields = "%7Bid,title,authors,totaltimesecs,language,url_librivox,url_iarchive%7D";
constexpr const char* kBookFields =
    "%7Bid,title,description,authors,totaltimesecs,url_iarchive,url_librivox,language,genres,sections%7D";
constexpr int64_t kLatestDays = 30;

bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool isAlnum(const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// n bytes of s into out (cap), cut on a UTF-8 boundary.
void copyCut(char* out, const size_t cap, const char* s, size_t n) {
  if (!cap) return;
  if (n >= cap) n = static_cast<size_t>(utf8SafeTruncateBuffer(s, static_cast<int>(cap - 1)));
  memcpy(out, s, n);
  out[n] = '\0';
}
void copyCut(char* out, const size_t cap, const char* s) { copyCut(out, cap, s ? s : "", s ? strlen(s) : 0); }

// Runs of white space as one space, none at either end (in place).
void squeeze(char* s) {
  char* w = s;
  bool space = false;
  for (const char* r = s; *r; r++) {
    if (isSpace(*r)) {
      space = w != s;
      continue;
    }
    if (space) *w++ = ' ';
    space = false;
    *w++ = *r;
  }
  *w = '\0';
}

bool startsNoCase(const char* s, const char* prefix) { return strncasecmp(s, prefix, strlen(prefix)) == 0; }

uint32_t fnv(const char* s, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) {
    h ^= static_cast<uint8_t>(s[i]);
    h *= 16777619u;
  }
  return h;
}

// Appends to out (cap) at n; false when it does not fit.
bool put(char* out, const size_t cap, size_t& n, const char* s) {
  const size_t len = strlen(s);
  if (n + len >= cap) return false;
  memcpy(out + n, s, len + 1);
  n += len;
  return true;
}
bool putEncoded(char* out, const size_t cap, size_t& n, const char* s) {
  if (n >= cap) return false;
  if (!urlEncode(s, out + n, cap - n)) return false;
  n += strlen(out + n);
  return true;
}

// The archive.org item named in an address: ".../details/<item>" or ".../compress/<item>/..." or ".../download/
// <item>/...".
void itemOf(const char* url, char* out, const size_t cap) {
  out[0] = '\0';
  const char* marks[] = {"/details/", "/compress/", "/download/"};
  for (const char* m : marks) {
    const char* p = strstr(url, m);
    if (!p) continue;
    p += strlen(m);
    size_t n = 0;
    while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != '&') n++;
    copyCut(out, cap, p, n);
    return;
  }
}

struct Genre {
  const char* name;
  int parent;
};

// 146 genres
constexpr Genre kGenres[] = {
    {"Children's Fiction", -1},
    {"Action & Adventure", 0},
    {"Animals & Nature", 0},
    {"Myths, Legends & Fairy Tales", 0},
    {"Family", 0},
    {"General", 0},
    {"Historical", 0},
    {"Poetry", 0},
    {"Religion", 0},
    {"School", 0},
    {"Short works", 0},
    {"Children's Non-fiction", -1},
    {"Arts", 11},
    {"General", 11},
    {"Reference", 11},
    {"Religion", 11},
    {"Science", 11},
    {"History", 11},
    {"Biography", 11},
    {"Action & Adventure Fiction", -1},
    {"Classics (Greek & Latin Antiquity)", -1},
    {"Crime & Mystery Fiction", -1},
    {"Detective Fiction", 21},
    {"Culture & Heritage Fiction", -1},
    {"Dramatic Readings", -1},
    {"Epistolary Fiction", -1},
    {"Travel Fiction", -1},
    {"Family Life", -1},
    {"Fantastic Fiction", -1},
    {"Myths, Legends & Fairy Tales", 28},
    {"Horror & Supernatural Fiction", 28},
    {"Gothic Fiction", 28},
    {"Science Fiction", 28},
    {"Fantasy Fiction", 28},
    {"Fictional Biographies & Memoirs", -1},
    {"General Fiction", -1},
    {"Published before 1800", 35},
    {"Published 1800 -1900", 35},
    {"Published 1900 onward", 35},
    {"Historical Fiction", -1},
    {"Humorous Fiction", -1},
    {"Literary Fiction", -1},
    {"Nature & Animal Fiction", -1},
    {"Nautical & Marine Fiction", -1},
    {"Plays", -1},
    {"Comedy", 44},
    {"Satire", 45},
    {"Drama", 44},
    {"Tragedy", 47},
    {"Romance", 44},
    {"Poetry", -1},
    {"Anthologies", 50},
    {"Single author", 50},
    {"Ballads", 50},
    {"Elegies & Odes", 50},
    {"Epics", 50},
    {"Free Verse", 50},
    {"Lyric", 50},
    {"Narratives", 50},
    {"Sonnets", 50},
    {"Multi-version (Weekly and Fortnightly poetry)", 50},
    {"Religious Fiction", -1},
    {"Christian Fiction", 61},
    {"Romance", -1},
    {"Sagas", -1},
    {"Satire", -1},
    {"Short Stories", -1},
    {"Anthologies", 66},
    {"Single Author Collections", 66},
    {"Sports Fiction", -1},
    {"Suspense, Espionage, Political & Thrillers", -1},
    {"War & Military Fiction", -1},
    {"Westerns", -1},
    {"*Non-fiction", -1},
    {"War & Military", 73},
    {"Animals", 73},
    {"Art, Design & Architecture", 73},
    {"Bibles", 73},
    {"American Standard Version", 77},
    {"World English Bible", 77},
    {"King James Version", 77},
    {"Weymouth New Testament", 77},
    {"Douay-Rheims Version", 77},
    {"Young's Literal Translation", 77},
    {"Biography & Autobiography", 73},
    {"Memoirs", 84},
    {"Business & Economics", 73},
    {"Crafts & Hobbies", 73},
    {"Education", 73},
    {"Language learning", 88},
    {"Essays & Short Works", 73},
    {"Family & Relationships", 73},
    {"Health & Fitness", 73},
    {"History", 73},
    {"Antiquity", 93},
    {"Middle Ages/Middle History", 93},
    {"Early Modern", 93},
    {"Modern (19th C)", 93},
    {"Modern (20th C)", 93},
    {"House & Home", 73},
    {"Cooking", 99},
    {"Gardening", 99},
    {"Humor", 73},
    {"Law", 73},
    {"Literary Collections", 73},
    {"Essays", 104},
    {"Short non-fiction", 104},
    {"Letters", 104},
    {"Literary Criticism", 73},
    {"Mathematics", 73},
    {"Medical", 73},
    {"Music", 73},
    {"Nature", 73},
    {"Performing Arts", 73},
    {"Philosophy", 73},
    {"Ancient", 114},
    {"Medieval", 114},
    {"Early Modern", 114},
    {"Modern", 114},
    {"Contemporary", 114},
    {"Atheism & Agnosticism", 114},
    {"Political Science", 73},
    {"Psychology", 73},
    {"Reference", 73},
    {"Religion", 73},
    {"Christianity - Commentary", 124},
    {"Christianity - Biographies", 124},
    {"Christianity - Other", 124},
    {"Other religions", 124},
    {"Science", 73},
    {"Astronomy, Physics & Mechanics", 129},
    {"Chemistry", 129},
    {"Earth Sciences", 129},
    {"Life Sciences", 129},
    {"Self-Help", 73},
    {"Social Science (Culture & Anthropology)", 73},
    {"Sports & Recreation", 73},
    {"Games", 136},
    {"Technology & Engineering", 73},
    {"Transportation", 138},
    {"Travel & Geography", 73},
    {"Exploration", 140},
    {"True Crime", 73},
    {"Writing & Linguistics", 73},
    {"Asian Antiquity", -1},
    {"Periodicals & Magazines", -1},
};
// 107 languages
constexpr const char* kLanguages[] = {
    "English",
    "French",
    "German",
    "Italian",
    "Spanish",
    "Acehnese",
    "Afrikaans",
    "Aleut",
    "Ancient Greek",
    "Arabic",
    "Assamese",
    "Balinese",
    "Belarusian",
    "Bengali",
    "Bisaya/Cebuano",
    "Braj",
    "Buginese",
    "Bulgarian",
    "Cantonese Chinese",
    "Catalan",
    "Chinese",
    "Church Slavonic",
    "Croatian",
    "Czech",
    "Danish",
    "Dholuo/Luo",
    "Dutch",
    "Esperanto",
    "Faroese",
    "Finnish",
    "Friulano",
    "Galician",
    "Gamilaraay",
    "Garo",
    "Gascon/Occitan",
    "Greek",
    "Hebrew",
    "Hindi",
    "Hungarian",
    "Icelandic",
    "Iloko",
    "Indonesian",
    "Interlingua",
    "Irish",
    "Iroquoian",
    "Japanese",
    "Javanese",
    "Kapampangan",
    "Khasi",
    "Korean",
    "Kurdish",
    "Latin",
    "Latvian",
    "Lithuanian",
    "Low German",
    "Luxembourgish",
    "Macedonian",
    "Malay",
    "Maltese",
    "Maori",
    "Marathi",
    "Mayan Languages",
    "Middle English",
    "Minangkabau",
    "Multilingual",
    "Nahuatl",
    "Neapolitan-Calabrian",
    "Nepali",
    "North American Indian (undetermined dialect)",
    "Norwegian",
    "Nynorsk",
    "Occitan",
    "Old English",
    "Old Javanese",
    "Old Norse",
    "Old Sundanese",
    "Old Tupi",
    "Oriya",
    "Other/Uncoded",
    "Palatine German",
    "Persian/Farsi",
    "Polish",
    "Portuguese",
    "Rajasthani",
    "Romanian",
    "Russian",
    "Sanskrit",
    "Scottish Gaelic",
    "Serbian",
    "Slovak",
    "Slovenian",
    "Sundanese",
    "Swahili",
    "Swedish",
    "Tagalog",
    "Tamil",
    "Telugu",
    "Thai",
    "Turkish",
    "Ukrainian",
    "Urdu",
    "Vietnamese",
    "Volapük",
    "Walloon",
    "Welsh",
    "Western Frisian",
    "Yiddish",
};

constexpr int kGenreCount = sizeof(kGenres) / sizeof(kGenres[0]);
constexpr int kLanguageCount = sizeof(kLanguages) / sizeof(kLanguages[0]);

// MARC codes archive.org files LibriVox's main languages under (its language field is not consistent: both are asked
// for).
struct Marc {
  const char* name;
  const char* code;
};
constexpr Marc kMarc[] = {{"English", "eng"},  {"French", "fre"},    {"German", "ger"},     {"Italian", "ita"},
                          {"Spanish", "spa"},  {"Dutch", "dut"},     {"Portuguese", "por"}, {"Russian", "rus"},
                          {"Polish", "pol"},   {"Swedish", "swe"},   {"Danish", "dan"},     {"Finnish", "fin"},
                          {"Japanese", "jpn"}, {"Chinese", "chi"},   {"Latin", "lat"},      {"Greek", "gre"},
                          {"Hebrew", "heb"},   {"Hungarian", "hun"}, {"Czech", "cze"},      {"Ukrainian", "ukr"},
                          {"Tagalog", "tgl"},  {"Esperanto", "epo"}};

// The interface languages (lib/I18n) LibriVox has books in.
struct UiLanguage {
  const char* ui;
  const char* name;
};
constexpr UiLanguage kUi[] = {
    {"EN", "English"},    {"AR", "Arabic"},    {"BG", "Bulgarian"}, {"CA", "Catalan"},       {"CS", "Czech"},
    {"DA", "Danish"},     {"DE", "German"},    {"ES", "Spanish"},   {"FA", "Persian/Farsi"}, {"FI", "Finnish"},
    {"FR", "French"},     {"HE", "Hebrew"},    {"HU", "Hungarian"}, {"ID", "Indonesian"},    {"IT", "Italian"},
    {"LT", "Lithuanian"}, {"NB", "Norwegian"}, {"NL", "Dutch"},     {"PL", "Polish"},        {"PT", "Portuguese"},
    {"P2", "Portuguese"}, {"RO", "Romanian"},  {"RU", "Russian"},   {"SK", "Slovak"},        {"SI", "Slovenian"},
    {"SV", "Swedish"},    {"TR", "Turkish"},   {"UK", "Ukrainian"}, {"VI", "Vietnamese"},    {"BE", "Belarusian"}};

}  // namespace

void setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*)) {
  g_alloc = alloc;
  g_grow = grow;
  g_release = release;
}

// ---- Lists ------------------------------------------------------------------------------------------------------

BookList::~BookList() { g_release(items_); }

void BookList::clear() {
  count_ = 0;
  more_ = false;
  nextOffset_ = 0;
}

Entry* BookList::add() {
  if (count_ >= kMaxEntries) return nullptr;
  if (count_ == capacity_) {
    const int grown = capacity_ + kPage;
    void* p = g_grow(items_, sizeof(Entry) * static_cast<size_t>(grown));
    if (!p) return nullptr;
    items_ = static_cast<Entry*>(p);
    capacity_ = grown;
  }
  Entry* e = new (&items_[count_++]) Entry();
  return e;
}

// ---- Addresses --------------------------------------------------------------------------------------------------

bool urlEncode(const char* s, char* out, const size_t cap) {
  static const char kHex[] = "0123456789ABCDEF";
  size_t n = 0;
  for (; s && *s; s++) {
    const auto c = static_cast<unsigned char>(*s);
    const bool plain = isAlnum(static_cast<char>(c)) || c == '-' || c == '.' || c == '_' || c == '~';
    if (n + (plain ? 1 : 3) >= cap) {
      if (cap) out[0] = '\0';
      return false;
    }
    if (plain) {
      out[n++] = static_cast<char>(c);
    } else {
      out[n++] = '%';
      out[n++] = kHex[c >> 4];
      out[n++] = kHex[c & 15];
    }
  }
  if (n >= cap) return false;
  out[n] = '\0';
  return true;
}

void titlePrefix(const char* text, char* out, const size_t cap) {
  if (!cap) return;
  char buf[160];
  copyCut(buf, sizeof(buf), text);
  squeeze(buf);
  for (char* p = buf; *p; p++) *p = lower(*p);
  const char* s = buf;
  // A leading article: the catalogue keeps titles without one ("Count of Monte Cristo").
  for (const char* a : {"the ", "a ", "an "}) {
    if (strncmp(s, a, strlen(a)) == 0 && s[strlen(a)]) {
      s += strlen(a);
      break;
    }
  }
  copyCut(out, cap, s);
}

void surname(const char* text, char* out, const size_t cap) {
  if (!cap) return;
  char buf[96];
  copyCut(buf, sizeof(buf), text);
  squeeze(buf);
  // Trailing punctuation ("Dickens.") is not part of the name.
  size_t n = strlen(buf);
  while (n > 0 && (buf[n - 1] == '.' || buf[n - 1] == ',' || buf[n - 1] == ';')) buf[--n] = '\0';
  const char* last = strrchr(buf, ' ');
  const char* s = last ? last + 1 : buf;
  copyCut(out, cap, s);
  for (char* p = out; *p; p++) *p = lower(*p);
}

bool listUrl(const Ask& a, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  size_t n = 0;
  char buf[24];
  if (a.kind == Kind::Popular) {
    // Keyless advanced search over LibriVox's collection, most downloaded first; items with a running time are books.
    std::string q = "collection:librivoxaudio AND runtime:[* TO *]";
    if (a.language && a.language[0]) {
      const char* code = nullptr;
      for (const Marc& m : kMarc) {
        if (strcmp(m.name, a.language) == 0) code = m.code;
      }
      q += " AND language:(";
      if (code) {
        q += code;
        q += " OR ";
      }
      q += "\"";
      q += a.language;
      q += "\")";
    }
    snprintf(buf, sizeof(buf), "%d", kPopularRows);
    const bool ok = put(out, cap, n, kArchive) && put(out, cap, n, "advancedsearch.php?q=") &&
                    putEncoded(out, cap, n, q.c_str()) &&
                    put(out, cap, n,
                        "&fl%5B%5D=identifier&fl%5B%5D=title&fl%5B%5D=creator&fl%5B%5D=runtime"
                        "&sort%5B%5D=downloads+desc&rows=") &&
                    put(out, cap, n, buf) && put(out, cap, n, "&page=1&output=json");
    if (!ok) out[0] = '\0';
    return ok;
  }
  char words[160];
  const char* key = nullptr;
  bool prefix = false;
  switch (a.kind) {
    case Kind::Title:
      titlePrefix(a.text, words, sizeof(words));
      key = "title";
      prefix = true;
      break;
    case Kind::Author:
      surname(a.text, words, sizeof(words));
      key = "author";
      break;
    case Kind::Genre:
      copyCut(words, sizeof(words), a.genre);
      key = "genre";
      break;
    case Kind::Latest:
      snprintf(words, sizeof(words), "%lld", static_cast<long long>(a.since));
      key = "since";
      break;
    case Kind::Popular:
      return false;
  }
  if (!words[0]) return false;
  snprintf(buf, sizeof(buf), "%d", a.offset > 0 ? a.offset : 0);
  bool ok = put(out, cap, n, kApi) && put(out, cap, n, "?format=json&extended=1&fields=") &&
            put(out, cap, n, kListFields) &&
            put(out, cap, n, "&limit=");
  char limit[8];
  snprintf(limit, sizeof(limit), "%d", kPage);
  ok = ok && put(out, cap, n, limit) && put(out, cap, n, "&offset=") && put(out, cap, n, buf) &&
       put(out, cap, n, "&") && put(out, cap, n, key) && put(out, cap, n, "=") &&
       (!prefix || put(out, cap, n, "%5E")) && putEncoded(out, cap, n, words);
  if (ok && a.kind == Kind::Latest) ok = put(out, cap, n, "&sort_order=desc");
  if (!ok) out[0] = '\0';
  return ok;
}

bool bookUrl(const uint32_t id, char* out, const size_t cap) {
  if (!id) return false;
  const int n = snprintf(out, cap, "%s?format=json&extended=1&fields=%s&id=%lu", kApi, kBookFields,
                         static_cast<unsigned long>(id));
  return n > 0 && static_cast<size_t>(n) < cap;
}

bool lookupUrl(const char* title, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  // The title's first words: up to the first mark that versions of it write differently (", or the Whale", "(version
  // 3)"). The answer names each book's item, so the one wanted is picked from it.
  char words[160];
  titlePrefix(title, words, sizeof(words));
  size_t k = 0;
  while (words[k] &&
         (isAlnum(words[k]) || words[k] == ' ' || words[k] == '\'' || static_cast<unsigned char>(words[k]) >= 0x80)) {
    k++;
  }
  words[k] = '\0';
  squeeze(words);
  if (!words[0]) return false;
  size_t n = 0;
  const bool ok = put(out, cap, n, kApi) && put(out, cap, n, "?format=json&fields=%7Bid,url_zip_file%7D&limit=50") &&
                  put(out, cap, n, "&title=%5E") && putEncoded(out, cap, n, words);
  if (!ok) out[0] = '\0';
  return ok;
}

bool directUrl(const char* in, char* out, const size_t cap) {
  if (!in || !cap) return false;
  static const char* const kWww[] = {"https://www.archive.org/", "http://www.archive.org/"};
  for (const char* www : kWww) {
    const size_t len = strlen(www);
    if (strncasecmp(in, www, len) == 0) return snprintf(out, cap, "%s%s", kArchive, in + len) < static_cast<int>(cap);
  }
  return snprintf(out, cap, "%s", in) < static_cast<int>(cap);
}

bool coverUrl(const char* item, char* out, const size_t cap) {
  if (!item || !item[0] || !cap) return false;
  size_t n = 0;
  out[0] = '\0';
  const bool ok = put(out, cap, n, kArchive) && put(out, cap, n, "services/img/") && putEncoded(out, cap, n, item);
  if (!ok) out[0] = '\0';
  return ok;
}

int64_t latestSince(const int64_t now, const int64_t floor) {
  const int64_t base = now > 0 ? now : floor;
  return base > kLatestDays * 86400 ? base - kLatestDays * 86400 : 0;
}

// ---- Books ------------------------------------------------------------------------------------------------------

Book::~Book() { g_release(chapters_); }

void Book::clear() {
  id = 0;
  seconds = 0;
  title[0] = author[0] = narrator[0] = language[0] = genre[0] = item[0] = about[0] = '\0';
  readers = 0;
  count_ = 0;
  tooMany_ = false;
}

Chapter* Book::addChapter() {
  if (count_ >= kMaxChapters) {
    tooMany_ = true;
    return nullptr;
  }
  if (count_ == capacity_) {
    const int grown = capacity_ ? capacity_ * 2 : 32;
    void* p = g_grow(chapters_, sizeof(Chapter) * static_cast<size_t>(grown));
    if (!p) {
      tooMany_ = true;  // not all of it could be held: not offered
      return nullptr;
    }
    chapters_ = static_cast<Chapter*>(p);
    capacity_ = grown;
  }
  return new (&chapters_[count_++]) Chapter();
}

// ---- Reading ----------------------------------------------------------------------------------------------------

// The parser's events, with where they are: the open containers and the keys that led into them.
struct Reader::Impl {
  static constexpr int kDepth = 12;
  struct Frame {
    bool array;
    char key[24];
  };

  Reader& r;
  Answer kind;
  BookList* list = nullptr;
  Book* book = nullptr;
  const char* language = "";
  const char* item = "";
  StreamingJsonParser parser;
  Frame frames[kDepth] = {};
  int depth = 0;
  bool deep = false;  // deeper than kDepth: nothing there is read
  int deepBy = 0;
  char key[24] = {};
  bool started = false;  // the root opened
  bool ended = false;    // and closed
  bool broken = false;   // a bracket that closes what is not open (the parser does not check them)
  bool sawList = false;  // "books" or "docs"
  // The entry or book being read.
  Entry* entry = nullptr;
  char entryLang[32] = {};
  char url[kUrlBytes] = {};  // url_librivox
  char zip[kUrlBytes] = {};  // url_zip_file (a lookup)
  uint32_t entryId = 0;
  char first[48] = {};
  char last[64] = {};
  int authorIndex = 0;
  char creator[kAuthorBytes] = {};
  bool creatorSet = false;
  // A book's section and reader.
  Chapter* chapter = nullptr;
  bool chapterUrlTooLong = false;
  char readerName[kAuthorBytes] = {};
  char firstReader[kAuthorBytes] = {};
  bool genreSet = false;

  Impl(Reader& owner, const Answer k) : r(owner), kind(k), parser(callbacks()) {}

  JsonCallbacks callbacks() {
    JsonCallbacks cb{};
    cb.ctx = this;
    cb.onKey = [](void* c, const char* s, size_t n) { static_cast<Impl*>(c)->onKey(s, n); };
    cb.onString = [](void* c, const char* s, size_t n) { static_cast<Impl*>(c)->value(s, n, true); };
    cb.onStringPrefix = [](void* c, const char* s, size_t n) { static_cast<Impl*>(c)->value(s, n, true); };
    cb.onNumber = [](void* c, const char* s, size_t n) { static_cast<Impl*>(c)->value(s, n, false); };
    cb.onBool = [](void* c, bool) { static_cast<Impl*>(c)->key[0] = '\0'; };
    cb.onNull = [](void* c) { static_cast<Impl*>(c)->key[0] = '\0'; };
    cb.onObjectStart = [](void* c) { static_cast<Impl*>(c)->open(false); };
    cb.onObjectEnd = [](void* c) { static_cast<Impl*>(c)->close(false); };
    cb.onArrayStart = [](void* c) { static_cast<Impl*>(c)->open(true); };
    cb.onArrayEnd = [](void* c) { static_cast<Impl*>(c)->close(true); };
    return cb;
  }

  void onKey(const char* s, const size_t n) { copyCut(key, sizeof(key), s, n); }

  // The key of the container at depth d (1 = the root).
  const char* keyAt(const int d) const { return d >= 1 && d <= depth ? frames[d - 1].key : ""; }
  bool is(const int d, const char* k) const { return d >= 1 && d <= depth && strcmp(frames[d - 1].key, k) == 0; }

  bool listKind() const { return kind == Answer::List || kind == Answer::Lookup || kind == Answer::Book; }
  // A LibriVox book object: root { "books": [ {here} ] }.
  bool inBookObject() const { return listKind() && depth >= 3 && is(2, "books") && frames[1].array; }
  // archive.org: root { "response": { "docs": [ {here} ] } }.
  bool inDoc() const { return kind == Answer::Popular && depth >= 4 && is(2, "response") && is(3, "docs"); }

  void open(const bool array) {
    if (deep || depth >= kDepth) {
      deep = true;
      deepBy++;
      key[0] = '\0';
      return;
    }
    Frame& f = frames[depth++];
    f.array = array;
    copyCut(f.key, sizeof(f.key), key);
    key[0] = '\0';
    if (depth == 1) started = true;
    if ((depth == 2 && array && strcmp(f.key, "books") == 0 && listKind()) ||
        (depth == 3 && array && strcmp(f.key, "docs") == 0 && kind == Answer::Popular)) {
      sawList = true;
    }
    if (depth == 3 && !array && inBookObject()) beginEntry();
    if (depth == 4 && !array && inDoc()) beginEntry();
    if (kind == Answer::Book && depth == 5 && !array && inBookObject() && is(4, "sections")) beginSection();
    if (kind == Answer::Book && depth == 7 && !array && inBookObject() && is(4, "sections") && is(6, "readers")) {
      readerName[0] = '\0';
    }
  }

  void close(const bool array) {
    if (deep) {
      if (--deepBy == 0) deep = false;
      return;
    }
    if (depth <= 0 || frames[depth - 1].array != array) {
      broken = true;
      return;
    }
    if (depth == 3 && !frames[2].array && inBookObject()) endEntry();
    if (depth == 4 && !frames[3].array && inDoc()) endEntry();
    if (kind == Answer::Book && depth == 5 && !frames[4].array && inBookObject() && is(4, "sections")) endSection();
    if (kind == Answer::Book && depth == 5 && !frames[4].array && inBookObject() && is(4, "authors")) authorIndex++;
    if (kind == Answer::Book && depth == 7 && inBookObject() && is(4, "sections") && is(6, "readers")) endReader();
    if ((kind == Answer::List || kind == Answer::Lookup) && depth == 5 && inBookObject() && is(4, "authors")) {
      authorIndex++;
    }
    depth--;
    if (depth == 0 && started) ended = true;
  }

  void beginEntry() {
    entryLang[0] = url[0] = zip[0] = first[0] = last[0] = creator[0] = '\0';
    entryId = 0;
    authorIndex = 0;
    creatorSet = false;
    entry = nullptr;
    if (kind == Answer::List || kind == Answer::Popular) {
      r.seen_++;
      entry = list->add();
    } else if (kind == Answer::Book && book->id == 0) {
      book->clear();
      genreSet = false;
      firstReader[0] = '\0';
    }
  }

  void endEntry() {
    if (kind == Answer::Lookup) {
      char got[kItemBytes];
      itemOf(zip, got, sizeof(got));
      if (!r.foundId_ && entryId && got[0] && strcmp(got, item) == 0) r.foundId_ = entryId;
      return;
    }
    if (kind == Answer::Book) {
      if (book->id == 0) book->id = entryId;
      char shown[kTitleBytes];
      restoreArticle(book->title, url, shown, sizeof(shown));
      copyCut(book->title, sizeof(book->title), shown);
      authorName(book->author, sizeof(book->author));
      if (book->readers == 1) {
        copyCut(book->narrator, sizeof(book->narrator), firstReader);
      } else {
        book->narrator[0] = '\0';
      }
      return;
    }
    if (!entry) return;
    if (kind == Answer::Popular) {
      char t[kTitleBytes];
      itemTitle(entry->title, creator, t, sizeof(t));
      copyCut(entry->title, sizeof(entry->title), t);
      copyCut(entry->author, sizeof(entry->author), creator);
      if (entry->seconds == 0 || !entry->item[0] || !entry->title[0]) {
        list->pop();
        entry = nullptr;
        return;
      }
    } else {
      entry->id = entryId;
      char shown[kTitleBytes];
      restoreArticle(entry->title, url, shown, sizeof(shown));
      copyCut(entry->title, sizeof(entry->title), shown);
      authorName(entry->author, sizeof(entry->author));
      // Projects not finished have no length (and no audio); the reader's language only.
      const bool wanted =
          entry->id != 0 && entry->seconds > 0 && entry->title[0] && (!language[0] || strcmp(entryLang, language) == 0);
      if (!wanted) {
        list->pop();
        entry = nullptr;
        return;
      }
    }
    r.added_++;
    entry = nullptr;
  }

  // "first_name last_name" of the first author.
  void authorName(char* out, const size_t cap) const {
    char both[kAuthorBytes + 64];
    snprintf(both, sizeof(both), "%s %s", first, last);
    squeeze(both);
    copyCut(out, cap, both);
  }

  void beginSection() {
    chapter = book->addChapter();
    chapterUrlTooLong = false;
  }

  void endSection() {
    if (!chapter) return;
    // A section with no audio (or an address too long to keep) cannot be downloaded: the book is not offered.
    if (!chapter->url[0] || chapterUrlTooLong) book->tooMany_ = true;
    chapter = nullptr;
  }

  void endReader() {
    if (!readerName[0]) return;
    if (!firstReader[0]) readerNameOf(readerName, firstReader, sizeof(firstReader));
  }

  static void readerNameOf(const char* s, char* out, const size_t cap) { librivox::readerName(s, out, cap); }

  void noteReader(const char* id, const size_t n) {
    const uint32_t h = fnv(id, n);
    for (int i = 0; i < book->readers && i < Book::kMaxReaders; i++) {
      if (book->readerIds_[i] == h) return;
    }
    if (book->readers < Book::kMaxReaders) book->readerIds_[book->readers] = h;
    book->readers++;
  }

  static uint32_t number(const char* s, const size_t n) {
    uint32_t v = 0;
    for (size_t i = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + static_cast<uint32_t>(s[i] - '0');
    return v;
  }

  void value(const char* s, const size_t n, const bool str) {
    char k[sizeof(key)];
    memcpy(k, key, sizeof(k));
    key[0] = '\0';
    if (deep) return;
    // LibriVox's answer when nothing matched: {"error":"Audiobooks could not be found"}.
    if (depth == 1 && strcmp(k, "error") == 0 && listKind()) {
      if (n >= 15 && strstr(std::string(s, n).c_str(), "could not be found")) {
        r.notFound_ = true;
      } else {
        copyCut(r.error_, sizeof(r.error_), s, n);
      }
      return;
    }
    if (kind == Answer::Popular) {
      popularValue(k, s, n);
      return;
    }
    if (!inBookObject()) return;
    if (depth == 3) {
      bookValue(k, s, n, str);
    } else if (depth == 5 && is(4, "authors") && authorIndex == 0) {
      if (strcmp(k, "first_name") == 0) copyCut(first, sizeof(first), s, n);
      if (strcmp(k, "last_name") == 0) copyCut(last, sizeof(last), s, n);
    } else if (kind == Answer::Book && depth == 5 && is(4, "genres") && !genreSet && strcmp(k, "name") == 0) {
      copyCut(book->genre, sizeof(book->genre), s, n);
      genreSet = true;
    } else if (kind == Answer::Book && depth == 5 && is(4, "sections") && chapter) {
      if (strcmp(k, "title") == 0) {
        std::string t(s, n);
        char plain[kChapterTitleBytes * 2];
        plainText(t.c_str(), plain, sizeof(plain));
        copyCut(chapter->title, sizeof(chapter->title), plain);
      } else if (strcmp(k, "listen_url") == 0) {
        if (n >= sizeof(chapter->url)) {
          chapterUrlTooLong = true;
        } else {
          copyCut(chapter->url, sizeof(chapter->url), s, n);
        }
      } else if (strcmp(k, "playtime") == 0) {
        chapter->seconds = number(s, n);
      }
    } else if (kind == Answer::Book && depth == 7 && is(4, "sections") && is(6, "readers")) {
      if (strcmp(k, "reader_id") == 0) noteReader(s, n);
      if (strcmp(k, "display_name") == 0) copyCut(readerName, sizeof(readerName), s, n);
    }
  }

  void bookValue(const char* k, const char* s, const size_t n, const bool str) {
    (void)str;
    if (strcmp(k, "id") == 0) {
      entryId = number(s, n);
    } else if (strcmp(k, "url_librivox") == 0) {
      copyCut(url, sizeof(url), s, n);
    } else if (strcmp(k, "url_zip_file") == 0) {
      copyCut(zip, sizeof(zip), s, n);
    } else if (kind == Answer::Book) {
      if (strcmp(k, "title") == 0) copyCut(book->title, sizeof(book->title), s, n);
      if (strcmp(k, "totaltimesecs") == 0) book->seconds = number(s, n);
      if (strcmp(k, "language") == 0) copyCut(book->language, sizeof(book->language), s, n);
      if (strcmp(k, "url_iarchive") == 0) {
        std::string u(s, n);
        itemOf(u.c_str(), book->item, sizeof(book->item));
      }
      if (strcmp(k, "description") == 0) {
        std::string html(s, n);
        plainText(html.c_str(), book->about, sizeof(book->about));
      }
    } else if (entry) {
      if (strcmp(k, "title") == 0) copyCut(entry->title, sizeof(entry->title), s, n);
      if (strcmp(k, "totaltimesecs") == 0) entry->seconds = number(s, n);
      if (strcmp(k, "language") == 0) copyCut(entryLang, sizeof(entryLang), s, n);
      if (strcmp(k, "url_iarchive") == 0) {  // 7a-19: the row's cover
        std::string u(s, n);
        itemOf(u.c_str(), entry->item, sizeof(entry->item));
      }
    }
  }

  void popularValue(const char* k, const char* s, const size_t n) {
    if (!inDoc() || !entry) return;
    // A field is a string, or (creator, language, title now and then) an array of them: the first one.
    const bool inArray = depth == 5 && frames[4].array;
    if (depth != 4 && !inArray) return;
    const char* field = inArray ? keyAt(5) : k;
    if (strcmp(field, "identifier") == 0 && !entry->item[0]) copyCut(entry->item, sizeof(entry->item), s, n);
    if (strcmp(field, "title") == 0 && !entry->title[0]) copyCut(entry->title, sizeof(entry->title), s, n);
    if (strcmp(field, "creator") == 0 && !creatorSet) {
      copyCut(creator, sizeof(creator), s, n);
      creatorSet = true;
    }
    if (strcmp(field, "runtime") == 0 && !entry->seconds) {
      std::string t(s, n);
      entry->seconds = runtimeSeconds(t.c_str());
    }
  }
};

Reader::Reader(BookList* list, const char* language) {
  void* mem = g_alloc(sizeof(Impl));
  if (!mem) return;
  impl_ = new (mem) Impl(*this, Answer::List);
  impl_->list = list;
  impl_->language = language ? language : "";
}

Reader::Reader(BookList* list, Answer) {
  void* mem = g_alloc(sizeof(Impl));
  if (!mem) return;
  impl_ = new (mem) Impl(*this, Answer::Popular);
  impl_->list = list;
}

Reader::Reader(Book* book) {
  void* mem = g_alloc(sizeof(Impl));
  if (!mem) return;
  impl_ = new (mem) Impl(*this, Answer::Book);
  impl_->book = book;
  book->clear();
}

Reader::Reader(const char* item) {
  void* mem = g_alloc(sizeof(Impl));
  if (!mem) return;
  impl_ = new (mem) Impl(*this, Answer::Lookup);
  impl_->item = item ? item : "";
}

Reader::~Reader() {
  if (!impl_) return;
  impl_->~Impl();
  g_release(impl_);
}

bool Reader::feed(const char* data, const size_t len) {
  if (!impl_) {
    snprintf(error_, sizeof(error_), "no memory");
    return false;
  }
  impl_->parser.feed(data, len);
  if (impl_->parser.hasError() || impl_->broken) {
    if (!error_[0]) snprintf(error_, sizeof(error_), "broken JSON");
    return false;
  }
  return true;
}

bool Reader::finish() {
  if (!impl_) return false;
  if (impl_->parser.hasError() || impl_->broken) return false;
  if (!impl_->ended) {
    if (!error_[0]) snprintf(error_, sizeof(error_), impl_->started ? "cut short" : "not JSON");
    return false;
  }
  switch (impl_->kind) {
    case Answer::List:
    case Answer::Popular:
      if (!impl_->sawList && !notFound_) {
        if (!error_[0]) snprintf(error_, sizeof(error_), "no list in it");
        return false;
      }
      return true;
    case Answer::Book:
      if (impl_->book->id == 0) {
        if (!error_[0]) snprintf(error_, sizeof(error_), notFound_ ? "not found" : "no book in it");
        return false;
      }
      return true;
    case Answer::Lookup:
      return impl_->sawList || notFound_;
  }
  return false;
}

// ---- Text -------------------------------------------------------------------------------------------------------

void restoreArticle(const char* title, const char* urlLibrivox, char* out, const size_t cap) {
  copyCut(out, cap, title);
  if (!title || !title[0] || !urlLibrivox) return;
  const char* p = strstr(urlLibrivox, "librivox.org/");
  if (!p) return;
  p += strlen("librivox.org/");
  struct Art {
    const char* slug;
    const char* word;
  };
  const Art arts[] = {{"the-", "The "}, {"a-", "A "}, {"an-", "An "}};
  for (const Art& a : arts) {
    if (strncmp(p, a.slug, strlen(a.slug)) != 0) continue;
    // Already there ("The Pickwick Papers" in both).
    if (startsNoCase(title, a.word)) return;
    const char* rest = p + strlen(a.slug);
    // The title's first word as the address writes it.
    size_t i = 0;
    size_t k = 0;
    while (title[i] && !isAlnum(title[i])) i++;
    while (title[i] && isAlnum(title[i])) {
      if (lower(title[i]) != rest[k]) return;
      i++;
      k++;
    }
    if (k == 0 || (rest[k] != '-' && rest[k] != '/' && rest[k] != '\0')) return;
    char joined[kTitleBytes + 8];
    snprintf(joined, sizeof(joined), "%s%s", a.word, title);
    copyCut(out, cap, joined);
    return;
  }
}

namespace {

void putCodepoint(const uint32_t cp, char* out, const size_t cap, size_t& n) {
  char b[4];
  int len = 0;
  if (cp < 0x80) {
    b[len++] = static_cast<char>(cp);
  } else if (cp < 0x800) {
    b[len++] = static_cast<char>(0xC0 | (cp >> 6));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    b[len++] = static_cast<char>(0xE0 | (cp >> 12));
    b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x110000) {
    b[len++] = static_cast<char>(0xF0 | (cp >> 18));
    b[len++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  }
  if (n + static_cast<size_t>(len) >= cap) return;
  memcpy(out + n, b, static_cast<size_t>(len));
  n += static_cast<size_t>(len);
}

}  // namespace

void plainText(const char* html, char* out, const size_t cap) {
  if (!cap) return;
  size_t n = 0;
  const char* p = html ? html : "";
  const auto space = [&]() {
    if (n > 0 && out[n - 1] != ' ' && n + 1 < cap) out[n++] = ' ';
  };
  while (*p && n + 1 < cap) {
    const char c = *p;
    if (c == '<') {
      const char* end = strchr(p, '>');
      if (!end) break;  // a tag cut off at the end: dropped
      // A line break or a block's edge reads as a space between the words on either side; an inline tag (<em>,
      // <a>) is nothing ("<em>First Impressions</em>, but").
      const char* name = p + 1;
      if (*name == '/') name++;
      size_t len = 0;
      while (name + len < end && isAlnum(name[len])) len++;
      const std::string tag(name, len);
      static const char* const kBlocks[] = {"br", "p",  "div", "li", "ul", "ol", "tr",         "td",
                                            "h1", "h2", "h3",  "h4", "h5", "h6", "blockquote", "hr"};
      for (const char* b : kBlocks) {
        if (strcasecmp(tag.c_str(), b) == 0) space();
      }
      p = end + 1;
      continue;
    }
    if (c == '&') {
      const char* semi = strchr(p, ';');
      if (semi && semi - p <= 10) {
        const std::string ent(p + 1, static_cast<size_t>(semi - p - 1));
        uint32_t cp = 0;
        if (ent == "amp") cp = '&';
        if (ent == "lt") cp = '<';
        if (ent == "gt") cp = '>';
        if (ent == "quot") cp = '"';
        if (ent == "apos") cp = '\'';
        if (ent == "nbsp") cp = ' ';
        if (ent == "rsquo") cp = 0x2019;
        if (ent == "lsquo") cp = 0x2018;
        if (ent == "rdquo") cp = 0x201D;
        if (ent == "ldquo") cp = 0x201C;
        if (ent == "mdash") cp = 0x2014;
        if (ent == "ndash") cp = 0x2013;
        if (!ent.empty() && ent[0] == '#') {
          const bool hex = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X');
          cp = static_cast<uint32_t>(strtoul(ent.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10));
        }
        if (cp == ' ') {
          space();
          p = semi + 1;
          continue;
        }
        if (cp) {
          putCodepoint(cp, out, cap, n);
          p = semi + 1;
          continue;
        }
      }
    }
    if (isSpace(c)) {
      space();
      p++;
      continue;
    }
    // A no-break space (C2 A0) is a space too.
    if (static_cast<unsigned char>(c) == 0xC2 && static_cast<unsigned char>(p[1]) == 0xA0) {
      space();
      p += 2;
      continue;
    }
    out[n++] = c;
    p++;
  }
  while (n > 0 && out[n - 1] == ' ') n--;
  n = static_cast<size_t>(utf8SafeTruncateBuffer(out, static_cast<int>(n)));
  out[n] = '\0';
  // A leading space (a tag first) is not kept.
  if (out[0] == ' ') memmove(out, out + 1, n);
}

void readerName(const char* displayName, char* out, const size_t cap) {
  copyCut(out, cap, displayName);
  squeeze(out);
  size_t n = strlen(out);
  // "Name (1974-2021)": the dates go.
  if (n > 0 && out[n - 1] == ')') {
    char* open = strrchr(out, '(');
    if (open) {
      bool dates = true;
      bool digit = false;
      for (const char* q = open + 1; q < out + n - 1; q++) {
        if (*q >= '0' && *q <= '9') {
          digit = true;
        } else if (*q != '-' && *q != ' ' && *q != '?') {
          dates = false;
        }
      }
      if (dates && digit) {
        *open = '\0';
        squeeze(out);
      }
    }
  }
}

uint32_t runtimeSeconds(const char* s) {
  uint32_t parts[3] = {};
  int count = 0;
  bool digits = false;
  for (const char* p = s ? s : ""; *p; p++) {
    if (*p >= '0' && *p <= '9') {
      if (count == 0) count = 1;
      parts[count - 1] = parts[count - 1] * 10 + static_cast<uint32_t>(*p - '0');
      digits = true;
    } else if ((*p == ':' || *p == '.') && digits) {
      if (count >= 3) return 0;
      count++;
      digits = false;
    } else if (*p != ' ') {
      return 0;
    }
  }
  if (count == 3) return parts[0] * 3600 + parts[1] * 60 + parts[2];
  if (count == 2) return parts[0] * 60 + parts[1];
  return 0;
}

void itemTitle(const char* title, const char* creator, char* out, const size_t cap) {
  copyCut(out, cap, title);
  char* by = strstr(out, ", by ");
  if (by && (!creator || !creator[0] || strncasecmp(by + 5, creator, strlen(creator)) == 0 || strlen(by) < 48)) {
    *by = '\0';
  }
  squeeze(out);
}

void sizeText(const uint64_t bytes, char* out, const size_t cap) {
  // Decimal units, as the card's own size is given.
  const uint64_t mb = (bytes + 500000) / 1000000;
  if (mb >= 1000) {
    const unsigned tenths = static_cast<unsigned>((bytes + 50000000) / 100000000);
    snprintf(out, cap, "%u.%u GB", tenths / 10, tenths % 10);
  } else {
    snprintf(out, cap, "%u MB", static_cast<unsigned>(mb ? mb : 1));
  }
}

// ---- On the card --------------------------------------------------------------------------------------------------

namespace {

// What a FAT card or a computer refuses in a name, as spaces; white space as one; no dots or spaces at either end.
void cleanName(const char* s, char* out, const size_t cap) {
  if (!cap) return;
  size_t n = 0;
  for (const char* p = s ? s : ""; *p && n + 1 < cap; p++) {
    const auto c = static_cast<unsigned char>(*p);
    const bool bad = c < 0x20 || c == 0x7F || strchr("/\\:*?\"<>|", static_cast<char>(c)) != nullptr;
    out[n++] = bad ? ' ' : static_cast<char>(c);
  }
  out[n] = '\0';
  squeeze(out);
  size_t start = 0;
  while (out[start] == '.' || out[start] == ' ') start++;
  if (start) memmove(out, out + start, strlen(out + start) + 1);
  n = strlen(out);
  while (n > 0 && (out[n - 1] == '.' || out[n - 1] == ' ')) out[--n] = '\0';
}

// Cut to at most max bytes on a UTF-8 boundary, then no dots or spaces at the end.
void cutName(char* s, const size_t max) {
  size_t n = strlen(s);
  if (n > max) n = static_cast<size_t>(utf8SafeTruncateBuffer(s, static_cast<int>(max)));
  s[n] = '\0';
  while (n > 0 && (s[n - 1] == '.' || s[n - 1] == ' ')) s[--n] = '\0';
}

// A field of the chapter list: no tab or line end inside it.
std::string field(const char* s) {
  std::string out = s ? s : "";
  for (char& c : out) {
    if (c == '\t' || c == '\n' || c == '\r') c = ' ';
  }
  return out;
}

}  // namespace

void folderName(const char* author, const char* title, const uint32_t id, const int n, char* out, const size_t cap) {
  if (!cap) return;
  char a[kAuthorBytes * 2];
  char t[kTitleBytes * 2];
  cleanName(author, a, sizeof(a));
  cleanName(title, t, sizeof(t));
  char both[sizeof(a) + sizeof(t) + 4];
  if (a[0] && t[0]) {
    snprintf(both, sizeof(both), "%s - %s", a, t);
  } else {
    snprintf(both, sizeof(both), "%s", t[0] ? t : a);
  }
  if (!both[0]) snprintf(both, sizeof(both), "LibriVox %lu", static_cast<unsigned long>(id));
  char suffix[12] = "";
  if (n > 1) snprintf(suffix, sizeof(suffix), " (%d)", n);
  const size_t room = (cap - 1 < kFolderBytes ? cap - 1 : kFolderBytes) - strlen(suffix);
  cutName(both, room);
  snprintf(out, cap, "%s%s", both, suffix);
}

void chapterFile(const int index, const int count, const char* title, char* out, const size_t cap) {
  if (!cap) return;
  int width = 2;
  for (int c = count; c >= 100; c /= 10) width++;
  char num[12];
  snprintf(num, sizeof(num), "%0*d", width, index + 1);
  char t[kChapterTitleBytes * 2];
  cleanName(title, t, sizeof(t));
  const size_t limit = cap - 1 < kFileBytes ? cap - 1 : kFileBytes;
  const size_t fixed = strlen(num) + strlen(" - ") + strlen(".mp3");
  if (t[0] && limit > fixed + 1) {
    cutName(t, limit - fixed);
  } else {
    t[0] = '\0';
  }
  if (t[0]) {
    snprintf(out, cap, "%s - %s.mp3", num, t);
  } else {
    snprintf(out, cap, "%s.mp3", num);
  }
}

std::string chapterList(const Book& book) {
  std::string out = "CrossFade book 1\n";
  out += "title\t" + field(book.title) + "\n";
  if (book.author[0]) out += "author\t" + field(book.author) + "\n";
  if (book.narrator[0]) out += "narrator\t" + field(book.narrator) + "\n";
  char id[16];
  snprintf(id, sizeof(id), "%lu", static_cast<unsigned long>(book.id));
  out += std::string("librivox\t") + id + "\n";
  char cover[kUrlBytes];
  if (coverUrl(book.item, cover, sizeof(cover))) out += "cover\t" + field(cover) + "\n";
  char file[kFileBytes + 1];
  char ms[16];
  for (int i = 0; i < book.chapterCount(); i++) {
    const Chapter& c = book.chapter(i);
    chapterFile(i, book.chapterCount(), c.title, file, sizeof(file));
    snprintf(ms, sizeof(ms), "%lu", static_cast<unsigned long>(c.seconds) * 1000ul);
    out += "chapter\t" + field(file) + "\t" + ms + "\t" + field(c.title) + "\t" + field(c.url) + "\n";
  }
  return out;
}

uint64_t ownedKey(const char* title, const char* author) {
  std::string t = ::library::fold(title ? title : "");
  for (const char* a : {"the ", "a ", "an "}) {
    if (t.compare(0, strlen(a), a) == 0 && t.size() > strlen(a)) {
      t.erase(0, strlen(a));
      break;
    }
  }
  // Punctuation folds to spaces: none of them count.
  std::string compact;
  for (const char c : t) {
    if (c != ' ' && c != '\'') compact += c;
  }
  if (compact.empty()) return 0;
  const std::string a = ::library::authorKey(author ? author : "");
  return (static_cast<uint64_t>(fnv(compact.data(), compact.size())) << 32) | fnv(a.data(), a.size());
}

// ---- Built-in lists -----------------------------------------------------------------------------------------------

int genreCount() { return kGenreCount; }
const char* genreName(const int i) { return i >= 0 && i < kGenreCount ? kGenres[i].name : ""; }
const char* genreShown(const int i) {
  const char* n = genreName(i);
  return n[0] == '*' ? n + 1 : n;
}
int genreParent(const int i) { return i >= 0 && i < kGenreCount ? kGenres[i].parent : -1; }

namespace {

bool under(int i, const int top) {
  while (i >= 0) {
    if (i == top) return true;
    i = kGenres[i].parent;
  }
  return false;
}

// A top-level genre's place among them A to Z (worked out when asked: no table of it is kept in RAM).
int topRank(const int i) {
  int rank = 0;
  for (int j = 0; j < kGenreCount; j++) {
    if (kGenres[j].parent < 0 && strcasecmp(genreShown(j), genreShown(i)) < 0) rank++;
  }
  return rank;
}

}  // namespace

int topGenreCount() {
  int n = 0;
  for (int i = 0; i < kGenreCount; i++) n += kGenres[i].parent < 0;
  return n;
}

int topGenre(const int k) {
  for (int i = 0; i < kGenreCount; i++) {
    if (kGenres[i].parent < 0 && topRank(i) == k) return i;
  }
  return -1;
}

int familyCount(const int top) {
  int n = 0;
  for (int i = 0; i < kGenreCount; i++) {
    if (under(i, top)) n++;
  }
  return n;
}

int familyMember(const int top, const int k) {
  int n = 0;
  for (int i = 0; i < kGenreCount; i++) {
    if (!under(i, top)) continue;
    if (n == k) return i;
    n++;
  }
  return -1;
}

int languageCount() { return kLanguageCount; }
const char* language(const int i) { return i >= 0 && i < kLanguageCount ? kLanguages[i] : ""; }
int languageIndex(const char* name) {
  for (int i = 0; name && i < kLanguageCount; i++) {
    if (strcmp(kLanguages[i], name) == 0) return i;
  }
  return -1;
}

const char* languageForUi(const char* uiCode) {
  for (const UiLanguage& u : kUi) {
    if (uiCode && strcasecmp(u.ui, uiCode) == 0) return u.name;
  }
  return "English";
}

}  // namespace apps::audiobooks::librivox
