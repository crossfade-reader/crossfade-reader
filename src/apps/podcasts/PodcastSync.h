#pragma once

#include <atomic>
#include <cstdint>

#include "activities/Activity.h"
#include "network/NetSession.h"

// The Podcasts app's network work (CrossFade 5i): two jobs of a Wi-Fi session (network/NetSession.h), and the screen
// that drives a session started from the app.
namespace apps::podcasts {

// The jobs. Called by the session on its Wi-Fi connection; they neither start nor stop Wi-Fi.
namespace sync {

// A session begins: the summary of the last one is forgotten.
void beginSession();
// Update: every feed in /podcasts/feeds.txt is fetched and its episodes stored, new show artwork fetched.
void updateFeeds(const net::Hooks* hooks);
// One episode, resumed from where an earlier try stopped. True when it is on the card now.
bool download(const net::DownloadRef& episode, const net::Hooks* hooks);
// The session could not get on the network (stopped: by the user).
void noNetwork(bool stopped);
// What the session did, for the app's line at the foot of its list ("" when nothing to say). Kept across the
// session's restart by keepSummaryForRestart().
const char* lastSummary();
void keepSummaryForRestart();

}  // namespace sync

// 7a-18, builds with the radio's network code (radio::card::available()): the episodes queued in the Downloading group
// and Update run on the download task (radio/BackgroundTask.h), whatever screen is open: no screen of its own, the
// app's list keeps working (and the app may be left), and it reads how they stand on its ticks. Audio playing stops
// the downloads at their next piece (play wins: they wait for it to pause); its pause starts what waited, without
// opening anything. Update pauses what plays, as a tap on it always did, and lets it play on at its end. The podcast
// index is changed on the main task only (radio::bg::onMain()): the list reads it outside any lock. The other builds
// keep the session below (PodcastSyncActivity, net::run()).
namespace work {

// Main task: the jobs (net::kJobDownloads, net::kJobFeeds) run in the background now, or after the ones running.
void start(uint8_t jobs);
// rc3: the user tapped Update (Podcasts' own button only): an earbud search that is on gets 5 s, then stops for the
// update unless an earbud was found (EarbudTurn.h). Main task, before start().
void updateTapped();
// rc3b: the earbud search was stopped for the update and the player screen's connect is held until its jobs end
// (EarbudTurn.h SearchHold). Main task.
bool searchHeld();
// The download task works on Podcasts' jobs (joining, a transfer, between two).
bool running();
// What it is doing: the job (0 while joining), the episode coming in and its percentage.
net::Progress progress();
// The X on the episode coming in: it stops at its next piece (its part goes, downloads::cancelRunning()).
void stopRunning();
// The episode coming in: its time left at the speed measured (radio/DownloadRules.h), once known.
bool timeLeft(uint32_t& seconds);
// Counts what the list shows that the download task changed (an episode came or stopped, the index, the end).
uint32_t version();
// The app's look at each change of the index or the Downloading group (main task, the render lock held). nullptr
// (the app closing): none.
void watch(void (*fn)(void* ctx), void* ctx);

}  // namespace work

// The driver of a session started from the Podcasts app. It has no page of its own: the app's list stays on screen
// and keeps working while episodes download (6i): every touch, Back and the home gesture go to the app between two
// chunks of the transfer (the download runs on this task, in the session's net::run(), or 7a-15 net::runOnRadio() on
// builds with the radio's network code, which needs no restart; no task of its own), so the user pages, changes
// tabs, opens shows and rows, queues and cancels downloads. The app answers with what the session
// should do (Ask): stop the episode coming in (its X), or stop the whole session (the app was left, or a play was
// asked for: audio wins).
class PodcastSyncActivity final : public Activity {
 public:
  // show: the show whose episodes are on screen ("" for the main list), and arg: the app's tab and page, where the
  // restart returns to (the app updates both when the session ends: Host::ending).
  PodcastSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* show, uint8_t arg);
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  bool skipLoopDelay() override { return true; }

  // What the app asks of the session after an input (bits).
  enum Ask : uint8_t {
    kRedraw = 1 << 0,       // the list changed: paint it now
    kStopRunning = 1 << 1,  // stop the episode coming in (its part is dealt with by the download job)
    kStopSession = 1 << 2,  // stop everything: the session ends (and restarts)
  };
  // How the app wants the list painted.
  enum Paint : uint8_t { kPaintNone = 0, kPaintFast = 1, kPaintFull = 2 };

  // The app, while a session runs. paint: draw the list (render task, its lock held): kPaintNone leaves the panel as
  // it is, kPaintFull clears its ghosts (another page or tab). progress: what the session is doing now. touch: a
  // touch on the list, as App::handleTouch() gets it (Down, Tap, Up). back: Back, or the home gesture (home). ending:
  // as the session ends, before its restart: where the restart comes back to. progress, touch, back and ending run on
  // the main task with the render lock held.
  struct Host {
    void* context = nullptr;
    uint8_t (*paint)(void* context) = nullptr;
    void (*progress)(void* context, const net::Progress& progress) = nullptr;
    uint8_t (*touch)(void* context, uint8_t kind, int x, int y) = nullptr;
    uint8_t (*back)(void* context, bool home) = nullptr;
    void (*ending)(void* context, net::Return& out) = nullptr;
  };
  static void setHost(const Host& host);

 private:
  static bool keepGoing(void* self);
  static bool stopDownload(void* self);
  static void progress(void* self, const net::Progress& progress);
  static void ending(void* self, net::Return& out);
  void pumpInput();
  void apply(uint8_t ask);

  char show_[64] = {};
  uint8_t arg_ = 0;
  bool started_ = false;
  bool touchActive_ = false;
  int touchX_ = 0;
  int touchY_ = 0;
  bool stopAll_ = false;
  bool stopOne_ = false;
  unsigned long lastPaint_ = 0;
  net::Progress shown_{};
  bool shownOnce_ = false;
};

}  // namespace apps::podcasts
