#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <LibraryIndexFile.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "LibraryPages.h"
#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "crossfade/home/CfCovers.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::library {

// The Library in the CrossFade look (6h; mock-ups "v2" and "v5"): "‹ Home", the large title, the view, refresh and
// search buttons, Recent / Title / Author, then a page of books: rows with a small cover, the title on up to two
// lines, the author and how far the book is read, or covers three across with their titles. "1–6 / 393" at the
// bottom right. The books are /books (LibraryBuilder); the Recent tab puts the recently opened books on top.
//
// The view (rows or covers) is a setting; the tab, its order and the page are kept when the Library is left
// (LibraryPages.h Place). Opened from Home it starts on Recent's first page; opened from the in-book sheet's
// "‹ Library" (returnToPlace) it starts where it was left (a search is not kept: its tab, from the first page).
//
// Memory: the index stays on the card (LibraryIndexFile: one handle, a page of rows is a few seeks); this screen
// holds one page of strings and that page's covers (2 bits a pixel, PSRAM). A search holds one uint16_t per match.
//
// Covers are the books' own, made small once and kept on the card with the book's cache (Epub / Xtc
// thumb_<h>.bmp), ONE file a book at the grid's height; the list shows that file shrunk (6i: 6h made a second file
// for the list, so every book was opened and decoded twice). A cover not made yet shows a grey placeholder.
//
// Making a cover takes 0.7 to 5 s on the Picco and stops this task meanwhile (no touch is read). So (6i):
//  - a page's missing covers are made once the screen has been left alone for a moment, one at a time, each drawn
//    as it is ready, with "Loading covers 2 / 6" on the page while it goes on; the next one starts only after that
//    frame is up, so touches are read between covers;
//  - any touch stops it for this page (the rest stay placeholders until the page is shown again);
//  - Refresh goes on to make every missing cover in the library, with the same note;
//  - never while sound plays or the earbuds are connected (memory is short then): saved covers still show.
//
// On a reader without a touchscreen (8a, crossfade/ui/CfFocus.h) the keys move a ring: Up/Down one book (the covers
// in reading order, as the older button firmware's Library), the page following; a press from the first book goes up
// to the tabs, then the buttons over them, and from the last round to the first. Left/Right switch the tab (on the
// buttons they move along them); Confirm does what a tap does (on the tabs it turns the order round), Confirm held
// 1 s on a book opens its options as a long touch does, and Back is the back link's. Back in a book opened here comes
// back to the ring's book (backToLibrary()). Touch readers: none of it.
class CfLibraryActivity final : public Activity {
 public:
  CfLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const bool returnToPlace = false)
      : Activity("Library", renderer, mappedInput), returnToPlace_(returnToPlace) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static constexpr int kMaxPage = 12;  // the most rows or covers a page holds (a tall screen's list)
  static constexpr int kTabs = 3;      // Recent, Title, Author

  struct Item {
    std::string title;
    std::string author;
    std::string path;
    int entry = 0;               // its place in the list
    int8_t percent = -1;         // how far it is read; -1: not opened (nothing shown)
    bool percentPending = false;  // a saved place whose percent is worked out after the page is up
    bool coverWanted = false;     // no cover on the card yet: made after the page is up
    home::Thumb cover;
  };

  enum Hit : int16_t {
    HitItem = 1,
    HitSegment,
    HitView,
    HitRefresh,
    HitSearch,
    HitTransfer,
    HitFiles,
    HitFind,     // 7a-16: the title row's Find button, and the empty Library's "Find books" row
    HitFindRow,  // 7a-16: the search's "Search Project Gutenberg for “…”" row (after its matches, or alone)
    HitTabs,     // 8a, keys alone: the tabs as one target (Left/Right switch them, Confirm turns the order round)
  };
  enum class Empty : uint8_t { None, NoBooks, NoMatches, NoOpened, SearchFailed };

  // --- Data (main task) ---
  bool openIndex();
  void rebuildIndex();
  void resolvePins();
  void refreshPins();
  void applyFilter();
  bool openedOnly() const;
  int entryCount() const;
  const ::RecentBook* storeBook(int entry) const;
  bool readEntry(int entry, Item& out);
  // The page from first_ (its strings, the percents and covers already known), written under the render lock.
  void loadPage();
  void layout();
  // One piece of the page's background work: a percent; true when something changed.
  bool percentOnce();
  bool percentPending() const;
  bool coverWorkAllowed() const;
  // 6i covers (see the class comment).
  int coverFileH() const;
  bool coverWanted() const;
  bool makeCover(const std::string& path);
  void loadItemCover(Item& item);
  void coverStep();
  void allCoversStep();
  void stopCovers();
  bool anyInput() const;

  // --- Input ---
  void handleBack();
  void turnPage(int direction);
  void selectTab(int tab);
  void toggleView();
  void openSearch();
  // 7a-16: Project Gutenberg's catalogue (CfFindBooks.h): its menu, or its search for text. The Library builds its
  // index again when it is back and a book came (the new one on top of Recent).
  void openFind(const std::string& text);
  bool findRowShown() const;
  void openEntry(int slot);
  void showOptions(int slot);
  void promptRemoveRecent(const std::string& path, const std::string& title);
  void promptDelete(const std::string& path, const std::string& title);
  void afterChange(bool cleanRefresh);
  // A tap on a target, or Confirm on the keys' ring (held: a long touch).
  void onHit(const ui::Hit& hit, bool held);

  // --- The keys (8a; a reader without a touchscreen) ---
  bool keys();
  // The ring on that entry (a book, or the search's Find row), its page turned to.
  void focusEntry(int entry);
  int slotOf(int entry) const;
  // Passes over the tabs' segments: the keys take the tabs as one target (HitTabs).
  static bool skipTarget(const ui::Hit& hit, const void* ctx);

  // --- Drawing (render task) ---
  void drawHeader();
  void drawTabs();
  void drawList();
  void drawGrid();
  void drawEmpty();
  void drawCount();
  void drawLoading();
  int coverH() const;

  const bool returnToPlace_;
  ::library::LibraryIndexFile index_;
  int tab_ = 0;
  uint8_t descendingTabs_ = 1u << 0;  // Recent starts newest first
  ::library::SortOrder order_ = ::library::SortOrder::RecentDesc;
  bool degraded_ = false;

  std::string query_;
  std::unique_ptr<uint16_t[]> filtered_;
  uint16_t filteredCount_ = 0;
  bool filterFailed_ = false;

  uint16_t pinAscRows_[kMaxPins] = {};
  uint8_t pinTotal_ = 0;
  Pins pins_;

  // What the render task draws: written on the main task under the render lock (loadPage), so a frame never mixes
  // a tab or page being changed with the page it shows.
  struct Shown {
    int tab = 0;
    bool descending = true;
    bool searching = false;
    int first = 0;
  };
  Shown shown_;
  bool grid_ = false;
  int first_ = 0;  // the page's first entry
  int perPage_ = 6;
  int count_ = 0;       // the entries paged through (with the search's Find row, when it has one)
  int shownCount_ = 0;  // the books among them ("1–5 / 7" counts these)
  int findSlot_ = -1;   // 7a-16: where on the page the search's Find row is (-1: not on this page)
  ListLayout list_;
  GridLayout gridLayout_;
  Item items_[kMaxPage];
  int itemCount_ = 0;
  Empty empty_ = Empty::None;
  std::string title_;  // "Library", or the search in quotes

  ui::HitTable hits_;
  // The keys (8a): their ring, the boxes it goes around where not the target's own (the tabs), and where the
  // search's Find row is among the entries (-1: none).
  ui::FocusKeys keys_;
  ui::PageFocus focus_{skipTarget};
  ui::HitTable ringBoxes_;
  int findEntry_ = -1;
  OptionPopup popup_;
  std::atomic<bool> cleanNext_{true};
  std::atomic<bool> firstFrameDone_{false};
  int turnsSinceClean_ = 0;
  bool pageChanged_ = false;  // a percent arrived since the page was drawn
  unsigned long nextCoverCheckMs_ = 0;

  // 6i: the "Loading covers n / m" note (drawn by the render task; written under the render lock).
  struct Loading {
    bool active = false;
    int done = 0;
    int total = 0;
  };
  Loading loading_;
  bool coversPaused_ = false;         // a touch stopped this page's covers; cleared when a page is loaded
  bool allCovers_ = false;            // Refresh: every book's missing cover, from allNext_ in the index
  int allNext_ = 0;
  unsigned long quietSinceMs_ = 0;    // the last touch or page load
  std::atomic<uint32_t> frames_{0};   // frames drawn (render task)
  uint32_t coverAfterFrame_ = 0;      // the next cover waits for this frame, so each one is seen and touch is read

  // This visit's memory of slow answers: percents worked out, and covers that could not be made (not tried again).
  struct PercentMemo {
    uint64_t key = 0;
    int8_t percent = -1;
  };
  PercentMemo percents_[32];
  int percentsNext_ = 0;
  uint64_t noCover_[32] = {};
  int noCoverNext_ = 0;
};

// 8a, a reader without a touchscreen: true when this book was opened from the Library (since Home was last shown),
// so Back in it opens the Library again (returnToPlace, the ring on the book). Always false on a touch reader.
bool backToLibrary(const std::string& bookPath);
// Home is shown: a book opened from now on was not opened from the Library.
void forgetLibraryBook();

}  // namespace cf::library

#endif  // CROSSFADE_AUDIO
