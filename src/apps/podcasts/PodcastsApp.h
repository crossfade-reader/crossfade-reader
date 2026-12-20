#pragma once

/**
 * Podcasts: shows from /podcasts/feeds.txt (and Add feed, with the firmware's keyboard), episodes fetched with
 * Update and downloaded from their rows, both as jobs of a Wi-Fi session (network/NetSession.h, driven from here by
 * PodcastSyncActivity), played by audio::Player.
 *
 * List (design R2-Podcasts-Expanded): Update, the New / Shows / On this device tabs, episode rows: the show's name,
 * the title on one line, "date · length" (and what is left of one partly heard), and one button at the right end
 * whose job follows the episode: download (an arrow), play (a triangle) once it is on the card.
 *
 * Downloads (6i, PodcastDownloads.h): one tap on the arrow adds the episode to the Downloading group: with nothing
 * playing it downloads at once (or after the one coming in), with audio playing it waits for the audio to pause
 * ("Waiting for audio to pause"). A row in the group has a filled arrow; a second tap takes it out again. The one
 * coming in shows its percentage in the button and a bar under its text (its button does nothing: the X in On device
 * cancels). The Update button reads "Downloading n", filled, while the group has rows, and opens On device; feeds are
 * not updated until the group is empty. On device lists the group first ("Downloading · 40%", "Queued", "Paused ·
 * 40%", "Waiting for audio to pause", each with an X that cancels it and deletes its part), with "Download now · stops
 * audio" under it while audio plays and rows wait, then the downloaded episodes. While episodes download the whole
 * list keeps working (pages, tabs, shows, rows); leaving the app pauses them ("Paused · 40%"), and they go on the next
 * time Podcasts is opened with nothing playing; a play asked for meanwhile wins: the downloads wait for the audio.
 * After the session's quiet restart the list is back on the show, tab and page it ended on. 7a-15: on builds with the
 * radio's network code the session runs on the radio's Wi-Fi beside the earbud link (net::runOnRadio(),
 * radio/CardDownload.h): no restart, the list simply stays. 7a-18: there, downloads and Update run on the download task
 * (PodcastSync.h work::), the app may be left meanwhile, the audio's pause starts what waited without opening
 * anything, the running row says its time left once known, and while Bluetooth is on and nothing plays the group says
 * "Download faster · disconnects Bluetooth" under its rows.
 *
 * A tap anywhere else on a row opens it downward in a frame: the whole title, the description, Mark played / Mark
 * not played and Delete download; a tap on it again, or on another row, closes it. One row is open at a time, at
 * most about half the screen high. Shows lists the shows (and Add feed); a show opens its own episodes. A swipe up or
 * down turns the page; a swipe never cancels a download.
 *
 * Find (7a-14, FindPane.h): a row at the top of every page of the Shows tab opens a menu over the directory (search,
 * top shows, categories, the country) and a show's page with Subscribe. A subscribed show is listed by its name until
 * its first update.
 *
 * Player (design Podcasts-Player, the Music app's wheel layout): show and date on the top line, the title on up to
 * three lines, the Speed button (remembered for every episode) and the sleep timer's state, the episode's progress,
 * the volume. The ring scrubs, left / right are back 15 s / forward 30 s, the bottom is play / pause, MENU a list:
 * Speed, Sleep timer, Episodes (Mark played and Delete download are on the episode's row in the list). The side
 * buttons are the volume everywhere.
 */

#include <Controls.h>
#include <PsramAlloc.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <vector>

#include "FindPane.h"
#include "StatusLine.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/audioui/AudioKeys.h"
#include "apps/audioui/AudioUi.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioPlayer.h"
#include "audio/PodcastText.h"
#include "network/NetSession.h"

namespace apps::podcasts {

class PodcastsApp final : public App {
 public:
  explicit PodcastsApp(AppCanvas& canvas) : d_(canvas) {}
  ~PodcastsApp() override;

  // 7a-18: the object (the open row's description, the note, the player's snapshot, the covers' queue; about 3.5 KB)
  // is under the 4 KB below which every new is served from internal RAM first, the memory the earbuds and Wi-Fi need:
  // it is made in PSRAM however it is created, as AudiobooksApp is. Nothing in it is a DMA buffer or read by an
  // interrupt.
  static void* operator new(std::size_t bytes);
  static void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept;
  static void operator delete(void* p) noexcept;
  static void operator delete(void* p, const std::nothrow_t&) noexcept;

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;
  bool tick() override;
  void exit() override;
  bool keepAwake() const override { return busy_; }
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
  Activity* takeScreen() override;
  void screenDone(const ActivityResult& result) override;
  // Keys alone (8a, apps/audioui/AudioKeys.h): every screen drawn as on a touch reader, the wheel included; a ring on
  // the player's stops and on the list's targets, the lists over the wheel one row a press.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const cf::ui::FocusKey& key) override;

 private:
  enum class Screen : uint8_t { List, ShowEpisodes, Player, Menu, Speeds, Sleeps, Find };
  enum class Tab : uint8_t { New, Shows, Device };
  enum class Waiting : uint8_t { None, Keyboard, Sync, FindKeyboard };

  // One row of the list as it is laid out now.
  struct RowBox {
    int item = 0;  // items_ entry
    int y = 0;     // the row's own top (below a section label)
    int h = 0;
    bool open = false;
    int index = 0;  // its place in items_
    int above = 0;  // a section label over it (On device with a Downloading group)
    int below = 0;  // the group's Download now button under it
  };
  // The open row's wrapped text and height.
  struct OpenText {
    std::vector<std::string> title;
    std::vector<std::string> description;
    int h = 0;
  };
  static constexpr int kMaxBoxes = 8;

  void reload();
  void buildRows();
  int pageRows() const;
  int rowsTop() const;
  // Pages (6i): On device with a Downloading group has section labels and a button, so its pages hold fewer rows;
  // every other list keeps pageRows() a page.
  bool labelled() const;
  int blockAbove(int index, int first) const;
  int blockBelow(int index) const;
  int pageSize(int start) const;
  int pageStartBefore(int start) const;
  int pageIndex() const;
  int pageStartOf(int index) const;
  void snapTop();
  bool turnPage(int dir);
  int layoutRows(RowBox* out, int cap, OpenText& open);
  void measureOpen(int libRow, int maxH, OpenText& out);
  void drawList();
  void drawEpisodeRow(int y, int libRow, bool inGroup);
  void drawOpenRow(const RowBox& box, const OpenText& text);
  void drawRowButton(int x, int y, int libRow, bool inGroup);
  // maxW > 0: the room the line is drawn in (sansSmall); see the .cpp.
  void metaLine(int libRow, char* out, size_t cap, bool inGroup, int maxW = 0) const;
  void openRow(int libRow);
  void episodeTap(const RowBox& box, int x, int y);
  // A row's place in the Downloading group (PodcastDownloads.h).
  enum class RowDl : uint8_t { None, Queued, Running, Waiting, Paused };
  RowDl rowDl(int libRow) const;
  bool groupRow(int index) const { return labelled() && index < groupCount_; }
  bool groupButtonShown() const;
  int partPercent(int libRow) const;
  bool fullRow(int libRow) const;
  int rowFor(const net::DownloadRef& ref) const;
  void drawDownloadBar(int x, int y, int w) const;
  void downloadTap(int libRow);
  void cancelTap(int libRow);
  void playTap(int libRow);
  void groupButtonTap();
  void openDeviceTab();
  void playAfterSession();
  // The Update button: "Update", "Updating", or "Downloading n" (filled) while the group has rows.
  void updateLabel(char* out, size_t cap, bool& filled) const;
  int updateButtonW() const;
  // The tab and page as one byte for the session's record (the restart comes back to them).
  uint8_t packArg() const;
  void startSession(uint8_t jobs = net::kJobDownloads);
  // 7a-18 (builds with the radio's network code): the download task's state taken in (tick(), its watch).
  void takeWork();
  static void workChanged(void* self);
  // The group's "Download faster · disconnects Bluetooth" (under its rows, in place of Download now) and its height.
  bool fasterShown() const;
  int fasterH() const;
  // The session's driver (PodcastSyncActivity::Host).
  static uint8_t paintSession(void* self);
  static void sessionProgress(void* self, const net::Progress& progress);
  static uint8_t sessionTouch(void* self, uint8_t kind, int x, int y);
  static uint8_t sessionBack(void* self, bool home);
  static void sessionEnding(void* self, net::Return& out);
  void drawShowRow(int y, int show);
  void drawAddFeedRow(int y);
  void drawNote(int minTop);
  void drawFeedRow(int y, int feed);
  void listTap(int x, int y);
  void rowTap(int item, int x);
  void play(int libRow);
  int playingRow() const;
  // Player and its lists
  void drawPlayer();
  void drawMenuList();
  int listCount() const;
  void listLabel(int i, char* out, int cap) const;
  void listSelect();
  void openSleeps();
  void wheelTap(int x, int y);
  void setScreen(Screen s);
  void applyScrub();
  void note(const char* text);
  // Find (7a-14)
  bool findRowShown() const;
  void openFind();
  void closeFind();
  void findAct(FindPane::Act act);
  bool findTick();
  FindPane* find_ = nullptr;  // PSRAM, made when Find is first opened

  AppCanvas& d_;
  int width_ = 480;
  int height_ = 800;
  Screen screen_ = Screen::List;
  Tab tab_ = Tab::New;
  int show_ = -1;  // ShowEpisodes: the show
  bool busy_ = true;
  bool busyShown_ = false;
  bool full_ = true;
  bool topOnly_ = false;
  bool closeRequested_ = false;
  // What the list shows: library rows, or shows (Shows tab; -1 = Add feed). 7a-18: in PSRAM (a list of a few hundred
  // episodes was a block of internal RAM for as long as the app was open).
  std::vector<int, psram::Allocator<int>> items_;
  int top_ = 0;
  int open_ = -1;                                          // the library row tapped open, -1: none
  char openDesc_[audio::podcast::kDescriptionBytes] = {};  // its description, read from the card when it opens
  // Reads the open row's description; for a show stored without any (by an earlier build), what brings them.
  void readOpenDescription();
  bool sessionUp_ = false;     // a Wi-Fi session started from here runs (PodcastSyncActivity over this app)
  net::Progress session_{};    // what it is doing
  bool feedsRunning_ = false;  // its feed update runs: the index changes, the list is not repainted meanwhile
  bool feedsPainted_ = false;
  bool returnPending_ = false;  // opened by a session's restart (or Home's show tile): back to the show and tab
  bool restartReturn_ = false;  // opened by a session's restart: its page too, and nothing starts by itself
  int returnPage_ = 0;
  bool audioWasPlaying_ = false;  // as last seen: rows waiting for audio start when it goes from playing to not
  bool leaving_ = false;          // the session was stopped by leaving the app: its restart goes Home
  bool audioWins_ = false;        // ... by a play: the episode plays after it, the downloads wait for the audio
  uint8_t sessionAsk_ = 0;        // what a touch asks of the running session (PodcastSyncActivity::Ask)
  int groupCount_ = 0;            // On device: the first groupCount_ items are the Downloading group
  uint32_t rowsVersion_ = 0;      // the group's version (downloads::version()) the rows were built for
  uint32_t workSeen_ = 0;         // 7a-18: the download task's version (work::version()) taken in
  uint32_t progressMs_ = 0;       // 7a-18: when the running row was last drawn again for its progress
  uint32_t workPaintMs_ = 0;      // rc3: when the list was last drawn again for the work (at most once a second)
  bool workPending_ = false;      // rc3: the work changed what the list shows: drawn at its second
  char statusShown_[64] = {};     // rc3: the status line as last drawn
  // rc3: the status line: what the work does now, and its words ("" when none).
  status::Line statusLine() const;
  void statusText(char* out, size_t cap) const;
  bool fasterAsked_ = false;      // 7a-18: Download faster was tapped: Bluetooth goes off (the row stays away)
  void freshRows();
  net::DownloadRef fullRef_{};  // the row whose tap found the group full: it says so until the next tap
  bool fullSet_ = false;
  Waiting waiting_ = Waiting::None;
  Activity* pendingScreen_ = nullptr;
  char note_[400] = {};
  // Touch
  bool fromHome_ = false;  // opened on the player from Home: Back from it leaves the app
  int downX_ = 0;
  int downY_ = 0;
  audioui::RingDrag ring_;
  int scrubNet_ = 0;
  uint32_t scrubFromMs_ = 0;
  unsigned long lastStepMs_ = 0;
  bool listMoved_ = false;
  // Wheel lists
  int cursor_ = 0;
  int wtop_ = 0;
  // Player
  audio::NowPlaying np_;
  uint32_t drawnPosMs_ = 0;
  audioui::VolumeKeys volumeKeys_;
  bool cardShown_ = false;
  audioui::CoverMaker covers_;
  audio::WheelFrames frames_;
  // Keys alone (PodcastsKeys.cpp): the targets of the screen drawn last and the ring's place among them; Left/Right
  // held on the player scrub through the episode (keyScrub_: the seek waits for the key to be let go).
  // wheelRingShown_: the last frame drew the ring on the wheel (MENU or its centre). listFromMenu_: the Speed or Sleep
  // timer list on screen was opened from MENU's list (Back goes back there), not from the player's sleep button.
  audioui::KeyPage keys_;
  cf::ui::SideHold hold_;
  bool keyScrub_ = false;
  bool wheelRingShown_ = false;
  bool listFromMenu_ = false;
  // What a target is (its value: the row's place in items_, a feed).
  enum KeyTarget : int {
    kKeyUpdate = 1,
    kKeyTabs,
    kKeyFind,
    kKeyRow,
    kKeyRowButton,
    kKeyMark,
    kKeyDeleteDl,
    kKeyRemove,
    kKeyGroup,
    kKeySpeed,
    kKeySleep,
    kKeyVolume,
    kKeyMenu,   // the wheel's MENU
    kKeyWheel,  // the wheel's centre: the player's resting place
  };
  void addPlayerKeys();  // the player's stops above the wheel (drawPlayer())
  void focusOffPlayer();  // the ring on the list the player was left for
  static int menuRowFor(Screen list);  // MENU's row that opens the list (Speed, Sleep timer)
  KeyResult playerKey(const cf::ui::FocusKey& key);
  KeyResult menuKey(const cf::ui::FocusKey& key);
  KeyResult listKey(const cf::ui::FocusKey& key);
  KeyResult findKey(const cf::ui::FocusKey& key);  // Find (FindPane::key())
  void tabTap(int tab);  // the tab as drawn, tapped
  void addRowKeys(int y, int h, int buttonY, int index);
};

}  // namespace apps::podcasts
