#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>

#include "GutenbergCatalog.h"
#include "LibraryPages.h"
#include "activities/Activity.h"
#include "apps/podcasts/FindNet.h"
#include "crossfade/home/CfCovers.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"
#include "radio/DownloadRules.h"

namespace cf::library {

// 7a-16, the Library's Find (design "Library Find", the recommended frames 1a 1b 1f 2b-2e 3a-3k 4a 5a-5h 6b): Project
// Gutenberg's catalogue (GutenbergCatalog.h) searched, browsed and downloaded from inside the Library. A menu
// (Search, Popular, Latest, Categories, Language, and the two credit lines at its foot), lists of books (text only:
// the title on up to two lines and the author, in the Library row's geometry, ✓ on a book already in the Library),
// and a book's page: cover, title, author (a tap: the author's books), language and subjects, the description, a
// choice of the edition (Text only | With images, each with its size; Text only chosen when the page opens) and ONE
// button, "Download · 0.3 MB". After the download the page stays, with Read and "In your Library ✓"; the book is
// in /books and on top of Recent (RecentBooksStore), and the Library's index is marked to be built again.
//
// Requests: one per action, on the radio's Wi-Fi and network code beside the earbuds (radio/CardDownload.h): a
// list's page (about 60 KB, read as it comes: nothing of it is held but the books), the next 25 only when the user
// turns past the last page held, a book's page (2 to 14 KB) and then its one cover (20 to 45 KB, only while Wi-Fi is
// already up and no station has the network). Nothing is fetched ahead. A request runs on a tick after the frame that
// says "Loading…" is up; meanwhile Back, a tap on something that acts or a page turn ends it and is acted on
// (apps/podcasts/FindNet.h). Wi-Fi follows the radio's 3-minute rule.
//
// A download waits while audio plays ("Waiting for audio to pause", as Podcasts' downloads: a station would lose the
// network for as long as it takes, a book or song from the card would have its reading held up by the writes) and
// starts when it stops, while the page is open. 7a-18: under the button while it comes in, its time left once the
// speed is known, and with Bluetooth on "Download faster · disconnects Bluetooth": a tap turns Bluetooth off and the
// download goes on from where it is with the fast settings (radio/CardDownload.h). It comes in as "<file>.part" (the Library never lists half a file),
// is checked to be an EPUB and refused over 64 MB.
//
// Builds without the radio's network code (the release builds today) have no Find: available() is false and the
// Library shows neither the button nor the rows.
//
// Memory: the object (with its lists' and pages' memory, the reader of an answer and its XML parser) is in PSRAM;
// internal RAM is what the earbuds and Wi-Fi need. Text follows the interface text size; right to left mirrored as
// the Library (CfUi.h).
class FindBooksActivity final : public Activity {
 public:
  // searchText: opened from the Library search's row with that text: Search's results on top of the menu.
  FindBooksActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* searchText = nullptr);
  ~FindBooksActivity() override;
  // In PSRAM, whichever way it is made (as KeyboardEntryActivity): the object is under 4 KB, which would come from
  // internal RAM first.
  static void* operator new(std::size_t bytes);
  static void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept;
  static void operator delete(void* p) noexcept;
  static void operator delete(void* p, const std::nothrow_t&) noexcept;

  // Find is in this build (the radio's network code).
  static bool available();

  // The Library's own row to Find (frames 2b-2d): a magnifier in the cover column, "Find books" for no text, or
  // "Search Project Gutenberg" over "for “text”"; a chevron. Its height for that text in w, and the row drawn at x,
  // y (the left-to-right layout; mirrored right to left), w wide and h high.
  static int rowHeight(const GfxRenderer& r, const char* text, int w);
  static void drawRow(const GfxRenderer& r, int x, int y, int w, int h, const char* text);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  // The keyboard opened from here says "‹ Find".
  const char* backTitle() const override;

 private:
  enum class Level : uint8_t { Menu, Search, Popular, Latest, Categories, Category, Language, Author, Book };
  enum class Load : uint8_t { Empty, Loading, Ready, Failed };
  enum class Job : uint8_t { None, List, More, Book, Cover, Thumb, Download };
  enum class Dl : uint8_t { Choose, Waiting, Downloading, Done, Failed };
  enum Hit : int16_t {
    HitRow = 1,
    HitMenu,
    HitField,
    HitTryAgain,
    HitEdition,
    HitButton,
    HitAuthor,
    HitFaster,  // 7a-18: "Download faster · disconnects Bluetooth"
  };
  static constexpr int kMaxDepth = 8;

  // A book's page and what became of its download.
  struct Page {
    gutenberg::Book book;
    char shownTitle[gutenberg::kTitleBytes] = {};  // from the list until the page is read
    char shownAuthor[gutenberg::kAuthorBytes] = {};
    int choice = 0;
    bool owned = false;               // in the Library (by title and author, or downloaded here)
    char path[300] = {};              // the Library's file to Read ("" until known)
    uint16_t ownedOrdinal = 0xFFFF;   // the index record of an owned book (its path is read when Read is tapped)
    char coverFile[96] = {};          // the cover's JPEG on the card
    bool coverTried = false;
    home::Thumb cover;                // drawn (PSRAM); invalid: the placeholder
  };

  // One level of the stack.
  struct Frame {
    Level level = Level::Menu;
    int first = 0;  // the first row of the page shown
    Load load = Load::Empty;
    bool noWifi = false;                        // why it could not load
    gutenberg::BookList* list = nullptr;        // list levels (PSRAM)
    Page* page = nullptr;                       // Book (PSRAM)
    uint32_t bookId = 0;                        // Book
    int category = 0;                           // Category
    uint32_t authorId = 0;                      // Author
    char title[gutenberg::kAuthorBytes] = {};   // Category, Author: the title shown
    // 8a, keys alone: the target the ring was on when a level was opened over this one (Back brings it there).
    int16_t keyId = 0;
    int16_t keyValue = 0;
    bool trimmed = false;  // a book left the list while a level was open over it (hideBook())
  };

  // --- Levels ---
  Frame& top() { return stack_[depth_]; }
  const Frame& top() const { return stack_[depth_]; }
  bool push(Level level);
  void pop();
  void freeFrame(Frame& f);
  static bool listLevel(Level l) {
    return l == Level::Search || l == Level::Popular || l == Level::Latest || l == Level::Category ||
           l == Level::Author;
  }
  const char* titleOf(const Frame& f) const;
  const char* backWordOf(int depth) const;
  void openList(Level level);
  void openBook(int row);
  void openAuthor();
  void openKeyboard();
  void searchFor(const std::string& text);
  void leave();

  // --- Layout ---
  int headerBottom() const;
  int listTop(Level l) const;
  int listBottom() const;
  int bookRowH() const;
  int lineRowH() const;
  int menuRowH() const;
  int rows(Level l) const;
  int rowCount(const Frame& f) const;

  // --- Input ---
  void handleBack();
  void handleTap(int x, int y);
  void onHit(const ui::Hit& hit);  // a tap on a target, or Confirm on it

  // --- Keys alone (8a: a reader without a touchscreen; crossfade/ui/CfFocus.h) ---
  // A ring on one target of hits_ (the menu's items, the rows, Search's field, Try again, the book's author, its
  // choice of edition as one target, its button and Download faster; a list that is coming has none: the ring comes
  // with its rows). Up/Down one target a press in reading order, the page following (apps/audioui/ListKeys.h
  // pagedStep()); Left/Right a list's page, or on the edition the one on that side; Confirm as a tap there (on the
  // edition: the other one); Back the back link, the ring on the row the level was opened from.
  bool keys();
  void handleKey(const ui::FocusKey& key);
  void keyBack();
  void keyShowRow(int index);                   // the render lock held
  int walkFocus(int delta, bool wrap);           // the render lock held: KeyPage::walk()'s, on hits_
  bool upDownKey(bool down, bool repeat, bool thisPageOnly);  // the render lock held: Up/Down (false: not taken)
  bool pageAfter(const Frame& f) const;
  static bool skipTarget(const ui::Hit& hit, const void* self);
  static bool keysHook(void* self, ui::FocusKey::Kind key);
  bool acts(int x, int y);
  bool turns(int dir) const;
  static bool actsHook(void* self, int x, int y);
  static bool turnsHook(void* self, int dir);
  void turnPage(int dir);
  void afterRequest();
  void tapRow(int row);
  void tapMenu(int item);
  void tapButton();

  // --- Requests (main task) ---
  void want(Job job);
  void runList(bool more);
  void runBook();
  void runCover();
  void runThumb();
  void runDownload();
  bool fetchInto(const char* url, gutenberg::FeedReader& reader, bool& noWifi);
  static bool fetchCut(void* self);
  static bool fetchBody(void* self, const uint8_t* p, size_t n);
  static void downloadProgress(void* self, uint64_t have, uint64_t total);
  bool choosePath(const gutenberg::Edition& e, char* out, size_t cap, bool& already);
  void afterDownload(const char* path);

  // --- The Library's books (the ✓) ---
  void loadOwned();
  int ownedIndex(const char* title, const char* author) const;
  void addOwned(const char* title, const char* author);
  bool ownedPath(uint16_t ordinal, char* out, size_t cap);

  // --- Language ---
  void loadLanguage();
  void saveLanguage();
  const char* languageLabel() const;

  // --- Books that cannot be downloaded ---
  // A list never shows a sound recording (GutenbergCatalog.h). A book whose page says it cannot be downloaded
  // (copyrighted, not text, no EPUB, too large) is known only once that page is read: its number is kept on the card
  // (the last kMaxHidden), it leaves the lists held under the page, and lists read later leave it out.
  void loadHidden();
  void hideBook(uint32_t id);  // the render lock held

  // --- Drawing (render task) ---
  void drawMenu(int y0);
  void drawField(int y);
  void drawList(const Frame& f);
  void drawLines(const Frame& f);
  void drawState(const Frame& f, int y);
  void drawCount(const Frame& f);
  void drawBook(const Frame& f);
  int drawBookTop(const Page& p, int y);
  void drawCover(const Page& p, int x, int y);

  std::string startText_;
  Frame stack_[kMaxDepth];
  int depth_ = 0;
  char query_[72] = {};
  char language_[8] = {};
  // A request to make once the frame that says so is up.
  Job job_ = Job::None;
  uint32_t jobAfterFrame_ = 0;
  std::atomic<uint32_t> frames_{0};
  // The download on the page on top.
  Dl dl_ = Dl::Choose;
  bool dlNoWifi_ = false;
  bool dlPassing_ = false;  // 7a-18: it failed for a reason that passes (internal RAM short, the network busy)
  // Bytes of the download (written by its progress on the main task, drawn by the render task; a book is at most
  // 64 MB).
  std::atomic<uint32_t> dlHave_{0};
  std::atomic<uint32_t> dlTotal_{0};
  uint32_t dlShownMs_ = 0;
  uint32_t dlShownHave_ = 0;
  // 7a-18: the download's speed of the last seconds (main task) and its time left (drawn by the render task;
  // radio::dl::kUnknown until 10 s of it has come).
  radio::dl::RateMeter dlRate_;
  radio::dl::Mode dlRateMode_ = radio::dl::Mode::BesideBluetooth;
  uint32_t dlRateHave_ = 0;
  std::atomic<uint32_t> dlLeftS_{radio::dl::kUnknown};
  bool fasterAsked_ = false;  // Download faster was tapped: Bluetooth goes off (the row stays away)
  void fasterTap();
  // The answer being read (fetchInto) and what stopped it.
  gutenberg::FeedReader* reader_ = nullptr;
  bool readerBroken_ = false;
  bool lastCut_ = false;  // the last request was ended by a press (acted on after it)
  // The Library's books as keys (PSRAM): title and author hashes, and the index record.
  struct Owned {
    gutenberg::Key key;
    uint16_t ordinal;
  };
  Owned* owned_ = nullptr;
  int ownedCount_ = 0;
  int ownedCap_ = 0;
  // The books downloaded on this visit (the index is built again only when the Library is back): their files, for
  // Read on their pages opened again.
  static constexpr int kMaxCame = 8;
  struct Came {
    gutenberg::Key key;
    char path[300];
  };
  Came came_[kMaxCame] = {};
  int cameCount_ = 0;
  // The books left out of lists (loadHidden()), oldest first.
  static constexpr int kMaxHidden = 128;
  uint32_t hidden_[kMaxHidden] = {};
  int hiddenCount_ = 0;

  ui::HitTable hits_;
  // Keys alone (8a): the keys, the ring's target, and the boxes some rings go round (clear of a frame).
  ui::FocusKeys keyIn_;
  ui::PageFocus focus_{&FindBooksActivity::skipTarget, this};
  ui::HitTable ringBoxes_;
  apps::podcasts::findnet::InputHooks hooks_;
  Job running_ = Job::None;  // the request under way (what a tap during it may do)
  // Keys alone: Confirm was up since the last request (one pressed while it waited and let go after it is not a
  // choice of a row the page had not shown; S2, as Music's).
  bool confirmUp_ = true;
  std::atomic<bool> cleanNext_{true};
  int turnsSinceClean_ = 0;
  uint32_t thumbAfterMs_ = 0;  // a cover put off for the audio is tried again after this
  // 7a-19: a request a station's buffer put off (radio/RadioHandoff.h) is made again from this time on.
  uint32_t retryAtMs_ = 0;
  // 7a-19 (B1): the page's cover coming in is not cut by a tap that stays on the page; the tap is held (kTapHoldMs at
  // most) and acted on once the cover is in.
  bool tapHeld_ = false;
  int tapX_ = 0;
  int tapY_ = 0;
  uint32_t tapAtMs_ = 0;
  int coverFails_ = 0;  // B5: the page's cover failed for the connection: asked again (twice at most)
};

}  // namespace cf::library

#endif  // CROSSFADE_AUDIO
