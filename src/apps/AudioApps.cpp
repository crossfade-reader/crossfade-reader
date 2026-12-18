#include "AudioApps.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include <atomic>
#include <cstring>

#include "AppRegistry.h"
#include "podcasts/PodcastSync.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/apps/AppActivity.h"
#include "activities/home/HomeExtraEntries.h"
#include "audio/AudioDevice.h"
#include "audio/AudioLog.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "audio/PodcastLibrary.h"
#include "audio/RecentAudio.h"
#include "audio/AudioSettings.h"
#include "network/NetSession.h"
#include "audiocheck/AudioCheckApp.h"
#include "util/BackgroundService.h"
#if CROSSFADE_AUDIO_LE
#include "leaudio/LeAudioRadio.h"
#endif

// The firmware's renderer and input, defined in main.cpp.
extern GfxRenderer renderer;
extern bool (*audioWiredThenEarbudsHook)(uint8_t ask);  // audio/AudioPlayer.cpp
extern MappedInputManager mappedInputManager;

namespace apps::audio_apps {

namespace {

std::unique_ptr<Activity> makeScreen(const char* id) {
  const AppEntry* entry = findApp(id);
  if (!entry) return nullptr;
  auto activity = makeUniqueNoThrow<AppActivity>(renderer, mappedInputManager, *entry);
  if (!activity) LOG_ERR("APPS", "OOM: %s screen", id);
  return activity;
}

// The player runs from the main loop whatever screen is open. Nothing runs on
// a board the audio apps are not offered on.
// Wired audio, then the earbuds (network/NetPlan.h): the player's own asks (a play on the earbuds, a switch made
// outside Settings > Audio) wait here for the main loop, which makes the restart. 0: none.
std::atomic<uint8_t> g_earbudsAsk{0};
bool g_earbudsAskOver = false;  // asked once in this start: a restart that could not be made is not asked again

bool wiredThenEarbuds(const uint8_t ask) {
  if (g_earbudsAskOver) return false;
  uint8_t none = 0;
  g_earbudsAsk.compare_exchange_strong(none, ask);
  return true;
}

void tick() {
  static const bool supported = audio::deviceSupported();
  if (!supported) return;
  audio::Player::get().tick();
  if (const uint8_t ask = g_earbudsAsk.exchange(0)) {
    g_earbudsAskOver = true;
    net::restartForEarbuds(static_cast<net::EarbudsAsk>(ask), net::Screen::Home);
    // Still here: no restart (sleep is under way, or the simulator). The route is tried as it was before 5l.
    if (audio::Output::earbudsFor(audio::settings().output)) audio::Player::get().setOutputRoute(audio::OutputRoute::LeAudio);
  }
  if (!audio::Output::get().usbHostStarted()) return;
  // Serial is gone once the USB host runs, so the audio log on the card is the record of a hardware run. Its first
  // line of a start says which firmware and why it started (nothing is written on a start that never uses audio);
  // then the memory figures, every 30 s.
  static bool startLogged = false;
  if (!startLogged) {
    startLogged = true;
    audio::log::trace("start: CrossFade %s, reset reason %d", audiocheck::firmwareVersion(),
                      static_cast<int>(esp_reset_reason()));
  }
  static unsigned long lastMemLine = 0;
  if (millis() - lastMemLine >= 30000) {
    lastMemLine = millis();
    audio::log::line("mem: internal RAM free %u, lowest %u, largest block %u; PSRAM free %u",
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                     static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
                     static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  }
}

// While sound plays, and for a minute after a pause, auto-sleep waits (and so
// does the main loop's idle CPU slow-down).
bool keepsAwake() { return audio::Player::get().keepsAwake(); }

// Deep sleep or a restart: the sound stops here, so keep the place and let it
// fade out instead of cutting it.
void shutdown() {
  audio::Player& player = audio::Player::get();
  if (player.active()) {
    const bool playing = player.keepsAwake();
    player.pause();
    player.saveNow();
    audio::log::line("sleep or restart while playing: paused and saved first");
    if (playing) delay(300);  // the decode task's fade-out (~40 ms) and the earphones' own buffer
  }
  audio::log::flush();
}

void openMusic() { open("music"); }
void openAudiobooks() { open("audiobooks"); }
void openPodcasts() { open("podcasts"); }

const char* g_openOnPlayer = nullptr;  // the app openNowPlaying() opened

// The podcast index and its state tables in PSRAM, whoever uses them first (the app, the player, Home's resume).
void* psramAlloc(const size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}

// Runs before main(): the tables it fills are constant-initialised.
const bool registered = [] {
  audio::podcast::Library::setAllocator(&psramAlloc, &free);
  background::add({&tick, &keepsAwake, &shutdown});
  audioWiredThenEarbudsHook = &wiredThenEarbuds;
  home_extras::add({StrId::STR_APP_MUSIC, UIIcon::Blocks, &audio::deviceSupported, &openMusic});
  home_extras::add({StrId::STR_APP_AUDIOBOOKS, UIIcon::Blocks, &audio::deviceSupported, &openAudiobooks});
  home_extras::add({StrId::STR_APP_PODCASTS, UIIcon::Blocks, &audio::deviceSupported, &openPodcasts});
  return true;
}();

}  // namespace

bool openNowPlaying(const char* id) {
  g_openOnPlayer = id;
  return open(id);
}

bool takeOpenOnPlayer(const char* id) {
  const bool r = g_openOnPlayer && id && strcmp(g_openOnPlayer, id) == 0;
  g_openOnPlayer = nullptr;
  return r;
}

namespace {
const char* g_openApp = nullptr;
// The apps that play (not the audio check): while one is open the earbuds are made ready in the background (6f).
bool isPlayer(const char* id) {
  return id && (strcmp(id, "music") == 0 || strcmp(id, "audiobooks") == 0 || strcmp(id, "podcasts") == 0);
}
}  // namespace

const char* openAppId() { return g_openApp; }
void noteOpenApp(const char* id) {
  g_openApp = id;
  tellPlayerScreen();
}

void tellPlayerScreen() {
#if CROSSFADE_AUDIO_LE
  leaudio::playerScreen(isPlayer(g_openApp) && !apps::podcasts::work::searchHeld());
#endif
}

bool open(const char* id) {
  auto activity = makeScreen(id);
  if (!activity) return false;
  activityManager.replaceActivity(std::move(activity));
  return true;
}

void openOver(Activity& host, const char* id) {
  if (auto activity = makeScreen(id)) host.startActivityForResult(std::move(activity), nullptr);
}

namespace {
char g_podcastsShow[64] = {};
}
void requestPodcastsShow(const char* folder) { snprintf(g_podcastsShow, sizeof(g_podcastsShow), "%s", folder ? folder : ""); }
bool podcastsShowRequested() { return g_podcastsShow[0] != 0; }
bool takePodcastsShow(char* folder, const size_t cap) {
  if (!g_podcastsShow[0] || cap == 0) return false;
  snprintf(folder, cap, "%s", g_podcastsShow);
  g_podcastsShow[0] = 0;
  return true;
}

bool releaseForUsbDrive() {
  // 5i: USB Drive restarts into a mode of its own, so a started USB host no longer refuses it.
  audio::log::line("USB Drive asked: internal RAM free %u, largest %u, USB host %s",
                   static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                   static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                   audio::Output::get().usbHostStarted() ? "started" : "not started");
  audio::Player& player = audio::Player::get();
  if (player.active()) {
    player.pause();
    player.saveNow();
    audio::log::line("paused for USB Drive (the card goes to the computer)");
  }
  audio::log::flush();
  return true;
}

}  // namespace apps::audio_apps

// Home's recent-audio card (audio/RecentAudio.h): resume it if asked, then its app's player.
void audio::recent::open(const Item& item, const bool resumeFirst) {
  const char* id = appId(item.kind);
  if (!id) return;
  if (resumeFirst) resume(item);
  apps::audio_apps::openNowPlaying(id);
}

#endif  // CROSSFADE_AUDIO
