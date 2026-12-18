#include "leaudio/CoexTables.h"
#include "audio/AudioConfig.h"  // CF_TEST_TOOLS
#include "NetSession.h"

#include "WifiHostname.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#ifndef SIMULATOR
#include <lwip/priv/tcp_priv.h>  // 7a-24: releaseTimeWait()
#include <lwip/tcp.h>
#include <lwip/tcpip.h>
#endif

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "WifiCredentialStore.h"
#include "apps/AppStorage.h"
#include "apps/podcasts/PodcastSync.h"
#include "audio/AudioLog.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "audio/AudioSettings.h"
#include "audio/RecentAudio.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosRestart.h"
#include "crossfade/cosmos/TransitPages.h"
#if CROSSFADE_AUDIO_LE
#include "leaudio/LeAudioRadio.h"
#endif
#include "network/HttpDownloader.h"
#include "radio/CardDownload.h"
#include "radio/RadioDevice.h"
#include "radio/RadioTypes.h"
#include "apps/audiobooks/BookDownloads.h"
#include "apps/podcasts/PodcastDownloads.h"
#include "radio/BackgroundTask.h"

// The firmware's input, defined in main.cpp.
extern MappedInputManager mappedInputManager;

namespace net {

static_assert(kTlsMinFree == HttpDownloader::MIN_TLS_FREE_HEAP && kTlsMinLargest == HttpDownloader::MIN_TLS_MAX_ALLOC,
              "NetPlan.h's TLS floor is HttpDownloader's");

namespace {

// RTC memory: kept across ESP.restart(), anything at all after a power-on (intentValid() checks every field).
RTC_NOINIT_ATTR Intent g_slot;

Intent g_boot{};              // the record this start-up began with (phase None: none)
bool g_bootJobsDue = false;   // its jobs are still to run
bool g_bootResumeDue = false; // what was playing is still to be resumed
bool g_bootConnectDue = false; // a restart for the earbuds: they are still to be connected
bool g_bootPageDue = false;   // Home has not opened its page yet
WifiPage g_bootWifiPage = WifiPage::None;  // a restart into a Wi-Fi page: main.cpp has not opened it yet

// Wi-Fi pages (6o). active: a page paused what played, or this start-up was made for a page.
struct Hold {
  bool active = false;
  bool byRestart = false;  // this start-up is the restart into the page
  Held what;
};
Hold g_hold;
WifiPage g_wifiPage = WifiPage::None;  // the page that is about to start Wi-Fi
char g_wifiShow[sizeof(Intent::show)] = "";
Screen g_wifiOrigin = Screen::Home;
uint8_t g_wifiOriginArg = 0;
bool g_pageFromApps = false;

Pending g_pending;
DownloadQueue g_queue;
bool g_running = false;
bool g_widgetsOnRadio = false;  // 7a-23: runWidgetsOnRadio() is fetching (widgetsOnRadioWifi())

Memory memoryNow() {
  Memory m;
  m.freeInternal = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  m.largestInternal = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  return m;
}

static_assert(static_cast<uint8_t>(Screen::Transit) == cf::cosmos::kReturnToTransit, "TransitPages.h's value");

const char* screenName(const Screen s) {
  switch (s) {
    case Screen::Home:
      return "home";
    case Screen::Podcasts:
      return "podcasts";
    case Screen::AudioSettings:
      return "audio-settings";
    case Screen::Player:
      return "player";
    case Screen::Transit:
      return "transit";
    case Screen::More:
      return "more";
    case Screen::Library:
      return "library";
    case Screen::Settings:
      return "settings";
    case Screen::Audiobooks:
      return "audiobooks";
    case Screen::Weather:
      return "weather";
    case Screen::Calendar:
      return "calendar";
    case Screen::Horoscope:
      return "horoscope";
  }
  return "?";
}

#ifdef SIMULATOR
// The simulator's restart() returns and its RTC memory is plain memory: the record goes to the card instead, so a
// second run of the simulator on the same card starts up from it as the device does after its restart.
constexpr const char* kSimApp = "net";
constexpr const char* kSimFile = "intent.sim";
#endif

const char* phaseName(const uint8_t phase) {
  return phase == static_cast<uint8_t>(Phase::RunJobs) ? "run-jobs" : phase == static_cast<uint8_t>(Phase::Hold) ? "hold" : "resume";
}

const char* wifiPageName(const WifiPage p) {
  switch (p) {
    case WifiPage::FileTransfer:
      return "file-transfer";
    case WifiPage::Calibre:
      return "calibre";
    case WifiPage::Hotspot:
      return "hotspot";
    case WifiPage::PluginHub:
      return "plugin-catalogue";
    case WifiPage::Catalogs:
      return "catalogs";
    case WifiPage::FontDownload:
      return "font-download";
    case WifiPage::FirmwareUpdate:
      return "firmware-update";
    case WifiPage::WifiSettings:
      return "wifi-settings";
    case WifiPage::ClockSettings:
      return "clock-settings";
    case WifiPage::KOReaderSettings:
      return "koreader-settings";
    case WifiPage::Plugins:
      return "plugins";
    case WifiPage::Reader:
      return "reader";
    case WifiPage::None:
      break;
  }
  return "none";
}

void saveIntent(const Intent& in) {
  g_slot = in;
  sealIntent(g_slot);
  audio::log::trace("net: intent saved (phase %s, jobs 0x%02x, screen %s, resume kind %u at %lu ms, downloads %u, hop %u)",
                    phaseName(g_slot.phase), g_slot.jobs,
                    screenName(static_cast<Screen>(g_slot.screen)), g_slot.resumeKind,
                    static_cast<unsigned long>(g_slot.resumePositionMs), g_slot.downloadCount, g_slot.hops);
  audio::log::flush();
#ifdef SIMULATOR
  apps::storage::save(kSimApp, kSimFile, &g_slot, sizeof(g_slot));
#endif
}

// What plays now, for the record. Nothing playing (paused, stopped): ResumeKind::None, and nothing is resumed.
struct Playing {
  ResumeKind kind = ResumeKind::None;
  uint32_t positionMs = 0;
  uint32_t key = 0;
  bool paused = false;  // 7a-23: something played and was paused (kind None: not in the recent list, a station)
};

// Pauses what plays and saves its place; the recent list gets it at once (music's is otherwise written a moment
// after the pause, which a restart would cut off).
Playing pauseForHandover() {
  Playing was;
  audio::Player& player = audio::Player::get();
  if (!player.playing()) return was;
  player.pause();
  player.saveNow();
  was.paused = true;
  audio::recent::noteFromPlayer();
  audio::recent::Item item;
  if (audio::recent::list(&item, 1) == 1 && item.current) {
    was.kind = static_cast<ResumeKind>(item.kind);
    // An audiobook's item carries the place in the whole book; the book's own saved place is what resumes it.
    was.positionMs = item.kind == audio::recent::Kind::Audiobook ? 0 : item.positionMs;
    was.key = textKey(item.path);
  }
  audio::log::trace("net: playback paused for the session (kind %u at %lu ms)", static_cast<unsigned>(was.kind),
                    static_cast<unsigned long>(was.positionMs));
  return was;
}

// Plays the recorded item again from its saved place. The play request itself brings the earbuds up from their
// bonds; earbuds that are not found leave it paused, the place kept (the player's own behaviour).
// openPlayer: on the item's own player screen (as Home's recent-audio card opens it).
void resumePlaying(const ResumeKind kind, const uint32_t key, const uint32_t positionMs, const bool openPlayer = false) {
  if (kind == ResumeKind::None) return;
  auto* items = static_cast<audio::recent::Item*>(
      heap_caps_malloc(sizeof(audio::recent::Item) * audio::recent::kMaxItems, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!items) items = static_cast<audio::recent::Item*>(malloc(sizeof(audio::recent::Item) * audio::recent::kMaxItems));
  if (!items) return;
  const int n = audio::recent::list(items, audio::recent::kMaxItems);
  bool found = false;
  for (int i = 0; i < n && !found; i++) {
    audio::recent::Item& it = items[i];
    if (static_cast<uint8_t>(it.kind) != static_cast<uint8_t>(kind) || textKey(it.path) != key) continue;
    found = true;
    // Music: the place in the song rides in the record (resume() itself seeks only past 5 s, and the recent list's
    // copy may be older). A book or an episode resumes from the place the pause saved on the card.
    if (it.kind == audio::recent::Kind::Album) it.positionMs = 0;
    audio::Player& player = audio::Player::get();
    bool ok = player.playing();
    if (!ok && openPlayer) {
      audio::recent::open(it, /*resumeFirst=*/true);
      ok = player.active();
    } else if (!ok) {
      ok = audio::recent::resume(it);
    }
    if (ok && it.kind == audio::recent::Kind::Album && positionMs > 0) player.seekInItem(positionMs);
    audio::log::trace("net: resume %s (kind %u at %lu ms)", ok ? "asked" : "could not start",
                      static_cast<unsigned>(kind), static_cast<unsigned long>(positionMs));
  }
  if (!found) audio::log::trace("net: resume: the item is not in the recent list any more");
  free(items);
}

// Refused: Wi-Fi would not start for memory (6o-2).
enum class Join : uint8_t { Ok, NoSavedNetwork, NoWifi, Cancelled, Refused };

#ifndef SIMULATOR
// Wi-Fi is not up after it was asked for: its set-up was refused (leaudio's floor) or failed.
bool wifiDidNotStart() {
  if (WiFi.getMode() == WIFI_MODE_NULL) return true;
#if CROSSFADE_AUDIO_LE
  if (leaudio::wifiRefusedForMemory()) return true;
#endif
  return false;
}
#endif

// A session started by a screen that does not watch it (Home's tiles, the Weather and Calendar pages): Back stops
// it, so queued downloads riding along never hold the device with no way out.
bool g_stoppedByBack = false;
// 7b2: how the person left the screen while the session ran (Back or Home): the screen leaves that way after it.
Leave g_leave = Leave::None;

// Reads the screen's input once: Back (the button, the header's back link, the edge swipe) or the Home swipe ends the
// session and is kept as the way the person left; any other tap is dropped (7b2: a second tap on Update while one
// runs is not queued). The Home key's action is kept for the main loop, which dispatches it after.
void readLeave() {
  mappedInputManager.update(true);
  // On the release: a press handled here would leave its release to the screen as a stray Back.
  if (mappedInputManager.wasReleased(MappedInputManager::Button::Back)) {
    g_stoppedByBack = true;
    if (g_leave == Leave::None) g_leave = Leave::Back;
  } else if (mappedInputManager.wasHomeGesture()) {
    g_stoppedByBack = true;
    if (g_leave == Leave::None) g_leave = Leave::Home;
  } else if (mappedInputManager.homeButtonAction() == HomeButtonAction::Home) {
    g_stoppedByBack = true;  // the main loop goes Home with the key's kept action
  }
}

bool keepGoing(const Hooks* hooks) {
  if (hooks && hooks->keepGoing) return hooks->keepGoing(hooks->context);
  if (g_stoppedByBack) return false;
  readLeave();
  return !g_stoppedByBack;
}

#ifndef SIMULATOR
// Why the station last dropped, from Wi-Fi's own event (its task): the reason code and the signal it was heard at.
std::atomic<uint8_t> g_dropReason{0};
std::atomic<int8_t> g_dropRssi{0};

void onDrop(arduino_event_id_t, arduino_event_info_t info) {
  g_dropRssi.store(info.wifi_sta_disconnected.rssi);
  g_dropReason.store(info.wifi_sta_disconnected.reason);
}

// Listens for the drops while join() runs.
struct DropWatch {
  wifi_event_id_t id;
  DropWatch() : id(WiFi.onEvent(&onDrop, ARDUINO_EVENT_WIFI_STA_DISCONNECTED)) {}
  ~DropWatch() { WiFi.removeEvent(id); }
  DropWatch(const DropWatch&) = delete;
  DropWatch& operator=(const DropWatch&) = delete;
};
#endif

// Joins a saved network: the strongest in range first, then the next strongest (NetPlan.h joinOrder); kMaxJoinTries
// at most, kJoinTimeoutMs each. A join that fails is logged with Wi-Fi's reason, the signal and the time it took.
// wifiInitialised: Wi-Fi was brought up (from WiFi.mode(WIFI_STA) on), whether or not a network was joined.
Join join(const Hooks* hooks, bool& wifiInitialised) {
#ifdef SIMULATOR
  (void)hooks;
  wifiInitialised = true;  // pretend: the simulator's jobs read from the card
  return Join::Ok;
#else
  WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() == 0) return Join::NoSavedNetwork;
  WiFi.persistent(false);
  wifiInitialised = true;
  WiFi.mode(WIFI_STA);
  if (wifiDidNotStart()) return Join::Refused;
  std::vector<WifiCredential> networks;
  std::vector<int32_t> heardAt;  // each one's signal in the scan, dBm (0: not scanned)
  if (WIFI_STORE.getCredentialCount() == 1) {
    if (auto only = WIFI_STORE.getCredentialAt(0)) {
      networks.push_back(std::move(*only));
      heardAt.push_back(0);
    }
  } else {
    std::vector<std::string> names;
    std::vector<int32_t> rssi;
    const int16_t found = WiFi.scanNetworks();
    for (int16_t i = 0; i < found; i++) {
      std::string ssid = WiFi.SSID(i).c_str();
      if (!WIFI_STORE.findCredential(ssid)) continue;
      names.push_back(std::move(ssid));
      rssi.push_back(WiFi.RSSI(i));
    }
    WiFi.scanDelete();
    std::vector<const char*> ssids;
    for (const std::string& name : names) ssids.push_back(name.c_str());
    int order[kMaxJoinTries];
    const int tries = joinOrder(ssids.data(), rssi.data(), static_cast<int>(ssids.size()), order, kMaxJoinTries);
    for (int k = 0; k < tries; k++) {
      if (auto cred = WIFI_STORE.findCredential(names[order[k]])) {
        networks.push_back(std::move(*cred));
        heardAt.push_back(rssi[order[k]]);
      }
    }
  }
  if (networks.empty()) {
    LOG_INF("NET", "No saved network in range");
    audio::log::trace("net: Wi-Fi: no saved network in range");
    return Join::NoWifi;
  }
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  const DropWatch watch;
  for (size_t k = 0; k < networks.size(); k++) {
    const WifiCredential& n = networks[k];
    if (!keepGoing(hooks)) return Join::Cancelled;
    LOG_INF("NET", "Joining %s", n.ssid.c_str());
    // 6o-2: Wi-Fi stays up (wifioff false). Until 6o this switched it off, and begin() below started it a second
    // time: after the scan that second start found the memory in pieces and was refused (6o hardware run: 22516
    // in one piece), and the join then waited out its time limit on every network.
    WiFi.disconnect(false, true);
    delay(100);
    g_dropReason.store(0);  // the drop that disconnect() makes is not this join's
    g_dropRssi.store(0);
    applyWifiHostname();  // as the Wi-Fi screen's join: the router lists CrossFade-Reader-<MAC>
    WiFi.begin(n.ssid.c_str(), n.password.c_str());
    if (wifiDidNotStart()) return Join::Refused;
    const unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < kJoinTimeoutMs && keepGoing(hooks)) delay(100);
    const unsigned long took = millis() - t0;
    const bool joined = WiFi.status() == WL_CONNECTED;
    // The signal: as joined, as the scan heard it, or as the drop reported it (a single saved network is not scanned).
    const int32_t dbm = joined ? WiFi.RSSI() : heardAt[k] != 0 ? heardAt[k] : g_dropRssi.load();
    char level[16] = "unknown";
    if (dbm != 0) snprintf(level, sizeof(level), "%ld dBm", static_cast<long>(dbm));
    if (joined) {
      audio::log::trace("net: Wi-Fi joined \"%s\", signal %s, %lu ms", n.ssid.c_str(), level, took);
      break;
    }
    const uint8_t reason = g_dropReason.load();
    const char* why = reason != 0 ? WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(reason))
                                  : "no drop reported (still trying when it stopped)";
    audio::log::trace("net: Wi-Fi join failed: \"%s\", signal %s, %lu ms, reason %u %s%s", n.ssid.c_str(), level, took,
                      static_cast<unsigned>(reason), why ? why : "?", took >= kJoinTimeoutMs ? " (time limit)" : "");
    LOG_INF("NET", "Join %s failed after %lu ms: reason %u %s", n.ssid.c_str(), took, static_cast<unsigned>(reason),
            why ? why : "?");
  }
  if (WiFi.status() != WL_CONNECTED) return keepGoing(hooks) ? Join::NoWifi : Join::Cancelled;
  WiFi.setSleep(false);
  trustedtime::startSync();  // the clock floor, while the network is up
  return Join::Ok;
#endif
}

void wifiOff() {
#ifndef SIMULATOR
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    // Wi-Fi off (the earbud link hears it through its esp_wifi_stop hook).
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
#endif
}

struct WidgetHooks {
  const Hooks* hooks;
};

bool widgetKeepGoing(void* context) { return keepGoing(static_cast<WidgetHooks*>(context)->hooks); }

// The queued episodes, oldest first; ones queued while this runs are taken too. False: the session was stopped.
bool runDownloads(const Hooks* hooks, bool& any) {
  DownloadRef ref{};
  g_queue.releaseAll();
  while (g_queue.next(ref)) {
    if (!keepGoing(hooks)) return false;
    any = true;
    apps::podcasts::sync::download(ref, hooks);
    g_queue.remove(ref.folder, ref.id);
    g_queue.releaseAll();
  }
  return keepGoing(hooks);
}

void fillDownloads(Intent& in) {
  in.downloadCount = 0;
  for (int i = 0; i < g_queue.count() && in.downloadCount < kMaxDownloads; i++) {
    in.downloads[in.downloadCount++] = g_queue.at(i);
  }
}

#if CF_RADIO
// 7a-24 (item 2): connections this end closed first stay in TCP's TIME_WAIT for 2 minutes (lwIP: 2 x 60 s), each a
// connection record of internal RAM. An update makes about ten (7a-23: internal RAM stayed 1.5-2 KB lower until two
// minutes after the second update). They are let go at the update's end, as lwIP itself does with the oldest when it
// runs short of records (tcp_kill_timewait()): a late repeat of the server's last segment then gets a reset, which
// changes nothing for a request whose answer is complete. Returns how many were let go.
int releaseTimeWait() {
  int n = 0;
  LOCK_TCPIP_CORE();
  while (tcp_tw_pcbs != nullptr && n < 64) {
    tcp_abort(tcp_tw_pcbs);
    ++n;
  }
  UNLOCK_TCPIP_CORE();
  return n;
}

// 7a-23 (NetPlan.h widgetsBesideAudio()): the widgets' job on the radio's Wi-Fi beside the audio. Joined as a download
// joins it (beside the earbud link), every request through the radio's connections (from a station that plays, a
// borrow while its sound in hand covers it), nothing paused or shut down, and no restart. Blocks. True: it ran.
bool runWidgetsOnRadio(const Hooks* hooks, const uint8_t parts) {
  g_running = true;
  g_stoppedByBack = false;
  g_leave = Leave::None;
  const uint32_t t0 = millis();
  const unsigned freeBefore = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  const unsigned largestBefore = static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  audio::log::trace("net: widgets on the radio's Wi-Fi beside the audio: nothing paused, no restart | internal RAM "
                    "free %u, largest %u",
                    freeBefore, largestBefore);
  if (hooks && hooks->progress) {
    Progress p;  // job 0: getting on the network
    hooks->progress(hooks->context, p);
  }
  // Joined already (a station plays on it): used as it is, the station's reading not stopped for the look.
  char why[64] = "";
  const bool joined = WiFi.status() == WL_CONNECTED || radio::card::join(why, sizeof(why));
  int result = -1;
  if (joined) {
    if (hooks && hooks->progress) {
      Progress p;
      p.job = kJobWidgets;
      hooks->progress(hooks->context, p);
    }
    WidgetHooks wh{hooks};
    cf::cosmos::RefreshHooks rh;
    rh.context = &wh;
    rh.keepGoing = &widgetKeepGoing;
    g_widgetsOnRadio = true;
    radio::device::updateBegins();  // 7a-27: this update's wait for the station is its own
    const cf::cosmos::RefreshResult r = cf::cosmos::fetchConnected(parts, &rh);
    g_widgetsOnRadio = false;
    result = static_cast<int>(r);
  } else {
    audio::log::trace("net: widgets on the radio's Wi-Fi: not joined (%s)", why);
    cf::cosmos::noteNotFetched(cf::cosmos::RefreshResult::NoWifi, parts);
  }
  // 7a-24 (item 2): what the update kept of the internal RAM, and what letting its closed connections go gave back.
  const unsigned freeEnd = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  const int released = releaseTimeWait();
  audio::log::line("net: widgets on the radio's Wi-Fi done (result %d) in %lu ms | internal RAM free %u before, %u "
                   "after (%u once %d closed connections were let go), largest %u before, %u after",
                   result, static_cast<unsigned long>(millis() - t0), freeBefore, freeEnd,
                   static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), released, largestBefore,
                   static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  g_running = false;
  return true;
}
#endif

}  // namespace

#if CF_TEST_TOOLS && !defined(SIMULATOR)
// 6t test (network/WifiEarbudTest.cpp): a saved network joined as a session joins it, without the session around it
// (nothing paused, no memory floor, no restart). Main task.
bool joinForTest() {
  Hooks hooks;
  hooks.keepGoing = [](void*) {  // not keepGoing(nullptr): that reads the buttons
    coextest::note();  // 6t-6: which sharing table the chip uses at each stage of the join
    return true;
  };
  bool initialised = false;
  return join(&hooks, initialised) == Join::Ok;
}
#endif

void request(const uint8_t jobs, const Trigger trigger, const uint8_t widgetParts) {
  g_pending.add(jobs, trigger, widgetParts);
  audio::log::trace("net: job queued (mask 0x%02x, %s; waiting 0x%02x, widget parts 0x%02x, downloads %d)",
                    jobs & kJobAll, trigger == Trigger::User ? "tap" : "automatic", g_pending.all(),
                    g_pending.parts(), g_queue.count());
}

Leave takeLeave() {
  const Leave l = g_leave;
  g_leave = Leave::None;
  return l;
}

void quietInputAfter() {
  // What came in since the session's last look: Back or Home still counts as leaving, the rest is dropped.
  readLeave();
  g_stoppedByBack = false;
  // A finger still down from a tap made meanwhile does not become a tap when it lifts.
  gpio.suppressTouchContact();
}

uint8_t pending() { return g_pending.all(); }

uint8_t due() { return g_pending.due(audio::Player::get().playing()); }

DownloadQueue& downloads() { return g_queue; }

bool running() { return g_running; }

bool run(const Screen returnTo, const Hooks* hooks, const char* show, const uint8_t arg) {
  if (g_running) return false;
  // This start-up was itself a session's restart-first (asked once: whatever happens below, it is not asked again).
  // Its record says what was playing and where to go back to.
  const bool fresh = g_bootJobsDue;
  g_bootJobsDue = false;
  const uint8_t hopsBefore = fresh ? g_boot.hops : 0;
  // A session that ends before it begins, on the start-up made for it: what that restart paused goes on.
  const auto resumeIfFresh = [fresh] {
    if (fresh) resumePlaying(static_cast<ResumeKind>(g_boot.resumeKind), g_boot.resumeKey, g_boot.resumePositionMs);
  };
  if (!g_queue.empty()) g_pending.add(kJobDownloads, Trigger::Auto);
  uint8_t jobs = g_pending.all();
  // 7b2: the widgets' parts asked for: a page's own, or all (Home, automatic).
  uint8_t parts = g_pending.parts();
  if (g_queue.empty()) jobs &= static_cast<uint8_t>(~kJobDownloads);
  // Widgets with nothing set up need no network: no Wi-Fi, no restart.
  if ((jobs & kJobWidgets) && !cf::cosmos::wantsNetwork(parts)) {
    cf::cosmos::noteNotFetched(cf::cosmos::RefreshResult::NothingToFetch, parts);
    jobs &= static_cast<uint8_t>(~kJobWidgets);
  }
  // The automatic refresh: widgets whose data is over an hour old ride along on any session (it never starts one,
  // so it never interrupts what plays by itself). Not with a page's own update, which fetches its part only.
  if (jobs != 0 && !(jobs & kJobWidgets) && cf::cosmos::refreshDue() && cf::cosmos::wantsNetwork()) {
    jobs |= kJobWidgets;
    parts = kPartsAll;
    audio::log::trace("net: job queued (mask 0x%02x, automatic: the widgets are due)", kJobWidgets);
  }
  g_pending.clear();
  if (jobs == 0) {
    resumeIfFresh();
    return false;
  }

  // Before anything is paused or shut down: is there a network to go to at all?
  bool ownWifi = true;
  bool hotspot = false;
  bool noSavedNetwork = false;
#ifndef SIMULATOR
  const wifi_mode_t mode = WiFi.getMode();
  if (WiFi.status() == WL_CONNECTED) {
    ownWifi = false;  // another screen's connection: used as it is and left up
  } else if (mode == WIFI_AP || mode == WIFI_AP_STA) {
    hotspot = true;  // a hotspot (file transfer): another screen's, not touched
  } else {
    WIFI_STORE.loadFromFile();
    noSavedNetwork = WIFI_STORE.getCredentialCount() == 0;
  }
#endif
#if CF_RADIO
  // 7a-23: anything of the audio up: the widgets go on the radio's Wi-Fi beside it, and nothing is paused. Podcast jobs
  // that wait (Podcasts runs its own on the radio's Wi-Fi) are left for a session of their own.
  if (!hotspot && !noSavedNetwork && (jobs & kJobWidgets) &&
      widgetsBesideAudio(radio::card::available(), fresh, leaudio::radioClaimed(), audio::Player::get().playing(),
                         radio::device::holdsWifi())) {
    const uint8_t rest = jobs & static_cast<uint8_t>(~kJobWidgets);
    if (rest) g_pending.add(rest, Trigger::Auto);
    return runWidgetsOnRadio(hooks, parts);
  }
#endif
  apps::podcasts::sync::beginSession();
  if (hotspot || noSavedNetwork) {
    audio::log::trace("net: session not started (jobs 0x%02x): %s", jobs,
                      hotspot ? "Wi-Fi is a hotspot for another screen" : "no saved network");
    using cf::cosmos::RefreshResult;
    if (jobs & kJobWidgets) {
      cf::cosmos::noteNotFetched(hotspot ? RefreshResult::WifiBusy : RefreshResult::NoSavedNetwork, parts);
    }
    if (jobs & (kJobFeeds | kJobDownloads)) apps::podcasts::sync::noNetwork(false);
    g_queue.clear();
    resumeIfFresh();
    return true;
  }
  g_running = true;
  g_stoppedByBack = false;
  g_leave = Leave::None;

  const Memory before = memoryNow();
  audio::log::trace("net: session starts (jobs 0x%02x, screen %s%s) | internal RAM free %u, largest %u%s", jobs,
                    screenName(returnTo), fresh ? ", after its restart" : "", static_cast<unsigned>(before.freeInternal),
                    static_cast<unsigned>(before.largestInternal),
                    audio::Output::get().usbHostStarted() ? ", USB host running" : "");

  // The record's fixed part: where to come back to, and what to go on playing.
  Intent in;
  clearIntent(in);
  in.screen = static_cast<uint8_t>(returnTo);
  in.arg = pageScreen(returnTo) ? (g_pageFromApps ? kPageArgFromApps : 0) : arg;
  snprintf(in.show, sizeof(in.show), "%s", show ? show : "");
  // 7a-23: what this session paused that the record cannot name (a station: not in the recent list) goes on at its end.
  bool pausedUnnamed = false;
  if (fresh) {
    in.screen = g_boot.screen;
    in.arg = g_boot.arg;
    memcpy(in.show, g_boot.show, sizeof(in.show));
    in.resumeKind = g_boot.resumeKind;
    in.resumeKey = g_boot.resumeKey;
    in.resumePositionMs = g_boot.resumePositionMs;
    g_bootResumeDue = false;
  } else {
    const Playing was = pauseForHandover();
    in.resumeKind = static_cast<uint8_t>(was.kind);
    in.resumeKey = was.key;
    in.resumePositionMs = was.positionMs;
    pausedUnnamed = was.paused && was.kind == ResumeKind::None;
  }

  bool wifiInitialised = false;
  Join joined = Join::Ok;
  if (ownWifi) {
#if CROSSFADE_AUDIO_LE
    // The earbud link goes first, the way Wi-Fi's own start shuts it (leaudio::beforeWifi(), up to about 4 s), so
    // the memory below is what Wi-Fi will really find. An idle link that is merely on goes the same way.
    const bool linkUp = leaudio::radioClaimed();
    if (linkUp) {
      leaudio::beforeWifi();
      audio::log::trace("net: earbud link shut down for Wi-Fi");
    }
#ifndef SIMULATOR
    // 5j: the LC3 encoder's states and task stacks (11 to 27 KB of internal RAM) go back once the radio is off, a
    // moment later and on the feeder's task. Waited for here (1 s at most), so the measurement below has them.
    for (const unsigned long t0 = millis(); audio::Output::get().leEncoderHeld() && millis() - t0 < 1000;) {
      audio::Output::get().leWatch();
      delay(10);
    }
#endif
#endif
    const Memory m = memoryNow();
    const Before plan = planBefore(m, fresh);
    audio::log::trace("net: memory before joining: internal RAM free %u, largest %u (needs %u / %u)%s",
                      static_cast<unsigned>(m.freeInternal), static_cast<unsigned>(m.largestInternal),
                      static_cast<unsigned>(kJoinMinFree), static_cast<unsigned>(kJoinMinLargest),
                      plan == Before::RestartFirst ? ": restart first" : fresh && !memoryOkToJoin(m) ? ": short, trying" : "");
    if (plan == Before::RestartFirst && mayRestartAgain(hopsBefore)) {
      in.phase = static_cast<uint8_t>(Phase::RunJobs);
      in.jobs = jobs;
      in.widgetParts = parts;
      in.hops = static_cast<uint8_t>(hopsBefore + 1);
      fillDownloads(in);
      apps::podcasts::sync::keepSummaryForRestart();
      saveIntent(in);
      silentRestartQuiet();
      // Still here: no restart was made (sleep is under way, or this is the simulator). Go on with what there is.
      clearIntent(g_slot);
#ifdef SIMULATOR
      apps::storage::remove(kSimApp, kSimFile);
#endif
    }
    joined = join(hooks, wifiInitialised);
    audio::log::trace("net: Wi-Fi %s | internal RAM free %u, largest %u",
                      joined == Join::Ok               ? "joined"
                      : joined == Join::NoSavedNetwork ? "not started: no saved network"
                      : joined == Join::Cancelled      ? "stopped"
                      : joined == Join::Refused        ? "refused to start (memory)"
                                                       : "no saved network joined",
                      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                      static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  }

#ifndef SIMULATOR
  // 6o-2: Wi-Fi would not start. Nothing can be fetched with it: restart first, and run the jobs straight after.
  if (ownWifi && joined == Join::Refused) {
    if (planRefused(fresh, hopsBefore) == Joined::RestartFirst) {
      audio::log::trace("net: Wi-Fi refused to start: restart first");
      wifiOff();
      in.phase = static_cast<uint8_t>(Phase::RunJobs);
      in.jobs = jobs;
      in.widgetParts = parts;
      in.hops = static_cast<uint8_t>(hopsBefore + 1);
      fillDownloads(in);
      apps::podcasts::sync::keepSummaryForRestart();
      saveIntent(in);
      silentRestartQuiet();
      // Still here: no restart was made (sleep is under way).
      clearIntent(g_slot);
    }
    joined = Join::NoWifi;  // no restart could be made: reported as no Wi-Fi
  }
#endif

#ifndef SIMULATOR
  // 5j: joined, and the TLS floor is missed although the check before joining passed. Every job here is a TLS
  // transfer and would fail for memory: Wi-Fi goes off again and the session takes the restart-first path now.
  if (ownWifi && joined == Join::Ok) {
    const Memory m = memoryNow();
    if (planJoined(m, fresh, hopsBefore) == Joined::RestartFirst) {
      audio::log::trace("net: memory after joining: internal RAM free %u, largest %u (TLS needs %u / %u): restart first",
                        static_cast<unsigned>(m.freeInternal), static_cast<unsigned>(m.largestInternal),
                        static_cast<unsigned>(kTlsMinFree), static_cast<unsigned>(kTlsMinLargest));
      wifiOff();
      in.phase = static_cast<uint8_t>(Phase::RunJobs);
      in.jobs = jobs;
      in.widgetParts = parts;
      in.hops = static_cast<uint8_t>(hopsBefore + 1);
      fillDownloads(in);
      apps::podcasts::sync::keepSummaryForRestart();
      saveIntent(in);
      silentRestartQuiet();
      // Still here: no restart was made (sleep is under way). Wi-Fi is off: nothing is fetched, as when stopped.
      clearIntent(g_slot);
      joined = Join::Cancelled;
    } else if (!memoryOkForTls(m)) {
      audio::log::trace("net: memory after joining: internal RAM free %u, largest %u (TLS needs %u / %u): short, trying",
                        static_cast<unsigned>(m.freeInternal), static_cast<unsigned>(m.largestInternal),
                        static_cast<unsigned>(kTlsMinFree), static_cast<unsigned>(kTlsMinLargest));
    }
  }
#endif

  bool anyDownload = false;
  if (joined == Join::Ok) {
    // Downloads first (the list on screen stays as it is while they run), then the widgets, then the feeds, which
    // rebuild the podcast index.
    bool go = true;
    if (jobs & kJobDownloads) go = runDownloads(hooks, anyDownload);
    if (go && (jobs & kJobWidgets)) {
      if (hooks && hooks->progress) {
        Progress p;
        p.job = kJobWidgets;
        hooks->progress(hooks->context, p);
      }
      WidgetHooks wh{hooks};
      cf::cosmos::RefreshHooks rh;
      rh.context = &wh;
      rh.keepGoing = &widgetKeepGoing;
      const cf::cosmos::RefreshResult r = cf::cosmos::fetchConnected(parts, &rh);
      audio::log::trace("net: widgets done (parts 0x%02x, result %d)", parts, static_cast<int>(r));
      go = keepGoing(hooks);
    }
    if (go && !g_queue.empty()) go = runDownloads(hooks, anyDownload);  // queued meanwhile
    if (go && (jobs & kJobFeeds)) {
      apps::podcasts::sync::updateFeeds(hooks);
      audio::log::trace("net: feeds done");
    }
  } else {
    using cf::cosmos::RefreshResult;
    if (jobs & kJobWidgets) {
      cf::cosmos::noteNotFetched(joined == Join::NoSavedNetwork ? RefreshResult::NoSavedNetwork
                                 : joined == Join::Cancelled    ? RefreshResult::Cancelled
                                                                : RefreshResult::NoWifi,
                                 parts);
    }
    if (jobs & (kJobFeeds | kJobDownloads)) apps::podcasts::sync::noNetwork(joined == Join::Cancelled);
  }
  if (ownWifi) wifiOff();
  audio::log::trace("net: session done (Wi-Fi %s) | internal RAM free %u, largest %u",
                    wifiInitialised ? "was initialised" : "never started",
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  // Whatever was not downloaded (stopped, no network) is not kept waiting here: the screen that queued it keeps its
  // own list (Podcasts: paused, PodcastDownloads.h).
  g_queue.clear();
  g_running = false;
  // 6i: the screen says where the restart comes back to (it may have moved on, been left, or asked for a play).
  if (hooks && hooks->ending) {
    Return back;
    back.arg = in.arg;
    snprintf(back.show, sizeof(back.show), "%s", in.show);
    hooks->ending(hooks->context, back);
    applyReturn(in, back);
    if (!back.resume) pausedUnnamed = false;  // a play was asked for: what it asked plays instead
    audio::log::trace("net: the screen says: back to %s (arg 0x%02x)%s", screenName(static_cast<Screen>(in.screen)),
                      in.arg, back.resume ? "" : ", nothing resumed");
  }
  // 7b2: the person left the page while it updated: the restart comes back where they went (NetPlan.h leaveReturn()).
  if (g_leave != Leave::None) {
    leaveReturn(g_leave, in.screen, in.arg);
    audio::log::trace("net: left by %s while it ran: back to %s", g_leave == Leave::Back ? "Back" : "Home",
                      screenName(static_cast<Screen>(in.screen)));
  }

#if CROSSFADE_AUDIO_LE
  const bool radioShared = true;
#else
  const bool radioShared = false;  // no earbud radio in this build: Wi-Fi costs it nothing
#endif
  if (radioShared && planAfter(wifiInitialised) == After::Restart && mayRestartAgain(hopsBefore)) {
    in.phase = static_cast<uint8_t>(Phase::Resume);
    in.jobs = 0;
    in.downloadCount = 0;
    in.hops = static_cast<uint8_t>(hopsBefore + 1);
    cf::cosmos::keepResultForRestart();
    apps::podcasts::sync::keepSummaryForRestart();
    saveIntent(in);
    silentRestartQuiet();
    // Still here: no restart was made (sleep is under way, or this is the simulator).
    clearIntent(g_slot);
  }
#if CROSSFADE_AUDIO_LE
  // No restart: Wi-Fi never started, so the earbud link can come straight back.
  if (!wifiInitialised) leaudio::afterWifi("the session never started it");
#endif
  // What the session paused goes on (the play request brings the earbuds back by itself).
  resumePlaying(static_cast<ResumeKind>(in.resumeKind), in.resumeKey, in.resumePositionMs);
  // 7a-23: and what the record cannot name, as it was paused, whatever the jobs came to (7a-22: a station paused for
  // an update that could not run stayed paused, its buffer filling in silence).
  if (pausedUnnamed && !audio::Player::get().playing()) {
    audio::Player::get().resume();
    audio::log::trace("net: what the session paused plays on (resumed as it was paused)");
  }
  return true;
}

bool widgetsOnRadioWifi() { return g_widgetsOnRadio; }

bool runOnRadio(const Hooks* hooks) {
  if (g_running) return false;
  constexpr uint8_t kPodcastJobs = kJobFeeds | kJobDownloads;
  if (!g_queue.empty()) g_pending.add(kJobDownloads, Trigger::Auto);
  uint8_t jobs = g_pending.all() & kPodcastJobs;
  if (g_queue.empty()) jobs &= static_cast<uint8_t>(~kJobDownloads);
  g_pending.clear(kPodcastJobs);
  if (jobs == 0) return false;
  apps::podcasts::sync::beginSession();
  g_running = true;
  g_stoppedByBack = false;
  g_leave = Leave::None;
  audio::log::trace("net: session on the radio's Wi-Fi starts (jobs 0x%02x) | internal RAM free %u, largest %u", jobs,
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  // What plays pauses for the session, as it always did (the downloads start only with nothing playing; Update is a
  // tap over it), and goes on at its end: there is no restart now, and the earbuds stay connected.
  audio::Player& player = audio::Player::get();
  const bool wasPlaying = player.playing();
  if (wasPlaying) {
    player.pause();
    player.saveNow();
  }
  if (hooks && hooks->progress) {
    Progress p;  // job 0: getting on the network
    hooks->progress(hooks->context, p);
  }
  char why[64] = "";
  const bool joined = radio::card::join(why, sizeof(why));
  audio::log::trace("net: the radio's Wi-Fi %s%s%s | internal RAM free %u, largest %u",
                    joined ? "is joined" : "is not joined", joined ? "" : ": ", why,
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  if (joined) {
    // As run(): the downloads first, then the feeds, which rebuild the podcast index.
    bool anyDownload = false;
    bool go = true;
    if (jobs & kJobDownloads) go = runDownloads(hooks, anyDownload);
    if (go && !g_queue.empty()) go = runDownloads(hooks, anyDownload);  // queued meanwhile
    if (go && (jobs & kJobFeeds)) {
      apps::podcasts::sync::updateFeeds(hooks);
      audio::log::trace("net: feeds done");
    }
  } else {
    apps::podcasts::sync::noNetwork(false);
  }
  g_queue.clear();
  g_running = false;
  Return back;
  if (hooks && hooks->ending) hooks->ending(hooks->context, back);
  const bool resume = wasPlaying && back.resume;
  if (resume) player.resume();
  audio::log::trace("net: session on the radio's Wi-Fi done (%s) | internal RAM free %u, largest %u",
                    !wasPlaying ? "nothing was playing"
                    : resume    ? "what played goes on"
                                : "what played stays paused: a play was asked for",
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  return true;
}

// --- Wi-Fi pages --------------------------------------------------------------------------------------------------

void wifiPage(const WifiPage page, const char* show) {
  g_wifiPage = page;
  snprintf(g_wifiShow, sizeof(g_wifiShow), "%s", show ? show : "");
}

void wifiPageOrigin(const Screen origin, const uint8_t arg) {
  g_wifiOrigin = holdOrigin(origin) ? origin : Screen::Home;
  g_wifiOriginArg = arg;
}

void pageFromApps(const bool fromApps) { g_pageFromApps = fromApps; }

bool bootPageFromApps() { return bootHas() && pageScreen(bootScreen()) && (g_boot.arg & kPageArgFromApps) != 0; }

void wifiPagesLeft() {
  g_wifiPage = WifiPage::None;
  g_wifiShow[0] = '\0';
  g_wifiOrigin = Screen::Home;
  g_wifiOriginArg = 0;
  if (!g_hold.active) return;
  // The page was left and no restart followed (Wi-Fi never started): what it paused plays on here.
  const Held what = g_hold.what;
  g_hold = Hold{};
  audio::log::trace("net: Wi-Fi page left without a restart; %s", what.kind == ResumeKind::None ? "nothing was paused" : "playing on");
  resumePlaying(what.kind, what.key, what.positionMs);
}

bool wifiMayStart() {
  if (WiFi.getMode() != WIFI_MODE_NULL) return true;
  // What plays would go silent with the earbud link: it is paused instead, its place kept, and played on when the
  // screen that asked is left. A session pauses for itself.
  if (!g_running) {
    const Playing was = pauseForHandover();
    if (was.kind != ResumeKind::None) {
      g_hold.active = true;
      g_hold.what.kind = was.kind;
      g_hold.what.key = was.key;
      g_hold.what.positionMs = was.positionMs;
    }
  }
#if CROSSFADE_AUDIO_LE
  if (leaudio::prepareForWifi()) return true;
#else
  return true;
#endif
  if (!g_running && holdMayRestart(g_wifiPage, g_hold.byRestart)) {
    Intent in;
    holdIntent(in, g_wifiPage, g_wifiOrigin, g_hold.what, g_wifiShow);
    audio::log::trace("net: Wi-Fi page %s: too little memory with the earbud link down; restarting into it (back to %s "
                      "after, %s)",
                      wifiPageName(g_wifiPage), screenName(static_cast<Screen>(in.screen)),
                      in.resumeKind ? "then play on" : "nothing was playing");
    LOG_INF("NET", "Wi-Fi page %s: restarting into it", wifiPageName(g_wifiPage));
    saveIntent(in);
    silentRestart();
    // Still here: no restart was made (sleep is under way, or this is the simulator).
    clearIntent(g_slot);
#ifdef SIMULATOR
    apps::storage::remove(kSimApp, kSimFile);
#endif
  }
  // No restart: the screen shows its Restart button. What was paused stays paused and remembered: that button's
  // restart plays it on (holdBeforeRestart()), and so does going back Home instead (wifiPagesLeft()).
  return false;
}

void holdBeforeRestart() {
  if (intentValid(g_slot)) return;  // a restart with a record of its own
  if (!g_hold.active && g_wifiOrigin == Screen::Home) return;  // nothing to carry: an ordinary restart to Home
  Intent in;
  holdResumeIntent(in, g_wifiOrigin, g_hold.what, g_hold.byRestart, g_wifiOriginArg);
  audio::log::trace("net: Wi-Fi screen left: back to %s, %s", screenName(static_cast<Screen>(in.screen)),
                    in.resumeKind ? "then play on" : "nothing was playing");
  saveIntent(in);
}

void holdBeforeTargetRestart() {
  if (intentValid(g_slot)) return;
  if (!g_hold.active || g_hold.what.kind == ResumeKind::None) return;  // nothing was paused
  Intent in;
  holdResumeIntent(in, Screen::Home, g_hold.what, g_hold.byRestart);
  audio::log::trace("net: Wi-Fi screen left for a place of its own: then play on");
  saveIntent(in);
}

WifiPage takeBootWifiPage() {
  const WifiPage page = g_bootWifiPage;
  g_bootWifiPage = WifiPage::None;
  return page;
}

// --- Wired, then earbuds ------------------------------------------------------------------------------------------

EarbudsOutcome restartForEarbuds(const EarbudsAsk ask, const Screen from) {
  audio::Player& player = audio::Player::get();
  const bool playing = player.playing();
  const bool loaded = player.active();
  const EarbudsRestart plan = planEarbuds(ask, audio::Output::get().usbHostStarted(),
                                          audio::Output::routeAvailable(audio::OutputRoute::LeAudio), from, playing, loaded);
  static bool refused = false;
  if (!plan.restart || refused) return EarbudsOutcome::NotNeeded;
  refused = true;  // should the restart not happen
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Resume);
  in.screen = static_cast<uint8_t>(plan.screen);
  in.arg = plan.connect ? kEarbudsArgConnect : 0;
  in.hops = 1;
  if (plan.resume) {
    // The item and its place, playing or not (a play asked on the earbuds has loaded it and waits for them).
    player.pause();
    player.saveNow();
    audio::recent::noteFromPlayer();
    audio::recent::Item item;
    if (audio::recent::list(&item, 1) == 1 && item.current) {
      in.resumeKind = static_cast<uint8_t>(item.kind);
      in.resumePositionMs = item.kind == audio::recent::Kind::Audiobook ? 0 : item.positionMs;
      in.resumeKey = textKey(item.path);
    } else {
      in.arg = kEarbudsArgConnect;  // nothing to play again after all: the earbuds are connected at least
    }
  }
  // The output the start-up after the restart begins with.
  if (audio::settings().output != 1) {
    audio::settings().output = 1;
    audio::saveSettings();
  }
  audio::log::trace("route: wired audio has run and the earbuds are asked for (%s): restarting to free the USB host's "
                    "memory; back to %s, %s | internal RAM free %u, largest %u",
                    ask == EarbudsAsk::Select ? "output switched" : ask == EarbudsAsk::Connect ? "Connect" : "play",
                    screenName(plan.screen), in.resumeKind ? "then play on" : "then connect",
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  LOG_INF("NET", "Earbuds after wired audio: restarting (back to %s, %s)", screenName(plan.screen),
          in.resumeKind ? "then play on" : "then connect");
  saveIntent(in);
  silentRestart();
  // Still here: no restart was made (sleep is under way, or this is the simulator).
  clearIntent(g_slot);
  return EarbudsOutcome::NoRestart;
}

void bootConnectEarbuds() {
  if (!g_bootConnectDue) return;
  g_bootConnectDue = false;
  audio::log::trace("route: after the restart for the earbuds: connecting");
  LOG_INF("NET", "Earbuds after wired audio: restarted, connecting");
#if CROSSFADE_AUDIO_LE
  audio::Player::get().prepareOutput();
  leaudio::connectAndPair();
#endif
}

// --- After the radio's Wi-Fi (7a-20, 7a-21) ---------------------------------------------------------------------

namespace {
// 7a-21: a start-up made for a play (restartForPlay()): RTC memory, kept across the restart, anything after a power-on.
constexpr uint32_t kPlayMark = 0x50524553u;  // "PRES"
struct PlayGuard {
  uint32_t mark;
  uint32_t key;
  uint32_t sum;
};
RTC_NOINIT_ATTR PlayGuard g_playGuard;
uint32_t playGuardSum(const PlayGuard& g) { return (g.mark ^ 0x9E3779B9u) + g.key * 2654435761u; }
bool g_bootQuiet = false;     // this start-up came from a quiet restart (any kind)
bool g_bootForPlay = false;   // ... made for a play (restartForPlay())
std::atomic<bool> g_finishPending{false};
// The screen on show, as it says on every pass (returnPoint()).
Screen g_hereScreen = Screen::Home;
uint8_t g_hereArg = 0;
char g_hereShow[sizeof(Intent::show)] = "";
uint32_t g_hereMs = 0;

bool restartGap() { return restartGapOk(g_bootQuiet, millis()); }

bool downloadsActive() {
  const apps::audiobooks::dlq::Queue& books = apps::audiobooks::downloads::queue();
  const apps::podcasts::dl::List& episodes = apps::podcasts::downloads::list();
  return radio::bg::busy() || g_running || books.any(apps::audiobooks::dlq::State::Running) ||
         books.any(apps::audiobooks::dlq::State::Queued) || books.any(apps::audiobooks::dlq::State::Waiting) ||
         episodes.any(apps::podcasts::dl::State::Running) || episodes.any(apps::podcasts::dl::State::Queued) ||
         episodes.any(apps::podcasts::dl::State::Waiting);
}

bool audioNow() {
  const audio::Player& player = audio::Player::get();
  return player.playing() || player.radioWanted() || player.radioHeld();
}

// Back to the screen on show: Home needs no record; the others come back from one (Resume, nothing to play).
void restartHere(const char* why) {
  const Screen s = g_hereScreen;
  audio::log::trace("net: quiet restart (%s): back to %s%s%s | internal RAM free %u, largest %u", why, screenName(s),
                    g_hereShow[0] ? ", show " : "", g_hereShow,
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  LOG_INF("NET", "Quiet restart (%s)", why);
  if (s != Screen::Home) {
    Intent in;
    clearIntent(in);
    in.phase = static_cast<uint8_t>(Phase::Resume);
    in.screen = static_cast<uint8_t>(s);
    in.arg = g_hereArg;
    in.hops = 1;
    memcpy(in.show, g_hereShow, sizeof(in.show));
    saveIntent(in);
  }
  silentRestartQuiet();
  // Still here: no restart was made (sleep is under way, or this is the simulator).
  clearIntent(g_slot);
}
}  // namespace

void returnPoint(const Screen screen, const uint8_t arg, const char* show) {
  g_hereScreen = screen;
  g_hereArg = arg;
  snprintf(g_hereShow, sizeof(g_hereShow), "%s", show ? show : "");
  g_hereMs = millis() | 1;
}

void downloadsFinished(const char* what) {
  if (!g_finishPending.exchange(true)) {
    audio::log::trace("net: %s finished with nothing left to do: a quiet restart once nothing plays and the reader has "
                      "been still for %lu s", what, static_cast<unsigned long>(kStillMs / 1000));
  }
}

void restartTick(const bool homeShown, const uint32_t sinceInputMs) {
  if (!radio::card::available()) return;
  static uint32_t lookedAt = 0;
  const uint32_t now = millis();
  if (now - lookedAt < 250) return;
  lookedAt = now;
  if (homeShown) returnPoint(Screen::Home);
  const bool audio = audioNow();
  // 7a-21: the download queue's end first.
  if (g_finishPending.load()) {
    if (audio) {
      g_finishPending.store(false);
      audio::log::trace("net: the quiet restart after the downloads is dropped: something plays (a refused play or Home "
                        "restarts later)");
    } else {
      FinishRestart f;
      f.pending = true;
      f.downloads = downloadsActive();
      f.screenKnown = g_hereMs != 0 && now - g_hereMs < 1000;
      f.sinceInputMs = sinceInputMs;
      f.gapOk = restartGap();
      if (finishRestartDue(f)) {
        g_finishPending.store(false);
        restartHere("the last download finished");
        return;
      }
    }
  }
  // 7a-20: the backstop after Find's (or a station's) Wi-Fi, on an idle Home.
  IdleRestart r;
#if CROSSFADE_AUDIO_LE
  r.wifiUsed = leaudio::wifiRanSinceStart();
  r.earbudRadio = leaudio::radioClaimed();
#endif
  if (!r.wifiUsed) return;
  r.wifiOn = WiFi.getMode() != WIFI_MODE_NULL;
  r.homeShown = homeShown;
  r.sinceInputMs = sinceInputMs;
  r.audio = audio;
  r.downloads = downloadsActive();
  r.gapOk = restartGap();
  if (!idleRestartDue(r)) return;
  g_hereScreen = Screen::Home;
  restartHere("Wi-Fi was used and is off, Home idle");
}

bool restartForPlay(const char* why) {
  audio::Player& player = audio::Player::get();
  audio::recent::Item item;
  bool carry = false;
  if (!g_bootForPlay && restartGap() && player.source() != audio::Source::Radio) {
    player.pause();
    player.saveNow();
    audio::recent::noteFromPlayer();
    carry = audio::recent::list(&item, 1) == 1 && item.current;
  }
  if (!playRestartDue(true, true, g_bootForPlay, restartGap(), carry)) {
    audio::log::trace("net: a play refused for memory: no restart (%s): the refusal shows",
                      g_bootForPlay   ? "this start-up was made for a play already"
                      : !restartGap() ? "a quiet restart was made less than 60 s ago"
                                      : "nothing the record can play (a station)");
    return false;
  }
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Resume);
  in.screen = static_cast<uint8_t>(Screen::Player);
  in.hops = 1;
  in.resumeKind = static_cast<uint8_t>(item.kind);
  in.resumePositionMs = item.kind == audio::recent::Kind::Audiobook ? 0 : item.positionMs;
  in.resumeKey = textKey(item.path);
  g_playGuard.mark = kPlayMark;
  g_playGuard.key = in.resumeKey;
  g_playGuard.sum = playGuardSum(g_playGuard);
  audio::log::trace("net: a play refused for memory (%s): quiet restart, then it plays on: %s at %lu ms | internal RAM "
                    "free %u, largest %u", why, item.path, static_cast<unsigned long>(item.positionMs),
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  LOG_INF("NET", "Play refused for memory: restarting to play on");
  saveIntent(in);
  silentRestart();
  // Still here: no restart was made (sleep is under way, or this is the simulator).
  clearIntent(g_slot);
  g_playGuard.mark = 0;
  return false;
}

bool takeBootAudiobooksDownloads() {
  static bool taken = false;
  if (taken || !bootHas() || bootScreen() != Screen::Audiobooks || bootArg() != kAudiobooksArgDownloads) return false;
  taken = true;
  return true;
}

// --- Start-up -----------------------------------------------------------------------------------------------------

void boot(bool quietRestart) {
#ifdef SIMULATOR
  // The simulator always starts cold: a record left on the card by its last run stands in for the restart.
  if (apps::storage::load(kSimApp, kSimFile, &g_slot, sizeof(g_slot))) {
    apps::storage::remove(kSimApp, kSimFile);
    quietRestart = true;
  }
#endif
  // 7a-21: a start-up a quiet restart made (any kind; restartGapOk()), and one made for a play (restartForPlay()).
  g_bootQuiet = quietRestart;
  g_bootForPlay = quietRestart && g_playGuard.mark == kPlayMark && g_playGuard.sum == playGuardSum(g_playGuard);
  g_playGuard.mark = 0;
  // Taken and cleared before anything acts on it: a start-up that fails part-way is followed by an ordinary one.
  const bool had = takeIntent(g_slot, g_boot);
  if (had && !quietRestart) {
    clearIntent(g_boot);
    audio::log::trace("net: intent discarded (not a quiet restart)");
    return;
  }
  if (!had) return;
  const Phase phase = static_cast<Phase>(g_boot.phase);
  g_bootJobsDue = phase == Phase::RunJobs;
  g_bootResumeDue = phase == Phase::Resume && g_boot.resumeKind != static_cast<uint8_t>(ResumeKind::None);
  // 6o: a page is opened on both kinds of start-up (its jobs still to run, or done), so the restart never shows Home.
  g_bootPageDue = phase != Phase::Hold &&
                  (pageScreen(bootScreen()) ||
                   (phase == Phase::Resume && (bootScreen() == Screen::AudioSettings || bootScreen() == Screen::More)));
  if (phase == Phase::Hold) {
    // The restart into a Wi-Fi page: main.cpp opens it; what was playing waits until the page is left.
    g_bootWifiPage = static_cast<WifiPage>(g_boot.arg);
    g_wifiPage = g_bootWifiPage;
    memcpy(g_wifiShow, g_boot.show, sizeof(g_wifiShow));
    g_wifiOrigin = static_cast<Screen>(g_boot.screen);
    g_hold.active = true;
    g_hold.byRestart = true;
    g_hold.what.kind = static_cast<ResumeKind>(g_boot.resumeKind);
    g_hold.what.key = g_boot.resumeKey;
    g_hold.what.positionMs = g_boot.resumePositionMs;
  }
  g_bootConnectDue = phase == Phase::Resume && earbudsScreen(bootScreen()) && (g_boot.arg & kEarbudsArgConnect) != 0;
  if (g_bootJobsDue) {
    g_queue.restore(g_boot.downloads, g_boot.downloadCount);
    g_pending.add(g_boot.jobs, Trigger::User, g_boot.widgetParts);
  }
  audio::log::trace("net: intent taken (phase %s, jobs 0x%02x, screen %s, resume kind %u at %lu ms, downloads %u, hop %u)"
                    " | internal RAM free %u, largest %u",
                    phaseName(g_boot.phase), g_boot.jobs, screenName(bootScreen()), g_boot.resumeKind,
                    static_cast<unsigned long>(g_boot.resumePositionMs), g_boot.downloadCount, g_boot.hops,
                    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

bool bootHas() { return g_boot.phase != static_cast<uint8_t>(Phase::None); }

Screen bootScreen() { return bootHas() ? static_cast<Screen>(g_boot.screen) : Screen::Home; }

const char* bootShow() { return bootHas() ? g_boot.show : ""; }

uint8_t bootArg() { return bootHas() ? g_boot.arg : 0; }

Screen takeBootPage() {
  if (!g_bootPageDue) return Screen::Home;
  g_bootPageDue = false;
  return bootScreen();
}

bool bootPagePending() { return g_bootPageDue; }

bool bootJobsDue(const Screen host) {
  if (!g_bootJobsDue) return false;
  return (bootScreen() == Screen::Podcasts) == (host == Screen::Podcasts);
}

void bootResume() {
  if (!g_bootResumeDue) return;
  g_bootResumeDue = false;
  if (g_bootForPlay) {
    audio::log::trace("net: came back from a restart made for a play: playing kind %u at %lu ms",
                      static_cast<unsigned>(g_boot.resumeKind), static_cast<unsigned long>(g_boot.resumePositionMs));
  }
  // A restart for the earbuds asked by a play comes back on that player.
  resumePlaying(static_cast<ResumeKind>(g_boot.resumeKind), g_boot.resumeKey, g_boot.resumePositionMs,
                bootScreen() == Screen::Player);
}

}  // namespace net

#endif  // CROSSFADE_AUDIO
