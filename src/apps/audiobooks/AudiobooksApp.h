#pragma once

/**
 * Audiobooks: books from /audiobooks on the SD card (audio::BookLibrary), played by audio::Player, so a book goes
 * on after the app closes.
 *
 * The list (7a redesign, mock-up "Audiobooks & Find" frames 1a, 1c, 1d, 1e; AudiobooksPages.cpp): "‹ Home", the
 * title with the view button (rows or covers, remembered), Recent / Title / Author as the Library's segments (the
 * active one tapped again reverses it; remembered), then one page of books: Podcasts' 96 px rows with a 64 px cover,
 * the title on up to two lines and "Author · 4 h 51 min left" (and the percentage), "Author · 13 h 7 min" or
 * "Author · Finished" (the title lighter) under it; the book listened to last has a play button at its row's end
 * (one tap resumes it; pause while it plays). "1–5 / 23" under the last row. A swipe up or down, or Left / Right,
 * turns the page. No books: "No audiobooks yet" and a File Transfer row (frame 1e).
 *
 * The Find row (Podcasts' "Find podcasts" row) on top of every page and of the empty page opens Find (7a-17,
 * AudiobooksFind.cpp: LibriVox's catalogue, frames 3a 3c-3g 4a-4e 5a-5f); it is there only where the radio's network
 * code is (radio::card::available(): builds without CF_DEV_TOOLS have neither Find nor downloads). The rows per page
 * count it. While books download (BookDownloads.h), a dark button with their count beside the view button opens
 * Downloads (frames 6a-6d); a book coming in is in the list once its first chapter is on the card, its row saying
 * "Downloading · 4 of 22" over a thin bar. 7a-18: the books come in on the download task (radio/BackgroundTask.h),
 * whether the app is open or not; its pages read how they stand on a tick every few seconds (the bars, "About 20 min
 * left") and turn nothing over to a screen of their own. While Bluetooth is on and nothing plays, Downloads and the
 * LibriVox page say "Download faster · disconnects Bluetooth": a tap turns Bluetooth off and the book goes on faster.
 *
 * A row opens the book's page (frames 2a, 2b): its cover, title, author, reader (when the tags say), chapters and
 * length, where the listener is; one button, "Resume · Chapter 9" or "Play"; the chapters (✓ played, ▶ the one in
 * progress with the time left in it), opened at the page that holds the current one; a chapter plays from its start.
 * The bin at the top right asks once (frame 2c) and deletes the book's files and its saved place.
 *
 * A book partly on the card (a download's chapter list names chapters whose files are not there yet:
 * BookLibrary.h) is listed and plays what is there; its chapters not on the card are drawn grey and cannot be chosen,
 * on the book page and in the player's chapter list (frame 7c). Its page has the download's status row (frame 2d),
 * which opens Downloads. The player stops at the end of what is on the card without marking the book finished, and
 * goes on into a chapter that came meanwhile (AudioPlayer.h refreshBook()).
 *
 * Player (design Audiobooks-Player, the Music app's wheel layout; unchanged): "Chapter 7 of 23" and the time left in
 * the book, the cover with title, author and chapter, the Speed button (0.8, 1.0, 1.2, 1.5, 1.75, 2.0x; remembered
 * for every audiobook) and the sleep timer's state, the chapter's progress and times, the volume. The ring scrubs
 * through the book (30 s steps, growing as one drag turns on), left / right are the previous / next chapter, the
 * bottom is play / pause, MENU a list: Chapters, Speed, Sleep timer, Library. The side buttons are the volume
 * everywhere. Back from the player goes to where it was opened from (the book page, the list or Find's page).
 *
 * Memory: the list of books, its order, the book page, Find's lists and pages and the download queue live in PSRAM
 * (internal RAM is the earbuds' and Wi-Fi's).
 */

#include <Controls.h>
#include <PsramAlloc.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

#include "BookListModel.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/audioui/AudioKeys.h"
#include "apps/audioui/AudioUi.h"
#include "apps/audioui/ListKeys.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioPlayer.h"
#include "audio/BookLibrary.h"

// Find (LibriVox) and its downloads, where the radio's network code is in the build. 0: never (the rows start under
// the segments).
#ifndef CROSSFADE_AUDIOBOOKS_FIND
#define CROSSFADE_AUDIOBOOKS_FIND 1
#endif

namespace apps::audiobooks {

class AudiobooksApp final : public App {
 public:
  explicit AudiobooksApp(AppCanvas& canvas) : d_(canvas) {}
  ~AudiobooksApp() override;

  // The object (the player's snapshot, the covers' queue, the list's measures; about 2 KB) is under the 4 KB below
  // which every new is served from internal RAM first, the memory the earbuds and Wi-Fi need: it is made in PSRAM
  // however it is created, as KeyboardEntryActivity is (psram::alloc, the normal heap when PSRAM is full). Nothing
  // in it is a DMA buffer or read by an interrupt.
  static void* operator new(std::size_t bytes);
  static void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept;
  static void operator delete(void* p) noexcept;
  static void operator delete(void* p, const std::nothrow_t&) noexcept;

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;
  bool tick() override;
  void exit() override;
  bool keepAwake() const override { return busy_ != Busy::None || findWaits(); }
  bool fullScreen() const override { return true; }
  bool themeHeader() const override { return false; }
  bool takeFullRefresh() override;
  bool wantsTouch() const override { return true; }
  bool handleTouch(AppTouch kind, int x, int y) override;
  bool takeCloseRequest() override {
    const bool r = closeRequested_;
    closeRequested_ = false;
    return r;
  }
  bool keyConfirm() const override { return false; }
  bool sideButtonsRepeat() const override { return true; }
  void volumeKey(int direction, bool repeat) override;
  // Find's levels, lists and the LibriVox book page (PSRAM; AudiobooksFind.cpp).
  struct FindState;
  Activity* takeScreen() override;
  void screenDone(const ActivityResult& result) override;
  // Keys alone (8a, apps/audioui/AudioKeys.h): every screen drawn as on a touch reader, the wheel included; a ring on
  // the player's stops and on the list's and the book page's targets, the lists over the wheel one row a press.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const cf::ui::FocusKey& key) override;

 private:
  enum class Screen : uint8_t { Library, Book, Player, Menu, Chapters, Speeds, Sleeps, Find, Downloads };
  enum class Busy : uint8_t { None, Scan, Open };
  enum class Waiting : uint8_t { None, Keyboard };
  struct BookPage;  // the open book's description and its page (PSRAM; AudiobooksPages.cpp)

  // The list's measures at the text size and screen (measure()).
  struct Layout {
    int titleStep = 0;
    int titleLine = 0;
    int metaLine = 0;
    int rowH = 96;
    int findH = 52;
    int rowsTop = 0;
    int rows = 1;
    int gridTop = 0;
    model::Grid grid;
    int chapterRowH = 56;
  };

  // --- The list (AudiobooksPages.cpp) ---
  void scan();
  void applyOrder();
  void loadPrefs();
  void savePrefs() const;
  void measure();
  bool findRowShown() const;
  bool listScreen() const { return screen_ == Screen::Library || screen_ == Screen::Book || pageScreen(); }
  bool pageScreen() const { return screen_ == Screen::Find || screen_ == Screen::Downloads; }
  int perPage() const;
  int entryCount() const { return static_cast<int>(order_.size()); }
  const audio::BookEntry& entry(int i) const { return books_[order_[i]]; }
  int resumeBook() const;  // index into books_ of the book with the play button, -1: none
  bool openInPlayer(const audio::BookEntry& b) const;
  void drawLibrary();
  void drawListHeader();
  void drawSegments();
  void drawFindRow(int y);
  int drawRow(int y, int booksIndex, bool rule, bool draw = true);  // its height
  int rowHeightOf(int booksIndex);
  void drawDownloadsButton(int x, int y, int w);
  int downloadsButtonW() const;
  void drawRowButton(int x, int y, bool playing);
  void drawGrid();
  void drawEmpty();
  void drawPageCount(int y, int first, int shown, int count);
  void libraryTap(int x, int y);
  bool turnLibraryPage(int direction);
  void refreshPlayed();
  // --- The book page ---
  bool openBookPage(int booksIndex);
  void closeBookPage();
  void bookStateNow(int& chapter, uint32_t& bookMs, bool& started, bool& finished) const;
  void drawBookPage();
  void drawChapters(int top);
  void drawSheet();
  int sheetTop() const;
  void bookTap(int x, int y);
  bool turnChapterPage(int direction);
  void playFromPage(int chapter);
  void deleteOpenBook();
  void reloadBookPage(const char* path);  // a chapter of the open book came
  int drawStatusRow(int y, int queueIndex);
  // --- Find (AudiobooksFind.cpp) ---
  void openFind();
  void closeFind();
  void drawFind();
  void findTap(int x, int y);
  void findBack();
  bool findTurn(int dir);
  bool findTick();
  bool findWaits() const;         // a request is asked for (its frame first)
  bool findRequestReady() const;  // and its frame is up: made now
  bool runFindRequest();          // makes it (true: one was made)
  void findSearchFor(const char* text);
  void openFindKeyboard();
  void findDownload();
  void findListen();
  const char* findTitle() const;  // the Find page's title (Downloads' back word from it)
  bool findShowsQueuedBook() const;
  void findBooksChanged();        // the ✓ made again
  void noteFindStatusRow(int y, int h);
  void destroyFind();
  void drawFindMenu();
  void drawFindRows();
  void drawFindBookRow(int y, int i, bool rule);
  void drawFindLineRow(int y, int i, bool rule);
  void drawFindState(int y);
  void drawFindPage();
  int findRows() const;
  int findRowAt(int y) const;
  const char* findLineLabel(int i) const;
  int findLineH(int i) const;
  int findPageRows(int first) const;
  int findPageOf(int index) const;
  bool findActs(int x, int y) const;
  bool findTurns(int dir) const;
  void findOpenPage(int row);
  void findAfterRequest();
  bool findFetch(const char* url, uint64_t max, bool& noWifi);
  void findRunList(bool more);
  void findRunLookup();
  void findRunBook();
  void findRunCover();
  // 7a-19: the list's covers (B3), one a tick.
  void findQueueCovers();
  bool findCoversPending(bool soon) const;
  bool findCoverStep();
  static bool findActsHook(void* self, int x, int y);
  static bool findTurnsHook(void* self, int dir);
  static bool findCut(void* self);
  static bool findBody(void* self, const uint8_t* p, size_t n);
  int bookOnCard(const char* title, const char* author) const;  // books_ index, -1 none
  void markOwned();
  // --- Downloads (AudiobooksDownloads.cpp) ---
  void openDownloads(Screen from);
  void drawDownloads();
  void downloadsTap(int x, int y);
  void downloadsBack();
  bool downloadsTurn(int dir);
  bool downloadsTick();
  void startDownloads();
  void cancelDownload(uint32_t id);
  void groupButton();
  int queueIndexOf(const char* bookPath) const;
  void refreshBook(const char* folder);
  void stateWords(int queueIndex, bool chaptersWord, char* out, size_t cap) const;
  // 7a-18: "About 20 min left" for the book coming in ("" while not known); the Download faster button (7a-20: an
  // outlined button as Pause downloads, "Disconnects Bluetooth" in smaller type inside it; drawn at y, its foot back).
  bool leftWords(char* out, size_t cap) const;
  bool fasterRowWanted(int queueIndex) const;
  int fasterRowH();
  int drawFasterRow(int y);
  bool fasterRowTap(int y);
  // --- Busy ---
  void drawBusy();
  void openBook(int booksIndex);
  // --- The player and its lists ---
  void drawPlayer();
  void drawList();
  int listCount() const;
  void listLabel(int i, char* out, int cap) const;
  bool listRowGrey(int i) const;
  void listSelect();
  void openSleeps();
  void wheelTap(int x, int y);
  void setScreen(Screen s);
  void leavePlayer();
  void applyScrub();
  void markDirty(bool topOnly);

  AppCanvas& d_;
  int width_ = 480;
  int height_ = 800;
  Screen screen_ = Screen::Library;
  Screen playerFrom_ = Screen::Library;  // where Back from the player goes
  Busy busy_ = Busy::Scan;
  bool busyShown_ = false;
  bool full_ = true;
  bool closeRequested_ = false;
  // The books (PSRAM), the order they are shown in (indexes into books_, partly downloaded books left out).
  audio::BookList books_;
  std::vector<uint16_t, psram::Allocator<uint16_t>> order_;
  model::Prefs prefs_;
  Layout layout_;
  int libTop_ = 0;   // the first entry on the page
  int resume_ = -1;  // the book with the play button as the list was last drawn (resumeBook())
  int pendingOpen_ = -1;
  BookPage* page_ = nullptr;
  bool sheet_ = false;  // the delete question over the book page
  // Find and Downloads
  FindState* find_ = nullptr;
  Screen downloadsFrom_ = Screen::Library;  // where Back from Downloads goes
  Activity* pendingScreen_ = nullptr;  // the keyboard, for the host to open
  Waiting waiting_ = Waiting::None;
  uint32_t dlShown_ = 0;       // the queue's version as last drawn
  uint32_t changesSeen_ = 0;   // 7a-18: the download task's changes (downloads::changeSeq()) taken in
  uint32_t progressMs_ = 0;    // 7a-18: when a page with a download on it was last drawn again for its progress
  int fasterRowY_ = -1;        // 7a-18: "Download faster · disconnects Bluetooth" as drawn
  int fasterRowH_ = 0;
  bool fasterAsked_ = false;   // its tap: Bluetooth goes off (the row is not drawn again meanwhile)
  int downloadsTop_ = 0;
  int downloadsButtonY_ = -1;  // the group's button as drawn
  int statusRowY_ = -1;        // the book page's status row as drawn
  int statusRowH_ = 0;
  bool figuresKnown_ = false;
  uint64_t booksBytes_ = 0;
  uint64_t freeBytes_ = 0;
  // Touch
  bool fromHome_ = false;  // opened on the player from Home: Back from it leaves the app
  int downX_ = 0;
  int downY_ = 0;
  audioui::RingDrag ring_;
  int scrubNet_ = 0;  // net ring steps of the drag on the player
  uint32_t scrubFromMs_ = 0;
  unsigned long lastStepMs_ = 0;
  bool listMoved_ = false;
  // Lists
  int cursor_ = 0;
  int top_ = 0;
  // Player
  audio::NowPlaying np_;
  uint32_t drawnPosMs_ = 0;
  bool topOnly_ = false;
  audioui::VolumeKeys volumeKeys_;
  bool cardShown_ = false;
  audioui::CoverMaker covers_;
  audio::WheelFrames frames_;
  // Keys alone (AudiobooksKeys.cpp): the targets of the screen drawn last and the ring's place among them; Left/Right
  // held on the player scrub through the book (keyScrub_: the seek waits for the key to be let go). wheelRingShown_:
  // the last frame drew the ring on the wheel (MENU or its centre). listFromMenu_: the Chapters, Speed or Sleep timer
  // list on screen was opened from MENU's list (Back goes back there), not from the player's sleep button.
  audioui::KeyPage keys_;
  cf::ui::SideHold hold_;
  bool keyScrub_ = false;
  bool wheelRingShown_ = false;
  bool listFromMenu_ = false;
  // What a target is (its value: the row or cell on the page, the chapter).
  enum KeyTarget : int {
    kKeyView = 1,
    kKeyDownloads,
    kKeySegments,
    kKeyFind,
    kKeyRow,
    kKeyRowPlay,
    kKeyCell,
    kKeyTransfer,
    kKeyBin,
    kKeyResume,
    kKeyStatus,
    kKeyChapter,
    kKeyCancel,
    kKeyDelete,
    kKeySpeed,
    kKeySleep,
    kKeyVolume,
    kKeyMenu,   // the wheel's MENU
    kKeyWheel,  // the wheel's centre: the player's resting place
    // Find (AudiobooksFind.cpp) and Downloads (AudiobooksDownloads.cpp)
    kKeyFindSegment,  // Search's Title | Author: one target
    kKeyFindField,
    kKeyFindMenu,  // value: the menu's item
    kKeyFindRow,   // value: the row's index in the level's list
    kKeyFindTry,
    kKeyFindButton,
    kKeyFindStatus,
    kKeyFaster,     // Download faster (the LibriVox page and Downloads)
    kKeyDlRow,      // value: the queue's index
    kKeyDlCancel,   // the row's X
    kKeyDlGroup,    // Pause downloads / Download now
  };
  void addPlayerKeys();  // the player's stops above the wheel (drawPlayer())
  void focusOffPlayer();  // the ring's place on the screen the player was left for
  static int menuRowFor(Screen list);  // MENU's row that opens the list (Chapters, Speed, Sleep timer)
  KeyResult playerKey(const cf::ui::FocusKey& key);
  KeyResult listKey(const cf::ui::FocusKey& key);
  KeyResult libraryKey(const cf::ui::FocusKey& key);
  KeyResult bookKey(const cf::ui::FocusKey& key);
  // Find and Downloads (AudiobooksFind.cpp, AudiobooksDownloads.cpp): their targets as drawn, Up/Down one a press with
  // the page following (ListKeys.h pagedStep()), Left/Right a page, Confirm as a tap there.
  KeyResult findKey(const cf::ui::FocusKey& key);
  KeyResult downloadsKey(const cf::ui::FocusKey& key);
  void findKeyBack();                     // Back on Find: the level under it, the ring where it was there
  void findSearchSide(int step);          // Search's Title | Author: the option on that side
  bool findPageAfter() const;             // a page of rows after the one shown (held, or to ask for)
  static bool findKeysHook(void* self, cf::ui::FocusKey::Kind key);  // a key while a request waits (FindNet.h)
  void findInputKey(cf::ui::FocusKey::Kind key);  // that key, after the request
  // Up/Down on Find: the step they take (ListKeys.h pagedStep()); from: the ringed target (-1: none yet).
  apps::audioui::PagedStep findUpDown(bool down, bool repeat, int& from) const;
  // Up/Down pressed while a request waits would show another page (a page turn may end the request).
  bool findUpDownTurns(bool down) const;
  void findRequestDone();  // after each of Find's requests (keys alone: a Confirm still held is not a choice)
  // 8a, keys alone: the ring moved while a request waited (drawn once it is done), and whether Confirm was up since
  // the last request (one pressed during it and let go after is not a choice of a row the page had not shown).
  bool findKeyMoved_ = false;
  bool findConfirmUp_ = true;
  void keyTap(const cf::ui::Hit& hit);  // Confirm on a target of the list or the book page: as a tap there
  int pageBook() const;                 // the open book page's book (books_ index), its chapters' first shown
  int pageChapterTop() const;
  void segmentTap(int segment);         // the Library's segment as drawn, tapped
};

}  // namespace apps::audiobooks
