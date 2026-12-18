#pragma once

// One place that runs Wi-Fi jobs (CrossFade 5i).
//
// Wi-Fi and the LE Audio earbud link cannot run together, and after Wi-Fi has run the earbud link is unusable until
// the device restarts. A session therefore:
//   1. takes every job that waits (Home's widgets and the calendars, the podcast feeds, the queued episode
//      downloads): one session, one restart;
//   2. hands the radio over: what plays is paused and its place saved, the earbud link is shut down the way Wi-Fi's
//      own start does it, and the internal memory is measured BEFORE Wi-Fi is joined. Too little (a book open, a
//      fragmented heap, the wired USB host running): the device restarts quietly first and runs the jobs straight
//      after it, from the record in RTC memory;
//   3. joins a saved network, runs the jobs, switches Wi-Fi off;
//   4. restarts quietly when Wi-Fi was really initialised, comes back to the screen it was started from, and
//      resumes what was playing through the player's own resume, so the earbuds reconnect from their bonds and the
//      sound goes on from the saved place. Earbuds that are not found: it stays paused, the place kept.
//
// A tap runs a session at once, even over music. Anything automatic waits until nothing plays (request() with
// Trigger::Auto, then due()). An earbud link that is merely on never refuses Wi-Fi.
//
// Main task only. The pure parts are in NetPlan.h (host-tested).

#include "NetPlan.h"
#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

namespace net {

// What a session is doing, for the screen that started it.
struct Progress {
  uint8_t job = 0;          // the Job running (0: getting on the network)
  DownloadRef download{};   // kJobDownloads: the episode coming in
  int percent = -1;         // of that episode, 0..99; -1: its size is not known
  int step = 0;             // kJobFeeds: feed `step` of `steps`
  int steps = 0;
};

// Called on the main task while the session holds it.
struct Hooks {
  void* context = nullptr;
  // Polled between steps and with every network chunk: false stops the session (what is done stays done).
  bool (*keepGoing)(void* context) = nullptr;
  // Polled while an episode downloads: true stops that one (its part is kept) and goes on with the next.
  bool (*stopDownload)(void* context) = nullptr;
  void (*progress)(void* context, const Progress& progress) = nullptr;
  // Once, as a session that ran ends (before its restart): where the restart comes back to now (NetPlan.h Return:
  // out comes filled with where it started). Unset: where it started.
  void (*ending)(void* context, Return& out) = nullptr;
};

// Adds jobs to what waits ("net: job queued (mask ..)"). They run with the next session, whoever starts it.
// widgetParts (7b2, NetPlan.h kPart*): what kJobWidgets fetches; a page's Update asks for its own part only, Home
// and anything automatic for all.
void request(uint8_t jobs, Trigger trigger, uint8_t widgetParts = kPartsAll);
uint8_t pending();
// What may start now (0: nothing, or something plays and nobody tapped).
uint8_t due();
// The podcast episodes to download. A change here is followed by request(kJobDownloads, ..) by the caller.
DownloadQueue& downloads();
bool running();
// 7b2: how the person left the screen while the last session ran (Back or Home, which ended it), once: the screen
// leaves that way. A session started by a screen that passes no keepGoing hook reads the input itself.
Leave takeLeave();
// 7b2: after a session the screen started returned: the input that came since its last look is read and dropped
// (Back or Home in it still counts for takeLeave()), and a finger still down is not taken as a tap when it lifts.
// So a tap on Update made while one ran is ignored, not run again after it.
void quietInputAfter();

// Runs a session for everything that waits. Blocks; does not return when it ends in a restart. returnTo, show and
// arg are what the restart comes back to (show: the Podcasts show on screen, "" or nullptr for its main list).
// False: nothing ran (nothing waits, or a session is already running).
bool run(Screen returnTo, const Hooks* hooks = nullptr, const char* show = nullptr, uint8_t arg = 0);

// 7a-15: Podcasts' jobs (the feeds, the queued episodes) on the radio's Wi-Fi beside the earbud link
// (radio/CardDownload.h), for builds that have it (radio::card::available()). Nothing is shut down and the device does
// not restart: what plays is paused for the session and plays on as it ends (unless the screen's ending says not),
// the earbuds stay connected, and the screen is still there afterwards. Other jobs (the widgets) are left waiting for
// a session of their own. Blocks. False: nothing ran.
bool runOnRadio(const Hooks* hooks);
// 7a-23 (NetPlan.h widgetsBesideAudio()): run() takes the widgets' job on the radio's Wi-Fi beside the audio when
// anything of it is up; while it does, this is true and the widgets' requests go through the radio's connections
// (crossfade/cosmos/CosmosFetch.cpp, crossfade/calendar/CalendarFetch.cpp). Main task.
bool widgetsOnRadioWifi();

// --- Wi-Fi pages (6o; NetPlan.h) ---
// The screens that keep Wi-Fi on while they are open start it themselves, through wifiMayStart() (WifiStart.h).
// Before that, the screen says which page it is (show: PluginHub's plug-in folder), so that too little memory
// restarts the device straight into it instead of showing a Restart button. WifiPage::None: no such restart.
void wifiPage(WifiPage page, const char* show = "");
// Where the page was opened from: leaving it comes back there (Home when nothing was said). arg: Settings' section.
void wifiPageOrigin(Screen origin, uint8_t arg = 0);
// Home is up: no page any more. What a page paused without a restart ever following plays on.
void wifiPagesLeft();
// For silentRestart(), the restart a Wi-Fi screen makes as it is left: the record that brings the device back to
// where the page was opened from, and plays on. Nothing when a record waits already or there is nothing to carry.
void holdBeforeRestart();
// The same for a restart that goes to a place of its own (the open book, Settings > Network): only what was paused
// is carried, to be played on.
void holdBeforeTargetRestart();
// A page (Weather, Calendar, Horoscope, Transit) is being opened from the Apps list (true) or from Home (false):
// a session started on it comes back with the same way Back.
void pageFromApps(bool fromApps);
// The page takeBootPage() gave was opened from the Apps list.
bool bootPageFromApps();
// At start-up: the page this restart was made for (once; None: none). Its `show` is bootShow().
WifiPage takeBootWifiPage();

// Wired audio has run and the earbuds are asked for (NetPlan.h, "Wired, then earbuds"): what plays is paused and
// its place saved, the output is set to Bluetooth earbuds, and the device restarts quietly (this does not return).
// NotNeeded: nothing was in the way, carry on as usual. NoRestart: no restart could be made (sleep is under way, or
// this is the simulator); only the output setting was changed, and it is not tried again in this start.
// from: Screen::AudioSettings, or Screen::Home for anywhere else.
enum class EarbudsOutcome : uint8_t { NotNeeded, NoRestart };
EarbudsOutcome restartForEarbuds(EarbudsAsk ask, Screen from);
// After such a restart, once the first screen is up: the earbuds are connected (bootResume() plays instead when
// something was playing). Once.
void bootConnectEarbuds();

// --- Start-up ---
// In setup(), before the first screen is chosen: takes the record a session left before its restart and clears it
// ("net: intent taken"). quietRestart false (a cold start, a crash, a wake from sleep): the record is discarded.
void boot(bool quietRestart);
// A session's restart led to this start-up, and where it goes.
bool bootHas();
Screen bootScreen();
const char* bootShow();
uint8_t bootArg();
// Home: the page to open on top of it (Weather, Calendar, Horoscope, Transit or Settings > Audio), once.
// Screen::Home: none.
Screen takeBootPage();
// Such a page is still to be opened: Home does not draw itself under it (the panel keeps the page the restart left).
bool bootPagePending();
// The restart came before the jobs: they are still to run. Podcasts hosts its own; Home hosts every other screen's,
// and hands a page's to the page it opens (the page's own Update runs them).
bool bootJobsDue(Screen host);
// After the first paint: what was playing goes on (once; nothing when the jobs are still to run).
void bootResume();

// 7a-20 (NetPlan.h IdleRestart): main loop, every pass. Once the radio's Wi-Fi has been used and is off, and the reader
// is idle on Home, it restarts quietly (back on Home as it was; does not return then). homeShown: Home is the painted
// screen; sinceInputMs: since the last button, touch or tilt.
void restartTick(bool homeShown, uint32_t sinceInputMs);
// 7a-21 (NetPlan.h FinishRestart): a download queue ended with nothing left to do (audiobooks, Podcasts, a Library
// book): the quiet restart is made at the next still moment, back to the screen on show. Any task.
void downloadsFinished(const char* what);
// 7a-21: the screens a record comes back to say so on every pass (Home is told by restartTick()). arg and show: the
// screen's own (Podcasts: its tab and show; Audiobooks: kAudiobooksArgDownloads on its Downloads page). Main task.
void returnPoint(Screen screen, uint8_t arg = 0, const char* show = "");
// 7a-21 (NetPlan.h playRestartDue()): a play still refused for memory after the one free-and-retry: pause, a quiet
// restart, and it plays on from the record. False (and nothing done): not allowed now (a start-up made for a play
// already, within 60 s of a quiet restart, or nothing to carry): the refusal shows. Does not return otherwise.
bool restartForPlay(const char* why);
// 7a-21: once, after a restart back to Audiobooks' Downloads page.
bool takeBootAudiobooksDownloads();

// 6t test, development builds (CF_TEST_TOOLS) only: join a saved network the way a session does, with nothing
// around it (network/WifiEarbudTest.cpp). Main task.
bool joinForTest();

}  // namespace net

#endif  // CROSSFADE_AUDIO
