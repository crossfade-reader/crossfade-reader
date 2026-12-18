#pragma once

// The pure parts of a Wi-Fi session (NetSession.h): which jobs wait, the podcast download queue, when a job may
// start, when the device restarts, and the record kept in RTC memory across that restart. No Arduino, no audio, no
// radio here: host-tested (test/net_session).
//
// Why a session is what it is: Wi-Fi and the LE Audio earbud link cannot run together (one radio, and the internal
// RAM holds one of them), and once Wi-Fi has run the earbud link does not start again until the device restarts. So
// every piece of network work goes through one place that hands the radio over, does everything that waits in one
// go, and ends with one quiet restart that puts the screen and the sound back where they were.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace net {

// --- Jobs ---------------------------------------------------------------------------------------------------------

enum Job : uint8_t {
  kJobWidgets = 1 << 0,    // Home's widgets (weather, air, arrivals, the reading) and the calendars
  kJobFeeds = 1 << 1,      // the podcast feeds (Update in Podcasts)
  kJobDownloads = 1 << 2,  // the podcast episodes in the download queue
  kJobAll = kJobWidgets | kJobFeeds | kJobDownloads,
};

// Who asked. A tap runs at once, even over music; anything the device starts by itself waits for silence.
enum class Trigger : uint8_t { User, Auto };

// The screen the session was started from, and comes back to after its restart.
// AudioSettings and Player are where a restart for the earbuds comes back to (below, "Wired, then earbuds").
enum class Screen : uint8_t {
  Home = 0,
  Podcasts = 1,
  Weather = 2,
  Calendar = 3,
  Horoscope = 4,
  AudioSettings = 5,  // Settings > Audio
  Player = 6,         // the player of what is resumed (Music, Audiobooks or Podcasts)
  Transit = 7,
  // Where a Wi-Fi page was opened from (below, "Wi-Fi pages").
  More = 8,
  Library = 9,
  Settings = 10,  // the record's `arg` is the settings section (Resume)
  Audiobooks = 11,  // 7a-21: the Audiobooks app (arg 1: its Downloads page)
};
constexpr uint8_t kScreenCount = 12;
constexpr uint8_t kAudiobooksArgDownloads = 1;

// A page's `arg` (Weather, Calendar, Horoscope, Transit): it was opened from the Apps list, and its Back goes there.
constexpr uint8_t kPageArgFromApps = 1 << 0;

// The pages Home opens on top of itself after a session's restart (6o: the restart comes back ON the page, Home is
// not drawn under it first, and a page whose jobs are still to run runs them itself, as Podcasts does).
inline bool pageScreen(const Screen s) {
  return s == Screen::Weather || s == Screen::Calendar || s == Screen::Horoscope || s == Screen::Transit;
}

// What the start-up after a restart has to do.
enum class Phase : uint8_t {
  None = 0,
  RunJobs = 1,  // the restart came first (memory was short): run the jobs now
  Resume = 2,   // the jobs are done: back to the screen, and on with what was playing
  Hold = 3,     // a Wi-Fi page asked for the restart: open that page; what was playing waits until it is left
};

// What was playing (audio::recent::Kind's values).
enum class ResumeKind : uint8_t { None = 0, Album = 1, Audiobook = 2, Podcast = 3 };

enum class Start : uint8_t { Now, Later };

inline Start startFor(const Trigger trigger, const bool playing) {
  return trigger == Trigger::User || !playing ? Start::Now : Start::Later;
}

// 7b2: the parts of the widgets' job (crossfade/cosmos/CosmosData.h kFetch*: the same bits). A page's Update asks for
// its own part only (Weather: the weather and air; Transit: the stops; Horoscope: the reading; Calendar: the
// calendars); Home's taps and anything automatic ask for all of them, each fetched when it is due.
constexpr uint8_t kPartWeather = 1 << 0;
constexpr uint8_t kPartStops = 1 << 1;
constexpr uint8_t kPartReading = 1 << 2;
constexpr uint8_t kPartCalendars = 1 << 3;
constexpr uint8_t kPartsAll = kPartWeather | kPartStops | kPartReading | kPartCalendars;

// The jobs that wait, with who asked for each, and the widgets' parts asked for (all that were).
class Pending {
 public:
  // parts: kJobWidgets's; 0 (or none known) means all of them.
  void add(const uint8_t jobs, const Trigger trigger, const uint8_t parts = kPartsAll) {
    const uint8_t j = jobs & kJobAll;
    if (trigger == Trigger::User) {
      user_ |= j;
      automatic_ &= static_cast<uint8_t>(~j);
    } else {
      automatic_ |= static_cast<uint8_t>(j & ~user_);
    }
    if (j & kJobWidgets) parts_ |= (parts & kPartsAll) != 0 ? static_cast<uint8_t>(parts & kPartsAll) : kPartsAll;
  }
  uint8_t all() const { return user_ | automatic_; }
  // What the widgets' job fetches (0: no widgets' job waits).
  uint8_t parts() const { return (all() & kJobWidgets) ? parts_ : 0; }
  uint8_t user() const { return user_; }
  // What may start now: a session that starts takes everything that waits with it.
  uint8_t due(const bool playing) const {
    if (user_) return all();
    return playing ? 0 : automatic_;
  }
  void clear(const uint8_t jobs = kJobAll) {
    user_ &= static_cast<uint8_t>(~jobs);
    automatic_ &= static_cast<uint8_t>(~jobs);
    if (jobs & kJobWidgets) parts_ = 0;
  }

 private:
  uint8_t user_ = 0;
  uint8_t automatic_ = 0;
  uint8_t parts_ = 0;
};

// --- The download queue -------------------------------------------------------------------------------------------

constexpr int kMaxDownloads = 8;

// An episode by its show folder and id (list rows move when the index is rebuilt).
struct DownloadRef {
  char folder[64];
  uint32_t id;
};

inline bool sameDownload(const DownloadRef& a, const char* folder, const uint32_t id) {
  return a.id == id && strncmp(a.folder, folder ? folder : "", sizeof(a.folder)) == 0;
}

class DownloadQueue {
 public:
  enum class Tap : uint8_t {
    Waits,     // queued: it starts when playback pauses or stops
    Starts,    // queued to download now (or in the session that is running)
    Unchanged, // already queued to download now
    Full,
  };

  // A tap on an episode's Download button. Nothing playing: it downloads now. Something playing: the first tap
  // queues it until playback pauses or stops, a second tap on the queued row downloads now.
  Tap tap(const char* folder, const uint32_t id, const bool playing) {
    const int at = find(folder, id);
    if (at >= 0) {
      if (ready_[at]) return Tap::Unchanged;
      ready_[at] = true;
      return Tap::Starts;
    }
    if (count_ >= kMaxDownloads) return Tap::Full;
    snprintf(refs_[count_].folder, sizeof(refs_[count_].folder), "%s", folder ? folder : "");
    refs_[count_].id = id;
    ready_[count_] = !playing;
    count_++;
    return playing ? Tap::Waits : Tap::Starts;
  }

  int count() const { return count_; }
  bool empty() const { return count_ == 0; }
  bool contains(const char* folder, const uint32_t id) const { return find(folder, id) >= 0; }
  // Queued and still waiting for playback to stop.
  bool waiting(const char* folder, const uint32_t id) const {
    const int at = find(folder, id);
    return at >= 0 && !ready_[at];
  }
  bool anyReady() const {
    for (int i = 0; i < count_; i++) {
      if (ready_[i]) return true;
    }
    return false;
  }
  // Playback paused or stopped, or a session is starting anyway: nothing waits any longer.
  void releaseAll() {
    for (int i = 0; i < count_; i++) ready_[i] = true;
  }
  // The next one to download (the oldest that may start).
  bool next(DownloadRef& out) const {
    for (int i = 0; i < count_; i++) {
      if (!ready_[i]) continue;
      out = refs_[i];
      return true;
    }
    return false;
  }
  void remove(const char* folder, const uint32_t id) {
    const int at = find(folder, id);
    if (at < 0) return;
    for (int i = at; i + 1 < count_; i++) {
      refs_[i] = refs_[i + 1];
      ready_[i] = ready_[i + 1];
    }
    count_--;
  }
  void clear() { count_ = 0; }
  const DownloadRef& at(const int i) const { return refs_[i]; }
  // Put back from the record kept across a restart: all of them start.
  void restore(const DownloadRef* refs, const int n) {
    count_ = 0;
    for (int i = 0; i < n && i < kMaxDownloads; i++) {
      refs_[count_] = refs[i];
      refs_[count_].folder[sizeof(refs_[count_].folder) - 1] = '\0';
      ready_[count_] = true;
      count_++;
    }
  }

 private:
  int find(const char* folder, const uint32_t id) const {
    for (int i = 0; i < count_; i++) {
      if (sameDownload(refs_[i], folder, id)) return i;
    }
    return -1;
  }
  DownloadRef refs_[kMaxDownloads] = {};
  bool ready_[kMaxDownloads] = {};
  int count_ = 0;
};

// --- Joining a saved network --------------------------------------------------------------------------------------
// The strongest saved network in range is tried first, then the next strongest, kMaxJoinTries at most, each for up
// to kJoinTimeoutMs (10 s before 6k). Before 6k the network last joined went first, whatever its signal.
constexpr unsigned long kJoinTimeoutMs = 20000;
constexpr int kMaxJoinTries = 2;

// From the saved networks a scan found (ssids[i] heard at rssi[i] dBm; a network on several access points is heard
// once for each): the scan entries to try, strongest first, each network once (at its strongest), at most maxOut.
// Writes them to out and returns how many. Equal signals keep the scan's order.
inline int joinOrder(const char* const* ssids, const int32_t* rssi, const int n, int* out, const int maxOut) {
  int count = 0;
  while (count < maxOut) {
    int best = -1;
    for (int i = 0; i < n; i++) {
      if (!ssids[i]) continue;
      bool tried = false;
      for (int k = 0; k < count && !tried; k++) tried = strcmp(ssids[out[k]], ssids[i]) == 0;
      if (!tried && (best < 0 || rssi[i] > rssi[best])) best = i;
    }
    if (best < 0) break;
    out[count++] = best;
  }
  return count;
}

// --- Memory and restarts ------------------------------------------------------------------------------------------

struct Memory {
  uint32_t freeInternal = 0;
  uint32_t largestInternal = 0;
};

// What a TLS transfer needs in internal RAM once Wi-Fi is up (HttpDownloader::MIN_TLS_FREE_HEAP /
// MIN_TLS_MAX_ALLOC; NetSession.cpp checks that these are the same numbers).
constexpr uint32_t kTlsMinFree = 40000;
constexpr uint32_t kTlsMinLargest = 20000;

// What must be free in internal RAM BEFORE Wi-Fi is joined, with the earbud link already down, so that the TLS
// floor above still holds AFTER the join. Measured on the device (5i hardware run):
//   clean start:           114424 free / 69620 largest  ->  joined 64300 / 31732  ->  TLS worked
//   after music + earbuds:  87860 free / 34804 largest  ->  joined 49280 / 14324  ->  "not enough memory for TLS"
// Joining cost 50124 bytes of free memory and 37888 bytes of the largest block in the clean case.
//
// 6o: the largest block asked for was 60000 until 6n. On the device every session started over music then had
// 98000 to 103000 free with a largest block of 53236 to 59380, so every one of them restarted first, and the
// start-up after that restart had no more (6n hardware run):
//   102000 free / 53236 largest  ->  joined 51300 / 30708  ->  TLS worked (feeds)
//   104152 free / 34804 largest  ->  joined 53508 / 31732  ->  TLS worked (feeds and a download)
// The join does not take its memory out of the largest block alone, so the largest block before it says little;
// the free total is what told the failing case (87860) from the working ones. The largest block asked for is now
// 34000 (the smallest that was seen to work), the free total stays at 95000. A join that still leaves less than the
// TLS floor is caught after it (planJoined) and restarts first, as before.
constexpr uint32_t kJoinMinFree = 95000;
constexpr uint32_t kJoinMinLargest = 34000;

inline bool memoryOkToJoin(const Memory& m) {
  return m.freeInternal >= kJoinMinFree && m.largestInternal >= kJoinMinLargest;
}

inline bool memoryOkForTls(const Memory& m) {
  return m.freeInternal >= kTlsMinFree && m.largestInternal >= kTlsMinLargest;
}

enum class Before : uint8_t {
  Join,          // enough memory: join Wi-Fi now
  RestartFirst,  // too little even with the radio down: restart quietly and run the jobs straight after
};

// freshStart: this start-up is the restart that was made for these jobs. It never restarts a second time for
// memory: the jobs are tried with what there is (a job that still cannot run reports its own failure).
inline Before planBefore(const Memory& afterLinkDown, const bool freshStart) {
  return freshStart || memoryOkToJoin(afterLinkDown) ? Before::Join : Before::RestartFirst;
}

// 5j: the check before joining passed, and with Wi-Fi up the TLS floor is missed all the same (the join cost more
// than was measured above). No job is run into a certain failure: the session restarts first, as if the check
// before joining had said so. Once: never on the start-up made for the jobs (freshStart), and never past the hop
// limit; then the jobs run with what there is.
enum class Joined : uint8_t { RunJobs, RestartFirst };

inline bool mayRestartAgain(uint8_t previousHops);

inline Joined planJoined(const Memory& afterJoin, const bool freshStart, const uint8_t previousHops) {
  if (memoryOkForTls(afterJoin) || freshStart || !mayRestartAgain(previousHops)) return Joined::RunJobs;
  return Joined::RestartFirst;
}

// 6o-2: Wi-Fi itself refused to start for memory (the earbud radio's floor, leaudio/manager.cpp), although the check
// before joining passed. Nothing can be fetched: the session takes the restart-first path at once, under the same
// limits as above. (6o waited out the join's time limit on every saved network and reported "No Wi-Fi".)
inline Joined planRefused(const bool freshStart, const uint8_t previousHops) {
  return freshStart || !mayRestartAgain(previousHops) ? Joined::RunJobs : Joined::RestartFirst;
}

// 7a-23: the widgets (weather, air, transit, the reading, the calendars) beside audio. The hand-over above pauses what
// plays, shuts the earbud link and restarts after; and with the radio's Wi-Fi already up beside the earbuds (7a-22) it
// left 7 KB of internal RAM, which every secure connection refused, and paused a station it never played on. So when
// the build has the radio's network code (radioNet) and anything of the audio is up (the earbud link holds the radio,
// something plays, or a station is wanted), the widgets go on the radio's Wi-Fi beside it instead, through its
// connections (their TLS memory in PSRAM): nothing is paused or shut down and there is no restart. Not on the start-up
// a session's restart-first made (it runs the hand-over it was made for).
inline bool widgetsBesideAudio(const bool radioNet, const bool freshStart, const bool earbudLink, const bool playing,
                               const bool stationWanted) {
  return radioNet && !freshStart && (earbudLink || playing || stationWanted);
}

// 7b2: the person left the screen while its update ran (and so ended it): by Back (the button, the header's back
// link, the edge swipe) or Home (the bottom-edge swipe). The update is cut at its next look (what came is kept) and
// the screen is left that way.
enum class Leave : uint8_t { None, Back, Home };

// Where a session's restart comes back to when the person left: Back from a page goes where that page's Back goes
// (the Apps list it was opened from, else Home), Home goes Home; otherwise (and Back from any other screen) where it
// was going. screen and arg are the record's.
inline void leaveReturn(const Leave leave, uint8_t& screen, uint8_t& arg) {
  if (leave == Leave::Home) {
    screen = static_cast<uint8_t>(Screen::Home);
    arg = 0;
  } else if (leave == Leave::Back && screen < kScreenCount && pageScreen(static_cast<Screen>(screen))) {
    screen = static_cast<uint8_t>((arg & kPageArgFromApps) ? Screen::More : Screen::Home);
    arg = 0;
  }
}

enum class After : uint8_t { Stay, Restart };

// Only Wi-Fi that was really initialised costs a restart (a session that found no saved network, or had nothing to
// fetch, leaves the earbud link usable).
inline After planAfter(const bool wifiInitialised) { return wifiInitialised ? After::Restart : After::Stay; }

// --- Wired, then earbuds -------------------------------------------------------------------------------------------
// Once the wired USB host has started it holds internal memory until a restart, and the earbuds' radio cannot
// start beside it. So asking for the earbuds after wired audio restarts the device quietly, and the start-up after
// it does what was asked: the same screen, the output on Bluetooth earbuds, the earbuds connected, and what was
// playing going on at its place.
enum class EarbudsAsk : uint8_t {
  None = 0,
  Select = 1,   // the output was switched to Bluetooth earbuds
  Connect = 2,  // Connect was tapped
  Play = 3,     // a play was asked with the output already on the earbuds
};

struct EarbudsRestart {
  bool restart = false;  // false: nothing in the way, carry on as usual
  Screen screen = Screen::Home;
  bool resume = false;   // play again what plays now (Play: what was just asked for)
  bool connect = false;  // nothing to resume: connect the earbuds by themselves
};

// usbHostStarted: wired audio has run in this start. earbudsBuilt: the build has the earbuds route.
// from: the screen the ask came from (Settings > Audio, or Home for anywhere else). playing: something plays now.
// loaded: the player holds an item (Play: the one just asked for).
inline EarbudsRestart planEarbuds(const EarbudsAsk ask, const bool usbHostStarted, const bool earbudsBuilt,
                                  const Screen from, const bool playing, const bool loaded) {
  EarbudsRestart plan;
  if (ask == EarbudsAsk::None || !usbHostStarted || !earbudsBuilt) return plan;
  plan.restart = true;
  if (ask == EarbudsAsk::Play) {
    // A play that could not load anything has nothing to come back to but the screen it was asked from.
    plan.screen = loaded ? Screen::Player : from;
    plan.resume = loaded;
  } else {
    plan.screen = from;
    plan.resume = playing;
  }
  plan.connect = !plan.resume;
  return plan;
}

// The record's `arg` for those two screens.
constexpr uint8_t kEarbudsArgConnect = 1 << 0;
// Whether a record is such a restart's (its screen says so).
inline bool earbudsScreen(const Screen s) { return s == Screen::AudioSettings || s == Screen::Player; }

// --- After the radio's Wi-Fi (7a-20) -----------------------------------------------------------------------------
// Every older Wi-Fi session ends with a quiet restart (the heap as at power-on); the downloads, Find and stations on the
// radio's Wi-Fi (7a-15 to 7a-19) do not, and leave about 32 KB of internal RAM behind, in pieces that sat where the
// earbuds' radio then could not find an 8 KB block for its stream (7a-19: six plays refused, "largest block 7412").
// So once the radio's Wi-Fi has been used and has turned itself off, the reader restarts quietly at the next moment
// that interrupts nothing: Home on the screen (it comes back as it was, no splash, no popup), no input for
// kIdleRestartQuietMs, nothing playing or wanting to play, no download running, queued or waiting for the audio, and
// the earbuds' radio off (a restart would drop earbuds that are connected). Anything else defers it; sleep makes it
// unneeded (a wake starts with a fresh heap).
constexpr uint32_t kIdleRestartQuietMs = 30000;
// 7a-21: no quiet restart of any kind within kRestartGapMs of the start-up a quiet restart made (a loop is impossible).
constexpr uint32_t kRestartGapMs = 60000;
inline bool restartGapOk(const bool startedByQuietRestart, const uint32_t uptimeMs) {
  return !startedByQuietRestart || uptimeMs >= kRestartGapMs;
}
struct IdleRestart {
  bool wifiUsed = false;        // the radio's Wi-Fi ran since this start-up
  bool wifiOn = false;
  bool homeShown = false;       // Home is the screen, painted, nothing pending
  uint32_t sinceInputMs = 0;
  bool audio = false;           // something plays, or a station is wanted
  bool downloads = false;       // a download runs, or one is queued or waits for the audio
  bool earbudRadio = false;     // the earbuds' radio holds the controller
  bool gapOk = true;            // restartGapOk()
};
inline bool idleRestartDue(const IdleRestart& r) {
  return r.wifiUsed && !r.wifiOn && r.homeShown && r.sinceInputMs >= kIdleRestartQuietMs && !r.audio &&
         !r.downloads && !r.earbudRadio && r.gapOk;
}

// 7a-21 (the owner's test of 7a-20: a book downloaded inside Audiobooks with Bluetooth off, play pressed 12 s later,
// refused 13 times; the Home restart never came): the quiet restart comes when the last download finishes. A download
// queue that ends with nothing left to do (audiobooks, Podcasts' downloads or Update, a Library book) leaves it pending;
// it is made once nothing plays (a play that comes first drops it: that moment has passed), no download runs, queued
// or waits, the screen is one the reader comes back to (Home, the Library, Podcasts, Audiobooks), the user has been
// still for kStillMs (no gesture or text entry is cut), and restartGapOk(). Earbuds connected meanwhile are let go;
// the next play connects them again.
constexpr uint32_t kStillMs = 3000;
struct FinishRestart {
  bool pending = false;       // a download queue ended with nothing left to do
  bool audio = false;
  bool downloads = false;
  bool screenKnown = false;   // the screen shown is one a record comes back to
  uint32_t sinceInputMs = 0;
  bool gapOk = true;
};
inline bool finishRestartDue(const FinishRestart& r) {
  return r.pending && !r.audio && !r.downloads && r.screenKnown && r.sinceInputMs >= kStillMs && r.gapOk;
}

// 7a-21: a play still refused for memory after the reader's one free-and-retry restarts quietly and plays on (the
// record carries the item and its place, as "Wired, then earbuds" does). Never from a start-up that a play-restart made
// (refused again there, the refusal shows: no loop), never inside restartGapOk(), and only with an item to carry
// (a book, an episode or a song; a station is not in the recent list the record plays from).
inline bool playRestartDue(const bool refusedForMemory, const bool retried, const bool startUpForPlay,
                           const bool gapOk, const bool canCarry) {
  return refusedForMemory && retried && !startUpForPlay && gapOk && canCarry;
}

// --- Wi-Fi pages (6o) ----------------------------------------------------------------------------------------------
// The screens that keep Wi-Fi on for as long as they are open (they are CrossPoint's, and start Wi-Fi themselves).
// Asked for with the earbud link up or after music, Wi-Fi had too little memory and the page offered a Restart
// button. Now: what plays is paused and remembered, the device restarts by itself straight into the page (Hold),
// and leaving the page restarts once more, back to where the page was opened from, and plays on (Resume).
enum class WifiPage : uint8_t {
  None = 0,  // any other screen that starts Wi-Fi: no restart of its own (it shows the Restart button)
  FileTransfer = 1,
  Calibre = 2,
  Hotspot = 3,
  PluginHub = 4,  // a plug-in's catalogue; the record's `show` is the plug-in's folder name
  Catalogs = 5,   // Online catalogs (OPDS)
  FontDownload = 6,
  FirmwareUpdate = 7,
  WifiSettings = 8,  // Settings > Wi-Fi networks
  // These come back one step before the Wi-Fi screen itself (the page with its button), with memory to start it:
  ClockSettings = 9,     // the clock's Sync
  KOReaderSettings = 10, // KOReader sign-in and registration
  Plugins = 11,          // the Plugin Hub installer: the Plugins list
  Reader = 12,           // sync from the open book: the book
};
constexpr uint8_t kWifiPageCount = 13;

// Refused for memory: may the page restart into itself? Not on the start-up such a restart made (it has all the
// memory there is: the Restart button is then the last resort), and not for a screen that did not say which it is.
inline bool holdMayRestart(const WifiPage page, const bool startedForHold) {
  return page != WifiPage::None && !startedForHold;
}

// Where leaving a Wi-Fi page goes back to.
inline bool holdOrigin(const Screen s) {
  return s == Screen::Home || s == Screen::More || s == Screen::Library || s == Screen::Settings;
}

// --- The record kept across the restart ---------------------------------------------------------------------------

constexpr uint32_t kIntentMagic = 0x4E455435u;  // "NET5"
constexpr uint16_t kIntentVersion = 1;
// A session is at most: restart (memory), jobs, restart (radio). A record that has already been through two
// restarts is never written again.
constexpr uint8_t kMaxHops = 2;

struct Intent {
  uint32_t magic;
  uint16_t version;
  uint8_t phase;          // Phase
  uint8_t jobs;           // Job mask still to run (RunJobs)
  uint8_t screen;         // Screen to come back to
  uint8_t resumeKind;     // ResumeKind: what was playing when the session began
  uint8_t downloadCount;  // downloads[] in use (RunJobs)
  uint8_t hops;           // restarts this session has made, this one included
  uint8_t arg;            // the screen's own byte (Podcasts: the tab shown; Hold: the WifiPage)
  uint8_t widgetParts;    // 7b2: the widgets' parts still to fetch (kPart*; 0, as an older record has it: all)
  uint8_t reserved[2];
  uint32_t resumePositionMs;
  uint32_t resumeKey;     // textKey() of the playing item's path
  char show[64];          // Podcasts: the show whose episodes were on screen ("" = the main list)
  DownloadRef downloads[kMaxDownloads];
  uint32_t sum;
};

// Summed as raw bytes: the layout has no padding.
static_assert(sizeof(Intent) == 16 + 4 + 4 + 64 + kMaxDownloads * sizeof(DownloadRef) + 4, "Intent has padding");

// FNV-1a.
inline uint32_t textKey(const char* s) {
  uint32_t h = 2166136261u;
  for (; s && *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  return h;
}

inline uint32_t intentSum(const Intent& in) {
  uint32_t h = 2166136261u;
  const auto* p = reinterpret_cast<const uint8_t*>(&in);
  for (size_t i = 0; i < offsetof(Intent, sum); i++) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

inline void clearIntent(Intent& in) { memset(&in, 0, sizeof(in)); }

inline void sealIntent(Intent& in) {
  in.magic = kIntentMagic;
  in.version = kIntentVersion;
  in.show[sizeof(in.show) - 1] = '\0';
  in.sum = intentSum(in);
}

// RTC memory holds anything at all after a power-on: every field is checked.
inline bool intentValid(const Intent& in) {
  if (in.magic != kIntentMagic || in.version != kIntentVersion) return false;
  if (in.sum != intentSum(in)) return false;
  if (in.phase != static_cast<uint8_t>(Phase::RunJobs) && in.phase != static_cast<uint8_t>(Phase::Resume) &&
      in.phase != static_cast<uint8_t>(Phase::Hold)) {
    return false;
  }
  if (in.phase == static_cast<uint8_t>(Phase::Hold)) {
    if (in.arg == 0 || in.arg >= kWifiPageCount || !holdOrigin(static_cast<Screen>(in.screen))) return false;
    if (in.jobs != 0 || in.downloadCount != 0) return false;
  }
  if (in.screen >= kScreenCount || in.resumeKind > static_cast<uint8_t>(ResumeKind::Podcast)) return false;
  if ((in.jobs & ~kJobAll) != 0 || in.downloadCount > kMaxDownloads) return false;
  if ((in.widgetParts & ~kPartsAll) != 0) return false;
  if (in.hops == 0 || in.hops > kMaxHops) return false;
  if (memchr(in.show, '\0', sizeof(in.show)) == nullptr) return false;
  return true;
}

// At start-up: the record is copied out and the slot is cleared BEFORE anything acts on it, so a start-up that
// fails part-way is followed by an ordinary one. False: no (valid) record; out is then empty.
inline bool takeIntent(Intent& slot, Intent& out) {
  const bool ok = intentValid(slot);
  if (ok) {
    out = slot;
  } else {
    clearIntent(out);
  }
  clearIntent(slot);
  return ok;
}

// The two records of a Wi-Fi page. what: what was playing when the page asked for Wi-Fi (kind None: nothing).
struct Held {
  ResumeKind kind = ResumeKind::None;
  uint32_t key = 0;
  uint32_t positionMs = 0;
};

// The restart INTO the page.
inline void holdIntent(Intent& in, const WifiPage page, const Screen origin, const Held& what, const char* show) {
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Hold);
  in.arg = static_cast<uint8_t>(page);
  in.screen = static_cast<uint8_t>(holdOrigin(origin) ? origin : Screen::Home);
  in.resumeKind = static_cast<uint8_t>(what.kind);
  in.resumeKey = what.key;
  in.resumePositionMs = what.positionMs;
  snprintf(in.show, sizeof(in.show), "%s", show ? show : "");
  in.hops = 1;
}

// The restart OUT of it. cameByRestart: this start-up was the restart into the page.
// originArg: Settings' section.
inline void holdResumeIntent(Intent& in, const Screen origin, const Held& what, const bool cameByRestart,
                             const uint8_t originArg = 0) {
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Resume);
  in.screen = static_cast<uint8_t>(holdOrigin(origin) ? origin : Screen::Home);
  in.arg = origin == Screen::Settings ? originArg : 0;
  in.resumeKind = static_cast<uint8_t>(what.kind);
  in.resumeKey = what.key;
  in.resumePositionMs = what.positionMs;
  in.hops = cameByRestart ? 2 : 1;
}

// May this session write one more record (and restart)? previousHops: the hops of the record this start-up began
// with (0: none).
inline bool mayRestartAgain(const uint8_t previousHops) { return previousHops < kMaxHops; }

// --- Where the restart comes back to, as the screen says when the session ends (6i) --------------------------------
// The screen that started a session may have moved on while it ran (Podcasts: another show, tab or page), the user
// may have left it (the restart then goes Home), or asked for something to play (what the session paused is then not
// resumed: the screen plays what was asked for itself).
struct Return {
  bool leave = false;  // the user left the screen: back to Home
  bool resume = true;  // what the session paused plays again
  uint8_t arg = 0;     // the screen's own byte (Podcasts: the tab and the page)
  char show[64] = {};  // Podcasts: the show on screen ("" = the main list)
};

inline void applyReturn(Intent& in, const Return& r) {
  if (r.leave) {
    in.screen = static_cast<uint8_t>(Screen::Home);
    in.arg = 0;
    memset(in.show, 0, sizeof(in.show));
  } else {
    in.arg = r.arg;
    memset(in.show, 0, sizeof(in.show));
    snprintf(in.show, sizeof(in.show), "%.*s", static_cast<int>(sizeof(r.show)), r.show);
  }
  if (!r.resume) {
    in.resumeKind = static_cast<uint8_t>(ResumeKind::None);
    in.resumeKey = 0;
    in.resumePositionMs = 0;
  }
}

}  // namespace net
