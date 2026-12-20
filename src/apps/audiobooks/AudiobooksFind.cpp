// Audiobooks' Find (7a-17, mock-up "Audiobooks & Find" frames 3a 3c-3g 4a-4e 5a-5f): LibriVox's catalogue
// (LibriVox.h) searched and browsed from the Find row of the Audiobooks list, and a book's page with one button,
// Download (BookDownloads.h). A menu (Search, Popular, Genres, New releases, Language and the credit at its foot),
// lists of books (the Podcasts row: a cover tile, the title on up to two lines, "Author · 13 h 7 min", ✓ on a book
// already on the card; 7a-19: the rows' covers fetched for the page shown, findCoverStep()), the genres and languages
// (built in), and a book's page: its
// cover, title, author, genre, chapters and length, its reader, ONE button, the download's status row, the
// description to the foot of the screen.
//
// Requests: one per action, on the radio's Wi-Fi and network code beside the earbuds (radio/CardDownload.h fetch()),
// read as they come (nothing held but the books): a list's page (50 books, about 15 KB), the next 50 only when the
// user turns past the last page held, a book's page (5 to 80 KB), a Popular row's id (about 2 KB, then its page), and
// the page's one cover (archive.org's tile, about 23 KB; only while Wi-Fi is already up; 7a-19: over a station that
// plays only while its sound in hand covers the borrow, radio/RadioHandoff.h borrowPlan()). A request runs once the
// frame that says "Loading…" is on the panel; meanwhile Back, a tap on something that acts or a page turn ends it and
// is acted on (apps/podcasts/FindNet.h; 7a-19: a tap that stays on the page waits for the page's cover instead). While
// books download, a request cuts the chapter coming in (its part kept) and is made first.
//
// Laid out left to right and mirrored right to left as the list is; the faces follow the interface text size.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PsramAlloc.h>
#include <TrustedTime.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "AudiobooksApp.h"
#include "BookDownloads.h"
#include "LibriVox.h"
#include "MappedInputManager.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/podcasts/FindNet.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#include "crossfade/library/LibraryPages.h"
#include "crossfade/ui/CfFonts.h"
#include "crossfade/ui/CfGeometry.h"
#include "crossfade/ui/CfGfx.h"
#include "radio/CardDownload.h"
#include "radio/RadioHandoff.h"

// The firmware's renderer and input, defined in main.cpp.
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::audiobooks {

using namespace apps::audioui;
namespace lv = librivox;
namespace findnet = apps::podcasts::findnet;
using Kind = cf::ui::FocusKey::Kind;

namespace {

constexpr const char* kDir = "/.crosspoint/audiobook-find";
constexpr const char* kLanguageFile = "/.crosspoint/audiobook-find/language.txt";
constexpr int kFieldH = 52;
constexpr int kSegH = 44;
constexpr int kCheck = 26;
constexpr int kPageCover = 120;
constexpr int kButtonH = 52;
constexpr int kTryAgainH = 44;
constexpr int kStatusMinH = 56;
constexpr int kMenuItems = 5;
constexpr int kFoot = 70;
constexpr uint64_t kListMax = 256 * 1024;  // a list's answer (50 books: about 15 KB)
constexpr uint64_t kBookMax = 512 * 1024;  // a book's (600 sections: about 400 KB)
constexpr uint64_t kLookupMax = 64 * 1024;
constexpr uint64_t kCoverMax = 150 * 1024;
constexpr int kCoverFilesMax = 300;  // pictures kept on the card before they are all let go
// 7a-19: the list's covers (archive.org's tile for each row's item). archive.org asks automated clients for a
// descriptive User-Agent (cf::about::userAgent()), delays between requests, few at a time, a back-off after an error
// and on 429 (archive.org/developers/bots.html, read 2026-12-15): one request at a time, only for the rows shown, at
// least kListCoverGapMs from the end of one to the next, each picture kept on the card (never asked for again), a
// failure of the connection asked again kCoverRetries times at most after kCoverBackOffMs x the failures in a row,
// covers stopped for the page after kCoverFailsMax in a row, and kRateLimitMs (doubling, kRateLimitMaxMs at most)
// after a 429 or 503 (its Retry-After is not read: a minute is longer than archive.org's usual ask).
constexpr uint32_t kListCoverGapMs = 0;  // 7a-21, the owner: no spacing (was 1000 ms); one at a time, the back-offs kept
constexpr int kCoverRetries = 2;
constexpr int kCoverFailsMax = 3;
constexpr uint32_t kCoverBackOffMs = 5000;
constexpr uint32_t kRateLimitMs = 60000;
constexpr uint32_t kRateLimitMaxMs = 600000;
// 7a-19 (B1): the longest a tap on the book's page waits for the page's cover to come in.
constexpr uint32_t kTapHoldMs = 2500;

Face cfFace(const cf::Face& f) { return Face{f.id, f.style}; }
Face titleFace() { return cfFace(cf::face::rowLabel()); }
Face metaFace() { return cfFace(cf::face::tiny()); }
Face bodyFace() { return cfFace(cf::face::body()); }
Face strongFace() { return cfFace(cf::face::bodyStrong()); }

int measureMeta(void* ctx, const char* s) { return textWidth(*static_cast<AppCanvas*>(ctx), metaFace(), s); }

void chevron(AppCanvas& d, const int width, const int y, const int rowH) {
  icon(d, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d, width - kPageMargin - 20, 20),
       y + rowH / 2 - 10, 20);
}

uint32_t nameHash(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  return h;
}

// An archive.org item's picture on the card (the book's page and, 7a-19, the list's rows share it).
void coverFileFor(const char* item, char* out, const size_t cap) {
  snprintf(out, cap, "%s/c%08lx.jpg", kDir, static_cast<unsigned long>(nameHash(item)));
}

// A JPEG at path, or nothing (the covers are made from JPEGs).
bool keepJpeg(const char* path) {
  HalFile file = Storage.open(path, O_RDONLY);
  uint8_t head[2] = {};
  const bool jpeg = file && file.read(head, 2) == 2 && head[0] == 0xFF && head[1] == 0xD8;
  file.close();
  if (!jpeg) Storage.remove(path);
  return jpeg;
}

// archive.org asked for fewer requests (or was not able to answer): not a failure of this picture.
bool rateLimited(const radio::card::Outcome& o) {
  return o.result == radio::card::Result::Refused && (o.httpStatus == 429 || o.httpStatus == 503);
}

// A failure of the connection, worth asking again once the network is back (not an answer about the picture).
bool transientFailure(const radio::card::Outcome& o) {
  using radio::card::Result;
  return (o.result == Result::Failed && o.httpStatus == 0) || o.result == Result::LowMemory ||
         o.result == Result::NoWifi;
}

bool leapYear(const int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

// The firmware's build day (__DATE__, "Dec 15 2026") as unix time: New releases' floor while the clock is not known.
int64_t buildDay() {
  static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  static const int kBefore[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  const char* d = __DATE__;
  int month = 0;
  for (int m = 0; m < 12; m++) {
    if (strncmp(kMonths + m * 3, d, 3) == 0) month = m;
  }
  const int day = atoi(d + 4);
  const int year = atoi(d + 7);
  int64_t days = 0;
  for (int y = 1970; y < year; y++) days += leapYear(y) ? 366 : 365;
  days += kBefore[month] + day - 1;
  if (month > 1 && leapYear(year)) days++;
  return days * 86400;
}

}  // namespace

// Find's state: the levels shown (a stack), their lists, and the book page. In PSRAM (make()).
struct AudiobooksApp::FindState {
  enum class Level : uint8_t { Menu, Results, Popular, Genres, Family, Genre, Latest, Languages, Page };
  enum class Load : uint8_t { Empty, Loading, Ready, Failed };
  enum class Job : uint8_t { None, List, More, Lookup, Book, Cover };
  struct Frame {
    Level level = Level::Menu;
    int top = 0;     // the first row of the page shown
    int genre = -1;  // Family: its top genre; Genre: the genre
    Load load = Load::Empty;
    bool noWifi = false;
    bool moreFailed = false;       // the next page could not be read
    lv::BookList* list = nullptr;  // list levels (PSRAM)
    // 8a, keys alone: the target the ring was on when a level was opened over this one (Back brings it there again).
    int16_t keyId = 0;
    int16_t keyValue = 0;
  };
  static constexpr int kMaxDepth = 6;

  Frame stack[kMaxDepth];
  int depth = 0;
  bool authorMode = false;  // Search: Title | Author
  char query[64] = {};
  char language[48] = {};
  // The book page.
  lv::Book* book = nullptr;  // PSRAM
  lv::Entry entry;           // the row it was opened from (shown until the book is read)
  Load bookLoad = Load::Empty;
  bool bookNoWifi = false;
  char coverFile[96] = {};
  bool coverTried = false;
  char from[64] = {};  // the list's title: the page's back word
  // The request.
  Job job = Job::None;
  bool jobShown = false;
  lv::Reader* reader = nullptr;
  bool readerBroken = false;
  bool lastCut = false;
  // 7a-19: the last request was put off: a station that plays had too little sound in hand to lend the network
  // (findnet::Status::Busy, radio/RadioHandoff.h); asked again from retryAtMs on, the frame as it is.
  bool lastBusy = false;
  uint32_t retryAtMs = 0;
  findnet::InputHooks hooks;
  // 7a-19 (B1): the page's cover is coming in; a tap on the page that acts without leaving it (the button, the status
  // row) is held until the cover is in (kTapHoldMs at most, then the cover is cut and asked for again after) and acted
  // on then. Back and the back link end it at once, as before.
  bool coverRunning = false;
  bool tapHeld = false;
  int tapX = 0;
  int tapY = 0;
  uint32_t tapAtMs = 0;
  int pageCoverFails = 0;  // B5: the page's cover failed for the connection: asked again (kCoverRetries at most)
  uint32_t pageCoverAtMs = 0;
  // 7a-19 (B3): the list's covers: the rows of the page shown whose picture is not on the card, fetched one at a time
  // between the user's actions (a press ends one and is acted on), kListCoverGapMs apart, and kept on the card.
  static constexpr int kCoverQueue = 12;
  static constexpr int kFailedCovers = 48;
  int coverQueue[kCoverQueue] = {};
  int coverCount = 0;
  bool coversDirty = true;
  uint32_t failedCovers[kFailedCovers] = {};
  int failedCount = 0;
  struct CoverRetry {
    uint32_t hash;
    uint8_t tries;
  };
  CoverRetry coverRetries[kCoverQueue] = {};
  int coverRetryNext = 0;
  int coverFailsInRow = 0;
  uint32_t coverWaitUntilMs = 0;
  uint32_t coverBackOffMs = 0;  // archive.org said 429 or 503: the next one waits this long (doubling)
  // Layout, from the last draw.
  int menuH = 72;
  int lineH = 56;
  int buttonY = -1;
  int statusY = -1;
  int statusH = 0;
  int tryAgainY = -1;
  int tryAgainW = 0;
  int segX = 0;
  int segW = 0;
  int segSplit = 0;
  // The books on the card, as keys (the ✓); made once a visit.
  std::vector<uint64_t, psram::Allocator<uint64_t>> owned;
  bool ownedMade = false;

  static FindState* make() {
    void* mem = psram::alloc(sizeof(FindState));
    return mem ? new (mem) FindState() : nullptr;
  }
  static void destroy(FindState* f) {
    if (!f) return;
    for (Frame& fr : f->stack) freeList(fr);
    if (f->book) {
      f->book->~Book();
      free(f->book);
    }
    f->~FindState();
    free(f);
  }
  static void freeList(Frame& fr) {
    if (!fr.list) return;
    fr.list->~BookList();
    free(fr.list);
    fr.list = nullptr;
  }
  Frame& top() { return stack[depth]; }
  const Frame& top() const { return stack[depth]; }
  static bool listLevel(const Level l) {
    return l == Level::Results || l == Level::Popular || l == Level::Genre || l == Level::Latest;
  }
  static bool lineLevel(const Level l) { return l == Level::Genres || l == Level::Family || l == Level::Languages; }
  static int rowsTop(const Level l) {
    return l == Level::Results ? kPageHeaderBottom + 12 + kFieldH + 8 : kPageHeaderBottom + 16;
  }
  bool push(const Level l) {
    if (depth + 1 >= kMaxDepth) return false;
    Frame& f = stack[++depth];
    freeList(f);
    f = Frame{};
    f.level = l;
    job = Job::None;
    return true;
  }
  void pop() {
    freeList(stack[depth]);
    stack[depth] = Frame{};
    if (depth > 0) depth--;
  }
  // A request to make once the frame that says so is up (a cover: at once, the page is up).
  void want(const Job j) {
    job = j;
    jobShown = j == Job::Cover;
    if (j == Job::List || j == Job::More) top().load = Load::Loading;
    if (j == Job::Lookup || j == Job::Book) bookLoad = Load::Loading;
  }

  const char* title(const int d) const {
    const Frame& fr = stack[d];
    switch (fr.level) {
      case Level::Menu:
        return tr(STR_LIBFIND_FIND);
      case Level::Results:
        return tr(STR_SEARCH);
      case Level::Popular:
        return tr(STR_LIBFIND_POPULAR);
      case Level::Genres:
        return tr(STR_ABFIND_GENRES);
      case Level::Family:
      case Level::Genre:
        return lv::genreShown(fr.genre);
      case Level::Latest:
        return tr(STR_ABFIND_NEW_RELEASES);
      case Level::Languages:
        return tr(STR_LIBFIND_LANGUAGE);
      case Level::Page:
        return book && bookLoad == Load::Ready ? book->title : entry.title;
    }
    return "";
  }
  // The back link's word: the level under this one's title ("‹ Find", "‹ Crime & Mystery Fiction", "‹ Search").
  const char* back() const {
    if (depth == 0) return tr(STR_APP_AUDIOBOOKS);
    if (stack[depth].level == Level::Page) return from;
    return title(depth - 1);
  }
  // Rows of a level: its list's books, the genres, a genre's family, the languages, the menu.
  int count(const Frame& fr) const {
    switch (fr.level) {
      case Level::Menu:
        return kMenuItems;
      case Level::Genres:
        return lv::topGenreCount();
      case Level::Family:
        return lv::familyCount(fr.genre);
      case Level::Languages:
        return lv::languageCount();
      case Level::Page:
        return 0;
      default:
        return fr.list ? fr.list->count() : 0;
    }
  }
};

using FLevel = AudiobooksApp::FindState::Level;

// --- Opening and leaving --------------------------------------------------------------------------------------------

void AudiobooksApp::openFind() {
  if (!find_) {
    lv::setAllocator(&psram::alloc, &psram::grow, &free);
    find_ = FindState::make();
  }
  if (!find_) {
    audio::log::line("audiobook find: no memory for it");
    return;
  }
  FindState& f = *find_;
  while (f.depth > 0) f.pop();
  f.stack[0] = FindState::Frame{};
  f.job = FindState::Job::None;
  f.hooks.ctx = this;
  f.hooks.acts = &AudiobooksApp::findActsHook;
  f.hooks.turns = &AudiobooksApp::findTurnsHook;
  f.hooks.keys = &AudiobooksApp::findKeysHook;
  keys_.focusOn(kKeyFindMenu, 0);  // keys alone: the menu opens with the ring on Search
  // The language chosen last; at first the reader's interface language's when LibriVox has books in it.
  char saved[48] = "";
  {
    HalFile file = Storage.open(kLanguageFile, O_RDONLY);
    if (file) {
      const int n = file.read(saved, sizeof(saved) - 1);
      saved[n > 0 ? n : 0] = '\0';
      if (char* nl = strchr(saved, '\n')) *nl = '\0';
    }
  }
  if (lv::languageIndex(saved) < 0) {
    const int lang = static_cast<int>(I18N.getLanguage());
    snprintf(saved, sizeof(saved), "%s",
             lv::languageForUi(lang >= 0 && lang < static_cast<int>(Language::_COUNT) ? LANGUAGE_CODES[lang] : "EN"));
  }
  snprintf(f.language, sizeof(f.language), "%s", saved);
  // The pages' pictures are let go now and then, all at once (small, and fetched again when wanted): once per
  // start-up, when there are more than kCoverFilesMax (as Podcasts' Find does).
  static bool trimmed = false;
  if (!trimmed) {
    trimmed = true;
    int pictures = 0;
    for (int pass = 0; pass < 2; pass++) {
      HalFile folder = Storage.open(kDir, O_RDONLY);
      if (!folder || !folder.isDirectory()) break;
      char name[64];
      char path[96];
      for (HalFile file = folder.openNextFile(); file; file = folder.openNextFile()) {
        file.getName(name, sizeof(name));
        file.close();
        if (name[0] != 'c' || !strstr(name, ".jpg")) continue;
        if (pass == 0) {
          pictures++;
        } else {
          snprintf(path, sizeof(path), "%s/%s", kDir, name);
          Storage.remove(path);
        }
      }
      if (pass == 0 && pictures <= kCoverFilesMax) break;
      if (pass == 1) audio::log::line("audiobook find: %d pictures on the card let go", pictures);
    }
  }
  f.owned.clear();
  f.ownedMade = false;
  screen_ = Screen::Find;
  covers_.clear();
  full_ = true;
}

void AudiobooksApp::closeFind() {
  if (find_) {
    while (find_->depth > 0) find_->pop();
    find_->job = FindState::Job::None;
  }
  screen_ = Screen::Library;
  keys_.focusOn(kKeyFind);  // keys alone: the ring back on the Find row
  covers_.clear();
  full_ = true;
}

// The ✓: the books on the card as keys (made once a visit, again when a book comes in), and the lists marked.
void AudiobooksApp::markOwned() {
  if (!find_) return;
  FindState& f = *find_;
  psram::Scope psramFirst;  // the folds' strings
  if (!f.ownedMade) {
    f.owned.clear();
    f.owned.reserve(books_.size());
    for (const audio::BookEntry& b : books_) f.owned.push_back(lv::ownedKey(b.title, b.author));
    f.ownedMade = true;
  }
  for (int d = 0; d <= f.depth; d++) {
    lv::BookList* list = f.stack[d].list;
    for (int i = 0; list && i < list->count(); i++) {
      lv::Entry& e = list->at(i);
      const uint64_t k = lv::ownedKey(e.title, e.author);
      e.onCard = k != 0 && std::find(f.owned.begin(), f.owned.end(), k) != f.owned.end();
    }
  }
}

int AudiobooksApp::bookOnCard(const char* title, const char* author) const {
  psram::Scope psramFirst;
  const uint64_t k = lv::ownedKey(title, author);
  if (k == 0) return -1;
  for (size_t i = 0; i < books_.size(); i++) {
    if (lv::ownedKey(books_[i].title, books_[i].author) == k) return static_cast<int>(i);
  }
  return -1;
}

// --- Drawing
// ----------------------------------------------------------------------------------------------------------

int AudiobooksApp::findRows() const {
  const FindState& f = *find_;
  const FLevel l = f.top().level;
  if (l == FLevel::Menu) return kMenuItems;
  const int h = FindState::lineLevel(l) ? f.lineH : layout_.rowH;
  return std::max(1, (height_ - kFoot - FindState::rowsTop(l)) / std::max(1, h));
}

// A genre's or a language's line (frames 4b, 4e): on two lines when it does not fit one (never cut while there is
// room), the row taller by a line then.
const char* AudiobooksApp::findLineLabel(const int i) const {
  const FindState::Frame& fr = find_->top();
  if (fr.level == FLevel::Languages) return lv::language(i);
  return lv::genreShown(fr.level == FLevel::Genres ? lv::topGenre(i) : lv::familyMember(fr.genre, i));
}

int AudiobooksApp::findLineH(const int i) const {
  const int w = width_ - 2 * kPageMargin - 40;
  const bool two = wrapCut(d_, titleFace(), findLineLabel(i), w, 2).size() > 1;
  return find_->lineH + (two ? layout_.titleStep : 0);
}

// The rows of the page that starts at `first`: the book rows' fixed count, or the line rows that fit.
int AudiobooksApp::findPageRows(const int first) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  if (!FindState::lineLevel(fr.level)) return findRows();
  const int n = f.count(fr);
  const int bottom = height_ - kFoot;
  int y = FindState::rowsTop(fr.level);
  int k = 0;
  for (int i = first; i < n; i++) {
    const int h = findLineH(i);
    if (y + h > bottom && k > 0) break;
    y += h;
    k++;
  }
  return std::max(1, k);
}

// The first row of the page that holds `index`.
int AudiobooksApp::findPageOf(const int index) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  if (!FindState::lineLevel(fr.level)) return cf::library::pageStart(index, findRows());
  int start = 0;
  for (;;) {
    const int next = start + findPageRows(start);
    if (index < next || next >= f.count(fr)) return start;
    start = next;
  }
}

void AudiobooksApp::drawFind() {
  FindState& f = *find_;
  measure();
  f.menuH = std::max(72, layout_.titleLine + 40);
  f.lineH = std::max(56, layout_.titleLine + 24);
  f.tryAgainY = -1;
  f.buttonY = -1;
  f.statusY = -1;
  const FindState::Frame& fr = f.top();
  // Keys alone: a list that is coming has no targets (the ring comes with its rows).
  const bool keyed = !FindState::listLevel(fr.level) || fr.load == FindState::Load::Ready ||
                     fr.load == FindState::Load::Failed;
  if (fr.level == FLevel::Page) {
    drawFindPage();
  } else {
    int titleW = width_ - 2 * kPageMargin;
    if (fr.level == FLevel::Results) {
      // Title | Author where Podcasts has Update (frame 3c): the chosen one solid.
      const Face sf = strongFace();
      const int tw = textWidth(d_, sf, tr(STR_LIBRARY_TAB_TITLE)) + 28;
      const int aw = textWidth(d_, sf, tr(STR_LIBRARY_TAB_AUTHOR)) + 28;
      f.segW = tw + aw;
      f.segSplit = tw;
      f.segX = width_ - kPageMargin - f.segW;
      const int sy = kPageHeaderBottom - kSegH - 2;
      thickRect(d_, mirrorX(d_, f.segX, f.segW), sy, f.segW, kSegH, 2, true);
      const int ty = sy + (kSegH - lineHeight(d_, sf)) / 2;
      for (int k = 0; k < 2; k++) {
        const int cx = f.segX + (k == 0 ? 0 : tw);
        const int cw = k == 0 ? tw : aw;
        const int x = mirrorX(d_, cx, cw);
        const bool on = (k == 1) == f.authorMode;
        if (on) d_.fillRect(x, sy, cw, kSegH, true);
        textCenter(d_, sf, x + cw / 2, ty, k == 0 ? tr(STR_LIBRARY_TAB_TITLE) : tr(STR_LIBRARY_TAB_AUTHOR), cw - 8,
                   !on);
      }
      d_.drawFastVLine(mirrorX(d_, f.segX + tw, 1), sy, kSegH, true);
      titleW = width_ - 2 * kPageMargin - f.segW - 12;
      // Keys alone: the choice is one target (Left/Right pick a side, Confirm the other: Settings > Audio's Output).
      if (keyed) keys_.add(mirrorX(d_, f.segX, f.segW), sy, f.segW, kSegH, kKeyFindSegment);
    }
    drawPageHeader(d_, width_, f.title(f.depth), f.back(), titleW);
    if (fr.level == FLevel::Results) {
      // The search field: what was searched for; a tap opens the keyboard.
      const int fy = kPageHeaderBottom + 12;
      const int w = width_ - 2 * kPageMargin;
      thickRect(d_, kPageMargin, fy, w, kFieldH, 2, true);
      magnifier(d_, mirrorX(d_, kPageMargin + 14, 22), fy + (kFieldH - 22) / 2, 22);
      const Face qf = bodyFace();
      textFrom(d_, qf, kPageMargin + 46, fy + (kFieldH - lineHeight(d_, qf)) / 2, f.query, w - 46 - 14);
      // Keys alone: its ring clear of its frame.
      if (keyed) keys_.add(kPageMargin, fy - cf::ui::kFocusOut, w, kFieldH + 2 * cf::ui::kFocusOut, kKeyFindField);
    }
    f.coversDirty = true;  // 7a-19: the rows shown may have changed
    if (fr.level == FLevel::Menu) {
      drawFindMenu();
    } else if (FindState::listLevel(fr.level) && fr.top >= f.count(fr)) {
      drawFindState(FindState::rowsTop(fr.level) + 24);
    } else {
      drawFindRows();
    }
  }
  if (f.job != FindState::Job::None) f.jobShown = true;
}

// The menu (frame 3a): Search, Popular, Genres, New releases, Language (the one chosen before the chevron), and the
// credit at the foot.
void AudiobooksApp::drawFindMenu() {
  FindState& f = *find_;
  const Face tf = titleFace();
  const char* labels[kMenuItems] = {tr(STR_SEARCH), tr(STR_LIBFIND_POPULAR), tr(STR_ABFIND_GENRES),
                                    tr(STR_ABFIND_NEW_RELEASES), tr(STR_LIBFIND_LANGUAGE)};
  const int top = kPageHeaderBottom + 16;
  for (int i = 0; i < kMenuItems; i++) {
    const int y = top + i * f.menuH;
    const int ix = mirrorX(d_, kPageMargin + (model::kCover - 24) / 2, 24);
    const int iy = y + (f.menuH - 24) / 2;
    if (i == 0) magnifier(d_, ix, iy, 24);
    if (i == 1) findChart(d_, ix, iy, 24);
    if (i == 2) findGrid(d_, ix, iy, 24);
    if (i == 3) findSpark(d_, ix, iy, 24);
    if (i == 4) findGlobe(d_, ix, iy, 24);
    const int tx = kPageMargin + model::kCover + 14;
    int labelW = width_ - kPageMargin - 30 - tx;
    if (i == 4) {
      const Face vf = bodyFace();
      char shown[64];
      fit(d_, vf, f.language, (width_ - 2 * kPageMargin) / 2, shown, sizeof(shown));
      const int vw = textWidth(d_, vf, shown);
      textTo(d_, vf, width_ - kPageMargin - 36, y + (f.menuH - lineHeight(d_, vf)) / 2, shown);
      labelW = std::max(40, labelW - vw - 12);
    }
    textFrom(d_, tf, tx, y + (f.menuH - lineHeight(d_, tf)) / 2, labels[i], labelW);
    chevron(d_, width_, y, f.menuH);
    if (i + 1 < kMenuItems) d_.drawFastHLine(kPageMargin, y + f.menuH - 1, width_ - 2 * kPageMargin, true);
    keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, f.menuH, kKeyFindMenu, i);  // keys alone
  }
  // The credit LibriVox asks for, at the foot over a rule (wrapped, never cut).
  const Face cf = metaFace();
  const int w = width_ - 2 * kPageMargin;
  const auto lines = wrapCut(d_, cf, tr(STR_ABFIND_CREDIT), w, 3);
  int y = height_ - 28 - static_cast<int>(lines.size()) * lineHeight(d_, cf);
  d_.drawFastHLine(kPageMargin, y - 12, w, true);
  for (const auto& l : lines) {
    textFrom(d_, cf, kPageMargin, y, l.c_str(), w);
    y += lineHeight(d_, cf);
  }
}

// Where the rows go when there are none: "Loading…", "Could not load" (its reason, Try again), "No audiobooks found".
void AudiobooksApp::drawFindState(const int y) {
  FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  const Face tf = titleFace();
  const int w = width_ - 2 * kPageMargin;
  const bool page = fr.level == FLevel::Page;
  const FindState::Load load = page ? f.bookLoad : fr.load;
  const bool more = !page && fr.top > 0;  // the page after the last one held
  if (load == FindState::Load::Loading || load == FindState::Load::Empty ||
      (more && fr.list && fr.list->more() && !fr.moreFailed)) {
    textFrom(d_, tf, kPageMargin, y, tr(STR_LOADING), w);
    return;
  }
  if (load == FindState::Load::Failed || (more && fr.moreFailed)) {
    textFrom(d_, tf, kPageMargin, y, tr(STR_PODCAST_COULD_NOT_LOAD), w);
    int by = y + lineHeight(d_, tf) + 18;
    if (page ? f.bookNoWifi : fr.noWifi) {
      const Face rf = bodyFace();
      textFrom(d_, rf, kPageMargin, y + lineHeight(d_, tf) + 2, tr(STR_PODCAST_NO_WIFI_CONNECTION), w);
      by = y + lineHeight(d_, tf) + 2 + lineHeight(d_, rf) + 16;
    }
    const Face bf = strongFace();
    f.tryAgainW = textWidth(d_, bf, tr(STR_CF_RS_TRY_AGAIN)) + 32;
    f.tryAgainY = by;
    const int bx = mirrorX(d_, kPageMargin, f.tryAgainW);
    thickRect(d_, bx, by, f.tryAgainW, kTryAgainH, 2, true);
    textCenter(d_, bf, bx + f.tryAgainW / 2, by + (kTryAgainH - lineHeight(d_, bf)) / 2, tr(STR_CF_RS_TRY_AGAIN));
    keys_.add(bx, by, f.tryAgainW, kTryAgainH, kKeyFindTry);  // keys alone
    return;
  }
  textFrom(d_, tf, kPageMargin, y, tr(STR_ABFIND_NO_BOOKS_FOUND), w);
}

void AudiobooksApp::drawFindRows() {
  FindState& f = *find_;
  FindState::Frame& fr = f.top();
  const int n = f.count(fr);
  const bool lines = FindState::lineLevel(fr.level);
  if (fr.top >= n) fr.top = findPageOf(std::max(0, n - 1));
  const int rows = findPageRows(fr.top);
  const int y0 = FindState::rowsTop(fr.level);
  int y = y0;
  for (int r = 0; r < rows && fr.top + r < n; r++) {
    const bool rule = r + 1 < rows && fr.top + r + 1 < n;
    if (lines) {
      drawFindLineRow(y, fr.top + r, rule);
      y += findLineH(fr.top + r);
    } else {
      drawFindBookRow(y, fr.top + r, rule);
      y += layout_.rowH;
    }
  }
  // "1–5 / 9", "1–5 / 50+" while more may follow; under the last row's place (the book rows') or the last row.
  const bool more = fr.list && fr.list->more();
  if (n > rows || fr.top > 0 || more) {
    char buf[40];
    cf::library::countLabel(buf, sizeof(buf), fr.top, rows, n);
    if (more) snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "+");
    textTo(d_, metaFace(), width_ - kPageMargin, lines ? y + 2 : y0 + rows * layout_.rowH + 2, buf);
  }
}

// A book in a list (frames 3c, 4a, 4c, 4d): its cover (7a-19: archive.org's tile for its item once it is on the card;
// the tile with the book until then), the title on up to two lines, "Author · 13 h 7 min" under it, the ✓ at the end
// when it is on the card.
void AudiobooksApp::drawFindBookRow(const int y, const int i, const bool rule) {
  const FindState& f = *find_;
  const lv::Entry& e = f.top().list->at(i);
  const int h = layout_.rowH;
  const int cx = mirrorX(d_, kPageMargin, model::kCover);
  const int cy = y + (h - model::kCover) / 2;
  audio::CoverRef ref;
  if (e.item[0]) {
    coverFileFor(e.item, ref.path, sizeof(ref.path));
    if (Storage.exists(ref.path)) ref.type = audio::CoverType::Jpeg;
  }
  if (ref.valid()) {
    if (!cover(d_, ref, cx, cy, model::kCover, false, audio::blankart::Kind::Audiobook)) covers_.want(ref, model::kCover);
  } else {
    cover(d_, audio::CoverRef{}, cx, cy, model::kCover, false, audio::blankart::Kind::Audiobook);
  }
  const int tx = kPageMargin + model::kCover + 14;
  const int tw = width_ - kPageMargin - (e.onCard ? kCheck + 10 : 0) - tx;
  const Face tf = titleFace();
  const auto lines = wrapCut(d_, tf, e.title, tw, 2);
  const int titleLines = std::max(1, static_cast<int>(lines.size()));
  char len[48];
  audio::rules::lengthLabel(e.seconds, len, sizeof(len), durationWords());
  model::MetaLines meta;
  model::metaLines(e.author, len, titleLines, tw, &measureMeta, &d_, meta);
  const int step = layout_.titleStep;
  const int blockH = titleLines * step + 2 + meta.lines() * layout_.metaLine;
  int ty = y + (h - blockH) / 2;
  for (const auto& l : lines) {
    textFrom(d_, tf, tx, ty, l.c_str(), tw);
    ty += step;
  }
  ty += 2;
  textFrom(d_, metaFace(), tx, ty, meta.first, tw);
  if (meta.second[0]) textFrom(d_, metaFace(), tx, ty + layout_.metaLine, meta.second, tw);
  if (e.onCard) findCheck(d_, mirrorX(d_, width_ - kPageMargin - kCheck, kCheck), y + (h - kCheck) / 2, kCheck);
  if (rule) d_.drawFastHLine(kPageMargin, y + h - 1, width_ - 2 * kPageMargin, true);
  // Keys alone; not while the list is asked for again (Title | Author: its rows stay until the new ones come).
  if (f.top().load != FindState::Load::Loading) keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyFindRow, i);
}

// One line (frames 4b, 4e): a genre (a chevron), or a language (the ✓ on the one chosen).
void AudiobooksApp::drawFindLineRow(const int y, const int i, const bool rule) {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  const Face tf = titleFace();
  const int h = findLineH(i);
  const int w = width_ - 2 * kPageMargin - 40;
  const auto lines = wrapCut(d_, tf, findLineLabel(i), w, 2);
  const int step = layout_.titleStep;
  int ty = y + (h - (static_cast<int>(lines.size()) - 1) * step - lineHeight(d_, tf)) / 2;
  for (const auto& l : lines) {
    textFrom(d_, tf, kPageMargin, ty, l.c_str(), w);
    ty += step;
  }
  if (fr.level == FLevel::Languages) {
    if (strcmp(lv::language(i), f.language) == 0) {
      findCheck(d_, mirrorX(d_, width_ - kPageMargin - kCheck, kCheck), y + (h - kCheck) / 2, kCheck);
    }
  } else {
    chevron(d_, width_, y, h);
  }
  if (rule) d_.drawFastHLine(kPageMargin, y + h - 1, width_ - 2 * kPageMargin, true);
  keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyFindRow, i);  // keys alone
}

// A LibriVox book's page (frames 5a-5f): the title on as many lines as it takes (up to four), the cover with the
// author, genre, "22 chapters · 6 h 56 min" and the reader beside it, ONE button, the download's status row, then the
// description to the foot of the screen.
void AudiobooksApp::drawFindPage() {
  FindState& f = *find_;
  drawPageHeader(d_, width_, "", f.back());
  const bool ready = f.book && f.bookLoad == FindState::Load::Ready;
  const lv::Book* b = ready ? f.book : nullptr;
  const int w = width_ - 2 * kPageMargin;
  const char* title = f.title(f.depth);
  const Face hf = headlineFor(title);
  const auto titleLines = wrapCut(d_, hf, title, w, 4);
  const int hh = lineHeight(d_, hf);
  int y = kPageHeaderBottom - hh;
  for (size_t k = 0; k < titleLines.size(); k++) {
    textFrom(d_, hf, kPageMargin, y, titleLines[k].c_str(), w);
    y += k + 1 < titleLines.size() ? lineStep(d_, hf) * 11 / 13 + 2 : hh;
  }
  const int coverY = y + 18;
  audio::CoverRef ref;
  if (f.coverFile[0] && Storage.exists(f.coverFile)) {
    snprintf(ref.path, sizeof(ref.path), "%s", f.coverFile);
    ref.type = audio::CoverType::Jpeg;
  }
  if (!cover(d_, ref, mirrorX(d_, kPageMargin, kPageCover), coverY, kPageCover, false,
             audio::blankart::Kind::Audiobook) &&
      ref.valid()) {
    covers_.want(ref, kPageCover);
  }
  const int mx = kPageMargin + kPageCover + 16;
  const int mw = width_ - kPageMargin - mx;
  const Face bf = bodyFace();
  const int bl = lineHeight(d_, bf);
  int my = coverY + 2;
  const auto line = [&](const Face face, const char* s) {
    for (const auto& l : wrapCut(d_, face, s, mw, 2)) {
      textFrom(d_, face, mx, my, l.c_str(), mw);
      my += bl;
    }
  };
  char buf[200];
  line(strongFace(), b ? b->author : f.entry.author);
  if (b && b->genre[0]) line(bf, b->genre);
  char len[48];
  audio::rules::lengthLabel(b ? b->seconds : f.entry.seconds, len, sizeof(len), durationWords());
  if (b) {
    char chapters[48];
    if (b->chapterCount() == 1) {
      snprintf(chapters, sizeof(chapters), "%s", tr(STR_AUDIO_ONE_CHAPTER));
    } else {
      snprintf(chapters, sizeof(chapters), tr(STR_AUDIO_CHAPTER_COUNT_FORMAT), b->chapterCount());
    }
    snprintf(buf, sizeof(buf), "%s \xC2\xB7 %s", chapters, len);
    if (textWidth(d_, bf, buf) <= mw) {
      line(bf, buf);
    } else {
      line(bf, chapters);
      line(bf, len);
    }
    if (b->narrator[0]) {
      snprintf(buf, sizeof(buf), tr(STR_AUDIO_READ_BY_FORMAT), b->narrator);
      line(bf, buf);
    } else if (b->readers > 1) {
      snprintf(buf, sizeof(buf), tr(STR_ABFIND_READ_BY_READERS_FORMAT), b->readers);
      line(bf, buf);
    }
  } else {
    line(bf, len);
  }
  int by = std::max(coverY + kPageCover, my) + 20;
  if (!b) {
    // Not read yet, or it failed: where the button goes.
    drawFindState(by);
    return;
  }
  // The button and the status row: what the queue and the card say of this book.
  const dlq::Queue& q = downloads::queue();
  const int qi = q.find(b->id);
  const int onCard = bookOnCard(b->title, b->author);
  const bool whole = onCard >= 0 && !books_[onCard].partial();
  const Face lf = titleFace();
  const int ly = by + (kButtonH - lineHeight(d_, lf)) / 2;
  f.buttonY = by;
  const auto filled = [&](const char* label) {
    d_.fillRect(kPageMargin, by, w, kButtonH, true);
    textCenter(d_, lf, width_ / 2, ly, label, w - 24, false);
  };
  const auto outlined = [&](const char* label) {
    thickRect(d_, kPageMargin, by, w, kButtonH, 2, true);
    textCenter(d_, lf, width_ / 2, ly, label, w - 24);
  };
  int after = by + kButtonH;
  if (qi >= 0 && q.at(qi).done == 0) {
    // Nothing of it on the card yet (frames 5b, 5c): the button says what the download does.
    const dlq::Entry& e = q.at(qi);
    char words[96];
    stateWords(qi, false, words, sizeof(words));
    outlined(words);
    if (q.stateAt(qi) == dlq::State::Running) {
      const int fill = w * dlq::Queue::permille(e, downloads::chapterPermille()) / 1000;
      d_.fillRect(mirrorX(d_, kPageMargin, std::max(2, fill)), by + kButtonH - 6, std::max(2, fill), 6, true);
    }
  } else if (qi >= 0 || whole) {
    // Listen (frames 5d-5f), and under it how the download stands, or "✓ On this device · 200 MB".
    filled(tr(STR_ABFIND_LISTEN));
    if (qi >= 0) {
      after = drawStatusRow(by + kButtonH + 12, qi);
    } else {
      const int sy = by + kButtonH + 12;
      char size[24];
      lv::sizeText(b->bytes(), size, sizeof(size));
      snprintf(buf, sizeof(buf), tr(STR_ABFIND_ON_THIS_DEVICE_FORMAT), size);
      const Face sf = strongFace();
      const int rowH = std::max(kStatusMinH, lineHeight(d_, sf) + 12);
      d_.drawFastHLine(kPageMargin, sy, w, true);
      findCheck(d_, mirrorX(d_, kPageMargin, 22), sy + (rowH - 22) / 2, 22);
      textFrom(d_, sf, kPageMargin + 34, sy + (rowH - lineHeight(d_, sf)) / 2, buf, w - 34);
      d_.drawFastHLine(kPageMargin, sy + rowH - 1, w, true);
      after = sy + rowH;
    }
  } else if (b->downloadable()) {
    // Download · its size (frame 5a); for a book partly on the card, the size of the rest.
    uint64_t bytes = b->bytes();
    if (onCard >= 0) {
      const audio::BookEntry& be = books_[onCard];
      bytes = bytes * static_cast<uint64_t>(std::max(0, be.chapterCount - be.chaptersOnCard)) /
              static_cast<uint64_t>(std::max(1, be.chapterCount));
    }
    char size[24];
    lv::sizeText(bytes, size, sizeof(size));
    snprintf(buf, sizeof(buf), tr(STR_LIBFIND_DOWNLOAD_FORMAT), size);
    filled(buf);
  } else {
    outlined(tr(STR_LIBFIND_NOT_AVAILABLE));
    f.buttonY = -1;
  }
  // Keys alone: the ring on the page's one button whatever it says (clear of its frame), Confirm as a tap on it.
  keys_.add(kPageMargin, by - cf::ui::kFocusOut, w, kButtonH + 2 * cf::ui::kFocusOut, kKeyFindButton);
  // 7a-18: the book coming in with nothing of it on the card yet: its time left under the button, once known. Then,
  // with Bluetooth on and nothing playing, the row that turns Bluetooth off for speed.
  if (qi >= 0 && q.at(qi).done == 0 && q.stateAt(qi) == dlq::State::Running) {
    char left[64];
    if (leftWords(left, sizeof(left))) {
      textFrom(d_, metaFace(), kPageMargin, after + 8, left, w);
      after += 8 + lineHeight(d_, metaFace());
    }
  }
  fasterRowY_ = -1;
  if (qi >= 0 && fasterRowWanted(qi)) after = drawFasterRow(after + 12);
  // The description: cut with "…" only at the foot of the screen.
  int dy = after + 20;
  const int step = lineHeight(d_, bf);
  const int lines = std::max(0, (height_ - 16 - dy) / std::max(1, step));
  const bool rtlText = cf::rtlText(b->about);
  for (const auto& l : wrapCut(d_, bf, b->about, w, lines)) {
    if (rtlText) {
      textRight(d_, bf, kPageMargin + w, dy, l.c_str());
    } else {
      text(d_, bf, kPageMargin, dy, l.c_str());
    }
    dy += step;
  }
}

// --- Input
// ------------------------------------------------------------------------------------------------------------

int AudiobooksApp::findRowAt(const int y) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  if (fr.level == FLevel::Page) return -1;
  const int top0 = FindState::rowsTop(fr.level);
  if (FindState::lineLevel(fr.level)) {
    int ry = top0;
    const int rows = findPageRows(fr.top);
    for (int r = 0; r < rows && fr.top + r < f.count(fr); r++) {
      const int h = findLineH(fr.top + r);
      if (y >= ry && y < ry + h) return fr.top + r;
      ry += h;
    }
    return -1;
  }
  const int h = fr.level == FLevel::Menu ? f.menuH : FindState::lineLevel(fr.level) ? f.lineH : layout_.rowH;
  if (y < top0 || h <= 0) return -1;
  const int r = (y - top0) / h;
  if (r >= findRows()) return -1;
  const int i = (fr.level == FLevel::Menu ? 0 : fr.top) + r;
  return i < f.count(fr) ? i : -1;
}

// What a tap would do (while a request waits: only such a tap ends it).
bool AudiobooksApp::findActs(const int tapX, const int y) const {
  if (homeLinkHit(tapX, y)) return true;
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  if (f.tryAgainY >= 0 && y >= f.tryAgainY - 6 && y < f.tryAgainY + kTryAgainH + 6 && x < kPageMargin + f.tryAgainW + 6)
    return true;
  if (fr.level == FLevel::Page) {
    return (f.buttonY >= 0 && y >= f.buttonY && y < f.buttonY + kButtonH) ||
           (f.statusY >= 0 && y >= f.statusY && y < f.statusY + f.statusH);
  }
  if (fr.level == FLevel::Results) {
    if (y >= kPageHeaderBottom + 12 && y < kPageHeaderBottom + 12 + kFieldH) return true;
    if (y >= kPageHeaderBottom - kSegH - 8 && y < kPageHeaderBottom && x >= f.segX) return true;
  }
  return findRowAt(y) >= 0;
}

bool AudiobooksApp::findTurns(const int dir) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  if (fr.level == FLevel::Menu || fr.level == FLevel::Page) return false;
  const int rows = findPageRows(fr.top);
  const int n = f.count(fr);
  if (dir < 0) return fr.top > 0;
  return fr.top + rows < n || (fr.list && fr.list->more() && fr.load == FindState::Load::Ready);
}

bool AudiobooksApp::findActsHook(void* self, const int x, const int y) {
  auto* app = static_cast<AudiobooksApp*>(self);
  if (!app->find_ || !app->findActs(x, y)) return false;
  FindState& f = *app->find_;
  // 7a-19 (B1): the page's cover coming in is not cut by a tap that stays on the page (the button, the status row):
  // the tap is held and acted on once the cover is in. The back link leaves: it ends it at once.
  if (f.coverRunning && f.top().level == FLevel::Page && !homeLinkHit(x, y)) {
    if (!f.tapHeld) {
      f.tapHeld = true;
      f.tapX = x;
      f.tapY = y;
      f.tapAtMs = millis();
    }
    return false;
  }
  return true;
}

bool AudiobooksApp::findTurnsHook(void* self, const int dir) {
  auto* app = static_cast<AudiobooksApp*>(self);
  return app->find_ && app->findTurns(dir);
}

void AudiobooksApp::openFindKeyboard() {
  if (pendingScreen_ || !find_) return;
  // 7a-18: the downloads go on behind the keyboard (they are the download task's).
  pendingScreen_ = new (std::nothrow)
      KeyboardEntryActivity(renderer, mappedInputManager, tr(STR_SEARCH), find_->query, 60, InputType::Text);
  if (pendingScreen_) waiting_ = Waiting::Keyboard;
}

// The keyboard's text: Search's results (a new search), on top of the menu.
void AudiobooksApp::findSearchFor(const char* text) {
  if (!find_) return;
  while (text && *text == ' ') text++;
  if (!text || !*text) return;
  FindState& f = *find_;
  snprintf(f.query, sizeof(f.query), "%s", text);
  while (f.depth > 0) f.pop();
  f.push(FLevel::Results);
  f.want(FindState::Job::List);
  keys_.focusOn(kKeyFindRow, 0);  // keys alone: the ring comes with the first book found
  full_ = true;
}

void AudiobooksApp::findOpenPage(const int row) {
  FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  if (!fr.list || row < 0 || row >= fr.list->count()) return;
  snprintf(f.from, sizeof(f.from), "%s", f.title(f.depth));
  f.entry = fr.list->at(row);
  if (!f.book) {
    void* mem = psram::alloc(sizeof(lv::Book));
    f.book = mem ? new (mem) lv::Book() : nullptr;
  }
  if (!f.book) return;
  f.book->clear();
  f.bookLoad = FindState::Load::Empty;
  f.bookNoWifi = false;
  f.coverFile[0] = '\0';
  f.coverTried = false;
  f.pageCoverFails = 0;
  f.pageCoverAtMs = 0;
  if (!f.push(FLevel::Page)) return;
  // A Popular row is archive.org's: its LibriVox number is found first.
  f.want(f.entry.id ? FindState::Job::Book : FindState::Job::Lookup);
  covers_.clear();
  full_ = true;
}

void AudiobooksApp::findTap(const int tapX, const int y) {
  if (!find_) return;
  FindState& f = *find_;
  if (homeLinkHit(tapX, y)) {
    findBack();
    return;
  }
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  FindState::Frame& fr = f.top();
  full_ = true;
  if (f.tryAgainY >= 0 && y >= f.tryAgainY - 6 && y < f.tryAgainY + kTryAgainH + 6 &&
      x < kPageMargin + f.tryAgainW + 6) {
    if (fr.level == FLevel::Page) {
      f.want(f.entry.id ? FindState::Job::Book : FindState::Job::Lookup);
    } else if (fr.top > 0 && fr.moreFailed) {
      fr.moreFailed = false;
      f.want(FindState::Job::More);
    } else {
      f.want(FindState::Job::List);
    }
    return;
  }
  switch (fr.level) {
    case FLevel::Menu: {
      const int r = findRowAt(y);
      if (r == 0) {
        openFindKeyboard();
      } else if (r == 1) {
        f.push(FLevel::Popular);
        f.want(FindState::Job::List);
      } else if (r == 2) {
        f.push(FLevel::Genres);
      } else if (r == 3) {
        f.push(FLevel::Latest);
        f.want(FindState::Job::List);
      } else if (r == 4) {
        f.push(FLevel::Languages);
        // The page with the language chosen.
        f.top().top = findPageOf(std::max(0, lv::languageIndex(f.language)));
      }
      return;
    }
    case FLevel::Results:
      if (y >= kPageHeaderBottom + 12 && y < kPageHeaderBottom + 12 + kFieldH) {
        openFindKeyboard();
        return;
      }
      if (y >= kPageHeaderBottom - kSegH - 8 && y < kPageHeaderBottom && x >= f.segX) {
        // Title | Author: the same words looked up the other way.
        const bool author = x >= f.segX + f.segSplit;
        if (author != f.authorMode) {
          f.authorMode = author;
          fr.top = 0;
          f.want(FindState::Job::List);
        }
        return;
      }
      findOpenPage(findRowAt(y));
      return;
    case FLevel::Popular:
    case FLevel::Genre:
    case FLevel::Latest:
      findOpenPage(findRowAt(y));
      return;
    case FLevel::Genres: {
      const int r = findRowAt(y);
      if (r < 0) return;
      const int g = lv::topGenre(r);
      // A genre with others under it opens them (itself first); one alone opens its books.
      if (lv::familyCount(g) > 1) {
        f.push(FLevel::Family);
        f.top().genre = g;
      } else {
        f.push(FLevel::Genre);
        f.top().genre = g;
        f.want(FindState::Job::List);
      }
      return;
    }
    case FLevel::Family: {
      const int r = findRowAt(y);
      if (r < 0) return;
      const int g = lv::familyMember(fr.genre, r);
      f.push(FLevel::Genre);
      f.top().genre = g;
      f.want(FindState::Job::List);
      return;
    }
    case FLevel::Languages: {
      const int r = findRowAt(y);
      if (r < 0) return;
      snprintf(f.language, sizeof(f.language), "%s", lv::language(r));
      Storage.mkdir(kDir);
      HalFile file = Storage.open(kLanguageFile, O_WRONLY | O_CREAT | O_TRUNC);
      if (file) {
        file.write(reinterpret_cast<const uint8_t*>(f.language), strlen(f.language));
        file.close();
      }
      findBack();
      return;
    }
    case FLevel::Page:
      if (f.buttonY >= 0 && y >= f.buttonY && y < f.buttonY + kButtonH) {
        const dlq::Queue& q = downloads::queue();
        const int qi = f.book ? q.find(f.book->id) : -1;
        const int onCard = f.book ? bookOnCard(f.book->title, f.book->author) : -1;
        const bool whole = onCard >= 0 && !books_[onCard].partial();
        if (qi >= 0 && q.at(qi).done == 0) {
          // Its words say how it stands. 7a-20: a tap always acts and logs: paused (a chapter failed, no room, Pause
          // downloads, a restart), waiting, or marked as coming in with no run on, it goes on as Download now does
          // (with audio playing it waits for the audio to pause); queued or coming in, the log says so.
          const dlq::State st = q.stateAt(qi);
          if (st == dlq::State::Paused || st == dlq::State::Waiting ||
              (st == dlq::State::Running && !downloads::running())) {
            downloads::startAll("the book's page");
          } else {
            audio::log::line("audiobook downloads: the book's page: %s is %s already", q.at(qi).folder,
                             st == dlq::State::Running ? "coming in" : "queued");
          }
          full_ = true;
          return;
        }
        if (qi >= 0 || whole) {
          findListen();
        } else {
          findDownload();
        }
        return;
      }
      if (f.statusY >= 0 && y >= f.statusY && y < f.statusY + f.statusH) {
        openDownloads(Screen::Find);
        return;
      }
      fasterRowTap(y);
      return;
  }
}

void AudiobooksApp::findBack() {
  if (!find_) return;
  FindState& f = *find_;
  f.job = FindState::Job::None;  // what was to be asked for the level left is not
  full_ = true;
  covers_.clear();
  if (f.depth == 0) {
    closeFind();
    return;
  }
  f.pop();
}

bool AudiobooksApp::findTurn(const int dir) {
  if (!find_ || !findTurns(dir)) return false;
  FindState& f = *find_;
  FindState::Frame& fr = f.top();
  const int n = f.count(fr);
  if (dir > 0) {
    fr.top += findPageRows(fr.top);
  } else {
    fr.top = findPageOf(std::max(0, fr.top - 1));
  }
  f.coverFailsInRow = 0;  // 7a-19: this page's covers are tried (those that failed are not asked again)
  // Past the last page held of a list that has more: its next page is asked for (nothing ahead of that).
  if (dir > 0 && fr.top >= n && fr.list && fr.list->more()) {
    fr.moreFailed = false;
    f.want(FindState::Job::More);
  }
  full_ = true;
  return true;
}

// Download on the page: the book's folder, chapter list and cover on the card, the book in the queue; nothing
// plays: the session starts (or the running one takes it in its turn); audio plays: it waits for it to pause.
void AudiobooksApp::findDownload() {
  FindState& f = *find_;
  if (!f.book || f.bookLoad != FindState::Load::Ready) return;
  char folder[dlq::kFolderBytes];
  const bool playing = audio::Player::get().playing();
  const char* cover = f.coverFile[0] && Storage.exists(f.coverFile) ? f.coverFile : "";
  const downloads::Added a = downloads::add(*f.book, cover, playing, folder, sizeof(folder));
  full_ = true;
  // On the download task, now or after the book coming in (7a-18: in the background; nothing opens over the page).
  if (a == downloads::Added::Starts) startDownloads();
}

// Listen: the book on the card plays from where it was left (its first chapter at first); Back from the player comes
// back to this page.
void AudiobooksApp::findListen() {
  FindState& f = *find_;
  if (!f.book) return;
  const int i = bookOnCard(f.book->title, f.book->author);
  if (i < 0) return;
  playerFrom_ = Screen::Find;
  openBook(i);
}

const char* AudiobooksApp::findTitle() const { return find_ ? find_->title(find_->depth) : ""; }

// 7a-18: the LibriVox page of a book in the queue is on screen (its bar and time left move with the download).
bool AudiobooksApp::findShowsQueuedBook() const {
  if (!find_ || screen_ != Screen::Find) return false;
  const FindState& f = *find_;
  return f.depth >= 0 && f.stack[f.depth].level == FindState::Level::Page && f.book &&
         downloads::queue().find(f.book->id) >= 0;
}

void AudiobooksApp::noteFindStatusRow(const int y, const int h) {
  if (!find_) return;
  find_->statusY = y;
  find_->statusH = h;
  keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyFindStatus);  // keys alone: it opens Downloads
}

void AudiobooksApp::destroyFind() {
  FindState::destroy(find_);
  find_ = nullptr;
}

// A book came in (or went): the ✓ is made again from the list of books.
void AudiobooksApp::findBooksChanged() {
  if (!find_) return;
  find_->ownedMade = false;
  markOwned();
}

// --- Requests (main task) -------------------------------------------------------------------------------------------

bool AudiobooksApp::findWaits() const { return find_ && find_->job != FindState::Job::None; }

bool AudiobooksApp::findRequestReady() const { return findWaits() && find_->jobShown; }

bool AudiobooksApp::findCut(void* self) {
  if (findnet::ended()) return true;
  // 7a-19 (B1): a tap held for the page's cover waits kTapHoldMs at most: then the cover is cut and the tap acted on.
  const FindState* f = static_cast<AudiobooksApp*>(self)->find_;
  return f && f->coverRunning && f->tapHeld && millis() - f->tapAtMs >= kTapHoldMs;
}

bool AudiobooksApp::findBody(void* self, const uint8_t* p, const size_t n) {
  FindState& f = *static_cast<AudiobooksApp*>(self)->find_;
  if (!f.reader) return false;
  // What the reader makes as it reads (its strings) goes to PSRAM; the network code around it is left as it is.
  psram::Scope psramFirst;
  if (!f.reader->feed(reinterpret_cast<const char*>(p), n)) {
    f.readerBroken = true;
    return false;
  }
  return true;
}

// GET url, read as it comes by find_->reader. True: the whole answer came and was read. noWifi: no saved network
// joined. lastCut: a press ended it (acted on after it).
bool AudiobooksApp::findFetch(const char* url, const uint64_t max, bool& noWifi) {
  FindState& f = *find_;
  f.readerBroken = false;
  radio::card::Fetch rq;
  rq.url = url;
  rq.maxBytes = max;
  rq.ctx = this;
  rq.cancel = &AudiobooksApp::findCut;
  rq.body = &AudiobooksApp::findBody;
  findnet::watch(f.hooks);
  const uint32_t t0 = millis();
  const radio::card::Outcome o = radio::card::fetch(rq);
  findnet::unwatch();
  // findCut() is asked only for the input: a Cancelled answer the reader did not stop is a press.
  f.lastCut = o.result == radio::card::Result::Cancelled && !f.readerBroken;
  // 7a-19: put off for a station's sound in hand (or the network not had): asked again a moment later.
  f.lastBusy = o.result == radio::card::Result::Busy;
  if (f.lastBusy) f.retryAtMs = millis() + radio::handoff::kBorrowRetryMs;
  noWifi = o.result == radio::card::Result::NoWifi;
  // LibriVox says "nothing found" with a 404 and a JSON body: read as an empty list.
  const bool answered = o.result == radio::card::Result::Done ||
                        (o.result == radio::card::Result::Refused && o.httpStatus == 404 && o.bytes > 0);
  const bool read = answered && f.reader->finish();
  // The address without its query: what was typed stays out of the log.
  const char* q = strchr(url, '?');
  audio::log::line("audiobook find: %.*s%s: %s%s%s, HTTP %d, %llu bytes in %lu ms, %d of %d kept%s%s",
                   static_cast<int>(q ? q - url : static_cast<long>(strlen(url))), url, q ? "?..." : "",
                   f.readerBroken ? "not read" : radio::card::resultName(o.result), o.reason[0] ? ": " : "", o.reason,
                   o.httpStatus, static_cast<unsigned long long>(o.bytes), static_cast<unsigned long>(millis() - t0),
                   f.reader->added(), f.reader->seen(), f.reader->error()[0] ? ", " : "", f.reader->error());
  return read;
}

void AudiobooksApp::findRunList(const bool more) {
  FindState& f = *find_;
  FindState::Frame& fr = f.top();
  lv::Ask ask;
  int64_t now = 0;
  switch (fr.level) {
    case FLevel::Results:
      ask.kind = f.authorMode ? lv::Kind::Author : lv::Kind::Title;
      ask.text = f.query;
      break;
    case FLevel::Popular:
      ask.kind = lv::Kind::Popular;
      ask.language = f.language;
      break;
    case FLevel::Genre:
      ask.kind = lv::Kind::Genre;
      ask.genre = lv::genreName(fr.genre);
      break;
    case FLevel::Latest:
      now = trustedtime::trustedNow();
      ask.kind = lv::Kind::Latest;
      ask.since = lv::latestSince(now, buildDay());
      break;
    default:
      return;
  }
  if (more && !fr.list) return;
  ask.offset = more ? fr.list->nextOffset() : 0;
  if (!more) {
    FindState::freeList(fr);
    void* mem = psram::alloc(sizeof(lv::BookList));
    fr.list = mem ? new (mem) lv::BookList() : nullptr;
  }
  char url[700];
  if (!fr.list || !lv::listUrl(ask, url, sizeof(url))) {
    fr.load = FindState::Load::Failed;
    fr.noWifi = false;
    return;
  }
  const int before = fr.list->count();
  bool noWifi = false;
  bool read = false;
  {
    alignas(lv::Reader) unsigned char mem[sizeof(lv::Reader)];
    lv::Reader* reader = ask.kind == lv::Kind::Popular ? new (mem) lv::Reader(fr.list, lv::Reader::Answer::Popular)
                                                       : new (mem) lv::Reader(fr.list, f.language);
    f.reader = reader;
    read = findFetch(url, kListMax, noWifi);
    f.reader = nullptr;
    if (read) {
      if (ask.kind == lv::Kind::Popular) {
        fr.list->setMore(false, 0);
      } else {
        fr.list->pageRead(ask.offset, reader->seen());
      }
    }
    reader->~Reader();
  }
  if (f.lastCut || f.lastBusy) {
    // A press ended it, or a station's buffer put it off: asked again if the level stays (a page cut short keeps
    // what came of it out).
    while (fr.list->count() > before) fr.list->pop();
    fr.load = more ? FindState::Load::Ready : FindState::Load::Empty;
    if (more) fr.top = std::max(0, fr.top - findRows());
    return;
  }
  if (!read) {
    while (fr.list->count() > before) fr.list->pop();
    if (more) {
      fr.load = FindState::Load::Ready;
      fr.moreFailed = true;
    } else {
      fr.load = FindState::Load::Failed;
      fr.noWifi = noWifi;
    }
    return;
  }
  fr.load = FindState::Load::Ready;
  fr.moreFailed = false;
  markOwned();
  // A page that brought nothing in the language: the next is asked for at the next turn; the rows stay.
  if (more && fr.list->count() == before && fr.top >= fr.list->count()) {
    fr.top = cf::library::clampPage(fr.top, fr.list->count(), findRows());
  }
}

// A Popular row: its LibriVox number from a title search for it (the answer names each book's archive.org item).
void AudiobooksApp::findRunLookup() {
  FindState& f = *find_;
  char url[400];
  if (!lv::lookupUrl(f.entry.title, url, sizeof(url))) {
    f.bookLoad = FindState::Load::Failed;
    return;
  }
  bool noWifi = false;
  bool read = false;
  uint32_t id = 0;
  {
    lv::Reader reader(f.entry.item);
    f.reader = &reader;
    read = findFetch(url, kLookupMax, noWifi);
    f.reader = nullptr;
    id = reader.foundId();
  }
  if (f.lastCut || f.lastBusy) {
    f.bookLoad = FindState::Load::Empty;
    return;
  }
  if (!read || id == 0) {
    if (read) audio::log::line("audiobook find: no LibriVox book for archive.org's %s", f.entry.item);
    f.bookLoad = FindState::Load::Failed;
    f.bookNoWifi = noWifi;
    return;
  }
  f.entry.id = id;
  // The row keeps it: opened again, its page is asked for at once.
  if (lv::BookList* list = f.depth > 0 ? f.stack[f.depth - 1].list : nullptr) {
    for (int i = 0; i < list->count(); i++) {
      if (strcmp(list->at(i).item, f.entry.item) == 0) list->at(i).id = id;
    }
  }
  f.want(FindState::Job::Book);
  f.jobShown = true;  // the page says "Loading…" already
}

void AudiobooksApp::findRunBook() {
  FindState& f = *find_;
  char url[400];
  if (!f.book || !lv::bookUrl(f.entry.id, url, sizeof(url))) {
    f.bookLoad = FindState::Load::Failed;
    return;
  }
  bool noWifi = false;
  bool read = false;
  {
    lv::Reader reader(f.book);
    f.reader = &reader;
    read = findFetch(url, kBookMax, noWifi);
    f.reader = nullptr;
  }
  if (f.lastCut || f.lastBusy) {
    f.bookLoad = FindState::Load::Empty;
    return;
  }
  f.bookLoad = read ? FindState::Load::Ready : FindState::Load::Failed;
  f.bookNoWifi = noWifi;
  if (read && f.book->item[0]) {
    // Its picture's file, named after the archive.org item (one fetched on an earlier visit is drawn at once).
    coverFileFor(f.book->item, f.coverFile, sizeof(f.coverFile));
  }
  if (read) {
    audio::log::line("audiobook find: book %lu: %d chapters, %d readers, %s", static_cast<unsigned long>(f.book->id),
                     f.book->chapterCount(), f.book->readers, f.book->downloadable() ? "offered" : "not offered");
  }
}

// The page's one cover: archive.org's tile, kept in /.crosspoint/audiobook-find, its thumbnail made on a later tick.
// 7a-19: a tap that stays on the page does not cut it (findActsHook()); a failure of the connection is asked again
// (B5, kCoverRetries at most); a station's buffer too short puts it off (findTick()).
void AudiobooksApp::findRunCover() {
  FindState& f = *find_;
  char url[300];
  if (!f.book || !f.coverFile[0] || !lv::coverUrl(f.book->item, url, sizeof(url))) return;
  if (Storage.exists(f.coverFile)) return;  // fetched on an earlier visit: drawn from the file
  Storage.mkdir(kDir);
  radio::card::Request rq;
  rq.url = url;
  rq.path = f.coverFile;
  rq.resume = false;
  rq.maxBytes = kCoverMax;
  rq.ctx = this;
  rq.cancel = &AudiobooksApp::findCut;
  f.coverRunning = true;
  findnet::watch(f.hooks);
  const radio::card::Outcome o = radio::card::download(rq);
  findnet::unwatch();
  f.coverRunning = false;
  f.lastCut = o.result == radio::card::Result::Cancelled;
  f.pageCoverAtMs = millis();
  if (f.lastCut || o.result == radio::card::Result::Busy) {
    f.coverTried = false;  // asked again if the page stays
    if (o.result == radio::card::Result::Busy) f.pageCoverAtMs = millis() + radio::handoff::kBorrowRetryMs;
    return;
  }
  if (o.result != radio::card::Result::Done) {
    if ((transientFailure(o) || rateLimited(o)) && f.pageCoverFails < kCoverRetries) {
      f.pageCoverFails++;
      f.coverTried = false;
      f.pageCoverAtMs = millis() + (rateLimited(o) ? kRateLimitMs : kCoverBackOffMs * f.pageCoverFails);
      audio::log::line("audiobook find: the page's cover was not fetched (%s): asked again (%d of %d)",
                       radio::card::resultName(o.result), f.pageCoverFails, kCoverRetries);
    }
    return;
  }
  keepJpeg(f.coverFile);
}

// --- The list's covers (7a-19, B3) -----------------------------------------------------------------------------------

// The rows of the page shown whose picture is not on the card (and has not failed), top to bottom.
void AudiobooksApp::findQueueCovers() {
  FindState& f = *find_;
  f.coversDirty = false;
  f.coverCount = 0;
  const FindState::Frame& fr = f.top();
  if (!FindState::listLevel(fr.level) || fr.load != FindState::Load::Ready || !fr.list) return;
  const int n = fr.list->count();
  const int rows = findRows();
  for (int i = fr.top; i < n && i < fr.top + rows && f.coverCount < FindState::kCoverQueue; i++) {
    const lv::Entry& e = fr.list->at(i);
    if (!e.item[0]) continue;
    const uint32_t h = nameHash(e.item);
    bool failed = false;
    for (int k = 0; k < f.failedCount && !failed; k++) failed = f.failedCovers[k] == h;
    if (failed) continue;
    char path[96];
    coverFileFor(e.item, path, sizeof(path));
    if (Storage.exists(path)) continue;
    f.coverQueue[f.coverCount++] = i;
  }
}

// A cover may be asked for now: one is wanted for the page shown, none failed too often, the pace and any back-off
// allow it, Wi-Fi is up (never a join for a cover), a station that plays can lend the network (7a-19), and the card
// may be written.
// soon: within the pace between two (the thumbnails wait for those: one redraw for the page's pictures).
bool AudiobooksApp::findCoversPending(const bool soon) const {
  if (!find_ || screen_ != Screen::Find) return false;
  const FindState& f = *find_;
  const int32_t wait = static_cast<int32_t>(f.coverWaitUntilMs - millis());
  return f.job == FindState::Job::None && (f.coversDirty || f.coverCount > 0) &&
         f.coverFailsInRow < kCoverFailsMax && wait <= (soon ? static_cast<int32_t>(kListCoverGapMs) : 0) &&
         findnet::online() && findnet::mayBorrow() && audio::cover::cardWorkAllowed() && audio::cover::pacedNow();
}

// One cover of the list shown, on the main task between the user's actions: a press (Back, a tap that acts, a page
// turn) ends it at once and is acted on (findnet), as for every request of Find. True: redraw (input was taken).
bool AudiobooksApp::findCoverStep() {
  if (!findCoversPending(false)) return false;
  FindState& f = *find_;
  if (f.coversDirty) findQueueCovers();
  if (f.coverCount == 0) return false;
  const FindState::Frame& fr = f.top();
  const int index = f.coverQueue[0];
  for (int k = 1; k < f.coverCount; k++) f.coverQueue[k - 1] = f.coverQueue[k];
  f.coverCount--;
  if (!fr.list || index >= fr.list->count()) return false;
  const lv::Entry& e = fr.list->at(index);
  char url[300];
  if (!lv::coverUrl(e.item, url, sizeof(url))) return false;
  audio::CoverRef ref;
  coverFileFor(e.item, ref.path, sizeof(ref.path));
  ref.type = audio::CoverType::Jpeg;
  Storage.mkdir(kDir);
  radio::card::Request rq;
  rq.url = url;
  rq.path = ref.path;
  rq.resume = false;
  rq.maxBytes = kCoverMax;
  rq.ctx = this;
  rq.cancel = &AudiobooksApp::findCut;
  findnet::watch(f.hooks);
  const uint32_t t0 = millis();
  const radio::card::Outcome o = radio::card::download(rq);
  findnet::unwatch();
  audio::cover::stepDone("a list cover fetched (see the download's lines for network and card)", millis() - t0);
  const uint32_t h = nameHash(e.item);
  if (o.result == radio::card::Result::Done) {
    f.coverFailsInRow = 0;
    f.coverBackOffMs = 0;
    f.coverWaitUntilMs = millis() + kListCoverGapMs;
    if (keepJpeg(ref.path)) covers_.want(ref, model::kCover);  // its thumbnail once the page's pictures are here
  } else if (o.result == radio::card::Result::Cancelled || o.result == radio::card::Result::Busy) {
    f.coversDirty = true;  // asked again (a press ended it, or a station's buffer put it off)
    if (o.result == radio::card::Result::Busy) f.coverWaitUntilMs = millis() + radio::handoff::kBorrowRetryMs;
  } else if (rateLimited(o)) {
    f.coverBackOffMs = f.coverBackOffMs ? std::min(f.coverBackOffMs * 2, kRateLimitMaxMs) : kRateLimitMs;
    f.coverWaitUntilMs = millis() + f.coverBackOffMs;
    f.coversDirty = true;
    audio::log::line("audiobook find: archive.org answered %d to a cover: none asked for %lu s", o.httpStatus,
                     static_cast<unsigned long>(f.coverBackOffMs / 1000));
  } else {
    // B5: a failure of the connection is asked again (kCoverRetries at most, after the back-off, once Wi-Fi is up);
    // any other is not asked for again in this visit.
    bool again = false;
    if (transientFailure(o)) {
      FindState::CoverRetry* r = nullptr;
      for (FindState::CoverRetry& c : f.coverRetries) {
        if (c.hash == h && c.tries > 0) r = &c;
      }
      if (!r) {
        r = &f.coverRetries[f.coverRetryNext];
        f.coverRetryNext = (f.coverRetryNext + 1) % FindState::kCoverQueue;
        *r = FindState::CoverRetry{h, 0};
      }
      again = r->tries < kCoverRetries;
      if (again) r->tries++;
    }
    if (again) {
      f.coversDirty = true;
    } else if (f.failedCount < FindState::kFailedCovers) {
      f.failedCovers[f.failedCount++] = h;
    }
    f.coverFailsInRow++;
    f.coverWaitUntilMs = millis() + kCoverBackOffMs * static_cast<uint32_t>(f.coverFailsInRow);
    audio::log::line("audiobook find: a list cover was not fetched (%s: %s; %d in a row)%s",
                     radio::card::resultName(o.result), o.reason, f.coverFailsInRow,
                     again ? ": asked again once the network is back" : "");
  }
  findRequestDone();
  const findnet::Input in = findnet::takeInput();
  if (in.kind == findnet::InputKind::None) return false;
  switch (in.kind) {
    case findnet::InputKind::Back:
      findBack();
      break;
    case findnet::InputKind::Tap:
      findTap(in.x, in.y);
      break;
    case findnet::InputKind::Turn:
      findTurn(in.dir);
      break;
    case findnet::InputKind::Key:
      findInputKey(in.key);
      break;
    case findnet::InputKind::None:
      break;
  }
  full_ = true;
  return true;
}

// The input that ended the last request, acted on now; 7a-19: or the tap held for the page's cover.
void AudiobooksApp::findAfterRequest() {
  const findnet::Input in = findnet::takeInput();
  FindState* f = find_;
  const bool held = f && f->tapHeld;
  const int hx = f ? f->tapX : 0;
  const int hy = f ? f->tapY : 0;
  if (f) f->tapHeld = false;
  switch (in.kind) {
    case findnet::InputKind::Back:
      findBack();
      return;
    case findnet::InputKind::Tap:
      findTap(in.x, in.y);
      return;
    case findnet::InputKind::Turn:
      findTurn(in.dir);
      return;
    case findnet::InputKind::Key:
      findInputKey(in.key);
      return;
    case findnet::InputKind::None:
      break;
  }
  if (held && find_) findTap(hx, hy);
}

// Makes the request that waits, once its frame is up. True: one was made (redraw).
bool AudiobooksApp::runFindRequest() {
  if (!findRequestReady()) return false;
  FindState& f = *find_;
  if (static_cast<int32_t>(millis() - f.retryAtMs) < 0) return false;  // 7a-19: a station's buffer put it off
  const FindState::Job job = f.job;
  f.job = FindState::Job::None;
  f.lastBusy = false;
  switch (job) {
    case FindState::Job::List:
      findRunList(false);
      break;
    case FindState::Job::More:
      findRunList(true);
      break;
    case FindState::Job::Lookup:
      findRunLookup();
      break;
    case FindState::Job::Book:
      findRunBook();
      break;
    case FindState::Job::Cover:
      findRunCover();
      break;
    case FindState::Job::None:
      break;
  }
  findRequestDone();
  findAfterRequest();
  full_ = true;
  return true;
}

// From tick() (no session runs): a level whose request a press ended is asked again; the request whose frame is up is
// made; the page's cover is fetched once it is read (never with a join of its own; 7a-19: over a station's stream only
// while its sound in hand covers the borrow); then the list's covers, one a tick.
bool AudiobooksApp::findTick() {
  if (!find_ || screen_ != Screen::Find) return false;
  findnet::shown();
  // Keys alone: Confirm is up on a pass after a request (tick() runs on a pass that took no key, so none was let go).
  if (!findConfirmUp_ && !mappedInputManager.isPressed(MappedInputManager::Button::Confirm)) findConfirmUp_ = true;
  if (findKeyMoved_) {
    findKeyMoved_ = false;  // the ring moved while the last request waited: drawn now, before the next one
    return true;
  }
  FindState& f = *find_;
  if (f.job == FindState::Job::None) {
    const FindState::Frame& fr = f.top();
    if (FindState::listLevel(fr.level) && fr.load == FindState::Load::Empty) {
      f.want(FindState::Job::List);
      full_ = true;
      return true;
    }
    if (fr.level == FLevel::Page && f.bookLoad == FindState::Load::Empty) {
      f.want(f.entry.id ? FindState::Job::Book : FindState::Job::Lookup);
      full_ = true;
      return true;
    }
    if (fr.level == FLevel::Page && f.bookLoad == FindState::Load::Ready && !f.coverTried && f.coverFile[0]) {
      if (Storage.exists(f.coverFile)) {
        f.coverTried = true;  // on the card from an earlier visit
      } else if (findnet::online() && findnet::mayBorrow() && audio::cover::cardWorkAllowed() &&
                 audio::cover::pacedNow(/*pageCover=*/true) && static_cast<int32_t>(millis() - f.pageCoverAtMs) >= 0) {
        f.coverTried = true;
        f.want(FindState::Job::Cover);
      }
    }
  }
  if (runFindRequest()) return true;
  return findCoverStep();
}

// --- Keys alone (8a) -------------------------------------------------------------------------------------------------
//
// Find worked with the keys on a reader without a touchscreen (apps/audioui/AudioKeys.h): its targets go to keys_ as
// they are drawn (the menu's items, the rows, Search's field and its Title | Author, Try again, the page's one button,
// its status row and Download faster); a list that is coming has none, so the ring comes with its rows. Up/Down move
// the ring one target a press in reading order, the page following (ListKeys.h pagedStep(): past a page's last row the
// next page, asked for when it is not held; a press at the ends goes round to the first or the last row, a held key
// stops). Left/Right turn a list's page (right to left the other way round), the ring to its first row; on Title |
// Author they pick that side. Confirm does what a tap there does. Back is the back link, the ring on the row the level
// was opened from.

bool AudiobooksApp::findPageAfter() const {
  const FindState::Frame& fr = find_->top();
  if (fr.level == FLevel::Menu || fr.level == FLevel::Page) return false;
  return findTurns(1);
}

void AudiobooksApp::findSearchSide(const int step) {
  FindState& f = *find_;
  if (f.top().level != FLevel::Results) return;
  const int to = pairSide(f.authorMode ? 1 : 0, step);
  if (to < 0) return;
  // As a tap on that half: the same words looked up the other way; the ring stays on the choice.
  f.authorMode = to == 1;
  f.top().top = 0;
  f.want(FindState::Job::List);
  keys_.focusOn(kKeyFindSegment);
  full_ = true;
}

void AudiobooksApp::findKeyBack() {
  if (!find_) return;
  const bool leaves = find_->depth == 0;
  findBack();
  if (leaves || !find_) return;  // closeFind(): the ring on the list's Find row
  keys_.focusOn(find_->top().keyId, find_->top().keyValue);
}

App::KeyResult AudiobooksApp::findKey(const cf::ui::FocusKey& key) {
  if (!find_ || key.release) return KeyResult::None;
  FindState& f = *find_;
  FindState::Frame& fr = f.top();
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const bool menu = fr.level == FLevel::Menu;
  const bool listed = !menu && fr.level != FLevel::Page;  // a level with rows in pages
  const int n = f.count(fr);
  switch (key.kind) {
    case Kind::Back:
      findKeyBack();
      return KeyResult::Redraw;
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      int from = -1;
      const PagedStep step = findUpDown(down, key.repeat, from);
      if (from < 0) return keys_.walk(1, false) < 0 ? KeyResult::None : KeyResult::Redraw;  // the first target
      const auto showRow = [&](const int index) {
        const int page = findPageOf(index);
        keys_.focusOn(kKeyFindRow, index);
        if (page == fr.top) return;  // on this page: the ring moves (a fast refresh)
        fr.top = page;
        f.coverFailsInRow = 0;  // as findTurn(): this page's covers are tried
        full_ = true;           // another page: as a page turn
      };
      switch (step) {
        case PagedStep::Walk:
          return keys_.walk(down ? 1 : -1, false) < 0 ? KeyResult::None : KeyResult::Redraw;
        case PagedStep::Round:
          return keys_.walk(down ? 1 : -1, true) < 0 ? KeyResult::None : KeyResult::Redraw;
        case PagedStep::Stay:
          return KeyResult::None;
        case PagedStep::NextPage:
          if (!findTurn(1)) return KeyResult::None;
          keys_.focusOn(kKeyFindRow, f.top().top);  // a page asked for: once its rows are here
          return KeyResult::Redraw;
        case PagedStep::PrevPage: {
          if (!findTurn(-1)) return KeyResult::None;
          const FindState::Frame& now = f.top();
          keys_.focusOn(kKeyFindRow, std::min(f.count(now), now.top + findPageRows(now.top)) - 1);
          return KeyResult::Redraw;
        }
        case PagedStep::First:
          if (menu) {
            keys_.focusOn(kKeyFindMenu, 0);
          } else {
            showRow(0);
          }
          return KeyResult::Redraw;
        case PagedStep::Last:
          if (menu) {
            keys_.focusOn(kKeyFindMenu, kMenuItems - 1);
          } else {
            showRow(n - 1);
          }
          return KeyResult::Redraw;
      }
      return KeyResult::None;
    }
    case Kind::Left:
    case Kind::Right: {
      const int step = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      if (on && at.id == kKeyFindSegment) {
        findSearchSide(step);
        return KeyResult::Redraw;
      }
      // A list: its page before or after (none past the ends); a row's ring to the new page's first row.
      if (!listed || !findTurn(step)) return KeyResult::None;
      if (on && at.id == kKeyFindRow) keys_.focusOn(kKeyFindRow, f.top().top);
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      if (!findConfirmUp_) {
        findConfirmUp_ = true;  // pressed while a request waited, let go after it: not a choice
        return KeyResult::None;
      }
      if (!on || key.repeat) return KeyResult::None;
      if (at.id == kKeyFindSegment) {
        findSearchSide(f.authorMode ? -1 : 1);  // the other one, as a tap on it
        return KeyResult::Redraw;
      }
      fr.keyId = static_cast<int16_t>(at.id);  // where Back brings the ring to this level
      fr.keyValue = static_cast<int16_t>(at.value);
      const int depth = f.depth;
      findTap(at.x + at.w / 2, at.y + at.h / 2);
      if (screen_ != Screen::Find || !find_) return closeRequested_ ? KeyResult::Close : KeyResult::Redraw;
      const FindState::Frame& now = find_->top();
      if (find_->depth > depth) {
        // A level opened: the ring on its button, the language chosen, or its first row (once they are drawn).
        if (now.level == FLevel::Page) {
          keys_.focusOn(kKeyFindButton);
        } else if (now.level == FLevel::Languages) {
          keys_.focusOn(kKeyFindRow, std::max(0, lv::languageIndex(find_->language)));
        } else {
          keys_.focusOn(kKeyFindRow, now.top);
        }
      } else if (find_->depth < depth) {
        keys_.focusOn(now.keyId, now.keyValue);  // a language chosen: back on the menu's Language
      }
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

apps::audioui::PagedStep AudiobooksApp::findUpDown(const bool down, const bool repeat, int& from) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  cf::ui::Hit at{};
  keys_.current(at);
  const bool menu = fr.level == FLevel::Menu;
  const bool listed = !menu && fr.level != FLevel::Page;
  from = keys_.find();
  const bool ahead = from >= 0 && cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
  const bool firstRowLater = listed && at.id == kKeyFindRow && at.value == fr.top && fr.top > 0;
  const bool rows = menu || (listed && fr.top < f.count(fr));
  return pagedStep(down, repeat, ahead, firstRowLater, listed && findPageAfter(), rows);
}

bool AudiobooksApp::findUpDownTurns(const bool down) const {
  const FindState& f = *find_;
  const FindState::Frame& fr = f.top();
  int from = -1;
  const PagedStep step = findUpDown(down, false, from);
  if (from < 0) return false;  // nothing ringed yet: the first target, on this page
  const bool listed = fr.level != FLevel::Menu && fr.level != FLevel::Page;
  switch (step) {
    case PagedStep::NextPage:
    case PagedStep::PrevPage:
      return true;
    case PagedStep::First:
      return listed && findPageOf(0) != fr.top;
    case PagedStep::Last:
      return listed && findPageOf(std::max(0, f.count(fr) - 1)) != fr.top;
    default:
      return false;
  }
}

// A Confirm still held as a request ends was pressed while it waited. Where the frame had nothing to choose (the list
// or page coming: "Loading…", no targets) its release would choose a row the page had not shown: it is none. Where the
// page was up (a cover coming in under the rows) it is the choice of the ringed one, as it was.
void AudiobooksApp::findRequestDone() {
  if (cf::ui::focusShown() && keys_.hits().size() == 0 &&
      mappedInputManager.isPressed(MappedInputManager::Button::Confirm)) {
    findConfirmUp_ = false;
  }
}

// A key while a request waits (findnet). Only one that does what a tap does ends it (S2, as findActsHook() for a tap):
// Confirm on a target, Left/Right turning a list's page or picking Title | Author, Up/Down past the page's end (another
// page). Up/Down on the page move the ring now and the request goes on (the ring is drawn once it is done). On the
// page while its cover comes in, Confirm is held for it as a tap that stays on the page is (B1). A Confirm pressed
// while an earlier request waited and let go in this one is no choice.
bool AudiobooksApp::findKeysHook(void* self, const cf::ui::FocusKey::Kind key) {
  auto* app = static_cast<AudiobooksApp*>(self);
  if (!app->find_ || app->screen_ != Screen::Find || app->keys_.hits().size() == 0) return false;
  FindState& f = *app->find_;
  cf::ui::Hit at{};
  const bool on = app->keys_.current(at);
  switch (key) {
    case Kind::Confirm:
      if (!app->findConfirmUp_) {
        app->findConfirmUp_ = true;
        return false;
      }
      if (f.coverRunning && f.top().level == FLevel::Page) {
        if (!f.tapHeld && on) {
          f.tapHeld = true;
          f.tapX = at.x + at.w / 2;
          f.tapY = at.y + at.h / 2;
          f.tapAtMs = millis();
        }
        return false;
      }
      return on;
    case Kind::Left:
    case Kind::Right: {
      if (on && at.id == kKeyFindSegment) return true;
      const FLevel level = f.top().level;
      const bool listed = level != FLevel::Menu && level != FLevel::Page;
      return listed && app->findTurns(cf::ui::sideStep(key == Kind::Right, cf::rtl()));
    }
    case Kind::Up:
    case Kind::Down: {
      if (app->findUpDownTurns(key == Kind::Down)) return true;
      cf::ui::FocusKey k;
      k.kind = key;
      if (app->findKey(k) == KeyResult::Redraw) app->findKeyMoved_ = true;
      return false;
    }
    default:
      return false;
  }
}

void AudiobooksApp::findInputKey(const cf::ui::FocusKey::Kind key) {
  cf::ui::FocusKey k;
  k.kind = key;
  if (findKey(k) == KeyResult::Close) closeRequested_ = true;
}

}  // namespace apps::audiobooks

#endif  // CROSSFADE_AUDIO
