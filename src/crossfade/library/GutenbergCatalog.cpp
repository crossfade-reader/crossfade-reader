#include "GutenbergCatalog.h"

#include <LibraryText.h>
#include <Utf8.h>
#include <expat.h>
#include <strings.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "util/OpdsFilename.h"

namespace cf::library::gutenberg {

namespace {

void* (*g_alloc)(size_t) = &malloc;
void* (*g_grow)(void*, size_t) = &realloc;
void (*g_release)(void*) = &free;

void* xmlAlloc(const size_t n) { return g_alloc(n); }
void* xmlGrow(void* p, const size_t n) { return g_grow(p, n); }
void xmlFree(void* p) { g_release(p); }

// The index keeps a title's fold and an author key at most this long (LibraryFormat.h CLIX_FOLD_BYTES,
// CLIX_AUTHOR_KEY_BYTES; the Library's own files are not included here to keep this file free of the card).
constexpr size_t kFoldBytes = 96;
constexpr size_t kAuthorKeyBytes = 12;

bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// n bytes of s into out (cap), cut on a UTF-8 boundary.
void copyCut(char* out, const size_t cap, const char* s, size_t n) {
  if (!cap) return;
  if (n >= cap) n = static_cast<size_t>(utf8SafeTruncateBuffer(s, static_cast<int>(cap - 1)));
  memcpy(out, s, n);
  out[n] = '\0';
}

// The element's own name: "dcterms:language" -> "language".
const char* local(const char* name) {
  const char* colon = strrchr(name, ':');
  return colon ? colon + 1 : name;
}

const char* attr(const char** attrs, const char* key) {
  for (int i = 0; attrs && attrs[i]; i += 2) {
    if (strcmp(attrs[i], key) == 0) return attrs[i + 1];
  }
  return nullptr;
}

bool hasNoCase(const char* s, const char* part) { return s && strcasestr(s, part) != nullptr; }

// "/ebooks/1342.opds" (or the whole address, or with a query after it): 1342. 0: not a book's page.
uint32_t bookIdOf(const char* s) {
  if (!s) return 0;
  const char* p = strstr(s, "/ebooks/");
  if (!p) return 0;
  p += 8;
  if (!isdigit(static_cast<unsigned char>(*p))) return 0;
  uint64_t id = 0;
  while (isdigit(static_cast<unsigned char>(*p))) {
    id = id * 10 + static_cast<uint64_t>(*p - '0');
    if (id > 0xFFFFFFFFull) return 0;
    p++;
  }
  if (strncmp(p, ".opds", 5) != 0) return 0;
  p += 5;
  if (*p != '\0' && *p != '?' && *p != '/' && *p != '#') return 0;
  return static_cast<uint32_t>(id);
}

// "urn:gutenberg:84:2" -> 84.
uint32_t urnIdOf(const char* s) {
  if (!s || strncmp(s, "urn:gutenberg:", 14) != 0) return 0;
  return static_cast<uint32_t>(strtoul(s + 14, nullptr, 10));
}

// "/ebooks/author/61.opds" -> 61.
uint32_t authorIdOf(const char* s) {
  const char* p = s ? strstr(s, "/ebooks/author/") : nullptr;
  if (!p) return 0;
  p += 15;
  if (!isdigit(static_cast<unsigned char>(*p))) return 0;
  char* end = nullptr;
  const unsigned long id = strtoul(p, &end, 10);
  return end && strncmp(end, ".opds", 5) == 0 ? static_cast<uint32_t>(id) : 0;
}

uint64_t numberOf(const char* s) {
  if (!s || !isdigit(static_cast<unsigned char>(*s))) return 0;
  return strtoull(s, nullptr, 10);
}

// FNV-1a over n bytes.
uint32_t fnv(const char* s, const size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) {
    h ^= static_cast<uint8_t>(s[i]);
    h *= 16777619u;
  }
  return h;
}

// A list entry's thumbnail that is the catalogue's loudspeaker icon (its sound recordings), a 22 x 22 PNG as a
// data: address: its length and FNV-1a (seen in every answer saved, 2026-12-14 to 2026-12-20).
constexpr size_t kSoundIconBytes = 1878;
constexpr uint32_t kSoundIconHash = 0x7f3473a6u;

bool soundIcon(const char* href) {
  const size_t n = strlen(href);
  return n == kSoundIconBytes && fnv(href, n) == kSoundIconHash;
}

constexpr Category kCategories[] = {
    {"Best Books Ever", 13, nullptr},
    {"Harvard Classics", 40, nullptr},
    {"Classics of Literature", 649, nullptr},
    {"Adventure", 644, nullptr},
    {"Crime, Thrillers & Mystery", 640, nullptr},
    {"Detective Fiction", 30, nullptr},
    {"Science Fiction & Fantasy", 638, nullptr},
    {"Romance", 639, nullptr},
    {"Historical Novels", 635, nullptr},
    {"Short Stories", 634, nullptr},
    {"Children & Young Adults", 636, nullptr},
    {"Gothic Fiction", 39, nullptr},
    // No shelf of these was seen in the catalogue's answers: their subject word, most downloaded first.
    {"Poetry", 0, "poetry"},
    {"History", 0, "history"},
    {"Philosophy & Ethics", 691, nullptr},
    {"Politics", 694, nullptr},
};

// Roughly by how many books the catalogue has in each (its language pages, December 2026).
constexpr Language kLanguages[] = {
    {"en", "English"},   {"fr", "French"},    {"fi", "Finnish"},   {"de", "German"},      {"nl", "Dutch"},
    {"it", "Italian"},   {"es", "Spanish"},   {"pt", "Portuguese"}, {"zh", "Chinese"},    {"el", "Greek"},
    {"sv", "Swedish"},   {"hu", "Hungarian"}, {"eo", "Esperanto"}, {"la", "Latin"},       {"da", "Danish"},
    {"tl", "Tagalog"},   {"ca", "Catalan"},   {"pl", "Polish"},    {"ja", "Japanese"},    {"no", "Norwegian"},
    {"cs", "Czech"},     {"ru", "Russian"},   {"cy", "Welsh"},     {"is", "Icelandic"},   {"ga", "Irish"},
    {"gl", "Galician"},  {"he", "Hebrew"},    {"ro", "Romanian"},  {"af", "Afrikaans"},   {"fy", "Frisian"},
    {"oc", "Occitan"},   {"bg", "Bulgarian"}, {"sr", "Serbian"},   {"sl", "Slovenian"},   {"et", "Estonian"},
    {"lt", "Lithuanian"}, {"sk", "Slovak"},   {"ko", "Korean"},    {"ar", "Arabic"},      {"yi", "Yiddish"},
};

}  // namespace

void setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*)) {
  g_alloc = alloc;
  g_grow = grow;
  g_release = release;
}

// ---- BookList -------------------------------------------------------------------------------------------------

BookList::~BookList() { clear(); }

void BookList::clear() {
  if (items_) g_release(items_);
  items_ = nullptr;
  count_ = capacity_ = 0;
  next_[0] = '\0';
}

Entry* BookList::add() {
  if (count_ >= kMaxEntries) return nullptr;
  if (count_ == capacity_) {
    const int want = capacity_ + kPageEntries > kMaxEntries ? kMaxEntries : capacity_ + kPageEntries;
    void* p = g_grow(items_, sizeof(Entry) * static_cast<size_t>(want));
    if (!p) return nullptr;
    items_ = static_cast<Entry*>(p);
    capacity_ = want;
  }
  Entry* e = &items_[count_++];
  *e = Entry{};
  return e;
}

int BookList::removeId(const uint32_t id) {
  int first = -1;
  int kept = 0;
  for (int i = 0; i < count_; i++) {
    if (items_[i].id == id) {
      if (first < 0) first = i;
      continue;
    }
    if (kept != i) items_[kept] = items_[i];
    kept++;
  }
  count_ = kept;
  return first;
}

void BookList::setNext(const char* url) {
  // A full list asks for no more (more()): kMaxEntries is what one list keeps.
  if (!url || !siteUrl(url, next_, sizeof(next_))) next_[0] = '\0';
}

// ---- FeedReader -----------------------------------------------------------------------------------------------

FeedReader::FeedReader(BookList* list) : list_(list) { setup(); }
FeedReader::FeedReader(Book* book) : book_(book) { setup(); }

void FeedReader::setup() {
  static const XML_Memory_Handling_Suite kSuite = {&xmlAlloc, &xmlGrow, &xmlFree};
  // No namespace processing: "dcterms:language" is matched by its own name (local()).
  XML_Parser p = XML_ParserCreate_MM("UTF-8", &kSuite, nullptr);
  parser_ = p;
  if (!p) {
    broken_ = true;
    error_ = "out of memory";
    return;
  }
  XML_SetUserData(p, this);
  XML_SetElementHandler(p, &FeedReader::onStart, &FeedReader::onEnd);
  XML_SetCharacterDataHandler(p, &FeedReader::onText);
  // A new list's next page is the one this answer names (none when it names none).
  if (list_) list_->setNext(nullptr);
}

FeedReader::~FeedReader() {
  if (parser_) XML_ParserFree(static_cast<XML_Parser>(parser_));
}

bool FeedReader::feed(const char* data, const size_t len) {
  if (broken_) return false;
  if (XML_Parse(static_cast<XML_Parser>(parser_), data, static_cast<int>(len), 0) != XML_STATUS_OK) {
    broken_ = true;
    error_ = XML_ErrorString(XML_GetErrorCode(static_cast<XML_Parser>(parser_)));
    return false;
  }
  return true;
}

bool FeedReader::finish() {
  if (broken_) return false;
  if (XML_Parse(static_cast<XML_Parser>(parser_), "", 0, 1) != XML_STATUS_OK) {
    broken_ = true;
    error_ = XML_ErrorString(XML_GetErrorCode(static_cast<XML_Parser>(parser_)));
    return false;
  }
  if (!sawFeed_) {
    error_ = "not an Atom feed";
    return false;
  }
  return true;
}

void FeedReader::onStart(void* self, const char* name, const char** attrs) {
  static_cast<FeedReader*>(self)->start(name, attrs);
}
void FeedReader::onEnd(void* self, const char* name) { static_cast<FeedReader*>(self)->end(name); }
void FeedReader::onText(void* self, const char* s, const int len) { static_cast<FeedReader*>(self)->text(s, len); }

void FeedReader::start(const char* fullName, const char** attrs) {
  depth_++;
  const char* name = local(fullName);
  if (depth_ == 1) {
    sawFeed_ = strcmp(name, "feed") == 0;
    return;
  }
  if (!sawFeed_) return;
  if (field_ == Field::Para) {
    // Inside a paragraph of a book's description: a line break is a space, a link's words are words.
    if (strcmp(name, "br") == 0) bufSpace_ = bufLen_ > 0;
    return;
  }
  if (field_ != Field::None) return;
  if (strcmp(name, "entry") == 0 && entryDepth_ < 0 && depth_ == 2) {
    entryDepth_ = depth_;
    entries_++;
    cur_ = Entry{};
    curLinkId_ = 0;
    curSound_ = false;
    return;
  }
  if (strcmp(name, "link") == 0) {
    link(attrs);
    return;
  }
  if (entryDepth_ < 0) return;
  const int inEntry = depth_ - entryDepth_;
  const auto begin = [&](const Field f) {
    field_ = f;
    fieldDepth_ = depth_;
    bufLen_ = 0;
    bufSpace_ = false;
  };
  if (inEntry == 1) {
    if (strcmp(name, "id") == 0) {
      begin(Field::Id);
    } else if (strcmp(name, "title") == 0) {
      begin(Field::Title);
    } else if (strcmp(name, "content") == 0) {
      contentDepth_ = depth_;
      // A list's entry has the author as plain text; a book's has XHTML paragraphs (read one by one below).
      const char* type = attr(attrs, "type");
      if (!type || strcmp(type, "xhtml") != 0) begin(Field::Content);
    } else if (strcmp(name, "rights") == 0) {
      begin(Field::Rights);
    } else if (strcmp(name, "language") == 0) {
      begin(Field::Language);
    } else if (strcmp(name, "author") == 0) {
      authorDepth_ = depth_;
    } else if (strcmp(name, "category") == 0 && book_ && entries_ == 1) {
      const char* scheme = attr(attrs, "scheme");
      const char* term = attr(attrs, "term");
      // Its type: Text when any of them says so.
      if (scheme && term && strstr(scheme, "DCMIType") && term[0] && (!book_->type[0] || strcmp(term, "Text") == 0)) {
        copyCut(book_->type, sizeof(book_->type), term, strlen(term));
        return;
      }
      // The plain subjects ("Science fiction"), not the subdivided ones ("Monsters -- Fiction").
      if (scheme && term && strstr(scheme, "LCSH") && !strstr(term, " -- ") && term[0]) {
        for (auto& s : book_->subjects) {
          if (strcmp(s, term) == 0) break;
          if (!s[0]) {
            copyCut(s, sizeof(s), term, strlen(term));
            break;
          }
        }
      }
    }
    return;
  }
  if (inEntry == 2 && authorDepth_ >= 0 && strcmp(name, "name") == 0) {
    begin(Field::Name);
    return;
  }
  if (contentDepth_ >= 0 && strcmp(name, "p") == 0 && book_) begin(Field::Para);
}

void FeedReader::link(const char** attrs) {
  const char* rel = attr(attrs, "rel");
  const char* href = attr(attrs, "href");
  if (!rel || !href) return;
  // A data: address (each list entry's 1.8 KB thumbnail) is looked at only for the loudspeaker; never kept.
  if (strncmp(href, "data:", 5) == 0) {
    if (list_ && entryDepth_ >= 0 && strcmp(rel, "http://opds-spec.org/image/thumbnail") == 0 && soundIcon(href)) {
      curSound_ = true;
    }
    return;
  }
  if (entryDepth_ < 0) {
    if (list_ && strcmp(rel, "next") == 0) list_->setNext(href);
    return;
  }
  if (list_) {
    if (strcmp(rel, "subsection") == 0) curLinkId_ = bookIdOf(href);
    return;
  }
  if (!book_) return;
  const char* type = attr(attrs, "type");
  if (strstr(rel, "opds-spec.org/acquisition") && type && strcmp(type, "application/epub+zip") == 0) {
    // Each edition's first EPUB: the one without images is named so (.noimages); else the entries' order says.
    Edition* e = hasNoCase(href, ".noimages")                   ? &book_->text
                 : hasNoCase(href, ".images") || entries_ >= 2 ? &book_->images
                                                                : &book_->text;
    if (!e->url[0] && siteUrl(href, e->url, sizeof(e->url))) e->bytes = numberOf(attr(attrs, "length"));
    return;
  }
  if (strcmp(rel, "http://opds-spec.org/image") == 0 && !book_->cover[0]) {
    siteUrl(href, book_->cover, sizeof(book_->cover));
    return;
  }
  if (strcmp(rel, "related") == 0 && !book_->authorId) book_->authorId = authorIdOf(href);
}

void FeedReader::text(const char* s, const int len) {
  if (field_ == Field::None) return;
  const size_t cap = field_ == Field::Para ? sizeof(buf_) : field_ == Field::Title ? kTitleBytes : 256;
  for (int i = 0; i < len; i++) {
    const char c = s[i];
    if (isSpace(c)) {
      bufSpace_ = bufLen_ > 0;
      continue;
    }
    if (bufSpace_) {
      if (bufLen_ + 1 >= cap) return;
      buf_[bufLen_++] = ' ';
      bufSpace_ = false;
    }
    if (bufLen_ + 1 >= cap) return;
    buf_[bufLen_++] = c;
  }
}

void FeedReader::end(const char* fullName) {
  const char* name = local(fullName);
  if (field_ != Field::None && depth_ == fieldDepth_) {
    const Field f = field_;
    field_ = Field::None;
    buf_[bufLen_] = '\0';
    // Cut on a UTF-8 boundary when the buffer filled up mid-character.
    bufLen_ = static_cast<size_t>(utf8SafeTruncateBuffer(buf_, static_cast<int>(bufLen_)));
    buf_[bufLen_] = '\0';
    switch (f) {
      case Field::Id:
        if (list_) cur_.id = bookIdOf(buf_);
        if (book_ && !book_->id) book_->id = urnIdOf(buf_) ? urnIdOf(buf_) : bookIdOf(buf_);
        break;
      case Field::Title:
        if (list_) copyCut(cur_.title, sizeof(cur_.title), buf_, bufLen_);
        if (book_ && !book_->title[0]) copyCut(book_->title, sizeof(book_->title), buf_, bufLen_);
        break;
      case Field::Content:
        if (list_) copyCut(cur_.author, sizeof(cur_.author), buf_, bufLen_);
        break;
      case Field::Rights:
        if (book_ && !book_->rights[0]) {
          copyCut(book_->rights, sizeof(book_->rights), buf_, bufLen_);
          // Conservative: anything that speaks of copyright and not of the public domain is not offered.
          book_->copyrighted = hasNoCase(buf_, "copyright") && !hasNoCase(buf_, "public domain");
        }
        break;
      case Field::Language:
        if (book_ && !book_->language[0]) copyCut(book_->language, sizeof(book_->language), buf_, bufLen_);
        break;
      case Field::Name:
        if (book_ && !book_->author[0]) copyCut(book_->author, sizeof(book_->author), buf_, bufLen_);
        break;
      case Field::Para:
        if (book_ && !book_->summary[0] && strncmp(buf_, "Summary:", 8) == 0) {
          const char* from = buf_ + 8;
          while (*from == ' ') from++;
          copyCut(book_->summary, sizeof(book_->summary), from, strlen(from));
        }
        break;
      case Field::None:
        break;
    }
  }
  if (depth_ == contentDepth_) contentDepth_ = -1;
  if (depth_ == authorDepth_) authorDepth_ = -1;
  if (depth_ == entryDepth_ && strcmp(name, "entry") == 0) {
    entryDepth_ = -1;
    entryEnd();
  }
  depth_--;
}

void FeedReader::entryEnd() {
  if (!list_) return;
  // Only books: the entries that lead to other lists ("Authors", "Subjects", "See also") are left out.
  const uint32_t id = cur_.id ? cur_.id : curLinkId_;
  if (!id || !cur_.title[0]) {
    skipped_++;
    return;
  }
  // Nothing to read: a sound recording, or a book whose page said it cannot be downloaded.
  bool hidden = curSound_;
  for (int i = 0; i < hiddenCount_ && !hidden; i++) hidden = hidden_[i] == id;
  if (hidden) {
    leftOut_++;
    return;
  }
  Entry* e = list_->add();
  if (!e) return;
  *e = cur_;
  e->id = id;
  added_++;
}

bool followOn(const FeedReader& reader, const BookList& list) {
  return reader.added() == 0 && reader.leftOut() > 0 && list.more();
}

// ---- Addresses ------------------------------------------------------------------------------------------------

bool queryEncode(const char* text, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  if (!text) return true;
  while (*text == ' ') text++;
  size_t end = strlen(text);
  while (end > 0 && text[end - 1] == ' ') end--;
  size_t n = 0;
  static constexpr char kHex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < end; i++) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      if (n + 1 >= cap) return false;
      out[n++] = static_cast<char>(c);
    } else if (c == ' ') {
      if (n + 1 >= cap) return false;
      out[n++] = '+';
    } else {
      if (n + 3 >= cap) return false;
      out[n++] = '%';
      out[n++] = kHex[c >> 4];
      out[n++] = kHex[c & 15];
    }
  }
  out[n] = '\0';
  return true;
}

bool siteUrl(const char* href, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  if (!href || !href[0]) return false;
  const char* path = nullptr;
  static constexpr const char* kHosts[] = {"https://www.gutenberg.org/", "http://www.gutenberg.org/",
                                           "//www.gutenberg.org/", "https://gutenberg.org/", "http://gutenberg.org/"};
  for (const char* h : kHosts) {
    const size_t n = strlen(h);
    if (strncasecmp(href, h, n) == 0) {
      path = href + n - 1;
      break;
    }
  }
  if (!path && href[0] == '/' && href[1] != '/') path = href;
  if (!path) return false;
  const int n = snprintf(out, cap, "%s%s", kSite, path);
  if (n < 0 || static_cast<size_t>(n) >= cap) {
    out[0] = '\0';
    return false;
  }
  return true;
}

bool listUrl(const ListAsk& a, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  const char* lang = a.language && a.language[0] ? a.language : nullptr;
  int n = -1;
  switch (a.kind) {
    case ListKind::Search: {
      char q[200];
      if (!queryEncode(a.text, q, sizeof(q)) || !q[0]) return false;
      n = lang ? snprintf(out, cap, "%s/ebooks/search.opds/?query=%s+l.%s", kSite, q, lang)
               : snprintf(out, cap, "%s/ebooks/search.opds/?query=%s", kSite, q);
      break;
    }
    case ListKind::Popular:
    case ListKind::Latest: {
      const char* order = a.kind == ListKind::Popular ? "downloads" : "release_date";
      n = lang ? snprintf(out, cap, "%s/ebooks/search.opds/?query=l.%s&sort_order=%s", kSite, lang, order)
               : snprintf(out, cap, "%s/ebooks/search.opds/?sort_order=%s", kSite, order);
      break;
    }
    case ListKind::Category: {
      if (a.category < 0 || a.category >= categoryCount()) return false;
      const Category& c = category(a.category);
      n = c.shelf > 0 ? snprintf(out, cap, "%s/ebooks/bookshelf/%d.opds", kSite, c.shelf)
                      : snprintf(out, cap, "%s/ebooks/search.opds/?query=s.%s&sort_order=downloads", kSite, c.word);
      break;
    }
    case ListKind::Author:
      if (!a.authorId) return false;
      n = snprintf(out, cap, "%s/ebooks/author/%lu.opds", kSite, static_cast<unsigned long>(a.authorId));
      break;
  }
  if (n < 0 || static_cast<size_t>(n) >= cap) {
    out[0] = '\0';
    return false;
  }
  return true;
}

bool bookUrl(const uint32_t id, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  if (!id) return false;
  const int n = snprintf(out, cap, "%s/ebooks/%lu.opds", kSite, static_cast<unsigned long>(id));
  if (n < 0 || static_cast<size_t>(n) >= cap) {
    out[0] = '\0';
    return false;
  }
  return true;
}

// ---- Tables ---------------------------------------------------------------------------------------------------

int categoryCount() { return static_cast<int>(sizeof(kCategories) / sizeof(kCategories[0])); }
const Category& category(const int i) { return kCategories[i < 0 ? 0 : i >= categoryCount() ? 0 : i]; }

int languageCount() { return static_cast<int>(sizeof(kLanguages) / sizeof(kLanguages[0])); }
const Language& language(const int i) { return kLanguages[i < 0 ? 0 : i >= languageCount() ? 0 : i]; }

int languageIndex(const char* code) {
  if (!code || !code[0]) return -1;
  for (int i = 0; i < languageCount(); i++) {
    if (strcasecmp(kLanguages[i].code, code) == 0) return i;
  }
  return -1;
}

const char* languageForInterface(const char* i18nCode) {
  if (!i18nCode || !i18nCode[0]) return "";
  // The interface's codes that are not the language's own two letters.
  struct Odd {
    const char* ui;
    const char* code;
  };
  static constexpr Odd kOdd[] = {{"NB", "no"}, {"PT", "pt"}, {"P2", "pt"}, {"CAV", "ca"}, {"SI", "sl"}};
  for (const Odd& o : kOdd) {
    if (strcmp(o.ui, i18nCode) == 0) return o.code;
  }
  if (strlen(i18nCode) != 2) return "";
  const int i = languageIndex(i18nCode);
  return i >= 0 ? kLanguages[i].code : "";
}

const char* languageName(const char* code) {
  const int i = languageIndex(code);
  return i >= 0 ? kLanguages[i].name : (code ? code : "");
}

// ---- What the screens show ------------------------------------------------------------------------------------

void displayName(const char* filed, char* out, const size_t cap) {
  if (!cap) return;
  out[0] = '\0';
  if (!filed) return;
  const char* comma = strchr(filed, ',');
  if (!comma || strchr(comma + 1, ',')) {
    copyCut(out, cap, filed, strlen(filed));
    return;
  }
  const char* first = comma + 1;
  while (*first == ' ') first++;
  size_t lastLen = static_cast<size_t>(comma - filed);
  while (lastLen > 0 && filed[lastLen - 1] == ' ') lastLen--;
  if (!*first || lastLen == 0) {
    copyCut(out, cap, filed, strlen(filed));
    return;
  }
  char both[2 * kAuthorBytes];
  const int n = snprintf(both, sizeof(both), "%s %.*s", first, static_cast<int>(lastLen), filed);
  copyCut(out, cap, both, n > 0 ? std::min(static_cast<size_t>(n), sizeof(both) - 1) : 0);
}

void sizeNumber(const uint64_t bytes, char* out, const size_t cap) {
  uint64_t tenths = (bytes + 50000) / 100000;
  if (tenths < 1) tenths = 1;
  snprintf(out, cap, "%llu.%llu", static_cast<unsigned long long>(tenths / 10),
           static_cast<unsigned long long>(tenths % 10));
}

void progressNumber(const uint64_t bytes, char* out, const size_t cap) {
  const uint64_t tenths = (bytes + 50000) / 100000;
  snprintf(out, cap, "%llu.%llu", static_cast<unsigned long long>(tenths / 10),
           static_cast<unsigned long long>(tenths % 10));
}

void sizeLabel(const uint64_t bytes, char* out, const size_t cap) {
  char n[24];
  sizeNumber(bytes, n, sizeof(n));
  snprintf(out, cap, "%s MB", n);
}

bool downloadable(const Edition& e) { return e.url[0] && e.bytes <= kMaxBookBytes; }

bool isText(const Book& b) { return !b.type[0] || strcmp(b.type, "Text") == 0; }

const Edition* chosen(const Book& b, const int choice) {
  if (b.copyrighted || !isText(b)) return nullptr;
  const Edition& e = choice == 1 ? b.images : b.text;
  return downloadable(e) ? &e : nullptr;
}

bool readable(const Book& b) { return chosen(b, 0) || chosen(b, 1); }

int firstChoice(const Book& b) { return b.text.url[0] || !b.images.url[0] ? 0 : 1; }

void countLabel(char* out, const size_t cap, const int first, const int perPage, const int count, const bool more) {
  if (!out || !cap) return;
  out[0] = '\0';
  if (count <= 0 || perPage <= 0 || first >= count) return;
  const int last = first + perPage < count ? first + perPage : count;
  snprintf(out, cap, "%d\xE2\x80\x93%d / %d%s", first + 1, last, count, more ? "+" : "");
}

// ---- The file on the card -------------------------------------------------------------------------------------

bool bookPath(const char* folder, const char* author, const char* title, const int n, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  std::string name = opdsBookFilename(author ? author : "", title ? title : "", OpdsFilenameFormat::AuthorTitle);
  if (n > 1) {
    const size_t dot = name.rfind(".epub");
    char suffix[16];
    snprintf(suffix, sizeof(suffix), " (%d)", n);
    name.insert(dot == std::string::npos ? name.size() : dot, suffix);
  }
  const int w = snprintf(out, cap, "%s/%s", folder && folder[0] ? folder : "", name.c_str());
  if (w < 0 || static_cast<size_t>(w) >= cap) {
    out[0] = '\0';
    return false;
  }
  return true;
}

// ---- Already in the Library -----------------------------------------------------------------------------------

uint32_t hashBytes(const char* s, const size_t n) { return fnv(s, n); }

Key keyOfIndexed(const char* fold, const size_t foldLen, const char* authorKey, const size_t authorKeyLen) {
  Key k;
  k.title = foldLen ? fnv(fold, foldLen) : 0;
  k.author = fnv(authorKey, authorKeyLen);
  return k;
}

Key keyOf(const char* title, const char* author) {
  // As the index builder makes them (LibraryBuilder.cpp): the title's fold cut on a UTF-8 boundary, an author
  // "Unknown" as none, the author key cut to its bytes.
  std::string folded = ::library::fold(title ? title : "");
  size_t foldLen = folded.size() < kFoldBytes ? folded.size() : kFoldBytes;
  foldLen = static_cast<size_t>(utf8SafeTruncateBuffer(folded.data(), static_cast<int>(foldLen)));
  std::string who = author ? author : "";
  if (!who.empty() && ::library::fold(who) == "unknown") who.clear();
  const std::string key = ::library::authorKey(who);
  const size_t keyLen = key.size() < kAuthorKeyBytes ? key.size() : kAuthorKeyBytes;
  return keyOfIndexed(folded.data(), foldLen, key.data(), keyLen);
}

}  // namespace cf::library::gutenberg
