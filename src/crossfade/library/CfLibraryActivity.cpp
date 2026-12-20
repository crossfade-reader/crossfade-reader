#include "CfLibraryActivity.h"

#include "CfFindBooks.h"
#include "network/NetSession.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "components/UITheme.h"
#include "util/BookCacheUtils.h"
#include "util/BookProgress.h"
#include "util/ButtonNavigator.h"

namespace cf::library {

namespace {

constexpr int kRecent = 0;
constexpr int kTitle = 1;
constexpr int kAuthor = 2;

// The mock-ups' measures (480 x 800). The list and the grid fill the height the screen has.
constexpr int kButtonY = 84;
constexpr int kButton = 44;
constexpr int kButtonGap = 12;
constexpr int kTabsY = 144;
constexpr int kTabsH = 44;
constexpr int kListTop = 196;
constexpr int kCountFromBottom = 36;  // the count's baseline above the bottom edge
constexpr int kListFromBottom = 64;   // the list ends this far above it

// A row: the cover in 48 x 64 at the left, the title (two lines at most) over the author, and the percent at the
// right in a column as wide as "100%".
constexpr int kThumbW = 48;
constexpr int kThumbH = 64;  // the height list covers are made at (thumb_64.bmp)
constexpr int kRowTextX = ui::kSide + kThumbW + 16;
constexpr int kRowPad = 8;  // at least this above and below a row's text

// The empty screen (mock-library-empty): the open book, the line, then File Transfer and Browse Files.
constexpr int kEmptyIconY = 232;
constexpr int kEmptyIcon = 64;
constexpr int kEmptyRowH = 78;

// Cover making needs the image decoders' working memory: never while sound plays or the earbuds stream (about
// 20 KB of internal RAM is free then), and not on less than this.
constexpr size_t kCoverMinInternal = 48 * 1024;
// 6i: covers are made only once the screen has been left alone this long (paging quickly never waits for one).
constexpr unsigned long kCoverQuietMs = 700;

// Where the Library was last left (Place): RTC memory, checked before use.
RTC_NOINIT_ATTR Place g_place;

// 8a, keys: the entry the ring was on when the Library was left (sealFocus), and the book opened from it (a hash of
// its path, and the hash's complement as a check; both 0: none), so that Back in the book comes back to it.
RTC_NOINIT_ATTR uint32_t g_focus;
RTC_NOINIT_ATTR uint32_t g_openedBook[2];

// A Confirm held this long on a book opens its options, as a long touch does (the stock Library's hold).
constexpr unsigned long kOptionsHoldMs = 1000;

uint32_t pathHash(const std::string& path) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (const char c : path) {
    h ^= static_cast<uint8_t>(c);
    h *= 16777619u;
  }
  return h;
}

// Keys only: the book is about to open from the Library.
void noteOpenedBook(const std::string& path) {
  if (!ui::focusShown()) return;
  const uint32_t h = pathHash(path);
  g_openedBook[0] = h;
  g_openedBook[1] = ~h;
}

constexpr bool isDescending(const ::library::SortOrder order) {
  return order == ::library::SortOrder::RecentDesc || order == ::library::SortOrder::TitleDesc ||
         order == ::library::SortOrder::AuthorDesc;
}

::library::SortOrder orderFor(const int tab, const uint8_t descendingTabs) {
  const bool descending = (descendingTabs & (1u << tab)) != 0;
  if (tab == kTitle) return descending ? ::library::SortOrder::TitleDesc : ::library::SortOrder::TitleAsc;
  if (tab == kAuthor) return descending ? ::library::SortOrder::AuthorDesc : ::library::SortOrder::AuthorAsc;
  return descending ? ::library::SortOrder::RecentDesc : ::library::SortOrder::RecentAsc;
}

const char* tabLabel(const int tab) {
  if (tab == kTitle) return tr(STR_LIBRARY_TAB_TITLE);
  if (tab == kAuthor) return tr(STR_LIBRARY_TAB_AUTHOR);
  return tr(STR_LIBRARY_TAB_RECENT);
}

// The header's buttons from the right: search, refresh, then the view button to the left of refresh.
int buttonX(const int fromRight) { return ui::contentRight() - kButton - fromRight * (kButton + kButtonGap); }

uint64_t keyOf(const std::string& path) { return ::library::clixPathHash(path.data(), path.size()); }

// --- Icons, drawn in a 24 px box ---------------------------------------------------------------------------------
void searchIcon(const GfxRenderer& r, const int x, const int y) {
  disc(r, x + 10, y + 10, 8, true);
  disc(r, x + 10, y + 10, 6, false);
  stroke(r, x + 15, y + 15, x + 21, y + 21, 2);
}

// Four covers: the view button's picture while the list shows (it switches to the covers).
void gridIcon(const GfxRenderer& r, const int x, const int y) {
  for (int i = 0; i < 4; ++i) r.fillRect(x + 2 + (i % 2) * 11, y + 2 + (i / 2) * 11, 9, 9, true);
}

// Rows with a small cover: its picture while the covers show (it switches back to the list). x is the box as
// drawn; right to left the covers are at its right, as the rows have them.
void listIcon(const GfxRenderer& r, const int x, const int y) {
  const int coverX = rtl() ? x + 17 : x + 1;
  const int lineX = rtl() ? x + 1 : x + 10;
  for (int i = 0; i < 3; ++i) {
    r.fillRect(coverX, y + 3 + i * 7, 6, 5, true);
    r.fillRect(lineX, y + 4 + i * 7, 13, 3, true);
  }
}

// The open book of the empty screen (64 x 64): two pages from a spine, 2 px strokes.
void openBookIcon(const GfxRenderer& r, const int x, const int y) {
  const int s = kEmptyIcon;
  const int spineX = x + s / 2;
  stroke(r, spineX, y + s * 24 / 100, spineX, y + s * 84 / 100, 2);
  const int left[] = {spineX, y + s * 24 / 100, x + s * 30 / 100, y + s * 16 / 100, x + s * 8 / 100, y + s * 20 / 100,
                      x + s * 8 / 100, y + s * 78 / 100, x + s * 30 / 100, y + s * 74 / 100, spineX, y + s * 84 / 100};
  for (int i = 0; i + 3 < 12; i += 2) {
    stroke(r, left[i], left[i + 1], left[i + 2], left[i + 3], 2);
    stroke(r, 2 * spineX - left[i], left[i + 1], 2 * spineX - left[i + 2], left[i + 3], 2);
  }
}

// A sort direction mark (9 x 5) in white on the selected segment: down for newest or Z first, up for A first.
void directionMark(const GfxRenderer& r, const int x, const int y, const bool down) {
  for (int k = 0; k < 5; ++k) {
    const int row = down ? k : 4 - k;
    r.fillRect(x + k, y + row, 9 - 2 * k, 1, false);
  }
}

// Wrapped text, at most maxLines, each line starting at x of the left-to-right layout (mirrored right to left).
int drawLines(const GfxRenderer& r, const Face& f, const int x, const int firstBase, const int maxW, const char* s,
              const int maxLines, const uint8_t level = kInk) {
  const auto lines = r.wrappedText(f.id, s, maxW, maxLines, f.style);
  int base = firstBase;
  for (const auto& line : lines) {
    ui::textFrom(r, f, x, base, line.c_str(), level, maxW);
    base += lineBox(f);
  }
  return static_cast<int>(lines.size());
}

}  // namespace

// --- Lifecycle ----------------------------------------------------------------------------------------------------

void CfLibraryActivity::onEnter() {
  const unsigned long t0 = millis();
  {
    // One lock over the base lifecycle and the data: the render task must not read the page before it is in place,
    // and a rebuild wants the card to itself.
    RenderLock lock(*this);
    Activity::onEnter();
    grid_ = SETTINGS.cfLibraryView == CrossPointSettings::CF_LIBRARY_COVERS;
    const bool back = returnToPlace_ && placeValid(g_place, kTabs);
    if (back) {
      tab_ = g_place.tab;
      descendingTabs_ = g_place.descendingTabs;
      order_ = orderFor(tab_, descendingTabs_);
    }
    // Recent is backed by the resident store; prune it before the index handle opens.
    if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();
    const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
    if (::library::isLibraryIndexDirty() || !openIndex() || index_.header().metadataEnabled != readMetadata) {
      index_.close();
      GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
      ::library::BuildStats stats;
      if (!::library::buildLibraryIndex("/", stats, readMetadata)) LOG_ERR("CFLIB", "index build failed");
      openIndex();
    }
    resolvePins();
    applyFilter();
    first_ = back ? g_place.first : 0;  // loadPage() keeps it on a page of the list as it is now
  }
  if (degraded_) LOG_ERR("CFLIB", "the index has no sort orders (walk order)");
  const unsigned long t1 = millis();
  loadPage();
  LOG_INF("CFLIB", "open: %u books, index %lu ms, page %lu ms, internal free %u, largest %u",
          static_cast<unsigned>(index_.bookCount()), t1 - t0, millis() - t1,
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  if (ui::focusShown()) {
    // Keys: back from a book, the ring on that book: on the page the Library was left on, or (opening it put it on
    // top of Recent) on the first page; else where the ring was. Otherwise the first book.
    const bool fromBook = returnToPlace_ && placeValid(g_place, kTabs);
    const bool opened = g_openedBook[0] == ~g_openedBook[1] && (g_openedBook[0] | g_openedBook[1]) != 0;
    const uint32_t book = g_openedBook[0];
    forgetLibraryBook();
    const auto slotOfBook = [this](const uint32_t hash) {
      for (int i = 0; i < itemCount_; ++i) {
        if (pathHash(items_[i].path) == hash) return i;
      }
      return -1;
    };
    int slot = -1;
    if (fromBook && opened) {
      const int left = first_;
      slot = slotOfBook(book);
      if (slot < 0 && left != 0) {
        first_ = 0;
        loadPage();
        slot = slotOfBook(book);
        if (slot < 0) {
          first_ = left;
          loadPage();
        }
      }
    }
    const int entry = fromBook && slot < 0 ? focusOf(g_focus) : -1;
    RenderLock lock(*this);
    if (slot < 0 && entry >= 0) slot = slotOf(entry);
    if (slot < 0 && entry >= 0 && entry == findEntry_) {
      focus_.focus().focusOn(HitFindRow, 0);
    } else {
      focus_.focus().focusOn(HitItem, slot >= 0 ? slot : 0);
    }
  }
  cleanNext_ = true;
  requestUpdate();
}

void CfLibraryActivity::onExit() {
  // No RenderLock here: ActivityManager calls onExit with the render lock already held (exitActivity), and it is not
  // a recursive lock. Taking it again froze the reader on every way out of the Library (6h on the device).
  sealPlace(g_place, tab_, descendingTabs_, query_.empty() ? first_ : 0);
  if (ui::focusShown()) {
    // Keys: the book the ring is on, for Back from it (nothing kept from a search, which is not kept either).
    ui::Hit at{};
    int entry = -1;
    if (query_.empty() && focus_.focus().current(at)) {
      if (at.id == HitItem && at.value >= 0 && at.value < itemCount_) entry = items_[at.value].entry;
      if (at.id == HitFindRow) entry = findEntry_;
    }
    g_focus = entry >= 0 ? sealFocus(entry) : 0;
  }
  for (Item& item : items_) item.cover.release();
  itemCount_ = 0;
  index_.close();
  Activity::onExit();
}

bool CfLibraryActivity::openIndex() {
  const bool ok = index_.open(::library::libraryIndexPath());
  degraded_ = ok && index_.ranksDegraded();
  return ok;
}

void CfLibraryActivity::rebuildIndex() {
  {
    RenderLock lock(*this);
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    index_.close();
    ::library::BuildStats stats;
    if (!::library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0)) {
      LOG_ERR("CFLIB", "index build failed");
    }
    openIndex();
    resolvePins();
    applyFilter();
    first_ = clampPage(first_, entryCount(), perPage_);
  }
  afterChange(true);
  // 6i: Refresh also makes every cover the library still lacks (stopped by a touch; not with the earbuds connected).
  allCovers_ = true;
  allNext_ = 0;
}

// --- Data ---------------------------------------------------------------------------------------------------------

// The pinned books' rows in the index, matched by path (and size, a cheap first test).
void CfLibraryActivity::resolvePins() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinTotal_ = static_cast<uint8_t>(std::min<size_t>(books.size(), std::min(RecentBooksStore::MAX_RECENT_BOOKS, kMaxPins)));
  for (int i = 0; i < pinTotal_; i++) pinAscRows_[i] = kNoRow;
  if (pinTotal_ > 0 && index_.isOpen()) {
    ::library::BookIdentity ids[kMaxPins];
    for (int i = 0; i < pinTotal_; i++) {
      const std::string& path = books[static_cast<size_t>(i)].path;
      ids[i].pathHash = ::library::clixPathHash(path.data(), path.size());
      ids[i].fileSize = 0;
      HalFile file;
      if (Storage.exists(path.c_str()) && Storage.openFileForRead("CFLIB", path.c_str(), file)) {
        ids[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
    }
    if (!index_.recentRowsFor(ids, pinTotal_, pinAscRows_)) {
      // Without the match every pinned book in the index would show twice: no pins rather than doubles.
      LOG_ERR("CFLIB", "recent-book lookup failed; no pins");
      pinTotal_ = 0;
    }
  }
  refreshPins();
}

bool CfLibraryActivity::openedOnly() const {
  return SETTINGS.libraryRecentOpenedOnly != 0 && tab_ == kRecent && query_.empty();
}

void CfLibraryActivity::refreshPins() {
  // On top of the Recent tab, newest first, with nothing searched (the setting: the opened books alone).
  const bool onTop = !openedOnly() && tab_ == kRecent && query_.empty() && isDescending(order_);
  pins_ = pinsFor(pinAscRows_, pinTotal_, index_.bookCount(), isDescending(order_), onTop);
}

int CfLibraryActivity::entryCount() const {
  if (!query_.empty()) return filteredCount_;
  if (openedOnly()) return pinTotal_;
  return ::cf::library::entryCount(pins_, index_.bookCount());
}

// The store book behind entry; oldest first reads the store backwards.
const RecentBook* CfLibraryActivity::storeBook(const int entry) const {
  const auto& books = RECENT_BOOKS.getBooks();
  const int count = std::min(static_cast<int>(books.size()), static_cast<int>(pinTotal_));
  if (entry < 0 || entry >= count) return nullptr;
  return &books[static_cast<size_t>(isDescending(order_) ? entry : count - 1 - entry)];
}

bool CfLibraryActivity::readEntry(const int entry, Item& out) {
  out.title.clear();
  out.author.clear();
  out.path.clear();
  if (query_.empty() && (openedOnly() || entry < pins_.shown)) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    out.title = book->title;
    out.author = book->author;
    out.path = book->path;
    if (out.title.empty()) {
      const size_t slash = out.path.find_last_of('/');
      out.title = out.path.substr(slash == std::string::npos ? 0 : slash + 1);
    }
    return true;
  }
  int row = entry;
  if (!query_.empty()) {
    if (!filtered_ || entry < 0 || entry >= filteredCount_) return false;
    row = filtered_[entry];
  } else {
    row = rowFor(pins_, entry);
  }
  const uint16_t ordinal = index_.ordinalForRow(order_, static_cast<uint16_t>(row));
  ::library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index_.readRecord(ordinal, record) || !index_.readPath(record, out.path)) return false;
  // The build chose both: the book's own title and author when it has them, one spelling per author.
  if (!index_.readAuthor(record, out.author)) out.author.clear();
  if (!index_.readTitle(record, out.title) || out.title.empty()) index_.readName(record, out.title);
  if (out.title.empty()) out.title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

// One pass over the sort order, keeping what matches the title or the author (as the stock Library).
void CfLibraryActivity::applyFilter() {
  filtered_.reset();
  filteredCount_ = 0;
  filterFailed_ = false;
  refreshPins();
  if (query_.empty()) return;
  const int total = static_cast<int>(index_.bookCount());
  if (total <= 0) return;
  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));
  if (!matches) {
    LOG_ERR("CFLIB", "cannot allocate %u-byte search result", static_cast<unsigned>(total * sizeof(uint16_t)));
    filterFailed_ = true;
    return;
  }
  const std::string needle = ::library::fold(query_);
  std::string author;
  uint16_t n = 0;
  for (int row = 0; row < total; row++) {
    const uint16_t ordinal = index_.ordinalForRow(order_, static_cast<uint16_t>(row));
    ::library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index_.readRecord(ordinal, record)) continue;
    if (::library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
      matches[n++] = static_cast<uint16_t>(row);
      continue;
    }
    author.clear();
    if (index_.readAuthor(record, author) && ::library::matchesQuery(::library::fold(author), needle)) {
      matches[n++] = static_cast<uint16_t>(row);
    }
  }
  filtered_ = std::move(matches);
  filteredCount_ = n;
}

int CfLibraryActivity::coverH() const { return grid_ ? gridLayout_.coverH : kThumbH; }

// The one cover file a book has: the grid's height, whichever view shows.
int CfLibraryActivity::coverFileH() const { return gridLayout_.coverH; }

// The item's cover from its file, shrunk for the list. Leaves a placeholder when the file is empty or unreadable.
void CfLibraryActivity::loadItemCover(Item& item) {
  const std::string thumb = home::bookThumbPath(item.path, coverFileH());
  if (thumb.empty()) return;
  if (!home::loadThumb(thumb.c_str(), item.cover)) return;
  if (!grid_ && !home::shrinkThumb(item.cover, kThumbW, kThumbH)) item.cover.release();
}

// Rows (or covers) per page for the text size and screen: called with the render lock held.
void CfLibraryActivity::layout() {
  const int top = kListTop;
  const int bottom = ui::screenH() - kListFromBottom;
  const Face tf = face::rowLabel();
  const Face af = face::tiny();
  const int minRow = std::max(kThumbH + 2 * kRowPad, 2 * lineBox(tf) + lineBox(af) + 2 * kRowPad);
  list_ = listLayout(top, bottom, minRow);
  const Face gf = face::bodyStrong();
  gridLayout_ = gridLayout(ui::contentW(), top + 8, bottom, 8 + 2 * lineBox(gf) + 10);
  perPage_ = std::min(kMaxPage, grid_ ? gridLayout_.cols * gridLayout_.rows : list_.rows);
}

void CfLibraryActivity::loadPage() {
  const unsigned long t0 = millis();
  // The page is read under the render lock: a frame is never drawn from half a page.
  RenderLock lock(*this);
  layout();
  shownCount_ = entryCount();
  count_ = shownCount_;
  // 7a-16: the search's row to Project Gutenberg after its matches (frame 2d); in the covers, on a row of its own.
  int findEntry = -1;
  if (findRowShown()) {
    const int cols = grid_ ? gridLayout_.cols : 1;
    findEntry = (shownCount_ + cols - 1) / cols * cols;
    count_ = findEntry + 1;
  }
  first_ = clampPage(first_, count_, perPage_);
  findSlot_ = findEntry >= first_ && findEntry < first_ + perPage_ ? findEntry - first_ : -1;
  findEntry_ = findEntry;
  title_ = query_.empty() ? std::string(tr(STR_LIBRARY)) : "\xE2\x80\x9C" + query_ + "\xE2\x80\x9D";
  shown_ = Shown{tab_, isDescending(order_), !query_.empty(), first_};
  if (shownCount_ > 0) {
    empty_ = Empty::None;
  } else if (filterFailed_) {
    empty_ = Empty::SearchFailed;
  } else if (!query_.empty()) {
    empty_ = Empty::NoMatches;
  } else if (openedOnly() && index_.bookCount() > 0) {
    empty_ = Empty::NoOpened;
  } else {
    empty_ = Empty::NoBooks;
  }
  const int h = coverFileH();
  coversPaused_ = false;
  if (!allCovers_) loading_ = Loading{};
  quietSinceMs_ = millis();
  int n = 0;
  for (int e = first_; e < shownCount_ && n < perPage_; ++e) {
    Item& item = items_[n];
    item.cover.release();
    item.percent = -1;
    item.percentPending = false;
    item.coverWanted = false;
    if (!readEntry(e, item)) continue;
    item.entry = e;
    // How far it is read: remembered percents only now; a saved place not remembered is worked out after the page
    // is up (it opens the book's cache).
    const uint64_t key = keyOf(item.path);
    bool memo = false;
    for (const PercentMemo& m : percents_) {
      if (m.key == key) {
        item.percent = m.percent;
        memo = true;
        break;
      }
    }
    if (!memo) {
      const int pct = loadBookProgress(item.path, ProgressLookup::RememberedOnly);
      item.percentPending = pct == kProgressNotRemembered;
      item.percent = static_cast<int8_t>(pct >= 0 ? pct : -1);
    }
    // The cover, if it is on the card already.
    const std::string thumb = home::bookThumbPath(item.path, h);
    if (!thumb.empty()) {
      if (Storage.exists(thumb.c_str())) {
        loadItemCover(item);  // an empty file (no usable cover) stays a placeholder
      } else {
        item.coverWanted = std::find(std::begin(noCover_), std::end(noCover_), key) == std::end(noCover_);
      }
    }
    ++n;
  }
  for (int i = n; i < itemCount_; ++i) items_[i].cover.release();
  itemCount_ = n;
  pageChanged_ = false;
  LOG_DBG("CFLIB", "page %d-%d of %d (%s): %lu ms", first_ + 1, first_ + n, count_, grid_ ? "covers" : "rows",
          millis() - t0);
}

bool CfLibraryActivity::coverWorkAllowed() const {
  if (audio::Player::get().playing()) return false;
  audio::OutputStatus out;
  audio::Output::get().status(out);
  if (out.leLanes != 0) return false;
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= kCoverMinInternal;
}

bool CfLibraryActivity::percentPending() const {
  for (int i = 0; i < itemCount_; ++i) {
    if (items_[i].percentPending) return true;
  }
  return false;
}

bool CfLibraryActivity::coverWanted() const {
  for (int i = 0; i < itemCount_; ++i) {
    if (items_[i].coverWanted) return true;
  }
  return false;
}

// Only the main task writes the page, so it reads it here without the lock; what it writes, it writes under it.
bool CfLibraryActivity::percentOnce() {
  for (int i = 0; i < itemCount_; ++i) {
    if (!items_[i].percentPending) continue;
    const std::string path = items_[i].path;
    const int pct = loadBookProgress(path, ProgressLookup::OpenNotRemember);
    percents_[percentsNext_] = PercentMemo{keyOf(path), static_cast<int8_t>(pct >= 0 ? pct : -1)};
    percentsNext_ = (percentsNext_ + 1) % static_cast<int>(sizeof(percents_) / sizeof(percents_[0]));
    RenderLock lock(*this);
    items_[i].percentPending = false;
    items_[i].percent = static_cast<int8_t>(pct >= 0 ? pct : -1);
    return true;
  }
  return false;
}

// Makes the book's one cover file (slow: this task does nothing else meanwhile). A book without a usable cover
// gets an empty file in its place, so it is not opened again on every visit.
bool CfLibraryActivity::makeCover(const std::string& path) {
  const int h = coverFileH();
  const unsigned long t0 = millis();
  const size_t freeBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const bool made = home::makeBookThumb(path, h);
#ifdef SIMULATOR
  // The simulator makes a cover in milliseconds; SIM_COVER_MS gives it the device's seconds, to see the note.
  if (const char* ms = getenv("SIM_COVER_MS")) delay(static_cast<uint32_t>(atoi(ms)));
#endif
  if (!made && !home::markNoBookThumb(path, h)) {
    noCover_[noCoverNext_] = keyOf(path);
    noCoverNext_ = (noCoverNext_ + 1) % static_cast<int>(sizeof(noCover_) / sizeof(noCover_[0]));
  }
  LOG_DBG("CFLIB", "cover %s (%d px): %s, %lu ms, internal free %u before, lowest ever %u", path.c_str(), h,
          made ? "made" : "none", millis() - t0, static_cast<unsigned>(freeBefore),
          static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  return made;
}

// A touch while covers are being made: no more for this page (or of a Refresh pass), and the note goes.
void CfLibraryActivity::stopCovers() {
  // Only once the note is up: the tap that opened this screen or pressed Refresh must not cancel what it started.
  if (!loading_.active) return;
  allCovers_ = false;
  coversPaused_ = true;
  {
    RenderLock lock(*this);
    loading_ = Loading{};
  }
  LOG_INF("CFLIB", "covers stopped by a touch");
  requestUpdate();
}

// One of the page's missing covers, after the note (or the cover before it) is on the screen.
void CfLibraryActivity::coverStep() {
  if (frames_.load() < coverAfterFrame_) return;
  int wanted = 0;
  int slot = -1;
  for (int i = 0; i < itemCount_; ++i) {
    if (!items_[i].coverWanted) continue;
    if (slot < 0) slot = i;
    ++wanted;
  }
  if (slot < 0) return;
  if (!loading_.active) {
    // The note first: it is on the page before the first cover stops this task.
    {
      RenderLock lock(*this);
      loading_ = Loading{true, 0, wanted};
    }
    coverAfterFrame_ = frames_.load() + 1;
    requestUpdate();
    return;
  }
  const std::string path = items_[slot].path;
  const bool made = makeCover(path);
  Item loaded;
  loaded.path = path;
  if (made) loadItemCover(loaded);
  {
    RenderLock lock(*this);
    items_[slot].coverWanted = false;
    items_[slot].cover.release();
    items_[slot].cover = loaded.cover;  // the page owns the pixels now
    loaded.cover = home::Thumb{};
    loading_.done++;
    if (wanted <= 1) loading_ = Loading{};
  }
  coverAfterFrame_ = frames_.load() + 1;
  requestUpdate();
}

// Refresh: the next book in the index without a cover file. Books that have one are passed over quickly.
void CfLibraryActivity::allCoversStep() {
  if (frames_.load() < coverAfterFrame_) return;
  const int total = static_cast<int>(index_.bookCount());
  const unsigned long t0 = millis();
  bool made = false;
  while (allNext_ < total && millis() - t0 < 80) {
    const uint16_t ordinal = static_cast<uint16_t>(allNext_++);
    ::library::ClixRecord record{};
    std::string path;
    if (!index_.readRecord(ordinal, record) || !index_.readPath(record, path)) continue;
    const std::string thumb = home::bookThumbPath(path, coverFileH());
    if (thumb.empty() || Storage.exists(thumb.c_str())) continue;
    if (std::find(std::begin(noCover_), std::end(noCover_), keyOf(path)) != std::end(noCover_)) continue;
    if (!loading_.active) {
      // The note first, then this book on the next pass.
      --allNext_;
      {
        RenderLock lock(*this);
        loading_ = Loading{true, allNext_, total};
      }
      coverAfterFrame_ = frames_.load() + 1;
      requestUpdate();
      return;
    }
    makeCover(path);
    made = true;
    break;
  }
  const bool finished = allNext_ >= total;
  if (finished) {
    allCovers_ = false;
    const bool shown = loading_.active;
    if (shown || made) {
      loadPage();  // the page's own covers, now on the card (clears the note)
      coverAfterFrame_ = frames_.load() + 1;
      requestUpdate();
    }
    LOG_INF("CFLIB", "refresh: every cover is made");
    return;
  }
  if (made) {
    {
      RenderLock lock(*this);
      loading_.done = allNext_;
      // The page's own books show their covers as the pass reaches them.
      for (int i = 0; i < itemCount_; ++i) {
        if (!items_[i].coverWanted) continue;
        const std::string thumb = home::bookThumbPath(items_[i].path, coverFileH());
        if (thumb.empty() || !Storage.exists(thumb.c_str())) continue;
        items_[i].coverWanted = false;
        loadItemCover(items_[i]);
      }
    }
    coverAfterFrame_ = frames_.load() + 1;
    requestUpdate();
  }
}

// Anything the reader did on the screen or the Back button this pass (with keys alone, any of the keys).
bool CfLibraryActivity::anyInput() const {
  int x = 0;
  int y = 0;
  if (ui::focusShown()) {
    using B = MappedInputManager::Button;
    for (const B b : {B::Up, B::Down, B::Left, B::Right, B::Confirm}) {
      if (mappedInput.wasPressed(b)) return true;
    }
  }
  return mappedInput.isScreenTouchHeld(x, y) || mappedInput.wasScreenTapped(x, y) ||
         mappedInput.wasScreenLongPress(x, y) || mappedInput.wasScreenTouchReleased() ||
         mappedInput.wasSwipe() != MappedInputManager::SwipeDir::None ||
         mappedInput.wasReleased(MappedInputManager::Button::Back);
}

// --- Input --------------------------------------------------------------------------------------------------------

void CfLibraryActivity::afterChange(const bool cleanRefresh) {
  loadPage();
  if (cleanRefresh || ++turnsSinceClean_ >= 5) {
    // Covers leave ghosts on fast refreshes: every fifth page is a cleaning refresh.
    turnsSinceClean_ = 0;
    cleanNext_ = true;
  }
  requestUpdate();
}

void CfLibraryActivity::handleBack() {
  if (!query_.empty()) {
    query_.clear();
    applyFilter();
    first_ = 0;
    afterChange(false);
    return;
  }
  onGoHome();
}

void CfLibraryActivity::turnPage(const int direction) {
  const int next = direction > 0 ? nextPage(first_, count_, perPage_) : previousPage(first_, perPage_);
  if (next == first_) return;
  const unsigned long t0 = millis();
  first_ = next;
  afterChange(false);
  LOG_INF("CFLIB", "page turn to %d: %lu ms", first_ + 1, millis() - t0);
}

void CfLibraryActivity::selectTab(const int tab) {
  if (tab < 0 || tab >= kTabs) return;
  // A tap on the selected one turns its order round.
  if (tab == tab_) descendingTabs_ ^= static_cast<uint8_t>(1u << tab);
  tab_ = tab;
  order_ = orderFor(tab_, descendingTabs_);
  applyFilter();
  first_ = 0;
  afterChange(false);
}

void CfLibraryActivity::toggleView() {
  {
    RenderLock lock(*this);
    grid_ = !grid_;
    for (Item& item : items_) item.cover.release();  // made at the other view's size
  }
  SETTINGS.cfLibraryView = grid_ ? CrossPointSettings::CF_LIBRARY_COVERS : CrossPointSettings::CF_LIBRARY_LIST;
  SETTINGS.saveToFile();
  afterChange(true);
}

void CfLibraryActivity::openSearch() {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query_, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("CFLIB", "OOM: search keyboard");
    return;
  }
  if (FindBooksActivity::available()) {
    // 7a-16 (frames 2b, 2c): under the field, "Find books", or "Search Project Gutenberg for “…”" from the first
    // letter, with a 2 px rule under it. Done still searches the Library.
    KeyboardEntryActivity::FieldRow row;
    row.height = [](void*, const GfxRenderer& r, const std::string& text, const int w) {
      return FindBooksActivity::rowHeight(r, text.c_str(), w);
    };
    row.draw = [](void*, const GfxRenderer& r, const int x, const int y, const int w, const std::string& text) {
      const int h = FindBooksActivity::rowHeight(r, text.c_str(), w);
      FindBooksActivity::drawRow(r, x, y, w, h, text.c_str());
      r.fillRect(x, y + h - 2, w, 2, true);
    };
    keyboard->setFieldRow(row);
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (!result.isCancelled) {
      const KeyboardResult& typed = std::get<KeyboardResult>(result.data);
      if (typed.row) {
        // The row: Find's results for what was typed (the Library's own search is left as it was).
        afterChange(true);
        openFind(typed.text);
        return;
      }
      query_ = typed.text;
      applyFilter();
      first_ = 0;
      if (ui::focusShown()) {
        // Keys: the ring on the first match (or the first target when there is none).
        RenderLock lock(*this);
        focus_.focus().focusOn(HitItem, 0);
      }
    }
    afterChange(true);
  });
}

bool CfLibraryActivity::findRowShown() const {
  return !query_.empty() && !filterFailed_ && filteredCount_ > 0 && FindBooksActivity::available();
}

void CfLibraryActivity::openFind(const std::string& text) {
  auto find = makeUniqueNoThrow<FindBooksActivity>(renderer, mappedInput, text.empty() ? nullptr : text.c_str());
  if (!find) {
    LOG_ERR("CFLIB", "OOM: Find");
    return;
  }
  LOG_INF("CFLIB", "Find opened%s", text.empty() ? "" : " for the search's text");
  startActivityForResult(std::move(find), [this](const ActivityResult&) {
    // A book came: the index again (as on opening), on Recent's first page where it is now on top (frame 6b).
    const bool came = ::library::isLibraryIndexDirty();
    {
      RenderLock lock(*this);
      if (came) {
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        index_.close();
        ::library::BuildStats stats;
        const unsigned long t0 = millis();
        if (!::library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0)) {
          LOG_ERR("CFLIB", "index build failed");
        }
        openIndex();
        LOG_INF("CFLIB", "index built again after Find: %u books, %lu ms",
                static_cast<unsigned>(index_.bookCount()), millis() - t0);
        first_ = 0;
      }
      if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();
      resolvePins();
      applyFilter();
    }
    afterChange(true);
  });
}

void CfLibraryActivity::openEntry(const int slot) {
  if (slot < 0 || slot >= itemCount_) return;
  const std::string path = items_[slot].path;  // only the main task writes the page
  if (path.empty()) return;
  // The reader opens files of its own: the index handle goes first.
  index_.close();
  noteOpenedBook(path);
  onSelectBook(path);
}

// Hold on a book: open it, take it off the recent books (a pinned one), or delete it.
void CfLibraryActivity::showOptions(const int slot) {
  if (slot < 0 || slot >= itemCount_) return;
  const std::string path = items_[slot].path;
  const std::string title = items_[slot].title;
  const bool pinned = query_.empty() && (openedOnly() || items_[slot].entry < pins_.shown);
  const char* withRecent[] = {tr(STR_OPEN), tr(STR_REMOVE_FROM_RECENTS), tr(STR_DELETE)};
  const char* plain[] = {tr(STR_OPEN), tr(STR_DELETE)};
  popup_.show(tr(STR_LIBRARY), title.c_str(), pinned ? withRecent : plain, pinned ? 3 : 2, 0,
              [this, path, title, pinned](const int choice) {
                if (choice == 0) {
                  index_.close();
                  noteOpenedBook(path);
                  onSelectBook(path);
                } else if (pinned && choice == 1) {
                  promptRemoveRecent(path, title);
                } else if (choice == (pinned ? 2 : 1)) {
                  promptDelete(path, title);
                }
                requestUpdate();
              });
  requestUpdate();
}

void CfLibraryActivity::promptRemoveRecent(const std::string& path, const std::string& title) {
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this, path](const ActivityResult& result) {
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      RenderLock lock(*this);
      resolvePins();
    }
    afterChange(true);
  });
}

void CfLibraryActivity::promptDelete(const std::string& path, const std::string& title) {
  index_.close();
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!confirm) {
    openIndex();
    return;
  }
  startActivityForResult(std::move(confirm), [this, path](const ActivityResult& result) {
    if (result.isCancelled) {
      openIndex();
      afterChange(true);
      return;
    }
    if (!removeBookFile(path)) LOG_ERR("CFLIB", "cannot delete %s", path.c_str());
    RECENT_BOOKS.removeByPath(path);
    rebuildIndex();
  });
}

void CfLibraryActivity::onHit(const ui::Hit& hit, const bool held) {
  switch (hit.id) {
    case HitItem:
      if (held) {
        showOptions(hit.value);
      } else {
        openEntry(hit.value);
      }
      return;
    case HitSegment:
      selectTab(hit.value);
      return;
    case HitTabs:
      selectTab(tab_);  // the chosen tab again: its order turned round
      return;
    case HitView:
      toggleView();
      return;
    case HitRefresh:
      rebuildIndex();
      return;
    case HitSearch:
      openSearch();
      return;
    case HitTransfer:
      index_.close();
      net::wifiPageOrigin(net::Screen::Library);  // 6o: leaving File Transfer comes back here
      activityManager.goToFileTransfer();
      return;
    case HitFiles:
      index_.close();
      activityManager.goToFileBrowser();
      return;
    case HitFind:
      openFind(std::string());
      return;
    case HitFindRow:
      openFind(query_);
      return;
    default:
      return;
  }
}

// --- The keys (8a) ------------------------------------------------------------------------------------------------

bool CfLibraryActivity::skipTarget(const ui::Hit& hit, const void*) { return hit.id == HitSegment; }

int CfLibraryActivity::slotOf(const int entry) const {
  for (int i = 0; i < itemCount_; ++i) {
    if (items_[i].entry == entry) return i;
  }
  return -1;
}

void CfLibraryActivity::focusEntry(const int entry) {
  const int page = pageStart(entry, perPage_);
  {
    // Before the page is read, so no frame shows the new page with the ring elsewhere: its place on the page.
    RenderLock lock(*this);
    if (entry == findEntry_) {
      focus_.focus().focusOn(HitFindRow, 0);
    } else {
      focus_.focus().focusOn(HitItem, entry - page);
    }
  }
  if (page != first_) {
    first_ = page;
    loadPage();
    if (++turnsSinceClean_ >= 5) {  // as afterChange(): covers leave ghosts on fast refreshes
      turnsSinceClean_ = 0;
      cleanNext_ = true;
    }
  }
  // A book that could not be read shifts the page's slots: the book's own.
  const int slot = slotOf(entry);
  if (entry != findEntry_ && slot >= 0 && slot != entry - page) {
    RenderLock lock(*this);
    focus_.focus().focusOn(HitItem, slot);
  }
  requestUpdate();
}

bool CfLibraryActivity::keys() {
  using Key = ui::FocusKey::Kind;
  // Confirm held on a book: its options, as a long touch (the release that follows is not a Confirm). Held on anything
  // else (a tab, the Find row, a button): what a short Confirm there does, rather than nothing.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, kOptionsHoldMs)) {
    int slot = -1;
    ui::Hit other{};
    bool onOther = false;
    {
      RenderLock lock(*this);
      const int at = focus_.focus().find(hits_, skipTarget, this);
      if (at >= 0 && hits_.at(at).id == HitItem) {
        slot = hits_.at(at).value;
      } else if (at >= 0) {
        other = hits_.at(at);
        onOther = true;
      }
    }
    if (slot >= 0) {
      showOptions(slot);
    } else if (onOther) {
      onHit(other, false);
    }
    return true;
  }
  const ui::FocusKey key = keys_.poll(mappedInput, millis());
  if (key.kind == Key::None || key.kind == Key::Back) return false;  // Back: the page's own

  // What the ring is on, and where that is among the entries (books and the Find row; -1 for the rest).
  ui::Hit at{};
  int entry = -1;
  {
    RenderLock lock(*this);
    const int i = focus_.focus().find(hits_, skipTarget, this);
    if (i < 0) {
      // Nothing ringed yet: the first target is the move.
      if (focus_.focus().settle(hits_, skipTarget, this) >= 0) requestUpdate();
      return true;
    }
    at = hits_.at(i);
    if (at.id == HitItem && at.value < itemCount_) entry = items_[at.value].entry;
    if (at.id == HitFindRow && findSlot_ >= 0) entry = findEntry_;
  }
  const int last = findEntry_ >= 0 ? findEntry_ : shownCount_ - 1;
  const auto moveRing = [&](const ui::FocusDir dir) {
    RenderLock lock(*this);
    return focus_.focus().move(hits_, dir, false, skipTarget, this) >= 0;
  };
  // The tab before or after the chosen one, from the start edge (a press goes round). From a book the ring goes to
  // the new list's first book; on the tabs it stays there.
  const auto switchTab = [&](const bool right, const bool fromBook) {
    const int tab = ui::focusStep(tab_, kTabs, ui::sideStep(right, rtl()), !key.repeat);
    if (tab < 0 || tab == tab_) return;
    if (fromBook) {
      RenderLock lock(*this);
      focus_.focus().focusOn(HitItem, 0);
    }
    selectTab(tab);
  };

  switch (key.kind) {
    case Key::Up:
    case Key::Down: {
      const bool down = key.kind == Key::Down;
      if (entry >= 0) {
        // One book a press, in the list and the covers alike (the covers in reading order), the page following. A
        // held key stops at the first and the last book; a press goes on: from the first book to the tabs over the
        // books, from the last entry round to the first book.
        const int to = entryStep(entry, shownCount_, findEntry_, down ? 1 : -1);
        if (to >= 0) {
          focusEntry(to);
        } else if (key.repeat) {
          // stops
        } else if (to == kStepAbove) {
          RenderLock lock(*this);
          focus_.focus().focusOn(HitTabs, 0);
          requestUpdate();
        } else {
          focusEntry(0);
        }
        return true;
      }
      if (down && at.id == HitTabs && empty_ == Empty::None && first_ < shownCount_) {
        focusEntry(first_);  // the tabs span the page: under them its first book
        return true;
      }
      if (moveRing(down ? ui::FocusDir::Down : ui::FocusDir::Up)) {
        requestUpdate();
      } else if (!key.repeat) {
        if (!down && last >= 0) {
          focusEntry(last);
        } else {
          // A screen without books (the empty Library's rows): round among what it has.
          RenderLock lock(*this);
          focus_.focus().move(hits_, down ? ui::FocusDir::Down : ui::FocusDir::Up, true, skipTarget, this);
          requestUpdate();
        }
      }
      return true;
    }
    case Key::Left:
    case Key::Right: {
      const bool right = key.kind == Key::Right;
      if (at.id == HitTabs) {
        switchTab(right, false);
      } else if (entry >= 0) {
        switchTab(right, true);  // a book: Left/Right switch the tab, as on the tabbed lists (list and covers)
      } else if (moveRing(right ? ui::FocusDir::Right : ui::FocusDir::Left)) {
        requestUpdate();
      }
      return true;
    }
    case Key::Confirm:
      onHit(at, false);
      return true;
    default:
      return false;
  }
}

void CfLibraryActivity::loop() {
#if CROSSFADE_AUDIO
  net::returnPoint(net::Screen::Library);  // 7a-21: a quiet restart comes back here, at the place it was left
#endif
  // 6i: any touch ends cover making for this page (and a Refresh pass), then does what it always does.
  if (anyInput()) {
    quietSinceMs_ = millis();
    stopCovers();
  }
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;

  if (ui::focusShown() && keys()) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBack();
    return;
  }

  // Pages: a vertical swipe or the side buttons (no selection is shown; Confirm does nothing). With keys alone the
  // keys turn them (keys()).
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    turnPage(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
    return;
  }
  bool paged = false;
  if (!ui::focusShown()) {
    ButtonNavigator::onNextPress([&] {
      turnPage(1);
      paged = true;
    });
    ButtonNavigator::onPreviousPress([&] {
      turnPage(-1);
      paged = true;
    });
  }
  if (paged) return;

  int tx = 0;
  int ty = 0;
  const bool held = mappedInput.wasScreenLongPress(tx, ty);
  if (held || mappedInput.wasScreenTapped(tx, ty)) {
    ui::Hit hit{};
    bool found = false;
    {
      RenderLock lock(*this);
      if (const ui::Hit* h = hits_.find(tx, ty)) {
        hit = *h;
        found = true;
      }
    }
    if (!found) return;
    haptic_feedback::touchAction();
    onHit(hit, held);
    return;
  }

  // After the page is up: the percents and covers it still lacks, one per pass. The page is drawn again once they
  // are done, or once the rest has to wait (no covers are made while sound plays).
  if (!firstFrameDone_ || popup_.isActive()) return;
  if (percentPending()) {
    if (percentOnce()) pageChanged_ = true;
    if (!percentPending() && pageChanged_) {
      pageChanged_ = false;
      requestUpdate();
    }
    return;
  }
  // Covers: only on a screen left alone for a moment, and asked again a second later while sound says no.
  if (!allCovers_ && (coversPaused_ || !coverWanted())) return;
  if (millis() - quietSinceMs_ < kCoverQuietMs) return;
  if (static_cast<int32_t>(millis() - nextCoverCheckMs_) < 0) return;
  if (!coverWorkAllowed()) {
    nextCoverCheckMs_ = millis() + 1000;
    if (loading_.active) {
      RenderLock lock(*this);
      loading_ = Loading{};
      requestUpdate();
    }
    allCovers_ = false;
    return;
  }
  if (allCovers_) {
    allCoversStep();
  } else {
    coverStep();
  }
}

// --- Drawing ------------------------------------------------------------------------------------------------------

void CfLibraryActivity::render(RenderLock&&) {
  // Keys (8a): under the options sheet the page is drawn again without its ring, so that only the sheet's shows.
  const bool keysUnderPopup = ui::focusShown() && popup_.isActive();
  if (!keysUnderPopup && popup_.processRender(renderer, mappedInput)) return;
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  drawHeader();
  drawTabs();
  if (empty_ != Empty::None) {
    drawEmpty();
  } else if (grid_) {
    drawGrid();
  } else {
    drawList();
  }
  drawCount();
  drawLoading();
  if (keysUnderPopup) {
    popup_.processRender(renderer, mappedInput);
    return;
  }
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(cleanNext_.exchange(false) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstFrameDone_ = true;
  frames_.fetch_add(1);
}

void CfLibraryActivity::drawHeader() {
  const int viewX = buttonX(2);
  // 7a-16 (frames 1a, 1b): "Find" left of the view button, as Update sits in Podcasts; it costs no book a page.
  const bool find = FindBooksActivity::available();
  const Face ff = face::bodyStrong();
  const int findW = find ? textWidth(renderer, ff, tr(STR_LIBFIND_FIND)) + 28 : 0;
  const int findX = viewX - kButtonGap - findW;
  ui::pageHeader(renderer, ui::kBackTop, shown_.searching ? tr(STR_LIBRARY) : tr(STR_CF_HOME), title_.c_str(),
                 (find ? findX : viewX) - kButtonGap - ui::kSide);
  if (find) {
    const int x = ui::mx(findX, findW);
    frame(renderer, x, kButtonY, findW, kButton, 2);
    textCenter(renderer, ff, x + findW / 2, baseline(ff, kButtonY + (kButton - lineBox(ff)) / 2), tr(STR_LIBFIND_FIND),
               kInk, findW - 8);
    hits_.add(x, kButtonY, findW, kButton, HitFind);
  }
  struct Button {
    int x;
    Hit hit;
  };
  const Button buttons[] = {{viewX, HitView}, {buttonX(1), HitRefresh}, {buttonX(0), HitSearch}};
  for (const Button& b : buttons) {
    const int x = ui::mx(b.x, kButton);
    frame(renderer, x, kButtonY, kButton, kButton, 2);
    const int ix = x + (kButton - 24) / 2;
    const int iy = kButtonY + (kButton - 24) / 2;
    if (b.hit == HitView) {
      if (grid_) {
        listIcon(renderer, ix, iy);
      } else {
        gridIcon(renderer, ix, iy);
      }
    } else if (b.hit == HitRefresh) {
      refreshIcon(renderer, ix, iy, true, 24);
    } else {
      searchIcon(renderer, ix, iy);
    }
    hits_.add(x, kButtonY, kButton, kButton, b.hit);
  }
}

void CfLibraryActivity::drawTabs() {
  const char* labels[kTabs] = {tabLabel(kRecent), tabLabel(kTitle), tabLabel(kAuthor)};
  const Face f = face::bodyStrong();
  int segX[kTabs + 1] = {};
  ui::segmented(renderer, ui::kSide, kTabsY, ui::contentW(), kTabsH, labels, kTabs, shown_.tab, f, segX, true);
  for (int i = 0; i < kTabs; ++i) {
    int sx = 0;
    int sw = 0;
    ui::segmentSpan(segX, kTabs, i, sx, sw);
    hits_.add(sx, kTabsY, sw, kTabsH, HitSegment, i);
  }
  if (ui::focusShown()) {
    // Keys: the tabs are one target, ringed around the whole control.
    hits_.add(ui::kSide, kTabsY, ui::contentW(), kTabsH, HitTabs);
    ringBoxes_.add(ui::kSide - ui::kFocusOut, kTabsY - ui::kFocusOut, ui::contentW() + 2 * ui::kFocusOut,
                   kTabsH + 2 * ui::kFocusOut, HitTabs);
  }
  // The selected one again, with its direction mark after the label (before it, right to left).
  int sx = 0;
  int sw = 0;
  ui::segmentSpan(segX, kTabs, shown_.tab, sx, sw);
  const char* label = labels[shown_.tab];
  const int lw = textWidth(renderer, f, label);
  constexpr int kMarkW = 9;
  constexpr int kMarkGap = 6;
  if (lw + kMarkGap + kMarkW > sw - 12) return;  // too long for a mark: as segmented() drew it
  renderer.fillRect(sx, kTabsY + 2, sw, kTabsH - 4, true);
  const int start = sx + (sw - lw - kMarkGap - kMarkW) / 2;
  const int base = baseline(f, kTabsY + 2 + (kTabsH - 4 - lineBox(f)) / 2);
  const int labelX = rtl() ? start + kMarkW + kMarkGap : start;
  const int markX = rtl() ? start : start + lw + kMarkGap;
  textWhite(renderer, f, labelX, base, label);
  directionMark(renderer, markX, kTabsY + kTabsH / 2 - 3, shown_.descending);
}

void CfLibraryActivity::drawList() {
  const Face tf = face::rowLabel();
  const Face af = face::tiny();
  const Face pf = face::rowValue();
  const int pctW = textWidth(renderer, pf, "100%") + 12;
  const int maxW = ui::contentRight() - pctW - kRowTextX;
  for (int i = 0; i < itemCount_; ++i) {
    const Item& item = items_[i];
    const int y = kListTop + i * list_.rowH;
    const int h = list_.rowH;
    home::drawBookFit(renderer, item.cover, ui::mx(ui::kSide, kThumbW), y + (h - kThumbH) / 2, kThumbW, kThumbH, true);
    const auto lines = renderer.wrappedText(tf.id, item.title.c_str(), maxW, 2, tf.style);
    const int n = std::max(1, static_cast<int>(lines.size()));
    const bool hasAuthor = !item.author.empty();
    const int block = n * lineBox(tf) + (hasAuthor ? lineBox(af) : 0);
    const int top = y + (h - block) / 2;
    for (int k = 0; k < static_cast<int>(lines.size()); ++k) {
      ui::textFrom(renderer, tf, kRowTextX, baseline(tf, top + k * lineBox(tf)), lines[k].c_str(), kInk, maxW);
    }
    if (hasAuthor) {
      ui::textFrom(renderer, af, kRowTextX, baseline(af, top + n * lineBox(tf)), item.author.c_str(), kGrey, maxW);
    }
    if (item.percent >= 0) {
      char pct[8];
      snprintf(pct, sizeof(pct), "%d%%", item.percent);
      ui::textTo(renderer, pf, ui::contentRight(), baseline(pf, top), pct, kInk);
    }
    if (i + 1 < itemCount_ || findSlot_ == i + 1) hairline(renderer, ui::kSide, y + h - 1, ui::contentW());
    hits_.add(ui::kSide, y, ui::contentW(), h, HitItem, i);
  }
  if (findSlot_ >= 0) {
    // 7a-16 (frame 2d): the last row under the search's own matches.
    const int y = kListTop + findSlot_ * list_.rowH;
    FindBooksActivity::drawRow(renderer, ui::kSide, y, ui::contentW(), list_.rowH, query_.c_str());
    hits_.add(ui::kSide, y, ui::contentW(), list_.rowH, HitFindRow);
  }
}

void CfLibraryActivity::drawGrid() {
  const GridLayout& g = gridLayout_;
  const Face f = face::bodyStrong();
  for (int i = 0; i < itemCount_; ++i) {
    const Item& item = items_[i];
    const int x = ui::kSide + (i % g.cols) * (g.cellW + g.gap);
    const int y = kListTop + 8 + (i / g.cols) * g.pitch;
    const int cellX = ui::mx(x, g.cellW);
    home::drawBookFit(renderer, item.cover, cellX, y, g.cellW, g.coverH, true);
    const int textTop = y + g.coverH + 8;
    const int n = drawLines(renderer, f, x, baseline(f, textTop), g.cellW, item.title.c_str(), 2);
    if (item.percent >= 0) meter(renderer, cellX, textTop + std::max(1, n) * lineBox(f) + 4, g.cellW, item.percent);
    hits_.add(cellX, y, g.cellW, g.pitch - 12, HitItem, i);
  }
  if (findSlot_ >= 0) {
    // 7a-16: in the covers, the search's row to Project Gutenberg on a row of its own after the matches.
    const int y = kListTop + 8 + findSlot_ / g.cols * g.pitch;
    const int h = std::min(g.pitch - 12, FindBooksActivity::rowHeight(renderer, query_.c_str(), ui::contentW()) + 16);
    FindBooksActivity::drawRow(renderer, ui::kSide, y, ui::contentW(), h, query_.c_str());
    hits_.add(ui::kSide, y, ui::contentW(), h, HitFindRow);
  }
}

void CfLibraryActivity::drawEmpty() {
  openBookIcon(renderer, ui::mx(ui::kSide, kEmptyIcon), kEmptyIconY);
  const char* message = tr(STR_CF_LIBRARY_EMPTY);
  if (empty_ == Empty::NoMatches) message = tr(STR_LIBRARY_NO_RESULTS);
  if (empty_ == Empty::NoOpened) message = tr(STR_LIBRARY_NO_OPENED);
  if (empty_ == Empty::SearchFailed) message = tr(STR_LIBRARY_SEARCH_UNAVAILABLE);
  const Face f = face::homeTitle();
  const int firstBase = kEmptyIconY + kEmptyIcon + 40;
  const int n = drawLines(renderer, f, ui::kSide, firstBase, ui::contentW(), message, 3);
  const int ruleY = firstBase + (n - 1) * lineBox(f) + 20;
  const bool find = FindBooksActivity::available();
  if (empty_ == Empty::NoMatches && find) {
    // 7a-16 (frame 2e): no match in the Library: the row is the way on.
    renderer.fillRect(ui::kSide, ruleY, ui::contentW(), 1, true);
    const int y = ruleY + 14;
    char sub[120];
    snprintf(sub, sizeof(sub), tr(STR_LIBFIND_FOR_FORMAT), query_.c_str());
    const int h = std::max(kEmptyRowH, ui::listRowHeight(renderer, tr(STR_LIBFIND_SEARCH_GUTENBERG), sub, true));
    ui::listRow(renderer, y, h, tr(STR_LIBFIND_SEARCH_GUTENBERG), sub, true, false);
    hits_.add(ui::kSide, y, ui::contentW(), h, HitFindRow);
    return;
  }
  if (empty_ != Empty::NoBooks) return;
  // Where books come from.
  renderer.fillRect(ui::kSide, ruleY, ui::contentW(), 1, true);
  int y = ruleY + 14;
  if (find) {
    // 7a-16 (frame 1f).
    ui::listRow(renderer, y, kEmptyRowH, tr(STR_LIBFIND_FIND_BOOKS), tr(STR_LIBFIND_PROJECT_GUTENBERG), true, true);
    hits_.add(ui::kSide, y, ui::contentW(), kEmptyRowH, HitFind);
    y += kEmptyRowH;
  }
  ui::listRow(renderer, y, kEmptyRowH, tr(STR_FILE_TRANSFER), tr(STR_CF_FILE_TRANSFER_NOTE), true, true);
  hits_.add(ui::kSide, y, ui::contentW(), kEmptyRowH, HitTransfer);
  y += kEmptyRowH;
  ui::listRow(renderer, y, kEmptyRowH, tr(STR_BROWSE_FILES), tr(STR_CF_BROWSE_FILES_NOTE), true, true);
  hits_.add(ui::kSide, y, ui::contentW(), kEmptyRowH, HitFiles);
}

// 6i: "Loading covers 2 / 6" in a framed box at the foot of the page, clear of the covers it reports on, its text on
// the count's baseline (6k). It sits at the centre; beside a long count it moves to the left edge, away from the
// count, which is at the right in either direction.
void CfLibraryActivity::drawLoading() {
  if (!loading_.active || empty_ != Empty::None) return;
  char note[64];
  snprintf(note, sizeof(note), "%s %d / %d", tr(STR_CF_LOADING_COVERS), std::min(loading_.done + 1, loading_.total),
           loading_.total);
  const Face f = face::bodyStrong();
  const int tw = textWidth(renderer, f, note);
  const int w = tw + 28;
  const int h = lineBox(f) + 16;
  const int base = ui::screenH() - kCountFromBottom;  // drawCount()'s
  const int y = base - baseline(f, 0) - 8;            // the line box 8 px under the box's top, as before
  char count[40];
  countLabel(count, sizeof(count), shown_.first, perPage_, shownCount_);
  if (shown_.first >= shownCount_) count[0] = 0;
  const int countW = count[0] ? textWidth(renderer, face::bodyMedium(), count) + 12 : 0;
  int x = (ui::screenW() - w) / 2;
  if (x + w > ui::contentRight() - countW) x = ui::kSide;
  renderer.fillRect(x, y, w, h, false);
  frame(renderer, x, y, w, h, 2);
  text(renderer, f, x + 14, base, note, kInk, tw + 2);
}

void CfLibraryActivity::drawCount() {
  char count[40];
  countLabel(count, sizeof(count), shown_.first, perPage_, shownCount_);
  // A page that holds only the search's Find row (7a-16) has no books to count.
  if (!count[0] || shown_.first >= shownCount_) return;
  // At the bottom right in either direction, as the mock-ups keep it.
  textRight(renderer, face::bodyMedium(), ui::contentRight(), ui::screenH() - kCountFromBottom, count);
}

bool backToLibrary(const std::string& bookPath) {
  if (!ui::focusShown()) return false;
  const uint32_t h = pathHash(bookPath);
  return g_openedBook[0] == h && g_openedBook[1] == ~h;
}

void forgetLibraryBook() {
  g_openedBook[0] = 0;
  g_openedBook[1] = 0;
}

}  // namespace cf::library

#endif  // CROSSFADE_AUDIO
