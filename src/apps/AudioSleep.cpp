#include "AudioSleep.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Controls.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstring>
#include <ctime>
#include <memory>

#include "AudioApps.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "KeyRepeat.h"
#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "audio/AudioDevice.h"
#include "audio/AudioLog.h"
#include "apps/AppRegistry.h"
#include "audio/AudioPlayer.h"
#include "audio/AudioSettings.h"
#include "audio/CoverArt.h"
#include "audio/ListenRules.h"
#include "crossfade/light/CfLightAuto.h"
#include "audioui/AudioUi.h"
#include "audioui/SleepScreen.h"
#include "crossfade/sleephub/SleepHubMode.h"
#include "radio/RadioDevice.h"

// The firmware's renderer and input, defined in main.cpp.
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::audio_sleep {

namespace {

// What the activity stack holds while the screen sleeps: nothing to draw (the sleep screen is drawn from the main
// task), no gestures, and the device stays up.
bool g_activityIn = false;  // the activity below is the one in front

class AudioSleepActivity final : public Activity {
 public:
  AudioSleepActivity(GfxRenderer& r, MappedInputManager& in) : Activity("AudioSleep", r, in) {}
  void onEnter() override {
    Activity::onEnter();
    g_activityIn = true;
  }
  void onExit() override {
    g_activityIn = false;
    Activity::onExit();
  }
  bool preventAutoSleep() override { return true; }
  bool handleHomeGesture() override { return true; }
};

// A new chapter's or song's redraw waits until no other followed for this long (double presses in a row, a skip
// through several songs: one refresh, for the one they end on). From the older firmware (c.9.10.1).
constexpr unsigned long kItemSettleMs = 700;
// The volume on the foot line follows the side keys once they have rested this long.
constexpr unsigned long kFooterSettleMs = 800;

struct State {
  bool active = false;
  bool lightWasOn = false;
  bool fromReader = false;
  bool fromTimeout = false;
  char reopenApp[16] = {};
  GfxRenderer::Orientation orientation = GfxRenderer::Orientation::Portrait;
  unsigned long since = 0;
  unsigned long lastSoundMs = 0;
  unsigned long lastKeyMs = 0;
  audio::SleepPower power;
  uint32_t pressAtMs = 0;  // a short press waiting to see whether a second one follows (double click = play / pause)
  audio::SleepSideKeys sideKeys;
  KeyRepeat repeats[2];
  int volumeBefore[2] = {0, 0};
  audio::rules::SleepFace shown;
  bool shownArt = false;
  bool shownFrame = false;  // drawn with the empty frame of a cover still being made
  uint32_t seenVersion = 0;
  audio::rules::SleepRedraw due = audio::rules::SleepRedraw::None;
  unsigned long dueSince = 0;
  bool dueSettles = false;
};

State g;
apps::audioui::CoverMaker g_covers;

bool earbudsRoute() { return audio::Player::get().outputRoute() == audio::OutputRoute::LeAudio; }
bool darkNow() { return SETTINGS.screenInverted != 0; }

// The cover of what plays, at the sleep screen's size, asked for when its thumbnail is missing. True: one is being
// made (the screen is drawn with an empty frame meanwhile).
bool wantCover(const audio::NowPlaying& np) {
  g_covers.clear();
  if (!np.cover.valid()) return false;
  char path[128];
  if (audio::cover::thumbnail(np.cover, apps::audioui::kSleepCover, path, sizeof(path), false)) return false;
  g_covers.want(np.cover, apps::audioui::kSleepCover);
  return g_covers.busy();
}

// 6n: the minute the tiles sleep screen last showed.
long g_tilesMinute = -1;

void draw(const char* reason, const bool fast) {
  const unsigned long t0 = millis();
  audio::NowPlaying np;
  audio::Player::get().snapshot(np);
  const bool dark = darkNow();
  const bool earbuds = earbudsRoute();
  const bool pending = g_covers.busy();
  bool art;
  {
    HalPowerManager::Lock powerLock;  // full speed while drawing
    RenderLock lock;
    display.setInverted(false);  // dark is drawn as such: the cover must not be inverted
    if (crossfade::sleephub::selected()) {
      // 6n: the tiles sleep screen, its lead tile showing what plays. The loop keeps running here, so the clock
      // can always tick (loop() redraws each minute).
      crossfade::sleephub::draw(renderer, crossfade::sleephub::layoutSetting(), true, true);
      art = true;  // the tile sees to its own picture: no cover is waited for
      g_tilesMinute = static_cast<long>(time(nullptr) / 60);
    } else {
      art = apps::audioui::drawSleepScreen(renderer, np, dark, earbuds, pending);
    }
    renderer.displayBuffer(fast ? HalDisplay::FAST_REFRESH : HalDisplay::HALF_REFRESH);
    display.controllerIdle();  // the panel powered down until the next refresh
  }
  g.shown = apps::audioui::sleepFace(np, dark, earbuds);
  g.shownArt = art;
  g.shownFrame = !art && pending;
  if (!art && !pending) audio::cover::logNone("sleep", np.cover, np.bookPath);
  g.seenVersion = np.version;
  g.due = audio::rules::SleepRedraw::None;
  audio::log::line("sleep screen drawn: %s; %s, %s refresh, %lu ms", reason,
                   art            ? "cover"
                   : g.shownFrame ? "cover to follow"
                                  : "no cover",
                   fast ? "fast" : "half", millis() - t0);
}

// Up (direction 1) or Down (-1): the volume; pressed twice quickly, the next / previous item.
void sideKey(const int button, const KeyRepeat::Step step) {
  audio::Player& player = audio::Player::get();
  const int direction = button == 0 ? 1 : -1;
  const auto shownVolume = [&player] {
    return player.volume() < 0 ? static_cast<int>(audio::settings().bookStartVolume) : player.volume();
  };
  const uint32_t now = millis();
  g.lastKeyMs = now;
  switch (g.sideKeys.update(button, step == KeyRepeat::Step::Press, step == KeyRepeat::Step::Repeat, now)) {
    case audio::SleepSideKeys::Action::Volume:
      g.volumeBefore[button] = shownVolume();
      player.volumeStep(direction * 5);
      break;
    case audio::SleepSideKeys::Action::VolumeRepeat:
      player.volumeStep(direction * 5);
      break;
    case audio::SleepSideKeys::Action::UndoAndSkip:
      player.setVolume(g.volumeBefore[button]);
      player.skip(direction);
      audio::log::line("asleep: key %s pressed twice: %s", direction > 0 ? "up" : "down",
                       direction > 0 ? "next" : "previous");
      break;
    case audio::SleepSideKeys::Action::None:
      break;
  }
}

void leave() {
  g.active = false;
  g.due = audio::rules::SleepRedraw::None;
  g_covers.clear();
  RenderLock lock;
  renderer.setOrientation(g.orientation);
}

}  // namespace

// Not with Wi-Fi on: the Wi-Fi screens restart the device as they close (to give its memory back), which the swap to
// the sleep screen would set off; that sleep stays the full one, as before. A station that plays on the radio's own
// Wi-Fi is the exception: no Wi-Fi screen is open, and the stream needs it.
bool wanted() {
  const audio::Player& player = audio::Player::get();
  if (!audio::deviceSupported() || !player.playing()) return false;
  return WiFi.getMode() == WIFI_MODE_NULL || (player.source() == audio::Source::Radio && radio::device::holdsWifi());
}

bool fromTimeout() { return g.fromTimeout; }

bool active() { return g.active; }

void enter(const bool fromTimeout) {
  audio::Player& player = audio::Player::get();
  player.saveNow();
  const bool powerHeld = mappedInputManager.isPowerHeld();
  audio::log::line("screen sleep begins (%s), the sound goes on; Power %s", fromTimeout ? "timeout" : "asked",
                   powerHeld ? "still held: its release is ignored" : "up");
  g = State{};
  g.fromTimeout = fromTimeout;
  player.takeSleepRequest();  // a sleep timer that ran out earlier, while the screen was awake, is not this one
  g.fromReader = activityManager.isReaderActivity();
  APP_STATE.lastSleepFromReader = g.fromReader;
  APP_STATE.saveToFile();
  const char* app = audio_apps::openAppId();
  snprintf(g.reopenApp, sizeof(g.reopenApp), "%s", app ? app : "");
  // The screen that was open goes (it saves as on any exit); an empty one holds its place.
  activityManager.replaceActivity(std::make_unique<AudioSleepActivity>(renderer, mappedInputManager));
  activityManager.loop();
  g.lightWasOn = Frontlight.isOn();
  cf::light::screenSleeping();  // the front light schedule: this off is not a change by hand
  Frontlight.setOn(false);
  {
    RenderLock lock;
    g.orientation = renderer.getOrientation();
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);  // the sleep screen is portrait
  }
  g.power.begin();
  g.pressAtMs = 0;
  g.sideKeys.begin();
  g.active = true;
  g.since = millis();
  g.lastSoundMs = millis();
  audio::NowPlaying np;
  player.snapshot(np);
  wantCover(np);
  {
    // A clean to white first (as the sleep screens do), then the screen.
    HalPowerManager::Lock powerLock;
    RenderLock lock;
    display.setInverted(false);
    renderer.clearScreen();
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
  draw("sleep entered", false);
}

Pass loop() {
  if (!g.active) return Pass::Off;
  audio::Player& player = audio::Player::get();
  // The screen change enter() asked for can be put off (the page turner's radio going down first): it runs here.
  if (!g_activityIn) activityManager.loop();
  const uint32_t now = millis();

  // Side keys: the volume, or a skip.
  using B = MappedInputManager::Button;
  const B buttons[2] = {B::Up, B::Down};
  const bool both = mappedInputManager.isPressed(B::Up) && mappedInputManager.isPressed(B::Down);
  for (int i = 0; i < 2; i++) {
    if (both) {
      g.repeats[i].cancel();
      continue;
    }
    const KeyRepeat::Step step =
        g.repeats[i].update(mappedInputManager.wasPressed(buttons[i]), mappedInputManager.isPressed(buttons[i]), now);
    if (step != KeyRepeat::Step::None) sideKey(i, step);
  }

  // Power wakes (a short press on its release, a hold while still down). The press that started the sleep counts
  // only once it has been let go.
  const bool down = gpio.isPressed(HalGPIO::BTN_POWER) || mappedInputManager.isPowerHeld();
  const bool released = gpio.wasReleased(HalGPIO::BTN_POWER);
  const auto event = g.power.update(down, released, gpio.getPowerButtonHeldTime(), now, 1000);
  // With Power's double click set to Play / pause, a short press waits a moment: a second one pauses or resumes and
  // the screen stays asleep; alone, it wakes as before. A hold always wakes.
  constexpr uint32_t kDoubleMs = 450;
  const bool doublePause = SETTINGS.doublePwrBtn == CrossPointSettings::PWR_PLAY_PAUSE;
  bool wake = event == audio::SleepPower::Event::Wake || (event == audio::SleepPower::Event::PlayPause && !doublePause);
  if (doublePause && event == audio::SleepPower::Event::PlayPause) {
    if (g.pressAtMs != 0 && now - g.pressAtMs <= kDoubleMs) {
      g.pressAtMs = 0;
      if (player.active()) player.togglePause();
      audio::log::line("screen sleep: double press, %s", player.playing() ? "playing" : "paused");
    } else {
      g.pressAtMs = now ? now : 1;
    }
  } else if (doublePause && g.pressAtMs != 0 && now - g.pressAtMs > kDoubleMs && !down) {
    g.pressAtMs = 0;
    wake = true;
  }
  if (wake) {
    audio::log::line("wake from screen sleep after %lu ms", millis() - g.since);
    leave();
    if (g.lightWasOn) Frontlight.setOn(true);
    cf::light::screenWoke();  // the front light schedule applies again for the time it is now
    // This press must not run the Power button's own action (sleep) now or on its release.
    mappedInputManager.consumePowerGesture();
    mappedInputManager.beginPowerInput(true, mappedInputManager.isPowerHeld());
    powerManager.setPowerSaving(false);
    // Something is playing (or paused, ready to go on): its player, whatever screen the sleep began on.
    const char* listening = !player.active()                               ? nullptr
                            : player.source() == audio::Source::Book    ? "audiobooks"
                            : player.source() == audio::Source::Podcast ? "podcasts"
                                                                        : "music";
    if (listening && apps::findApp(listening)) {
      if (!audio_apps::openNowPlaying(listening)) activityManager.goHome();  // out of memory: never the blank sleep screen
    } else if (g.reopenApp[0]) {
      const bool opened =
          strcmp(g.reopenApp, "music") == 0 ? audio_apps::open(g.reopenApp) : audio_apps::openNowPlaying(g.reopenApp);
      if (!opened) activityManager.goHome();  // out of memory for it: never stay on the blank sleep screen
    } else if (g.fromReader && !APP_STATE.openEpubPath.empty()) {
      activityManager.goToReader(APP_STATE.openEpubPath);
    } else {
      activityManager.goHome();
    }
    return Pass::Woke;  // the screen change runs on the next pass
  }

  // The full sleep: the sleep timer ran out, or nothing played for a while.
  if (player.playing()) g.lastSoundMs = now;
  const bool timerEnded = player.takeSleepRequest();
  if (audio::rules::screenSleepEnds(player.playing(), now - g.lastSoundMs, timerEnded)) {
    audio::log::line("screen sleep ends after %lu ms: %s; full sleep", millis() - g.since,
                     timerEnded ? "the sleep timer ran out" : "no sound for 5 minutes");
    leave();
    return Pass::FullSleep;
  }

  // The screen follows what it shows: the item (and its cover), play / pause, the volume and the output.
  if (player.version() != g.seenVersion || darkNow() != g.shown.dark) {
    audio::NowPlaying np;
    player.snapshot(np);
    g.seenVersion = np.version;
    const audio::rules::SleepFace face = apps::audioui::sleepFace(np, darkNow(), earbudsRoute());
    const audio::rules::SleepRedraw r = audio::rules::sleepRedraw(g.shown, face);
    if (r == audio::rules::SleepRedraw::Whole) {
      if (g.due != audio::rules::SleepRedraw::Whole) wantCover(np);
      g.due = audio::rules::SleepRedraw::Whole;
      g.dueSettles = face.item != g.shown.item || face.index != g.shown.index;
      g.dueSince = now;
    } else if (r == audio::rules::SleepRedraw::None) {
      // Skipped back to what is shown: nothing to draw.
      if (g.due == audio::rules::SleepRedraw::Whole) g_covers.clear();
      g.due = audio::rules::SleepRedraw::None;
    } else if (g.due != audio::rules::SleepRedraw::Whole) {
      if (r == audio::rules::SleepRedraw::Tag || g.due != audio::rules::SleepRedraw::Tag) g.due = r;
      g.dueSince = now;
    }
  }
  if (g.due != audio::rules::SleepRedraw::None) {
    const bool settling =
        (g.due == audio::rules::SleepRedraw::Whole && g.dueSettles && now - g.dueSince < kItemSettleMs) ||
        (g.due == audio::rules::SleepRedraw::Footer && now - g.lastKeyMs < kFooterSettleMs);
    if (!settling) {
      const bool whole = g.due == audio::rules::SleepRedraw::Whole;
      draw(whole                                     ? "item changed"
           : g.due == audio::rules::SleepRedraw::Tag ? "play / pause"
                                                     : "volume",
           !whole || g_covers.busy());
    }
  } else if (crossfade::sleephub::selected() && static_cast<long>(time(nullptr) / 60) != g_tilesMinute) {
    draw("the minute", true);
  } else if (g_covers.tick() && !g.shownArt) {
    draw("cover ready", false);
  } else if (g.shownFrame && !g_covers.busy()) {
    draw("no cover after all", true);
  }

  // Lowest safe power: the CPU at full speed only while sound plays; the loop polls less often when quiet.
  powerManager.setPowerSaving(!player.playing());
  delay(player.playing() ? 20 : 50);
  return Pass::Asleep;
}

}  // namespace apps::audio_sleep

#endif  // CROSSFADE_AUDIO
