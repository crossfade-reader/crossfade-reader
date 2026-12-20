#include "network/NetSession.h"
#include "CfFindBooks.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <PsramAlloc.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/audioui/ListKeys.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#include "radio/CardDownload.h"
#include "radio/RadioHandoff.h"
#include "radio/FastDownload.h"
#include "util/BookCacheUtils.h"
#include "util/ButtonNavigator.h"

namespace cf::library {

namespace pg = gutenberg;
namespace findnet = apps::podcasts::findnet;

namespace {

constexpr const char* kDir = "/.crosspoint/book-find";  // the covers' pictures (audio/CoverArt.cpp fits them whole)
constexpr const char* kLanguageFile = "/.crosspoint/book-find/language.txt";
constexpr const char* kHiddenFile = "/.crosspoint/book-find/hidden.txt";  // one book number a line
constexpr const char* kBooksFolder = "/books";
constexpr int kCoverFilesMax = 300;  // pictures kept before they are all let go (at most once a start)

// The mock-ups' measures (480 x 800, the firmware's Medium text); what holds text grows with the text size.
constexpr int kListGap = 25;          // from under the title to the first row (146 at 480 x 800)
constexpr int kCountFromBottom = 36;  // the count's baseline above the bottom edge (the Library's)
constexpr int kListFromBottom = 64;   // the rows end this far above it
constexpr int kFieldGap = 18;         // Search's field under the title, 52 high
constexpr int kFieldH = 52;
constexpr int kRowPad = 8;            // a book row: at least this above and below its text (the Library's)
constexpr int kIcon = 26;             // the menu's signs
constexpr int kCheck = 24;            // the ✓ of a book already in the Library
constexpr int kCoverW = 104;          // a book's page: its cover
constexpr int kCoverH = 148;
constexpr int kTitleStep = 40;        // a book's title: its lines
constexpr int kTitleLines = 3;
constexpr int kPageBottom = 24;       // the description stops this far above the bottom edge
constexpr int kTryAgainH = 48;

// The requests. A list page is about 60 KB (45 KB of it the thumbnails, passed over); a book's page 2 to 14 KB.
constexpr uint64_t kAnswerMax = 512 * 1024;
constexpr uint64_t kCoverMax = 150 * 1024;  // the audio apps' picture limit
constexpr uint32_t kProgressMs = 2500;      // the downloading button is drawn again at most this often
constexpr uint32_t kThumbRetryMs = 3000;    // a cover put off for the audio ring

// The category names, in GutenbergCatalog.cpp's order (category()).
constexpr StrId kCategoryNames[] = {
    StrId::STR_LIBFIND_CAT_BEST,     StrId::STR_LIBFIND_CAT_HARVARD,  StrId::STR_LIBFIND_CAT_CLASSICS,
    StrId::STR_LIBFIND_CAT_ADVENTURE, StrId::STR_LIBFIND_CAT_CRIME,   StrId::STR_LIBFIND_CAT_DETECTIVE,
    StrId::STR_LIBFIND_CAT_SF,       StrId::STR_LIBFIND_CAT_ROMANCE,  StrId::STR_LIBFIND_CAT_HISTORICAL,
    StrId::STR_LIBFIND_CAT_SHORT,    StrId::STR_LIBFIND_CAT_CHILDREN, StrId::STR_LIBFIND_CAT_GOTHIC,
    StrId::STR_LIBFIND_CAT_POETRY,   StrId::STR_LIBFIND_CAT_HISTORY,  StrId::STR_LIBFIND_CAT_PHILOSOPHY,
    StrId::STR_LIBFIND_CAT_POLITICS,
};
static_assert(sizeof(kCategoryNames) / sizeof(kCategoryNames[0]) == 16, "one name per category");

const char* categoryName(const int i) {
  const int n = static_cast<int>(sizeof(kCategoryNames) / sizeof(kCategoryNames[0]));
  return i >= 0 && i < n && i < pg::categoryCount() ? I18N.get(kCategoryNames[i]) : pg::category(i).name;
}

// The menu's items, top to bottom (frame 3a).
enum MenuItem : int { kMenuSearch, kMenuPopular, kMenuLatest, kMenuCategories, kMenuLanguage, kMenuItems };

int centred(const Face& f, const int y, const int h) { return baseline(f, y + (h - lineBox(f)) / 2); }

// --- Signs, drawn in a size x size box at x (already placed for the direction), 2 px strokes -------------------------

void magnifier(const GfxRenderer& r, const int x, const int y, const int s) {
  const int cx = x + s * 10 / 24;
  const int cy = y + s * 10 / 24;
  const int rad = s * 8 / 24;
  disc(r, cx, cy, rad, true);
  disc(r, cx, cy, rad - 2, false);
  stroke(r, cx + rad * 7 / 10, cy + rad * 7 / 10, x + s * 22 / 24, y + s * 22 / 24, 3);
}

void bars(const GfxRenderer& r, const int x, const int y, const int s) {
  const int base = y + s * 21 / 24;
  r.fillRect(x + s * 3 / 24, base, s * 18 / 24, 2, true);
  const int tops[3] = {14, 5, 10};
  const int xs[3] = {7, 12, 17};
  for (int i = 0; i < 3; i++) r.fillRect(x + s * xs[i] / 24 - 1, y + s * tops[i] / 24, 3, base - y - s * tops[i] / 24, true);
}

// Latest: a spark of eight rays.
void spark(const GfxRenderer& r, const int x, const int y, const int s) {
  const auto p = [&](const int v) { return v * s / 24; };
  stroke(r, x + p(12), y + p(3), x + p(12), y + p(8), 2);
  stroke(r, x + p(12), y + p(16), x + p(12), y + p(21), 2);
  stroke(r, x + p(3), y + p(12), x + p(8), y + p(12), 2);
  stroke(r, x + p(16), y + p(12), x + p(21), y + p(12), 2);
  stroke(r, x + p(6), y + p(6), x + p(9), y + p(9), 2);
  stroke(r, x + p(15), y + p(15), x + p(18), y + p(18), 2);
  stroke(r, x + p(18), y + p(6), x + p(15), y + p(9), 2);
  stroke(r, x + p(9), y + p(15), x + p(6), y + p(18), 2);
}

void squares(const GfxRenderer& r, const int x, const int y, const int s) {
  const int e = s * 7 / 24;
  const int a = x + s * 3 / 24;
  const int b = x + s * 14 / 24;
  const int c = y + s * 3 / 24;
  const int d = y + s * 14 / 24;
  frame(r, a, c, e, e, 2);
  frame(r, b, c, e, e, 2);
  frame(r, a, d, e, e, 2);
  frame(r, b, d, e, e, 2);
}

void globe(const GfxRenderer& r, const int x, const int y, const int s) {
  const int cx = x + s / 2;
  const int cy = y + s / 2;
  const int rad = s * 9 / 24 + 1;
  disc(r, cx, cy, rad, true);
  disc(r, cx, cy, rad - 2, false);
  r.fillRect(cx - rad, cy - 1, 2 * rad + 1, 2, true);
  // The meridian: an ellipse a little under half as wide as the globe, 2 px.
  const int rx = rad * 4 / 9;
  for (int dy = -rad; dy <= rad; dy++) {
    for (int dx = -rx - 1; dx <= rx + 1; dx++) {
      const float u = static_cast<float>(dx) / static_cast<float>(rx);
      const float v = static_cast<float>(dy) / static_cast<float>(rad);
      const float in = rx > 2 ? (static_cast<float>(dx) / static_cast<float>(rx - 2)) *
                                        (static_cast<float>(dx) / static_cast<float>(rx - 2)) +
                                    v * v
                              : 2.0f;
      if (u * u + v * v <= 1.0f && in >= 1.0f) r.drawPixel(cx + dx, cy + dy, true);
    }
  }
}

void tick(const GfxRenderer& r, const int x, const int y, const int s, const bool black = true) {
  stroke(r, x + s * 4 / 24, y + s * 12 / 24, x + s * 9 / 24, y + s * 17 / 24, 3, black);
  stroke(r, x + s * 9 / 24, y + s * 17 / 24, x + s * 19 / 24, y + s * 6 / 24, 3, black);
}

// A solid 1 px rule across the content (the menu's and the short lists' rows: the mock-ups' #000).
void rule(const GfxRenderer& r, const int y) { r.fillRect(ui::kSide, y, ui::contentW(), 1, true); }

// Wrapped lines in the box x..x+w of the left-to-right layout (mirrored right to left, each line at the box's start
// edge, as textFrom() places one). Returns the lines drawn.
int linesIn(const GfxRenderer& r, const Face& f, const int x, const int top, const int w, const char* s,
            const int maxLines, const int step, const uint8_t level = kInk) {
  if (!s || !s[0] || maxLines <= 0) return 0;
  return wrapText(r, f, ui::mx(x, w), baseline(f, top), w, step, s, maxLines, level, true);
}

// White space in a thumbnail made to fit a square (audio/CoverArt.cpp fits a cover whole): cut off, so the cover
// stands in its box as tall as it is drawn. False: nothing but white, or no memory (t unchanged).
bool trimWhite(home::Thumb& t) {
  if (!t.valid()) return false;
  int x0 = t.w;
  int x1 = -1;
  int y0 = t.h;
  int y1 = -1;
  for (int y = 0; y < t.h; y++) {
    for (int x = 0; x < t.w; x++) {
      if (t.at(x, y) == 3) continue;
      x0 = std::min(x0, x);
      x1 = std::max(x1, x);
      y0 = std::min(y0, y);
      y1 = std::max(y1, y);
    }
  }
  if (x1 < 0) return false;
  const int w = x1 - x0 + 1;
  const int h = y1 - y0 + 1;
  if (w == t.w && h == t.h) return true;
  const int stride = (w + 3) / 4;
  auto* px = static_cast<uint8_t*>(psram::alloc(static_cast<size_t>(stride) * h));
  if (!px) return false;
  memset(px, 0xFF, static_cast<size_t>(stride) * h);  // white
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const uint8_t v = t.at(x0 + x, y0 + y);
      uint8_t& b = px[y * stride + (x >> 2)];
      const int shift = 6 - 2 * (x & 3);
      b = static_cast<uint8_t>((b & ~(3 << shift)) | (v << shift));
    }
  }
  free(t.px);
  t.px = px;
  t.w = w;
  t.h = h;
  return true;
}

// The width of the last of the lines s takes wrapped to maxW (at most maxLines; whole words, as wrapLines() puts
// them): where the author's chevron goes.
int lastLineWidth(const GfxRenderer& r, const Face& f, const char* s, const int maxW, const int maxLines) {
  char line[160] = "";
  int lines = 1;
  const char* p = s;
  while (*p) {
    while (*p == ' ') p++;
    const char* e = p;
    while (*e && *e != ' ') e++;
    if (e == p) break;
    char tryLine[160];
    snprintf(tryLine, sizeof(tryLine), "%s%s%.*s", line, line[0] ? " " : "", static_cast<int>(e - p), p);
    if (line[0] && textWidth(r, f, tryLine) > maxW && lines < maxLines) {
      lines++;
      snprintf(line, sizeof(line), "%.*s", static_cast<int>(e - p), p);
    } else {
      snprintf(line, sizeof(line), "%s", tryLine);
    }
    p = e;
  }
  return std::min(maxW, textWidth(r, f, line));
}

void removeIf(const char* path) {
  if (Storage.exists(path)) Storage.remove(path);
}

}  // namespace

// --- Making it --------------------------------------------------------------------------------------------------

void* FindBooksActivity::operator new(const std::size_t bytes) {
  void* p = psram::alloc(bytes);
  if (!p) abort();
  return p;
}
void* FindBooksActivity::operator new(const std::size_t bytes, const std::nothrow_t&) noexcept {
  return psram::alloc(bytes);
}
void FindBooksActivity::operator delete(void* p) noexcept { free(p); }
void FindBooksActivity::operator delete(void* p, const std::nothrow_t&) noexcept { free(p); }

FindBooksActivity::FindBooksActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* searchText)
    : Activity("FindBooks", renderer, mappedInput), startText_(searchText ? searchText : "") {}

FindBooksActivity::~FindBooksActivity() {
  for (int i = 0; i <= depth_ && i < kMaxDepth; i++) freeFrame(stack_[i]);
  free(owned_);
  owned_ = nullptr;
}

bool FindBooksActivity::available() { return radio::card::available(); }

// --- The Library's row -------------------------------------------------------------------------------------------

int FindBooksActivity::rowHeight(const GfxRenderer& r, const char* text, const int w) {
  const Face tf = face::rowLabel();
  const Face sf = face::tiny();
  const bool words = text && text[0];
  const int textW = w - 48 - 16 - 30;
  const int lines = words ? std::max(1, wrapLines(r, tf, tr(STR_LIBFIND_SEARCH_GUTENBERG), textW, 2)) : 1;
  return lines * lineBox(tf) + (words ? lineBox(sf) : 0) + 2 * 11;
}

void FindBooksActivity::drawRow(const GfxRenderer& r, const int x, const int y, const int w, const int h,
                                const char* text) {
  const Face tf = face::rowLabel();
  const Face sf = face::tiny();
  const bool words = text && text[0];
  // The magnifier in the Library's cover column (48 px), the words where a row's title starts.
  magnifier(r, ui::mx(x + (48 - kIcon) / 2, kIcon), y + (h - kIcon) / 2, kIcon);
  const int tx = x + 48 + 16;
  const int tw = w - 48 - 16 - 30;
  const char* title = words ? tr(STR_LIBFIND_SEARCH_GUTENBERG) : tr(STR_LIBFIND_FIND_BOOKS);
  const int lines = words ? std::max(1, wrapLines(r, tf, title, tw, 2)) : 1;
  const int block = lines * lineBox(tf) + (words ? lineBox(sf) : 0);
  const int top = y + (h - block) / 2;
  linesIn(r, tf, tx, top, tw, title, 2, lineBox(tf));
  if (words) {
    char sub[120];
    snprintf(sub, sizeof(sub), tr(STR_LIBFIND_FOR_FORMAT), text);
    ui::textFrom(r, sf, tx, baseline(sf, top + lines * lineBox(tf)), sub, kGrey, tw);
  }
  ui::chevronNext(r, x + w - 10, y + (h - 16) / 2);
}

// --- Lifecycle ----------------------------------------------------------------------------------------------------

void FindBooksActivity::onEnter() {
  Activity::onEnter();
  // The catalogue's lists, pages and XML parser in PSRAM (what is kept and what reads it).
  pg::setAllocator(&psram::alloc, &psram::grow, &free);
  hooks_.ctx = this;
  hooks_.acts = &FindBooksActivity::actsHook;
  hooks_.turns = &FindBooksActivity::turnsHook;
  hooks_.keys = &FindBooksActivity::keysHook;
  loadLanguage();
  loadHidden();
  loadOwned();
  // The pictures fetched for Find are let go now and then, all at once (they are small, and fetched again when a
  // book's page is opened): once per start-up, when there are more than kCoverFilesMax.
  static bool trimmed = false;
  if (!trimmed) {
    trimmed = true;
    int pictures = 0;
    HalFile folder = Storage.open(kDir, O_RDONLY);
    if (folder && folder.isDirectory()) {
      char name[64];
      for (HalFile f = folder.openNextFile(); f; f = folder.openNextFile()) {
        f.getName(name, sizeof(name));
        f.close();
        if (name[0] == 'c' && strstr(name, ".jpg")) pictures++;
      }
      folder.close();
    }
    if (pictures > kCoverFilesMax) {
      HalFile again = Storage.open(kDir, O_RDONLY);
      char name[64];
      char path[128];
      if (again && again.isDirectory()) {
        for (HalFile f = again.openNextFile(); f; f = again.openNextFile()) {
          f.getName(name, sizeof(name));
          f.close();
          if (name[0] != 'c' || !strstr(name, ".jpg")) continue;
          snprintf(path, sizeof(path), "%s/%s", kDir, name);
          Storage.remove(path);
        }
        again.close();
      }
      audio::log::line("book find: %d pictures on the card let go", pictures);
    }
  }
  {
    RenderLock lock(*this);
    depth_ = 0;
    stack_[0] = Frame{};
    if (!startText_.empty()) {
      // From the Library search's row: Search's results for that text, the menu under them.
      snprintf(query_, sizeof(query_), "%s", startText_.c_str());
      if (push(Level::Search)) want(Job::List);
      focus_.focus().focusOn(HitRow, 0);  // keys alone: the ring comes with the first book found
    }
  }
  audio::log::line("book find: opened (language %s, %d Library books known)", language_[0] ? language_ : "all",
                   ownedCount_);
  cleanNext_ = true;
  requestUpdate();
}

void FindBooksActivity::onExit() {
  // The render lock is held by ActivityManager here (as for the Library): none taken again.
  for (int i = 0; i <= depth_ && i < kMaxDepth; i++) freeFrame(stack_[i]);
  depth_ = 0;
  stack_[0] = Frame{};
  free(owned_);
  owned_ = nullptr;
  ownedCount_ = ownedCap_ = 0;
  Activity::onExit();
}

bool FindBooksActivity::preventAutoSleep() {
  return job_ != Job::None || running_ != Job::None || dl_ == Dl::Waiting;
}

const char* FindBooksActivity::backTitle() const { return tr(STR_LIBFIND_FIND); }

// --- Levels -------------------------------------------------------------------------------------------------------

bool FindBooksActivity::push(const Level level) {
  if (depth_ + 1 >= kMaxDepth) return false;
  Frame& f = stack_[++depth_];
  f = Frame{};
  f.level = level;
  dl_ = Dl::Choose;
  job_ = Job::None;
  cleanNext_ = true;
  return true;
}

void FindBooksActivity::freeFrame(Frame& f) {
  if (f.list) {
    f.list->~BookList();
    free(f.list);
    f.list = nullptr;
  }
  if (f.page) {
    f.page->cover.release();
    f.page->~Page();
    free(f.page);
    f.page = nullptr;
  }
}

void FindBooksActivity::pop() {
  if (depth_ == 0) return;
  freeFrame(stack_[depth_]);
  stack_[depth_] = Frame{};
  depth_--;
  // A list a book left while its page was open (hideBook()): the page that holds the row the book was opened from
  // (the next book now), within what is left. Worked out here, where this level's title sets its rows.
  Frame& f = top();
  if (f.trimmed && f.list) {
    f.trimmed = false;
    const int n = f.list->count();
    const int per = std::max(1, rows(f.level));
    if (f.keyId == HitRow) {
      f.keyValue = static_cast<int16_t>(std::max(0, std::min<int>(f.keyValue, n - 1)));
      f.first = f.keyValue / per * per;
    }
    if (f.first >= n) f.first = std::max(0, (n - 1) / per * per);
  }
  dl_ = Dl::Choose;
  job_ = Job::None;
  cleanNext_ = true;
}

const char* FindBooksActivity::titleOf(const Frame& f) const {
  switch (f.level) {
    case Level::Menu:
      return tr(STR_LIBFIND_FIND);
    case Level::Search:
      return tr(STR_SEARCH);
    case Level::Popular:
      return tr(STR_LIBFIND_POPULAR);
    case Level::Latest:
      return tr(STR_LIBFIND_LATEST);
    case Level::Categories:
      return tr(STR_LIBFIND_CATEGORIES);
    case Level::Category:
      return categoryName(f.category);
    case Level::Language:
      return tr(STR_LIBFIND_LANGUAGE);
    case Level::Author:
      return f.title;
    case Level::Book:
      if (!f.page) return "";
      return f.page->book.title[0] ? f.page->book.title : f.page->shownTitle;
  }
  return "";
}

// The back link: the level under this one by its title, the menu as "Find", and the Library under the menu.
const char* FindBooksActivity::backWordOf(const int depth) const {
  if (depth <= 0) return tr(STR_LIBRARY);
  return titleOf(stack_[depth - 1]);
}

void FindBooksActivity::openList(const Level level) {
  if (!push(level)) return;
  want(Job::List);
}

void FindBooksActivity::openBook(const int row) {
  const Frame& from = top();
  if (!from.list || row < 0 || row >= from.list->count()) return;
  const pg::Entry e = from.list->at(row);
  void* mem = psram::alloc(sizeof(Page));
  if (!mem) return;
  Page* page = new (mem) Page();
  coverFails_ = 0;
  snprintf(page->shownTitle, sizeof(page->shownTitle), "%s", e.title);
  snprintf(page->shownAuthor, sizeof(page->shownAuthor), "%s", e.author);
  {
    psram::Scope inPsram;  // the fold's strings
    const int k = ownedIndex(e.title, e.author);
    page->owned = k >= 0;
    if (k >= 0) page->ownedOrdinal = owned_[k].ordinal;
    // Downloaded on this visit: its file is known (the index does not hold it yet).
    const pg::Key key = pg::keyOf(e.title, e.author);
    for (int i = 0; i < cameCount_; i++) {
      if (pg::sameBook(came_[i].key, key)) snprintf(page->path, sizeof(page->path), "%s", came_[i].path);
    }
  }
  if (!push(Level::Book)) {
    page->~Page();
    free(page);
    return;
  }
  top().page = page;
  top().bookId = e.id;
  want(Job::Book);
}

void FindBooksActivity::openAuthor() {
  const Frame& from = top();
  if (from.level != Level::Book || !from.page || !from.page->book.authorId) return;
  char name[pg::kAuthorBytes];
  if (from.page->shownAuthor[0]) {
    snprintf(name, sizeof(name), "%s", from.page->shownAuthor);
  } else {
    pg::displayName(from.page->book.author, name, sizeof(name));
  }
  const uint32_t id = from.page->book.authorId;
  if (!push(Level::Author)) return;
  top().authorId = id;
  snprintf(top().title, sizeof(top().title), "%s", name);
  want(Job::List);
}

void FindBooksActivity::openKeyboard() {
  auto keyboard =
      makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_SEARCH), query_, 64, InputType::Text);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (!result.isCancelled) searchFor(std::get<KeyboardResult>(result.data).text);
    cleanNext_ = true;
    requestUpdate();
  });
}

void FindBooksActivity::searchFor(const std::string& text) {
  size_t a = 0;
  size_t b = text.size();
  while (a < b && text[a] == ' ') a++;
  while (b > a && text[b - 1] == ' ') b--;
  if (a == b) return;
  RenderLock lock(*this);
  snprintf(query_, sizeof(query_), "%.*s", static_cast<int>(b - a), text.data() + a);
  if (top().level == Level::Search) {
    // A new search on Search's own page: its list goes, the new one comes.
    freeFrame(top());
    top().first = 0;
    top().load = Load::Empty;
  } else if (!push(Level::Search)) {
    return;
  }
  want(Job::List);
  focus_.focus().focusOn(HitRow, 0);  // keys alone: the ring comes with the first book found
}

void FindBooksActivity::leave() {
  audio::log::line("book find: closed");
  finish();
}

// --- Layout -------------------------------------------------------------------------------------------------------

// Under the title's lines: one for the lists, as many as a long category or author name takes (two at most).
int FindBooksActivity::headerBottom() const {
  const Face tf = face::pageTitle();
  const int lines = std::max(1, wrapLines(renderer, tf, titleOf(top()), ui::contentW(), 2));
  return ui::kBackTop + ui::kBackH + lines * lineBox(tf);
}

int FindBooksActivity::listTop(const Level l) const {
  const int top = headerBottom() + kListGap;
  return l == Level::Search ? headerBottom() + kFieldGap + kFieldH + 10 : top;
}

int FindBooksActivity::listBottom() const { return ui::screenH() - kListFromBottom; }

// A book: the title on up to two lines over the author, as the Library's rows (101 px at the least at Medium).
int FindBooksActivity::bookRowH() const {
  const int minRow = std::max(64 + 2 * kRowPad, 2 * lineBox(face::rowLabel()) + lineBox(face::tiny()) + 2 * kRowPad);
  return listLayout(listTop(top().level), listBottom(), minRow).rowH;
}

int FindBooksActivity::lineRowH() const { return std::max(56, lineBox(face::rowLabel()) + 26); }
int FindBooksActivity::menuRowH() const { return std::max(72, lineBox(face::rowLabel()) + 42); }

// Rows a page holds.
int FindBooksActivity::rows(const Level l) const {
  const int band = listBottom() - listTop(l);
  if (listLevel(l)) {
    const int minRow =
        std::max(64 + 2 * kRowPad, 2 * lineBox(face::rowLabel()) + lineBox(face::tiny()) + 2 * kRowPad);
    return listLayout(listTop(l), listBottom(), minRow).rows;
  }
  if (l == Level::Categories || l == Level::Language) return std::max(1, band / lineRowH());
  return kMenuItems;
}

int FindBooksActivity::rowCount(const Frame& f) const {
  switch (f.level) {
    case Level::Categories:
      return pg::categoryCount();
    case Level::Language:
      return pg::languageCount() + 1;  // All languages first
    case Level::Menu:
      return kMenuItems;
    default:
      return f.list ? f.list->count() : 0;
  }
}

// --- Input --------------------------------------------------------------------------------------------------------

void FindBooksActivity::loop() {
  // A request asked for: made once the frame that says so is up (7a-19: and a station's buffer no longer puts it off).
  if (job_ != Job::None && frames_.load() >= jobAfterFrame_ && static_cast<int32_t>(millis() - retryAtMs_) >= 0) {
    const Job job = job_;
    job_ = Job::None;
    running_ = job;
    switch (job) {
      case Job::List:
        runList(false);
        break;
      case Job::More:
        runList(true);
        break;
      case Job::Book:
        runBook();
        break;
      case Job::Cover:
        runCover();
        break;
      case Job::Thumb:
        runThumb();
        break;
      case Job::Download:
        runDownload();
        break;
      case Job::None:
        break;
    }
    running_ = Job::None;
    // Keys alone: a Confirm still held was pressed while the request waited. Where the frame had nothing to choose
    // (the list or page coming: "Loading…") its release would choose a row the page had not shown: it is none. Where
    // the page was up (its cover, a book coming in) it is the choice of the ringed one, as it was. (Before the
    // repaint asked for below: the table is still the frame the request was made under.)
    if (ui::focusShown() && mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      RenderLock lock(*this);
      bool any = false;
      for (int i = 0; i < hits_.size() && !any; i++) any = !skipTarget(hits_.at(i), this);
      if (!any) confirmUp_ = false;
    }
    requestUpdate();
    afterRequest();
    return;
  }

  Frame& f = top();
  // A download that waits for the audio starts when it stops (while its page is open).
  if (f.level == Level::Book && dl_ == Dl::Waiting && !audio::Player::get().playing()) {
    RenderLock lock(*this);
    const pg::Edition* e = f.page ? pg::chosen(f.page->book, f.page->choice) : nullptr;
    dl_ = e ? Dl::Downloading : Dl::Choose;
    dlHave_ = 0;
    dlTotal_ = e ? static_cast<uint32_t>(e->bytes) : 0;
    audio::log::line("book find: the audio stopped: the download starts");
    if (e) want(Job::Download);
    return;
  }
  // A book's page, read: its one cover, never with a join of its own and (7a-19) over a station's stream only while its
  // sound in hand covers the borrow; then its thumbnail (the decode waits for the audio ring itself).
  if (job_ == Job::None && f.level == Level::Book && f.load == Load::Ready && f.page && !f.page->coverTried &&
      f.page->book.cover[0] && static_cast<int32_t>(millis() - thumbAfterMs_) >= 0) {
    Page& p = *f.page;
    if (!p.coverFile[0]) {
      snprintf(p.coverFile, sizeof(p.coverFile), "%s/c%08lx.jpg", kDir,
               static_cast<unsigned long>(pg::hashBytes(p.book.cover, strlen(p.book.cover))));
    }
    if (Storage.exists(p.coverFile)) {
      RenderLock lock(*this);
      p.coverTried = true;
      want(Job::Thumb);
    } else if (findnet::online() && findnet::mayBorrow()) {
      RenderLock lock(*this);
      p.coverTried = true;
      want(Job::Cover);
    }
  }
  // A list or page whose request a press ended while the level stayed: asked again.
  if (job_ == Job::None && f.load == Load::Empty && (listLevel(f.level) || f.level == Level::Book)) {
    RenderLock lock(*this);
    want(f.level == Level::Book ? Job::Book : Job::List);
    requestUpdate();
    return;
  }

  // 8a: a reader with keys alone works the page with them (keys()); the page turns below are the touch readers'.
  if (ui::focusShown()) {
    // Confirm up on a pass that took no key (so none was let go in it): the next release is a choice again.
    if (!keys() && !confirmUp_ && !mappedInput.isPressed(MappedInputManager::Button::Confirm)) confirmUp_ = true;
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBack();
    return;
  }
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    turnPage(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
    return;
  }
  bool paged = false;
  ButtonNavigator::onNextPress([&] {
    turnPage(1);
    paged = true;
  });
  ButtonNavigator::onPreviousPress([&] {
    turnPage(-1);
    paged = true;
  });
  if (paged) return;
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) handleTap(tx, ty);
}

void FindBooksActivity::handleBack() {
  if (depth_ == 0) {
    leave();
    return;
  }
  {
    RenderLock lock(*this);
    pop();
  }
  requestUpdate();
}

void FindBooksActivity::handleTap(const int x, const int y) {
  ui::Hit hit{};
  {
    RenderLock lock(*this);
    const ui::Hit* h = hits_.find(x, y);
    if (!h) return;
    hit = *h;
  }
  haptic_feedback::touchAction();
  onHit(hit);
}

void FindBooksActivity::onHit(const ui::Hit& hit) {
  switch (hit.id) {
    case HitMenu:
      tapMenu(hit.value);
      break;
    case HitRow:
      tapRow(hit.value);
      break;
    case HitField:
      openKeyboard();
      break;
    case HitTryAgain: {
      RenderLock lock(*this);
      Frame& f = top();
      if (f.level == Level::Book) {
        want(Job::Book);
      } else {
        want(f.list && f.list->count() > 0 ? Job::More : Job::List);
      }
      break;
    }
    case HitEdition: {
      RenderLock lock(*this);
      Frame& f = top();
      if (f.page && pg::chosen(f.page->book, hit.value)) {
        f.page->choice = hit.value;
        if (dl_ == Dl::Failed) dl_ = Dl::Choose;
      }
      break;
    }
    case HitButton:
      tapButton();
      break;
    case HitAuthor: {
      RenderLock lock(*this);
      openAuthor();
      break;
    }
    case HitFaster:
      fasterTap();
      break;
    default:
      break;
  }
  requestUpdate();
}

void FindBooksActivity::tapMenu(const int item) {
  if (item == kMenuSearch) {
    openKeyboard();
    return;
  }
  RenderLock lock(*this);
  switch (item) {
    case kMenuPopular:
      openList(Level::Popular);
      break;
    case kMenuLatest:
      openList(Level::Latest);
      break;
    case kMenuCategories:
      push(Level::Categories);
      break;
    case kMenuLanguage:
      if (push(Level::Language)) {
        // The page that holds the language chosen.
        const int chosen = language_[0] ? pg::languageIndex(language_) + 1 : 0;
        const int per = rows(Level::Language);
        top().first = per > 0 ? chosen / per * per : 0;
      }
      break;
    default:
      break;
  }
}

void FindBooksActivity::tapRow(const int row) {
  RenderLock lock(*this);
  Frame& f = top();
  if (listLevel(f.level)) {
    openBook(row);
  } else if (f.level == Level::Categories) {
    if (push(Level::Category)) {
      top().category = row;
      want(Job::List);
    }
  } else if (f.level == Level::Language) {
    if (row == 0) {
      language_[0] = '\0';
    } else if (row - 1 < pg::languageCount()) {
      snprintf(language_, sizeof(language_), "%s", pg::language(row - 1).code);
    }
    saveLanguage();
    audio::log::line("book find: language %s", language_[0] ? language_ : "all");
    pop();
  }
}

void FindBooksActivity::tapButton() {
  RenderLock lock(*this);
  Frame& f = top();
  if (f.level != Level::Book || !f.page || f.load != Load::Ready) return;
  Page& p = *f.page;
  if (p.owned) {
    // Read: the Library's file (the one downloaded here, or the book already there).
    char path[sizeof(p.path)];
    snprintf(path, sizeof(path), "%s", p.path);
    if (!path[0] && p.ownedOrdinal != 0xFFFF) ownedPath(p.ownedOrdinal, path, sizeof(path));
    if (!path[0] || !Storage.exists(path)) return;
    audio::log::line("book find: Read opens %s", path);
    onSelectBook(path);
    return;
  }
  switch (dl_) {
    case Dl::Choose:
    case Dl::Failed:
      if (!pg::chosen(p.book, p.choice)) return;
      dlNoWifi_ = false;
      dlPassing_ = false;
      if (audio::Player::get().playing()) {
        // As Podcasts' downloads: not while audio plays (Waiting for audio to pause); it starts when the audio stops.
        dl_ = Dl::Waiting;
        audio::log::line("book find: download of #%lu waits for the audio to pause", static_cast<unsigned long>(p.book.id));
      } else {
        dl_ = Dl::Downloading;
        dlHave_ = 0;
        dlTotal_ = static_cast<uint32_t>(pg::chosen(p.book, p.choice)->bytes);
        want(Job::Download);
      }
      break;
    case Dl::Waiting:
      dl_ = Dl::Choose;  // the wait given up
      break;
    case Dl::Downloading:
    case Dl::Done:
      break;
  }
}

void FindBooksActivity::turnPage(const int dir) {
  {
    RenderLock lock(*this);
    Frame& f = top();
    if (f.level == Level::Menu || f.level == Level::Book) return;
    const int n = rowCount(f);
    const int per = rows(f.level);
    if (per <= 0) return;
    if (dir > 0) {
      const int next = f.first + per;
      if (next < n) {
        f.first = next;
        if (f.load != Load::Ready && f.list && f.list->count() > 0) f.load = Load::Ready;
      } else if (listLevel(f.level) && f.list && f.list->more() && f.load == Load::Ready && next >= n && n > 0) {
        // Past the last page held: the next 25, now and only now.
        f.first = next;
        want(Job::More);
      } else {
        return;
      }
    } else {
      if (f.first <= 0) return;
      f.first = std::max(0, f.first - per);
      if (f.list && f.list->count() > 0) f.load = Load::Ready;
    }
    if (++turnsSinceClean_ >= 5) {
      turnsSinceClean_ = 0;
      cleanNext_ = true;
    }
  }
  requestUpdate();
}

// What a tap or a turn during a request does: it ends the request when it does something (FindNet.h).
bool FindBooksActivity::acts(const int x, const int y) {
  RenderLock lock(*this);
  const ui::Hit* h = hits_.find(x, y);
  if (!h) return false;
  // 7a-19 (B1): the page's cover coming in: a tap that stays on the page (the button, an edition, Download faster) is
  // held and acted on once the cover is in; the author's name leaves the page and ends it.
  if (running_ == Job::Cover && h->id != HitAuthor) {
    if (!tapHeld_) {
      tapHeld_ = true;
      tapX_ = x;
      tapY_ = y;
      tapAtMs_ = millis();
    }
    return false;
  }
  // A download is stopped only by its own button (and Back). 7a-18: Download faster turns Bluetooth off here and the
  // download goes on (radio/CardDownload.h takes it to the fast settings at its next piece): it does not end it.
  if (running_ == Job::Download) {
    if (h->id == HitFaster) {
      fasterTap();
      return false;
    }
    return h->id == HitButton;
  }
  return true;
}

// "Download faster · disconnects Bluetooth": Bluetooth off the way Settings > Audio's Disconnect turns it off; the row
// goes, and the download in progress (or the next) gets the fast settings once it is off.
void FindBooksActivity::fasterTap() {
  if (fasterAsked_) return;
  audio::log::line("book find: Download faster: Bluetooth goes off");
  radio::fast::bluetoothOff();
  fasterAsked_ = true;
  requestUpdate(true);
}

bool FindBooksActivity::turns(const int dir) const {
  if (running_ == Job::Download || running_ == Job::Cover || running_ == Job::Book) return false;
  const Frame& f = top();
  if (!listLevel(f.level)) return false;
  // While the next page loads, a turn back shows the page before it.
  return dir < 0 && f.first > 0;
}

bool FindBooksActivity::actsHook(void* self, const int x, const int y) {
  return static_cast<FindBooksActivity*>(self)->acts(x, y);
}
bool FindBooksActivity::turnsHook(void* self, const int dir) { return static_cast<FindBooksActivity*>(self)->turns(dir); }

void FindBooksActivity::afterRequest() {
  const findnet::Input in = findnet::takeInput();
  // 7a-19 (B1): a tap held while the page's cover came in, acted on now (unless other input ended the request).
  const bool held = tapHeld_;
  tapHeld_ = false;
  if (held && in.kind == findnet::InputKind::None) {
    handleTap(tapX_, tapY_);
    return;
  }
  switch (in.kind) {
    case findnet::InputKind::Back:
      handleBack();
      break;
    case findnet::InputKind::Tap:
      handleTap(in.x, in.y);
      break;
    case findnet::InputKind::Turn:
      turnPage(in.dir);
      break;
    case findnet::InputKind::Key: {
      ui::FocusKey k;
      k.kind = in.key;
      handleKey(k);
      break;
    }
    case findnet::InputKind::None:
      break;
  }
}

// --- Requests -----------------------------------------------------------------------------------------------------

void FindBooksActivity::want(const Job job) {
  // Called with the render lock held. A request the screen shows ("Loading…", "Downloading") waits for the next
  // frame, the one that says so; a cover is fetched and made with the page as it is.
  Frame& f = top();
  // A cover not fetched for this request is tried again after it.
  if ((job_ == Job::Cover || job_ == Job::Thumb) && job != job_ && f.page) f.page->coverTried = false;
  job_ = job;
  if (job == Job::List || job == Job::More || job == Job::Book) f.load = Load::Loading;
  if (job == Job::Cover || job == Job::Thumb) {
    jobAfterFrame_ = frames_.load();
    return;
  }
  jobAfterFrame_ = frames_.load() + 1;
  requestUpdate();
}

bool FindBooksActivity::fetchCut(void* self) {
  if (findnet::ended()) return true;
  // 7a-19 (B1): a tap held for the page's cover waits 2.5 s at most: then the cover is cut (asked again after).
  const auto* me = static_cast<FindBooksActivity*>(self);
  return me->running_ == Job::Cover && me->tapHeld_ && millis() - me->tapAtMs_ >= 2500;
}

bool FindBooksActivity::fetchBody(void* self, const uint8_t* p, const size_t n) {
  auto* me = static_cast<FindBooksActivity*>(self);
  if (!me->reader_) return false;
  if (!me->reader_->feed(reinterpret_cast<const char*>(p), n)) {
    me->readerBroken_ = true;
    return false;
  }
  return true;
}

// GET url, its body read as it comes. True: the whole answer came and was read (an answer cut off after some books
// keeps them: the reader holds what it read). noWifi: no saved network joined. False with no input taken: failed.
bool FindBooksActivity::fetchInto(const char* url, pg::FeedReader& reader, bool& noWifi) {
  reader_ = &reader;
  readerBroken_ = false;
  radio::card::Fetch f;
  f.url = url;
  f.maxBytes = kAnswerMax;
  f.ctx = this;
  f.cancel = &FindBooksActivity::fetchCut;
  f.body = &FindBooksActivity::fetchBody;
  findnet::watch(hooks_);
  const uint32_t t0 = millis();
  const radio::card::Outcome o = radio::card::fetch(f);
  findnet::unwatch();
  reader_ = nullptr;
  // fetchCut() is asked only for the input: a Cancelled answer the reader did not stop is a press. 7a-19: put off for a
  // station's sound in hand (Busy) reads the same: asked again a moment later, "Loading…" meanwhile.
  lastCut_ = (o.result == radio::card::Result::Cancelled && !readerBroken_) || o.result == radio::card::Result::Busy;
  if (o.result == radio::card::Result::Busy) retryAtMs_ = millis() + radio::handoff::kBorrowRetryMs;
  noWifi = o.result == radio::card::Result::NoWifi;
  const bool whole = o.result == radio::card::Result::Done;
  const bool read = whole && reader.finish();
  // The address without its query: the search text stays out of the log.
  const char* q = strchr(url, '?');
  audio::log::line(
      "book find: %.*s%s: %s%s%s, HTTP %d, %llu bytes in %lu ms, %d books (%d left out, %d other entries)%s%s",
      static_cast<int>(q ? q - url : static_cast<long>(strlen(url))), url, q ? "?..." : "",
      readerBroken_ ? "not read" : radio::card::resultName(o.result), o.reason[0] ? ": " : "", o.reason, o.httpStatus,
      static_cast<unsigned long long>(o.bytes), static_cast<unsigned long>(millis() - t0), reader.added(),
      reader.leftOut(), reader.skipped(), reader.error()[0] ? ", XML: " : "", reader.error());
  return read || (whole && reader.added() > 0);
}

void FindBooksActivity::runList(const bool more) {
  Frame& f = top();
  char url[pg::kUrlBytes + 64];
  bool ok = false;
  if (more) {
    ok = f.list && f.list->more() && snprintf(url, sizeof(url), "%s", f.list->next()) < static_cast<int>(sizeof(url));
  } else {
    pg::ListAsk ask;
    ask.text = query_;
    ask.language = language_;
    switch (f.level) {
      case Level::Search:
        ask.kind = pg::ListKind::Search;
        break;
      case Level::Popular:
        ask.kind = pg::ListKind::Popular;
        break;
      case Level::Latest:
        ask.kind = pg::ListKind::Latest;
        break;
      case Level::Category:
        ask.kind = pg::ListKind::Category;
        ask.category = f.category;
        break;
      case Level::Author:
        ask.kind = pg::ListKind::Author;
        ask.authorId = f.authorId;
        break;
      default:
        return;
    }
    ok = pg::listUrl(ask, url, sizeof(url));
  }
  void* listMem = psram::alloc(sizeof(pg::BookList));
  void* readerMem = psram::alloc(sizeof(pg::FeedReader));
  if (!ok || !listMem || !readerMem) {
    free(listMem);
    free(readerMem);
    RenderLock lock(*this);
    f.load = Load::Failed;
    f.noWifi = false;
    return;
  }
  auto* fresh = new (listMem) pg::BookList();
  bool noWifi = false;
  bool read = false;
  // A page whose books were all left out (sound recordings, books known not to download) shows nothing: the next
  // one is asked for at once, kFollowPages times at most, as a person would turn past it.
  for (int follow = 0;; follow++) {
    auto* reader = new (readerMem) pg::FeedReader(fresh);
    reader->hide(hidden_, hiddenCount_);
    read = fetchInto(url, *reader, noWifi);
    const bool again = read && follow < pg::kFollowPages && pg::followOn(*reader, *fresh) &&
                       snprintf(url, sizeof(url), "%s", fresh->next()) < static_cast<int>(sizeof(url));
    reader->~FeedReader();
    if (!again) break;
  }
  free(readerMem);
  const bool cut = !read && lastCut_;
  if (read) {
    // Which of them are in the Library already (the fold's strings in PSRAM).
    psram::Scope inPsram;
    for (int i = 0; i < fresh->count(); i++) {
      pg::Entry& e = fresh->at(i);
      e.inLibrary = ownedIndex(e.title, e.author) >= 0;
    }
  }
  {
    RenderLock lock(*this);
    if (read) {
      if (more && f.list) {
        // The next page after the ones held (the render task never sees the list grow mid-frame: the lock).
        for (int i = 0; i < fresh->count(); i++) {
          pg::Entry* e = f.list->add();
          if (!e) break;
          *e = fresh->at(i);
        }
        f.list->setNext(fresh->next());
        fresh->~BookList();
        free(listMem);
      } else {
        if (f.list) {
          f.list->~BookList();
          free(f.list);
        }
        f.list = fresh;
        f.first = 0;
      }
      f.load = Load::Ready;
      // A page that came back empty: the last page held is shown again.
      if (more && f.list && f.first >= f.list->count()) {
        const int per = rows(f.level);
        f.first = std::max(0, (f.list->count() - 1) / std::max(1, per) * per);
      }
    } else {
      fresh->~BookList();
      free(listMem);
      if (cut) {
        // Ended by a press (acted on next): what was shown stays; a page past the ones held is not shown.
        f.load = f.list && f.list->count() > 0 ? Load::Ready : Load::Empty;
        if (more && f.list && f.first >= f.list->count()) {
          const int per = std::max(1, rows(f.level));
          f.first = std::max(0, (f.list->count() - 1) / per * per);
        }
      } else {
        f.load = Load::Failed;
        f.noWifi = noWifi;
      }
    }
  }
}

void FindBooksActivity::runBook() {
  Frame& f = top();
  if (f.level != Level::Book || !f.page) return;
  char url[96];
  void* bookMem = psram::alloc(sizeof(pg::Book));
  void* readerMem = psram::alloc(sizeof(pg::FeedReader));
  if (!pg::bookUrl(f.bookId, url, sizeof(url)) || !bookMem || !readerMem) {
    free(bookMem);
    free(readerMem);
    RenderLock lock(*this);
    f.load = Load::Failed;
    return;
  }
  auto* fresh = new (bookMem) pg::Book();
  auto* reader = new (readerMem) pg::FeedReader(fresh);
  bool noWifi = false;
  const bool read = fetchInto(url, *reader, noWifi);
  reader->~FeedReader();
  free(readerMem);
  const bool cut = !read && lastCut_;
  {
    RenderLock lock(*this);
    if (read && (fresh->id || fresh->title[0])) {
      Page& p = *f.page;
      p.book = *fresh;
      if (!p.book.id) p.book.id = f.bookId;
      p.choice = pg::firstChoice(p.book);
      f.load = Load::Ready;
      if (!p.shownAuthor[0]) pg::displayName(p.book.author, p.shownAuthor, sizeof(p.shownAuthor));
      // Nothing of it can be downloaded (its page says why): out of the lists from now on. A book in the Library
      // stays (its page offers Read).
      if (!pg::readable(p.book) && !p.owned && !p.path[0]) hideBook(f.bookId);
    } else if (cut) {
      f.load = Load::Empty;
    } else {
      f.load = Load::Failed;
      f.noWifi = noWifi;
    }
  }
  fresh->~Book();
  free(bookMem);
}

void FindBooksActivity::runCover() {
  Frame& f = top();
  if (f.level != Level::Book || !f.page) return;
  Page& p = *f.page;
  Storage.mkdir(kDir);
  radio::card::Request rq;
  rq.url = p.book.cover;
  rq.path = p.coverFile;
  rq.resume = false;
  rq.maxBytes = kCoverMax;
  rq.ctx = this;
  rq.cancel = &FindBooksActivity::fetchCut;
  findnet::watch(hooks_);
  const radio::card::Outcome o = radio::card::download(rq);
  findnet::unwatch();
  using radio::card::Result;
  if (o.result == Result::Done) {
    coverFails_ = 0;
    RenderLock lock(*this);
    want(Job::Thumb);
  } else if (o.result == Result::Cancelled || o.result == Result::Busy) {
    p.coverTried = false;  // the page stays: fetched again when nothing else is asked
    if (o.result == Result::Busy) thumbAfterMs_ = millis() + radio::handoff::kBorrowRetryMs;
  } else if (((o.result == Result::Failed && o.httpStatus == 0) || o.result == Result::LowMemory ||
              o.httpStatus == 429 || o.httpStatus == 503) &&
             coverFails_ < 2) {
    // 7a-19 (B5): a failure of the connection (or the server asking for fewer requests): asked again after a pause.
    coverFails_++;
    p.coverTried = false;
    thumbAfterMs_ = millis() + (o.httpStatus == 429 || o.httpStatus == 503 ? 60000u : 5000u * coverFails_);
    audio::log::line("book find: the page's cover was not fetched (%s): asked again (%d of 2)",
                     radio::card::resultName(o.result), coverFails_);
  }
}

void FindBooksActivity::runThumb() {
  Frame& f = top();
  if (f.level != Level::Book || !f.page) return;
  Page& p = *f.page;
  audio::CoverRef ref;
  snprintf(ref.path, sizeof(ref.path), "%s", p.coverFile);
  ref.type = audio::CoverType::Jpeg;
  char thumb[160];
  // Fitted whole in kCoverH square (CoverArt.cpp: Find's pictures), decoded from PSRAM beside the earbuds.
  bool made = audio::cover::thumbnail(ref, kCoverH, thumb, sizeof(thumb), false);
  if (!made) made = audio::cover::thumbnail(ref, kCoverH, thumb, sizeof(thumb), true);
  if (!made) {
    if (audio::cover::wasPutOff()) {
      p.coverTried = false;
      thumbAfterMs_ = millis() + kThumbRetryMs;
    }
    return;
  }
  home::Thumb t;
  if (!home::loadThumb(thumb, t)) return;
  trimWhite(t);
  RenderLock lock(*this);
  p.cover.release();
  p.cover = t;
}

void FindBooksActivity::downloadProgress(void* self, const uint64_t have, const uint64_t total) {
  auto* me = static_cast<FindBooksActivity*>(self);
  me->dlHave_ = static_cast<uint32_t>(std::min<uint64_t>(have, UINT32_MAX));
  if (total) me->dlTotal_ = static_cast<uint32_t>(std::min<uint64_t>(total, UINT32_MAX));
  // 7a-18: the speed of the last seconds, and the time left at it; Bluetooth turned off for speed starts the measure
  // again (the speed before says nothing of the speed after).
  const uint32_t ms = millis();
  const radio::dl::Mode mode = radio::fast::modeNow();
  const uint32_t got = me->dlHave_.load();
  if (!me->dlRate_.running() || mode != me->dlRateMode_ || got < me->dlRateHave_) {
    me->dlRate_.restart(ms);
    me->dlRateMode_ = mode;
  } else {
    me->dlRate_.add(got - me->dlRateHave_, ms);
  }
  me->dlRateHave_ = got;
  const uint32_t whole = me->dlTotal_.load();
  me->dlLeftS_ = me->dlRate_.known(ms) && whole > got
                     ? radio::dl::secondsLeft(whole - got, me->dlRate_.bytesPerSecond(ms))
                     : radio::dl::kUnknown;
  // The button (its words and its bar) is drawn again as more comes, not more often than kProgressMs: each is a
  // refresh of the panel.
  const uint32_t now = static_cast<uint32_t>(std::min<uint64_t>(have, UINT32_MAX));
  if (now != me->dlShownHave_ && millis() - me->dlShownMs_ >= kProgressMs) {
    me->dlShownHave_ = now;
    me->dlShownMs_ = millis();
    me->requestUpdate(true);
  }
}

// The file for this book in /books: its name free, or this very edition already there (same size). False: ten names
// taken by other files.
bool FindBooksActivity::choosePath(const pg::Edition& e, char* out, const size_t cap, bool& already) {
  already = false;
  const Page& p = *top().page;
  const char* title = p.book.title[0] ? p.book.title : p.shownTitle;
  char author[pg::kAuthorBytes];
  if (p.shownAuthor[0]) {
    snprintf(author, sizeof(author), "%s", p.shownAuthor);
  } else {
    pg::displayName(p.book.author, author, sizeof(author));
  }
  if (!Storage.exists(kBooksFolder)) Storage.mkdir(kBooksFolder);
  psram::Scope inPsram;  // the file name's strings
  for (int n = 1; n <= 10; n++) {
    if (!pg::bookPath(kBooksFolder, author, title, n, out, cap)) return false;
    if (!Storage.exists(out)) return true;
    HalFile f = Storage.open(out, O_RDONLY);
    const uint64_t size = f ? f.fileSize64() : 0;
    if (f) f.close();
    if (e.bytes && size == e.bytes) {
      already = true;  // the same edition, downloaded before: nothing to fetch
      return true;
    }
  }
  return false;
}

void FindBooksActivity::runDownload() {
  Frame& f = top();
  if (f.level != Level::Book || !f.page) return;
  Page& p = *f.page;
  const pg::Edition* e = pg::chosen(p.book, p.choice);
  char path[sizeof(p.path)];
  bool already = false;
  if (!e || !choosePath(*e, path, sizeof(path), already)) {
    audio::log::line("book find: no file name free for #%lu in %s", static_cast<unsigned long>(p.book.id), kBooksFolder);
    RenderLock lock(*this);
    dl_ = Dl::Failed;
    return;
  }
  if (already) {
    audio::log::line("book find: #%lu is in the Library already (%s)", static_cast<unsigned long>(p.book.id), path);
    afterDownload(path);
    return;
  }
  dlShownMs_ = millis();
  dlShownHave_ = 0;
  dlRate_.stop();
  dlRateHave_ = 0;
  dlLeftS_ = radio::dl::kUnknown;
  radio::card::Request rq;
  rq.url = e->url;
  rq.path = path;
  rq.resume = true;  // a part left by a dropped connection is gone on from
  rq.maxBytes = pg::kMaxBookBytes;
  rq.ctx = this;
  rq.cancel = &FindBooksActivity::fetchCut;
  rq.progress = &FindBooksActivity::downloadProgress;
  audio::log::line("book find: download #%lu (%s, %llu bytes) to %s", static_cast<unsigned long>(p.book.id),
                   p.choice == 1 ? "with images" : "text only", static_cast<unsigned long long>(e->bytes), path);
  findnet::watch(hooks_);
  const radio::card::Outcome o = radio::card::download(rq);
  findnet::unwatch();
  char part[sizeof(path) + 16];
  snprintf(part, sizeof(part), "%s.part", path);
  if (o.result == radio::card::Result::Done) {
    // A real EPUB is a ZIP container (as the OPDS browser checks): an error page saved as one is refused.
    uint8_t magic[4] = {};
    {
      HalFile check = Storage.open(path, O_RDONLY);
      if (check) {
        check.read(magic, sizeof(magic));
        check.close();
      }
    }
    if (magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 && magic[3] == 4) {
      afterDownload(path);
      return;
    }
    audio::log::line("book find: %s is not an EPUB (%02x%02x%02x%02x): removed", path, magic[0], magic[1], magic[2],
                     magic[3]);
    Storage.remove(path);
    RenderLock lock(*this);
    dl_ = Dl::Failed;
    return;
  }
  if (o.result == radio::card::Result::Cancelled) {
    // Stopped by the user (its button, or Back): the part goes, as Podcasts' X takes an episode's.
    removeIf(part);
    char len[sizeof(part) + 8];
    snprintf(len, sizeof(len), "%s.len", part);
    removeIf(len);
    RenderLock lock(*this);
    dl_ = Dl::Choose;
    return;
  }
  RenderLock lock(*this);
  dl_ = Dl::Failed;
  dlNoWifi_ = o.result == radio::card::Result::NoWifi;
  dlPassing_ = o.result == radio::card::Result::LowMemory || o.result == radio::card::Result::Busy;
}

// The book is in /books: the Library builds its index again when it is next shown, the book goes on top of Recent,
// and the page says so.
void FindBooksActivity::afterDownload(const char* path) {
  Page& p = *top().page;
  const char* title = p.book.title[0] ? p.book.title : p.shownTitle;
  char author[pg::kAuthorBytes];
  if (p.shownAuthor[0]) {
    snprintf(author, sizeof(author), "%s", p.shownAuthor);
  } else {
    pg::displayName(p.book.author, author, sizeof(author));
  }
  clearBookCache(path);  // a cache left by another book of the same name
  ::library::markLibraryIndexDirty();
  {
    psram::Scope inPsram;  // the recent list's strings, and the fold's
    RECENT_BOOKS.addBook(path, title, author, "");
    addOwned(title, author);
    if (cameCount_ < kMaxCame) {
      came_[cameCount_].key = pg::keyOf(title, author);
      snprintf(came_[cameCount_].path, sizeof(came_[cameCount_].path), "%s", path);
      cameCount_++;
    }
  }
  audio::log::line("book find: #%lu downloaded to %s; on top of Recent, the index to be built again",
                   static_cast<unsigned long>(p.book.id), path);
#if CROSSFADE_AUDIO
  net::downloadsFinished("a Library book's download");  // 7a-21: the quiet restart at the next still moment
#endif
  RenderLock lock(*this);
  snprintf(p.path, sizeof(p.path), "%s", path);
  p.owned = true;
  dl_ = Dl::Done;
}

// --- The Library's books ------------------------------------------------------------------------------------------

// Every book in the Library's index as its two keys (PSRAM, 8 bytes and its record a book). An index being built
// again (a download, a file copied) gives none: no ✓ until it is.
void FindBooksActivity::loadOwned() {
  free(owned_);
  owned_ = nullptr;
  ownedCount_ = ownedCap_ = 0;
  if (::library::isLibraryIndexDirty()) return;
  ::library::LibraryIndexFile index;
  if (!index.open(::library::libraryIndexPath())) return;
  const int n = index.bookCount();
  ownedCap_ = n + 16;
  owned_ = static_cast<Owned*>(psram::alloc(sizeof(Owned) * static_cast<size_t>(ownedCap_)));
  if (!owned_) {
    ownedCap_ = 0;
    index.close();
    return;
  }
  for (int i = 0; i < n; i++) {
    ::library::ClixRecord rec{};
    if (!index.readRecord(static_cast<uint16_t>(i), rec)) continue;
    owned_[ownedCount_++] = Owned{pg::keyOfIndexed(rec.fold, rec.foldLen, rec.authorKey, rec.authorKeyLen),
                                  static_cast<uint16_t>(i)};
  }
  index.close();
}

int FindBooksActivity::ownedIndex(const char* title, const char* author) const {
  if (!owned_ || ownedCount_ == 0) return -1;
  const pg::Key k = pg::keyOf(title, author);
  for (int i = 0; i < ownedCount_; i++) {
    if (pg::sameBook(owned_[i].key, k)) return i;
  }
  return -1;
}

void FindBooksActivity::addOwned(const char* title, const char* author) {
  const pg::Key k = pg::keyOf(title, author);
  if (ownedCount_ >= ownedCap_) {
    const int cap = ownedCap_ + 16;
    void* grown = psram::grow(owned_, sizeof(Owned) * static_cast<size_t>(cap));
    if (!grown) return;
    owned_ = static_cast<Owned*>(grown);
    ownedCap_ = cap;
  }
  owned_[ownedCount_++] = Owned{k, 0xFFFF};
  // The lists held show the ✓ now too.
  RenderLock lock(*this);
  for (int d = 0; d <= depth_; d++) {
    gutenberg::BookList* list = stack_[d].list;
    if (!list) continue;
    for (int i = 0; i < list->count(); i++) {
      pg::Entry& e = list->at(i);
      if (!e.inLibrary && pg::sameBook(pg::keyOf(e.title, e.author), k)) e.inLibrary = true;
    }
  }
}

bool FindBooksActivity::ownedPath(const uint16_t ordinal, char* out, const size_t cap) {
  out[0] = '\0';
  ::library::LibraryIndexFile index;
  if (!index.open(::library::libraryIndexPath())) return false;
  ::library::ClixRecord rec{};
  std::string path;
  {
    psram::Scope inPsram;
    if (index.readRecord(ordinal, rec) && index.readPath(rec, path)) snprintf(out, cap, "%s", path.c_str());
  }
  index.close();
  return out[0] != '\0';
}

// --- Language ---------------------------------------------------------------------------------------------------

// The language chosen in Find, kept on the card ("*" for all languages); at first the interface's own.
void FindBooksActivity::loadLanguage() {
  language_[0] = '\0';
  HalFile f = Storage.open(kLanguageFile, O_RDONLY);
  if (f) {
    char buf[8] = {};
    const int n = f.read(buf, sizeof(buf) - 1);
    f.close();
    for (int i = 0; i < n; i++) {
      if (buf[i] == '\n' || buf[i] == '\r') buf[i] = '\0';
    }
    if (n > 0 && strcmp(buf, "*") == 0) return;
    if (n > 0 && pg::languageIndex(buf) >= 0) {
      snprintf(language_, sizeof(language_), "%s", buf);
      return;
    }
  }
  const int lang = static_cast<int>(I18N.getLanguage());
  snprintf(language_, sizeof(language_), "%s",
           pg::languageForInterface(lang >= 0 && lang < static_cast<int>(Language::_COUNT) ? LANGUAGE_CODES[lang] : "EN"));
}

void FindBooksActivity::saveLanguage() {
  Storage.mkdir(kDir);
  HalFile f = Storage.open(kLanguageFile, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;
  const char* v = language_[0] ? language_ : "*";
  f.write(reinterpret_cast<const uint8_t*>(v), strlen(v));
  f.write(reinterpret_cast<const uint8_t*>("\n"), 1);
  f.close();
}

const char* FindBooksActivity::languageLabel() const {
  return language_[0] ? pg::languageName(language_) : tr(STR_LIBFIND_ALL_LANGUAGES);
}

// --- Books that cannot be downloaded ------------------------------------------------------------------------------

void FindBooksActivity::loadHidden() {
  hiddenCount_ = 0;
  HalFile f = Storage.open(kHiddenFile, O_RDONLY);
  if (!f) return;
  uint32_t n = 0;
  bool digits = false;
  char buf[64];
  for (int got = f.read(buf, sizeof(buf)); got > 0; got = f.read(buf, sizeof(buf))) {
    for (int i = 0; i < got; i++) {
      const char c = buf[i];
      if (c >= '0' && c <= '9') {
        n = n * 10 + static_cast<uint32_t>(c - '0');
        digits = true;
        continue;
      }
      if (digits && n && hiddenCount_ < kMaxHidden) hidden_[hiddenCount_++] = n;
      n = 0;
      digits = false;
    }
  }
  if (digits && n && hiddenCount_ < kMaxHidden) hidden_[hiddenCount_++] = n;
  f.close();
}

void FindBooksActivity::hideBook(const uint32_t id) {
  if (!id) return;
  bool known = false;
  for (int i = 0; i < hiddenCount_ && !known; i++) known = hidden_[i] == id;
  if (!known) {
    // The last kMaxHidden: the oldest goes first.
    if (hiddenCount_ == kMaxHidden) {
      memmove(hidden_, hidden_ + 1, sizeof(hidden_[0]) * (kMaxHidden - 1));
      hiddenCount_--;
    }
    hidden_[hiddenCount_++] = id;
    Storage.mkdir(kDir);
    HalFile f = Storage.open(kHiddenFile, O_WRONLY | O_CREAT | O_TRUNC);
    if (f) {
      char line[16];
      for (int i = 0; i < hiddenCount_; i++) {
        const int len = snprintf(line, sizeof(line), "%lu\n", static_cast<unsigned long>(hidden_[i]));
        f.write(reinterpret_cast<const uint8_t*>(line), static_cast<size_t>(len));
      }
      f.close();
    }
  }
  // Out of the lists under the page; the row it was opened from is the next book's now.
  for (int d = 0; d < depth_; d++) {
    Frame& f = stack_[d];
    if (!f.list) continue;
    const int at = f.list->removeId(id);
    if (at < 0) continue;
    f.trimmed = true;
    if (f.keyId == HitRow && f.keyValue > at) f.keyValue--;
  }
  audio::log::line("book find: %lu cannot be downloaded: left out of lists (%d kept)", static_cast<unsigned long>(id),
                   hiddenCount_);
}

// --- Drawing ------------------------------------------------------------------------------------------------------

void FindBooksActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  const Frame& f = top();
  if (f.level == Level::Book) {
    drawBook(f);
  } else {
    // The back link, then the title (a long category or author name on two lines).
    ui::pageHeader(renderer, ui::kBackTop, backWordOf(depth_), "");
    const Face tf = face::pageTitle();
    linesIn(renderer, tf, ui::kSide, ui::kBackTop + ui::kBackH, ui::contentW(), titleOf(f), 2, lineBox(tf));
    switch (f.level) {
      case Level::Menu:
        drawMenu(listTop(Level::Menu));
        break;
      case Level::Search:
        drawField(headerBottom() + kFieldGap);
        drawList(f);
        break;
      case Level::Categories:
      case Level::Language:
        drawLines(f);
        break;
      default:
        drawList(f);
        break;
    }
  }
  focus_.ring(renderer, hits_, &ringBoxes_);  // keys alone (none on a touch reader)
  renderer.displayBuffer(cleanNext_.exchange(false) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  frames_.fetch_add(1);
}

void FindBooksActivity::drawMenu(const int y0) {
  const GfxRenderer& r = renderer;
  const Face lf = face::rowLabel();
  const Face vf = face::rowValue();
  const int h = menuRowH();
  const char* labels[kMenuItems] = {tr(STR_SEARCH), tr(STR_LIBFIND_POPULAR), tr(STR_LIBFIND_LATEST),
                                    tr(STR_LIBFIND_CATEGORIES), tr(STR_LIBFIND_LANGUAGE)};
  for (int i = 0; i < kMenuItems; i++) {
    const int y = y0 + i * h;
    const int ix = ui::mx(ui::kSide + 2, kIcon);
    const int iy = y + (h - kIcon) / 2;
    switch (i) {
      case kMenuSearch:
        magnifier(r, ix, iy, kIcon);
        break;
      case kMenuPopular:
        bars(r, ix, iy, kIcon);
        break;
      case kMenuLatest:
        spark(r, ix, iy, kIcon);
        break;
      case kMenuCategories:
        squares(r, ix, iy, kIcon);
        break;
      default:
        globe(r, ix, iy, kIcon);
        break;
    }
    const int labelX = ui::kSide + 36;
    int labelW = ui::contentRight() - 30 - labelX;
    if (i == kMenuLanguage) {
      const char* value = languageLabel();
      const int vw = std::min(textWidth(r, vf, value), labelW / 2);
      ui::textTo(r, vf, ui::contentRight() - 26, centred(vf, y, h), value, kInk, vw);
      labelW -= vw + 12;
    }
    ui::textFrom(r, lf, labelX, centred(lf, y, h), labels[i], kInk, labelW);
    ui::chevronNext(r, ui::contentRight() - 10, y + (h - 16) / 2);
    if (i + 1 < kMenuItems) rule(r, y + h - 1);
    hits_.add(ui::kSide, y, ui::contentW(), h, HitMenu, i);
  }
  // The credit at the foot (3a): the source and the catalogue's own words, small and grey.
  const Face cf = face::small();
  const int lastBase = ui::screenH() - 28 - (lineBox(cf) - baseline(cf, 0));
  const int firstBase = lastBase - lineBox(cf);
  const int ruleY = firstBase - baseline(cf, 0) - 12;
  if (ruleY > y0 + kMenuItems * h + 8) {
    rule(r, ruleY);
    ui::textFrom(r, cf, ui::kSide, firstBase, tr(STR_LIBFIND_SOURCE), kGrey, ui::contentW());
    ui::textFrom(r, cf, ui::kSide, lastBase, tr(STR_LIBFIND_PUBLIC_DOMAIN), kGrey, ui::contentW());
  }
}

void FindBooksActivity::drawField(const int y) {
  const GfxRenderer& r = renderer;
  frame(r, ui::kSide, y, ui::contentW(), kFieldH, 2);
  magnifier(r, ui::mx(ui::kSide + 12, 24), y + (kFieldH - 24) / 2, 24);
  const Face f = face::body();
  const int tx = ui::kSide + 12 + 24 + 10;
  ui::textFrom(r, f, tx, centred(f, y, kFieldH), query_, kInk, ui::contentRight() - 12 - tx);
  hits_.add(ui::kSide, y, ui::contentW(), kFieldH, HitField);
  // Keys alone: its ring clear of its frame.
  ringBoxes_.add(ui::kSide - ui::kFocusOut, y - ui::kFocusOut, ui::contentW() + 2 * ui::kFocusOut,
                 kFieldH + 2 * ui::kFocusOut, HitField);
}

void FindBooksActivity::drawState(const Frame& f, const int y) {
  const GfxRenderer& r = renderer;
  const Face mf = face::rowLabel();
  const int w = ui::contentW();
  if (f.load == Load::Loading || f.load == Load::Empty) {
    ui::textFrom(r, mf, ui::kSide, baseline(mf, y), tr(STR_LOADING), kInk, w);
    return;
  }
  if (f.load == Load::Failed) {
    ui::textFrom(r, mf, ui::kSide, baseline(mf, y), tr(STR_PODCAST_COULD_NOT_LOAD), kInk, w);
    int by = y + lineBox(mf) + 18;
    if (f.noWifi) {
      const Face rf = face::body();
      ui::textFrom(r, rf, ui::kSide, baseline(rf, y + lineBox(mf) + 6), tr(STR_PODCAST_NO_WIFI_CONNECTION), kInk, w);
      by = y + lineBox(mf) + 6 + lineBox(rf) + 18;
    }
    const Face bf = face::bodyStrong();
    const int bw = textWidth(r, bf, tr(STR_CF_RS_TRY_AGAIN)) + 36;
    const int bh = std::max(kTryAgainH, lineBox(bf) + 18);
    const int bx = ui::mx(ui::kSide, bw);
    ui::button(r, bx, by, bw, bh, tr(STR_CF_RS_TRY_AGAIN));
    hits_.add(bx, by, bw, bh, HitTryAgain);
    return;
  }
  ui::textFrom(r, mf, ui::kSide, baseline(mf, y), tr(STR_LIBFIND_NO_BOOKS_FOUND), kInk, w);
}

void FindBooksActivity::drawCount(const Frame& f) {
  char count[48];
  const int n = rowCount(f);
  pg::countLabel(count, sizeof(count), f.first, rows(f.level), n, listLevel(f.level) && f.list && f.list->more());
  if (!count[0]) return;
  // At the bottom right in either direction, as the Library keeps it.
  textRight(renderer, face::bodyMedium(), ui::contentRight(), ui::screenH() - kCountFromBottom, count);
}

void FindBooksActivity::drawList(const Frame& f) {
  const GfxRenderer& r = renderer;
  const int top = listTop(f.level);
  const int n = rowCount(f);
  // The first page coming, a page past the ones held coming, a failure, or nothing found.
  if (f.load != Load::Ready || n == 0 || f.first >= n) {
    drawState(f, top + 8);
    return;
  }
  const Face tf = face::rowLabel();
  const Face af = face::tiny();
  const int per = rows(f.level);
  const int h = bookRowH();
  const int maxW = ui::contentW() - kCheck - 12;
  for (int i = f.first; i < n && i < f.first + per; i++) {
    const pg::Entry& e = f.list->at(i);
    const int y = top + (i - f.first) * h;
    // The title on up to two lines; the author takes what is left of three (a long name wraps when the title fits
    // one line, frame 3f).
    const int titleLines = std::max(1, wrapLines(r, tf, e.title, maxW, 2));
    const int authorLines = e.author[0] ? std::max(1, wrapLines(r, af, e.author, maxW, 3 - titleLines)) : 0;
    const int block = titleLines * lineBox(tf) + authorLines * lineBox(af);
    const int textTop = y + (h - block) / 2;
    linesIn(r, tf, ui::kSide, textTop, maxW, e.title, 2, lineBox(tf));
    if (authorLines) {
      linesIn(r, af, ui::kSide, textTop + titleLines * lineBox(tf), maxW, e.author, authorLines, lineBox(af), kGrey);
    }
    if (e.inLibrary) tick(r, ui::mx(ui::contentRight() - kCheck, kCheck), textTop + (lineBox(tf) - kCheck) / 2, kCheck);
    if (i + 1 < n && i + 1 < f.first + per) hairline(r, ui::kSide, y + h - 1, ui::contentW());
    hits_.add(ui::kSide, y, ui::contentW(), h, HitRow, i);
  }
  drawCount(f);
}

void FindBooksActivity::drawLines(const Frame& f) {
  const GfxRenderer& r = renderer;
  const Face lf = face::rowLabel();
  const int top = listTop(f.level);
  const int h = lineRowH();
  const int n = rowCount(f);
  const int per = rows(f.level);
  const bool languages = f.level == Level::Language;
  const int chosen = language_[0] ? pg::languageIndex(language_) + 1 : 0;
  for (int i = f.first; i < n && i < f.first + per; i++) {
    const int y = top + (i - f.first) * h;
    const char* label = languages ? (i == 0 ? tr(STR_LIBFIND_ALL_LANGUAGES) : pg::language(i - 1).name)
                                  : categoryName(i);
    ui::textFrom(r, lf, ui::kSide, centred(lf, y, h), label, kInk, ui::contentW() - 36);
    if (!languages) {
      ui::chevronNext(r, ui::contentRight() - 10, y + (h - 16) / 2);
    } else if (i == chosen) {
      tick(r, ui::mx(ui::contentRight() - kCheck, kCheck), y + (h - kCheck) / 2, kCheck);
    }
    if (i + 1 < n && i + 1 < f.first + per) rule(r, y + h - 1);
    hits_.add(ui::kSide, y, ui::contentW(), h, HitRow, i);
  }
  drawCount(f);
}

// The cover in its box (the placeholder until it is here).
void FindBooksActivity::drawCover(const Page& p, const int x, const int y) {
  home::drawBookFit(renderer, p.cover, ui::mx(x, kCoverW), y, kCoverW, kCoverH, true);
}

// The cover and, beside it, the author (a tap: the author's books), the language and the first subjects. Returns
// the y under both.
int FindBooksActivity::drawBookTop(const Page& p, const int y) {
  const GfxRenderer& r = renderer;
  drawCover(p, ui::kSide, y);
  const int mx0 = ui::kSide + kCoverW + 16;
  const int mw = ui::contentRight() - mx0;
  const Face af = face::caption();
  const Face mf = face::tiny();
  int my = y;
  const char* author = p.shownAuthor;
  const bool tappable = p.book.authorId && depth_ + 1 < kMaxDepth;
  if (author[0]) {
    // The name on up to two lines, the chevron after its last line (room kept for it on every line).
    const int w = tappable ? mw - 18 : mw;
    const int n = std::max(1, linesIn(r, af, mx0, my, w, author, 2, lineBox(af)));
    if (tappable) {
      const int last = lastLineWidth(r, af, author, w, 2);
      ui::chevronNext(r, mx0 + last + 6, my + (n - 1) * lineBox(af) + (lineBox(af) - 16) / 2);
    }
    my += n * lineBox(af);
    if (tappable) {
      hits_.add(ui::mx(mx0, mw), y, mw, my - y, HitAuthor);
      // Keys alone: the ring round the name, 7 px of paper before it and above it (the cover 6 px further), its foot
      // in the 4 px over the language's line.
      constexpr int kBefore = 10;
      constexpr int kAbove = 8;
      ringBoxes_.add(ui::mx(mx0 - kBefore, mw + kBefore + ui::kFocusOut), y - kAbove, mw + kBefore + ui::kFocusOut,
                     my - y + kAbove + 3, HitAuthor);
    }
    my += 4;
  }
  if (p.book.language[0]) {
    ui::textFrom(r, mf, mx0, baseline(mf, my), pg::languageName(p.book.language), kInk, mw);
    my += lineBox(mf) + 4;
  }
  if (p.book.subjects[0][0]) {
    char subjects[140];
    snprintf(subjects, sizeof(subjects), "%s%s%s", p.book.subjects[0], p.book.subjects[1][0] ? " \xC2\xB7 " : "",
             p.book.subjects[1]);
    // Beside the cover as far as it goes, and two lines at the least (under it when the name took the room).
    const int lines = std::max(2, (y + kCoverH - my) / lineBox(mf));
    my += linesIn(r, mf, mx0, my, mw, subjects, std::min(3, lines), lineBox(mf)) * lineBox(mf);
  }
  return std::max(y + kCoverH, my);
}

void FindBooksActivity::drawBook(const Frame& f) {
  const GfxRenderer& r = renderer;
  ui::pageHeader(r, ui::kBackTop, backWordOf(depth_), "");
  const Face tf = face::pageTitle();
  const int titleTop = ui::kBackTop + ui::kBackH + 2;
  const int lines = linesIn(r, tf, ui::kSide, titleTop, ui::contentW(), titleOf(f), kTitleLines, kTitleStep);
  int y = titleTop + std::max(1, lines) * kTitleStep + 14;
  if (!f.page) return;
  const Page& p = *f.page;
  if (f.load != Load::Ready) {
    drawState(f, y);
    return;
  }
  y = drawBookTop(p, y);
  const int x = ui::kSide;
  const int w = ui::contentW();
  const Face bf = face::bodyStrong();
  const Face lf = face::caption();
  const Face sf = face::tiny();
  const int buttonH = std::max(56, lineBox(bf) + 28);
  // A status row: rules above and below, an optional ✓, a bold line and a line under it.
  const auto statusRow = [&](const int top, const bool check, const char* bold, const char* plain) {
    const int textH = lineBox(bf) + (plain ? lineBox(sf) : 0);
    const int h = std::max(60, textH + 12);
    rule(r, top);
    int tx = x;
    if (check) {
      tick(r, ui::mx(x, kCheck), top + (h - kCheck) / 2, kCheck);
      tx = x + kCheck + 12;
    }
    const int t0 = top + (h - textH) / 2;
    ui::textFrom(r, bf, tx, baseline(bf, t0), bold, kInk, x + w - tx);
    if (plain) ui::textFrom(r, sf, tx, baseline(sf, t0 + lineBox(bf)), plain, kInk, x + w - tx);
    rule(r, top + h - 1);
    return top + h;
  };
  if (p.owned || dl_ == Dl::Done) {
    // 5e: Read, and the fact.
    y += 16;
    ui::button(r, x, y, w, buttonH, tr(STR_LIBFIND_READ), true);
    hits_.add(x, y, w, buttonH, HitButton);
    ringBoxes_.add(x - ui::kFocusOut, y - ui::kFocusOut, w + 2 * ui::kFocusOut, buttonH + 2 * ui::kFocusOut,
                   HitButton);  // keys alone: clear of the button
    y = statusRow(y + buttonH + 12, true, tr(STR_LIBFIND_IN_YOUR_LIBRARY), nullptr);
  } else if (p.book.copyrighted || (!pg::chosen(p.book, 0) && !pg::chosen(p.book, 1))) {
    // 5f: nothing to download, said plainly.
    y = statusRow(y + 12, false, p.book.copyrighted ? tr(STR_LIBFIND_COPYRIGHTED) : tr(STR_LIBFIND_NOT_AVAILABLE),
                  p.book.copyrighted ? tr(STR_LIBFIND_NOT_AVAILABLE) : nullptr);
  } else {
    // The editions, each with its size (5a, 5b), when there are two.
    char mb[2][24];
    const pg::Edition* eds[2] = {&p.book.text, &p.book.images};
    for (int i = 0; i < 2; i++) {
      char n[16];
      pg::sizeNumber(eds[i]->bytes, n, sizeof(n));
      snprintf(mb[i], sizeof(mb[i]), tr(STR_LIBFIND_MB_FORMAT), n);
    }
    if (p.book.text.url[0] && p.book.images.url[0]) {
      y += 16;
      const int segH = std::max(64, lineBox(lf) + lineBox(sf) + 14);
      frame(r, x, y, w, segH, 2);
      const char* names[2] = {tr(STR_LIBFIND_TEXT_ONLY), tr(STR_LIBFIND_WITH_IMAGES)};
      const int half = w / 2;
      for (int i = 0; i < 2; i++) {
        const int sx = ui::mx(x + i * half, i == 0 ? half : w - half);
        const int sw = i == 0 ? half : w - half;
        const bool on = p.choice == i;
        const bool can = pg::chosen(p.book, i) != nullptr;
        const int t0 = y + (segH - lineBox(lf) - lineBox(sf)) / 2;
        if (on) {
          r.fillRect(sx, y, sw, segH, true);
          textWhiteIn(r, lf, sx, sw, baseline(lf, t0), names[i], sw - 8);
          textWhiteIn(r, sf, sx, sw, baseline(sf, t0 + lineBox(lf)), mb[i], sw - 8);
        } else {
          textCenter(r, lf, sx + sw / 2, baseline(lf, t0), names[i], kInk, sw - 8);
          textCenter(r, sf, sx + sw / 2, baseline(sf, t0 + lineBox(lf)), mb[i], kInk, sw - 8);
          if (!can) veil(r, sx + 2, y + 2, sw - 4, segH - 4);  // over 64 MB: not offered
        }
        if (can) hits_.add(sx, y, sw, segH, HitEdition, i);
        // Keys alone: the choice is one target, its ring round both (Settings > Audio's Output).
        ringBoxes_.add(x - ui::kFocusOut, y - ui::kFocusOut, w + 2 * ui::kFocusOut, segH + 2 * ui::kFocusOut,
                       HitEdition, i);
      }
      r.fillRect(x + half, y, 1, segH, true);
      y += segH;
    }
    // The one button (5a-5d).
    y += 12;
    const pg::Edition* e = pg::chosen(p.book, p.choice);
    const int choice = e ? p.choice : 0;
    char label[96];
    switch (dl_) {
      case Dl::Waiting:
        ui::button(r, x, y, w, buttonH, tr(STR_PODCAST_WAITING_FOR_AUDIO));
        break;
      case Dl::Downloading: {
        char have[16];
        pg::progressNumber(dlHave_.load(), have, sizeof(have));
        const uint32_t total = dlTotal_.load() ? dlTotal_.load() : static_cast<uint32_t>(eds[choice]->bytes);
        char whole[24];
        char n[16];
        pg::sizeNumber(total, n, sizeof(n));
        snprintf(whole, sizeof(whole), tr(STR_LIBFIND_MB_FORMAT), n);
        snprintf(label, sizeof(label), tr(STR_LIBFIND_DOWNLOADING_FORMAT), have, whole);
        ui::button(r, x, y, w, buttonH, label);
        // The bar fills from the left in either direction (CfUi.h: a bar is not mirrored).
        const uint32_t got = std::min(dlHave_.load(), total);
        if (total) r.fillRect(x, y + buttonH - 8, static_cast<int>(static_cast<uint64_t>(w) * got / total), 8, true);
        break;
      }
      default:
        snprintf(label, sizeof(label), tr(STR_LIBFIND_DOWNLOAD_FORMAT), mb[choice]);
        ui::button(r, x, y, w, buttonH, label, e != nullptr);
        if (!e) veil(r, x, y, w, buttonH);
        break;
    }
    if (e || dl_ == Dl::Waiting || dl_ == Dl::Downloading) hits_.add(x, y, w, buttonH, HitButton);
    ringBoxes_.add(x - ui::kFocusOut, y - ui::kFocusOut, w + 2 * ui::kFocusOut, buttonH + 2 * ui::kFocusOut,
                   HitButton);  // keys alone: clear of the button
    y += buttonH;
    if (dl_ == Dl::Failed) {
      // 7a-18: internal RAM short for a moment (or the network busy) reads as what it is: a load to try again (the
      // button is there for it).
      y = statusRow(y + 12, false, dlPassing_ ? tr(STR_PODCAST_COULD_NOT_LOAD) : tr(STR_LIBFIND_DOWNLOAD_FAILED),
                    dlNoWifi_ ? tr(STR_PODCAST_NO_WIFI_CONNECTION) : nullptr);
    }
    // 7a-18: its time left once the speed is known, then (Bluetooth on, nothing playing) the row that turns it off.
    if (dl_ == Dl::Downloading) {
      char left[64] = "";
      const uint32_t s = dlLeftS_.load();
      if (s != radio::dl::kUnknown) {
        radio::dl::leftText(radio::dl::leftOf(s), tr(STR_DL_LEFT_MIN_FORMAT), tr(STR_DL_LEFT_HOURS_FORMAT),
                            tr(STR_DL_LEFT_HOURS_MIN_FORMAT), left, sizeof(left));
      }
      if (left[0]) {
        y += 8;
        ui::textFrom(r, sf, x, baseline(sf, y), left, kInk, w);
        y += lineBox(sf);
      }
    }
    if (fasterAsked_ && !radio::fast::bluetoothOn()) fasterAsked_ = false;
    if (!fasterAsked_ && radio::dl::fasterRowShown(radio::fast::bluetoothOn(), audio::Player::get().playing(),
                                                   dl_ == Dl::Downloading)) {
      // A whole row, rules above and below, its words in bold and whole (two lines when one is too short).
      const int top = y + 12;
      const int n = std::max(1, wrapLines(r, bf, tr(STR_DL_FASTER_ROW), w, 2));
      const int h = std::max(60, n * lineBox(bf) + 24);
      rule(r, top);
      linesIn(r, bf, x, top + (h - n * lineBox(bf)) / 2, w, tr(STR_DL_FASTER_ROW), 2, lineBox(bf));
      rule(r, top + h - 1);
      hits_.add(x, top, w, h, HitFaster);
      y = top + h;
    }
  }
  // The description, down to the foot; "…" where it runs past it.
  if (p.book.summary[0]) {
    const Face df = face::body();
    const int top = y + 16;
    const int maxLines = (ui::screenH() - kPageBottom - top) / lineBox(df);
    if (maxLines > 0) linesIn(r, df, x, top, w, p.book.summary, maxLines, lineBox(df));
  }
}

// --- Keys alone (8a) -------------------------------------------------------------------------------------------------

// Passed over by the keys: Search's field while its list is coming (the ring comes with the rows), and the edition
// on the right when the one on the left is offered (the choice is one target).
bool FindBooksActivity::skipTarget(const ui::Hit& hit, const void* self) {
  const auto* me = static_cast<const FindBooksActivity*>(self);
  if (hit.id == HitField) {
    const Frame& f = me->top();
    return f.load == Load::Loading || f.load == Load::Empty;
  }
  if (hit.id == HitEdition && hit.value != 0) {
    for (int i = 0; i < me->hits_.size(); i++) {
      if (me->hits_.at(i).id == HitEdition && me->hits_.at(i).value == 0) return true;
    }
  }
  return false;
}

int FindBooksActivity::walkFocus(const int delta, const bool wrap) {
  ui::HitFocus& focus = focus_.focus();
  const int from = focus.find(hits_, skipTarget, this);
  if (from < 0) return focus.settle(hits_, skipTarget, this);  // nothing ringed yet: the first target is the move
  const int to = ui::walkStep(hits_, from, delta, wrap, rtl(), nullptr, nullptr, skipTarget, this);
  if (to < 0 || to == from) return -1;
  focus.focusOn(hits_.at(to).id, hits_.at(to).value);
  focus.settle(hits_, skipTarget, this);
  return to;
}

// A page after the one shown: rows held past it, or the next ones to ask for (as turnPage() turns).
bool FindBooksActivity::pageAfter(const Frame& f) const {
  if (!listLevel(f.level) && f.level != Level::Categories && f.level != Level::Language) return false;
  const int n = rowCount(f);
  const int next = f.first + rows(f.level);
  if (next < n) return true;
  return listLevel(f.level) && f.list && f.list->more() && f.load == Load::Ready && n > 0;
}

void FindBooksActivity::keyShowRow(const int index) {
  Frame& f = top();
  const int per = std::max(1, rows(f.level));
  focus_.focus().focusOn(HitRow, index);
  if (index / per * per == f.first) return;  // on this page: the ring moves
  f.first = index / per * per;
  if (f.list && f.list->count() > 0) f.load = Load::Ready;
  if (++turnsSinceClean_ >= 5) {  // as turnPage()
    turnsSinceClean_ = 0;
    cleanNext_ = true;
  }
}

void FindBooksActivity::keyBack() {
  if (depth_ == 0) {
    leave();
    return;
  }
  {
    RenderLock lock(*this);
    pop();
    focus_.focus().focusOn(top().keyId, top().keyValue);
  }
  requestUpdate();
}

bool FindBooksActivity::keys() {
  const ui::FocusKey key = keyIn_.poll(mappedInput, millis());
  if (key.kind == ui::FocusKey::Kind::None) return false;
  handleKey(key);
  return true;
}

// The render lock held. Up/Down: one target a press in reading order, the page following (ListKeys.h pagedStep()).
// thisPageOnly (a key while a request waits): only a step that stays on the page shown is taken; false for one that
// would show another page (nothing is done).
bool FindBooksActivity::upDownKey(const bool down, const bool repeat, const bool thisPageOnly) {
  using apps::audioui::PagedStep;
  Frame& f = top();
  ui::HitFocus& focus = focus_.focus();
  const int from = focus.find(hits_, skipTarget, this);
  const ui::Hit at = from >= 0 ? hits_.at(from) : ui::Hit{};
  const bool menu = f.level == Level::Menu;
  const bool listed = !menu && f.level != Level::Book;  // a level with rows in pages
  const int n = rowCount(f);
  const int per = std::max(1, rows(f.level));
  if (from < 0) {
    if (focus.settle(hits_, skipTarget, this) >= 0) requestUpdate();  // the first target
    return true;
  }
  const bool ahead = ui::walkStep(hits_, from, down ? 1 : -1, false, rtl(), nullptr, nullptr, skipTarget, this) >= 0;
  const bool firstRowLater = listed && at.id == HitRow && at.value == f.first && f.first > 0;
  const bool shown = menu || (listed && f.first < n && (!listLevel(f.level) || f.load == Load::Ready));
  const PagedStep step = apps::audioui::pagedStep(down, repeat, ahead, firstRowLater, listed && pageAfter(f), shown);
  if (thisPageOnly) {
    const auto elsewhere = [&](const int index) { return index / per * per != f.first; };
    if (step == PagedStep::NextPage || step == PagedStep::PrevPage) return false;
    if (!menu && step == PagedStep::First && elsewhere(0)) return false;
    if (!menu && step == PagedStep::Last && elsewhere(std::max(0, n - 1))) return false;
  }
  switch (step) {
    case PagedStep::Walk:
      if (walkFocus(down ? 1 : -1, false) >= 0) requestUpdate();
      break;
    case PagedStep::Round:
      if (walkFocus(down ? 1 : -1, true) >= 0) requestUpdate();
      break;
    case PagedStep::Stay:
      break;
    case PagedStep::NextPage: {
      const int next = f.first + per;
      if (next < n) {
        keyShowRow(next);
      } else {
        // Past the last page held: the next 25, the ring on the first of them once they are here.
        f.first = next;
        focus.focusOn(HitRow, next);
        want(Job::More);
      }
      requestUpdate();
      break;
    }
    case PagedStep::PrevPage:
      keyShowRow(std::min(n, f.first) - 1);
      requestUpdate();
      break;
    case PagedStep::First:
      if (menu) {
        focus.focusOn(HitMenu, 0);
      } else {
        keyShowRow(0);
      }
      requestUpdate();
      break;
    case PagedStep::Last:
      if (menu) {
        focus.focusOn(HitMenu, kMenuItems - 1);
      } else {
        keyShowRow(n - 1);
      }
      requestUpdate();
      break;
  }
  return true;
}

void FindBooksActivity::handleKey(const ui::FocusKey& key) {
  using Key = ui::FocusKey::Kind;
  if (key.kind == Key::Back) {
    keyBack();
    return;
  }
  RenderLock lock(*this);
  Frame& f = top();
  ui::HitFocus& focus = focus_.focus();
  const int from = focus.find(hits_, skipTarget, this);
  const ui::Hit at = from >= 0 ? hits_.at(from) : ui::Hit{};
  const bool listed = f.level != Level::Menu && f.level != Level::Book;  // a level with rows in pages
  switch (key.kind) {
    case Key::Up:
    case Key::Down:
      upDownKey(key.kind == Key::Down, key.repeat, false);
      return;
    case Key::Left:
    case Key::Right: {
      const int step = ui::sideStep(key.kind == Key::Right, rtl());
      if (from >= 0 && at.id == HitEdition && f.page) {
        // The edition on that side of the chosen one, when it is offered (as a tap on it).
        const int to = apps::audioui::pairSide(f.page->choice, step);
        if (to >= 0 && pg::chosen(f.page->book, to)) {
          f.page->choice = to;
          if (dl_ == Dl::Failed) dl_ = Dl::Choose;
          requestUpdate();
        }
        return;
      }
      if (!listed) return;
      const int before = f.first;
      const bool row = from >= 0 && at.id == HitRow;
      lock.unlock();
      turnPage(step);  // a page before or after (none past the ends; the next ones asked for past the last held)
      RenderLock again(*this);
      if (row && top().first != before) focus.focusOn(HitRow, top().first);
      return;
    }
    case Key::Confirm: {
      if (!confirmUp_) {
        confirmUp_ = true;  // pressed while a request waited, let go after it: not a choice
        return;
      }
      if (from < 0 || key.repeat) return;
      ui::Hit hit = at;
      if (at.id == HitEdition && f.page) {
        // Confirm on the choice picks the other one, as a tap on it (when it is offered).
        const int other = f.page->choice == 0 ? 1 : 0;
        if (!pg::chosen(f.page->book, other)) return;
        hit.value = static_cast<int16_t>(other);
      }
      f.keyId = at.id;  // where Back brings the ring to this level
      f.keyValue = at.value;
      const int depth = depth_;
      lock.unlock();
      onHit(hit);
      RenderLock again(*this);
      const Frame& now = top();
      if (depth_ > depth) {
        // A level opened: the ring on the book's button, the language chosen, or its first row (once drawn).
        if (now.level == Level::Book) {
          focus.focusOn(HitButton, 0);
        } else if (now.level == Level::Language) {
          focus.focusOn(HitRow, language_[0] ? pg::languageIndex(language_) + 1 : 0);
        } else {
          focus.focusOn(HitRow, now.first);
        }
      } else if (depth_ < depth) {
        focus.focusOn(now.keyId, now.keyValue);  // a language chosen: back on the menu's Language
      }
      return;
    }
    default:
      return;
  }
}

// A key while a request waits (findnet). Only one that does what a tap does ends it (afterRequest() hands it to
// handleKey(); S2, as acts() for a tap): Confirm on a target, Left/Right turning a list's page or picking the other
// edition, Up/Down past the page's end (another page). Up/Down on the page move the ring and the request goes on.
// While the page's cover comes in Confirm is held for it, as a tap that stays on the page is (B1); while a book comes
// in the ring moves on its page and the download goes on: Confirm on its button stops it (as a tap), on Download
// faster turns Bluetooth off. A Confirm pressed while an earlier request waited and let go in this one is no choice.
bool FindBooksActivity::keysHook(void* self, const ui::FocusKey::Kind key) {
  using Key = ui::FocusKey::Kind;
  auto* me = static_cast<FindBooksActivity*>(self);
  RenderLock lock(*me);
  if (key == Key::Confirm && !me->confirmUp_) {
    me->confirmUp_ = true;
    return false;
  }
  ui::HitFocus& focus = me->focus_.focus();
  const int at = focus.find(me->hits_, skipTarget, me);
  const ui::Hit hit = at >= 0 ? me->hits_.at(at) : ui::Hit{};
  if (me->running_ == Job::Cover && key == Key::Confirm && at >= 0 && hit.id != HitAuthor) {
    if (!me->tapHeld_) {
      me->tapHeld_ = true;
      me->tapX_ = hit.x + hit.w / 2;
      me->tapY_ = hit.y + hit.h / 2;
      me->tapAtMs_ = millis();
    }
    return false;
  }
  if (me->running_ == Job::Download) {
    if (key == Key::Confirm) {
      if (at >= 0 && hit.id == HitFaster) {
        lock.unlock();
        me->fasterTap();
        return false;
      }
      return at >= 0 && hit.id == HitButton;
    }
    if ((key == Key::Up || key == Key::Down) && me->walkFocus(key == Key::Down ? 1 : -1, true) >= 0) {
      me->requestUpdate();
    }
    return false;
  }
  bool any = false;
  for (int i = 0; i < me->hits_.size() && !any; i++) any = !skipTarget(me->hits_.at(i), me);
  if (!any) return false;
  const Frame& f = me->top();
  switch (key) {
    case Key::Confirm:
      return at >= 0;
    case Key::Left:
    case Key::Right: {
      const int step = ui::sideStep(key == Key::Right, rtl());
      if (at >= 0 && hit.id == HitEdition && f.page) {
        const int to = apps::audioui::pairSide(f.page->choice, step);
        return to >= 0 && pg::chosen(f.page->book, to);
      }
      const bool listed = f.level != Level::Menu && f.level != Level::Book;
      return listed && (step < 0 ? f.first > 0 : me->pageAfter(f));
    }
    case Key::Up:
    case Key::Down:
      return !me->upDownKey(key == Key::Down, false, true);  // moved on this page: the request goes on
    default:
      return false;
  }
}

}  // namespace cf::library

#endif  // CROSSFADE_AUDIO
