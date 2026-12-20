#pragma once

/**
 * Podcasts' Find (7a-14, design "Find podcasts", frames 1a 1c 2b 2c 3a-3d 4a-4e 5a-5e): from the Shows tab's Find row,
 * a menu (Search, Top shows, Categories, Country), lists of shows from the directory (audio/PodcastDirectory.h, Apple
 * in this build), the 19 categories and the countries (both built in), and a show's page with one button, Subscribe.
 * Subscribe saves the feed as Add feed does, with the show's name (PodcastLibrary), and the page stays.
 *
 * A list is asked for on a tick after its frame with "Loading…" is on the panel; covers come after the text, one
 * request at a time, and only while Wi-Fi is already joined and no radio station has the network. A show opened from
 * a chart is looked up by its id (the charts give no feed address); a show page with no description reads the start
 * of the show's feed for one (at most 32 KB; not while a station plays). A request waits on the main task (findnet):
 * Back, a tap on something that acts, or a page turn ends it and is then acted on. One request per action: nothing
 * is asked again by itself.
 *
 * The text follows the interface text size (CrossFade's faces); rows, the paging and the count are the Podcasts
 * lists'. Laid out left to right and mirrored right to left, as the Podcasts lists are (AudioUi.h). Its memory
 * (the lists, the show's page) is in PSRAM: make() places it there.
 */

#include <cstdint>

#include "FindNet.h"
#include "apps/AppCanvas.h"
#include "apps/audioui/AudioKeys.h"
#include "apps/audioui/AudioUi.h"
#include "apps/audioui/ListKeys.h"
#include "audio/PodcastDirectory.h"
#include "audio/PodcastText.h"

namespace audio::podcast {
class FeedParser;
}

namespace apps::podcasts {

class FindPane {
 public:
  enum class Act : uint8_t { None, Leave, Keyboard, Subscribed };

  // In PSRAM. nullptr: no memory. keys: the app's targets for the keys alone (8a; its ring drawn by the app).
  static FindPane* make(audioui::CoverMaker& covers, audioui::KeyPage& keys);
  static void destroy(FindPane* pane);

  // 8a, a reader without a touchscreen (apps/audioui/AudioKeys.h): Find's targets as drawn (ids clear of the app's
  // own): the menu's items, Search's field, the rows, Try again, the show's button. A list that is coming has none
  // (the ring comes with its rows). Up/Down one target a press in reading order, the page following
  // (ListKeys.h pagedStep()); Left/Right a list's page; Confirm as a tap there; Back the back link, the ring on the row
  // the level was opened from. redraw: the screen changed; turned: to another page or level (drawn whole, as after a
  // tap or a swipe; a ring that moved on the page is a fast refresh).
  enum KeyTarget : int { kKeyMenu = 101, kKeyField, kKeyRow, kKeyTry, kKeyButton };
  Act key(const cf::ui::FocusKey& key, bool& redraw, bool& turned);

  // The Find row at the top of every page of the Shows tab (frame 7c: a magnifier, "Find podcasts", a chevron and a
  // 2 px rule under it), kFindRowH high, its top at y.
  static constexpr int kFindRowH = 52;
  static void drawFindRow(AppCanvas& d, int width, int y);

  // From the Find row: the menu.
  void open();
  void draw(AppCanvas& d);
  // Main task, the render lock held (as every call below). x, y: on the canvas.
  Act tap(int x, int y);
  Act back();
  // A page on (+1) or back (-1). True: it turned.
  bool turn(int dir);
  // The requests and the covers. True: redraw. act: what a press during a request asked for.
  bool tick(Act& act);
  // A request is to be made, or a cover fetched now: the covers' thumbnails wait until the page's pictures are here.
  bool busy() const;
  // The keyboard's text (Search): its results.
  void searchFor(const char* text);
  const char* query() const { return query_; }

 private:
  enum class Level : uint8_t { Menu, Results, Top, Categories, Category, Countries, Show };
  enum class Job : uint8_t { None, List, Lookup, Describe };
  enum class ListState : uint8_t { Empty, Ready, Failed };
  struct Frame {
    Level level;
    int top;  // the first row of the page shown
    // 8a, keys alone: the target the ring was on when a level was opened over this one.
    int keyId = 0;
    int keyValue = 0;
  };
  static constexpr int kMaxDepth = 5;
  static constexpr int kCoverQueue = 8;
  static constexpr int kFailedCovers = 32;

  FindPane(audioui::CoverMaker& covers, audioui::KeyPage& keys) : covers_(covers), keys_(keys) {}
  // Keys alone (8a)
  bool listComing() const;  // a list level whose list is asked for or not read yet ("Loading…")
  Act keyBack();
  bool keyShowRow(int index);  // true: another page
  static bool keysHook(void* self, cf::ui::FocusKey::Kind key);
  // Up/Down pressed while a request waits would show another page (a page turn may end the request).
  apps::audioui::PagedStep upDown(bool down, bool repeat, int& from) const;  // the step (ListKeys.h pagedStep())
  bool upDownTurns(bool down) const;
  void requestDone();  // after each request (keys alone: a Confirm still held is not a choice)
  // Keys alone: the ring moved while a request waited (drawn once it is done), and whether Confirm was up since the
  // last request (one pressed during it and let go after is not a choice of a row the page had not shown).
  bool keyMoved_ = false;
  bool confirmUp_ = true;
  Level level() const { return stack_[depth_].level; }
  int& top() { return stack_[depth_].top; }
  int topNow() const { return stack_[depth_].top; }
  void push(Level level);
  static bool listLevel(Level l) { return l == Level::Results || l == Level::Top || l == Level::Category; }
  void listKey(char* out, size_t cap) const;
  void wantList();
  const char* title(Level l) const;
  const char* backWord() const;
  // Layout (from the faces: they follow the text size). Rows of shows, menu rows, one-line rows.
  void measure(AppCanvas& d);
  int listTop(Level l) const;
  int rowHeight(Level l) const;
  int count(Level l) const;
  int pageRows(Level l) const;
  bool hasRows(Level l) const;
  // Drawing
  void drawRows(AppCanvas& d);
  void drawShowRow(AppCanvas& d, int y, int i);
  void drawLineRow(AppCanvas& d, int y, int i);
  void drawMenu(AppCanvas& d);
  void drawSearchField(AppCanvas& d);
  void drawState(AppCanvas& d);
  void drawShow(AppCanvas& d);
  void drawCount(AppCanvas& d, int y);
  // A cover: its file when fetched (false: none yet).
  bool coverRef(const audio::podcast::dir::Found& f, int size, audio::CoverRef& out) const;
  void coverPath(const char* url, int size, char* out, size_t cap) const;
  void drawCover(AppCanvas& d, const audio::podcast::dir::Found& f, int x, int y, int size);
  // Taps
  bool acts(int x, int y);
  static bool actsHook(void* self, int x, int y);
  static bool turnsHook(void* self, int dir);
  int rowAt(int y) const;
  bool tryAgainHit(int x, int y) const;
  // The show's page
  void openShow(int i);
  Act subscribe();
  bool inShows(const audio::podcast::dir::Found& f) const;
  // Requests
  void runList();
  void runLookup();
  void runDescribe();
  bool describeNow() const;
  static bool describeEnough(void* self, const char* body, size_t n);
  bool coverStep();
  void queueCovers();
  void afterRequest(Act& act);
  // The country
  void loadCountry();
  void saveCountry();

  audioui::CoverMaker& covers_;
  audioui::KeyPage& keys_;
  Frame stack_[kMaxDepth] = {{Level::Menu, 0}};
  int depth_ = 0;
  int width_ = 480;
  int height_ = 800;
  int rowH_ = 96;
  int menuH_ = 72;
  int lineH_ = 56;
  int showButtonY_ = 0;
  int tryAgainY_ = -1;
  int tryAgainW_ = 0;
  // The list (search results, top shows, a category's) and what it holds.
  audio::podcast::dir::FoundList list_;
  ListState listState_ = ListState::Empty;
  findnet::Status listStatus_ = findnet::Status::Ok;
  char listKey_[96] = {};
  Job job_ = Job::None;
  bool jobShown_ = false;
  char query_[64] = {};
  int category_ = 0;
  char country_[3] = {};
  // The show's page.
  audio::podcast::dir::Found show_;
  char showFrom_[48] = {};  // the list's title: its back word
  char about_[audio::podcast::kDescriptionBytes] = {};
  bool needLookup_ = false;
  bool lookupFailed_ = false;
  bool needDescribe_ = false;
  bool subscribeAfterLookup_ = false;
  bool subscribed_ = false;
  bool subscribeFailed_ = false;
  audio::podcast::dir::FoundList one_{2};         // a lookup's answer
  audio::podcast::FeedParser* parser_ = nullptr;  // the feed's start, while it is read
  size_t parsed_ = 0;
  // Covers: those of the page shown that are not on the card yet, fetched one per tick.
  struct CoverWant {
    int index;  // in list_, -1: the show's page
    int size;
  };
  CoverWant coverQueue_[kCoverQueue] = {};
  int coverCount_ = 0;
  bool coversDirty_ = true;
  uint32_t failedCovers_[kFailedCovers] = {};
  int failedCount_ = 0;
  int coverFailsInRow_ = 0;
  uint32_t coverWaitUntilMs_ = 0;
  // 7a-19: covers whose fetch failed for the connection (findnet::lastFailTransient()), asked again up to kCoverRetries
  // times each once the network is back (5b: those of later pages stayed blank after a reopen failed).
  static constexpr int kCoverRetries = 2;
  struct CoverRetry {
    uint32_t hash;
    uint8_t tries;
  };
  CoverRetry coverRetries_[kCoverQueue] = {};
  int coverRetryNext_ = 0;
  // 7a-19: a request the station's buffer put off (findnet::Status::Busy) is made again from this time on.
  uint32_t retryAtMs_ = 0;
  findnet::InputHooks hooks_;
};

}  // namespace apps::podcasts
