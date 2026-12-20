#include <Arduino.h>
#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <DeviceSecret.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <ReaderFallbackFont.h>
#include <SPI.h>
#include <TrustedTime.h>
#include <VectorFontSupport.h>
#include <WiFi.h>
#include <XteinkDetect.h>
#include <builtinFonts/all.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "network/WifiStart.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "audio/AudioConfig.h"
#include "KOReaderCredentialStore.h"
#include "LcpPassphraseStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "OpdsTokenStore.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/reader/ReaderOpenGuard.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/boot_sleep/CfBootArt.h"
#include "activities/network/UsbDriveActivity.h"
#include "activities/settings/OtaUpdateActivity.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/CardUpdater.h"
#include "platform/UsbSerialJtagHandoff.h"
#include "sync/SyncEngine.h"
#if CROSSFADE_AUDIO
#include "apps/AudioApps.h"
#include "activities/network/NetworkModeSelectionActivity.h"
#include "activities/settings/SettingsActivity.h"
#include "network/NetSession.h"
#include "apps/AudioSleep.h"
#include "audio/AudioLog.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#endif
#include "util/BackgroundService.h"
#endif
#if CROSSFADE_AUDIO_LE
#include "leaudio/LeAudioRadio.h"
#include "network/WifiEarbudTest.h"
#endif
#include "radio/RadioConsole.h"
#include "radio/RadioService.h"
#include "util/ButtonNavigator.h"
#include "util/MemCensus.h"
#include "util/PluginEvents.h"
#include "util/ScreenshotUtil.h"
#include "util/SlideSwitch.h"
#include "util/Timezones.h"
#if CROSSFADE_AUDIO
#include "crossfade/about/CfVersion.h"
#include "network/WifiHostname.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/sleephub/SleepHubMode.h"
#include "crossfade/ui/CfFonts.h"
#include "crossfade/home/CfHomeActivity.h"
#include "crossfade/ui/CfGfx.h"
#endif

#if CROSSPOINT_VECTOR_FONTS
// Rendering (incl. FreeType TTF rasterization) runs on the Arduino loop task.
// The default 8 KB stack overflows inside FreeType's FT_Open_Face / variable-font
// parsing. This runtime override applies even with the prebuilt (dio_opi) core,
// where CONFIG_ARDUINO_LOOP_STACK_SIZE from sdkconfig is baked in and ignored.
// Vector-font boards only: without TTF the stock loop stack has always sufficed,
// and non-PSRAM boards need the 16KB back in DRAM.
// 6t-3 TEST ONLY: 16 KB (was 24). The 6t-1 census saw at most 10.7 KB used without a TrueType font; FreeType is
// not measured, so this must not ship before it is.
SET_LOOP_TASK_STACK_SIZE(16 * 1024)
#endif

GfxRenderer renderer(display);
MappedInputManager mappedInputManager(gpio, renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts(), renderer.getTtfFonts());
static unsigned long allowSleepAt = 0;

// Fonts
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
EpdFont notosans14ItalicFont(&notosans_14_italic);
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
EpdFontFamily notosans14FontFamily(14, &notosans14RegularFont, &notosans14BoldFont, &notosans14ItalicFont,
                                   &notosans14BoldItalicFont);
#ifndef OMIT_FONTS
EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
EpdFont notosans12ItalicFont(&notosans_12_italic);
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
EpdFontFamily notosans12FontFamily(12, &notosans12RegularFont, &notosans12BoldFont, &notosans12ItalicFont,
                                   &notosans12BoldItalicFont);
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
EpdFont notosans16ItalicFont(&notosans_16_italic);
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
EpdFontFamily notosans16FontFamily(16, &notosans16RegularFont, &notosans16BoldFont, &notosans16ItalicFont,
                                   &notosans16BoldItalicFont);
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
EpdFont notosans18ItalicFont(&notosans_18_italic);
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
EpdFontFamily notosans18FontFamily(18, &notosans18RegularFont, &notosans18BoldFont, &notosans18ItalicFont,
                                   &notosans18BoldItalicFont);

#endif  // OMIT_FONTS

EpdFont smallFont(&ubuntu_8_regular);
EpdFontFamily smallFontFamily(8, &smallFont);

EpdFont ui10RegularFont(&ubuntu_10_regular);
EpdFont ui10BoldFont(&ubuntu_10_bold);
EpdFontFamily ui10FontFamily(10, &ui10RegularFont, &ui10BoldFont);

EpdFont ui12RegularFont(&ubuntu_12_regular);
EpdFont ui12BoldFont(&ubuntu_12_bold);
EpdFontFamily ui12FontFamily(12, &ui12RegularFont, &ui12BoldFont);

// Definitions for SilentRestart.h. RTC_NOINIT survives ESP.restart() but not power loss.
RTC_NOINIT_ATTR uint32_t silentRebootMagic;
RTC_NOINIT_ATTR uint32_t silentRebootTarget;
RTC_NOINIT_ATTR uint32_t silentRebootPayload;
constexpr uint32_t SILENT_REBOOT_MAGIC = 0xC1EAB007;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME = 0;
constexpr uint32_t SILENT_REBOOT_TARGET_READER = 1;
constexpr uint32_t SILENT_REBOOT_TARGET_SETTINGS = 2;
constexpr uint32_t SILENT_REBOOT_TARGET_JOIN_NETWORK = 3;
// USB Drive starts from a restart of its own: nothing else has run (no Wi-Fi, no earbud radio, no USB host), so the
// USB port and the memory are as at power-on (5i; before, Wi-Fi left on sent it back to Home, and a started USB host
// refused it).
constexpr uint32_t SILENT_REBOOT_TARGET_USB_DRIVE = 4;
constexpr uint32_t SILENT_REBOOT_TARGET_MAX = SILENT_REBOOT_TARGET_USB_DRIVE;
constexpr uint32_t SILENT_REBOOT_LIGHT_ON = 1U << 0;
constexpr uint32_t SILENT_REBOOT_SUPPRESS_POWER = 1U << 1;

// How the device is coming back to life, resolved once at boot. Both resume
// flows suppress the splash and leave the panel holding its pre-boot frame; a
// plain boot shows the splash. See setup() for the resolution.
enum class BootResume : uint8_t {
  Splash,          // cold boot, flash, panic, or plain reboot
  Silent,          // heap-defrag ESP.restart() (RTC flag; lost on power loss)
  SplashlessWake,  // wake from deep sleep with the splash suppressed by the SD flag
};

// Latched true once enterDeepSleep() commits to sleeping, before it tears down
// the current activity. WiFi activities call silentRestart() in onExit() to
// clear heap fragmentation on the way out, but deep sleep is a full chip reset
// on wake and already clears the heap, so rebooting here would just power the
// device back up against the user's sleep gesture. Never cleared:
// startDeepSleep() does not return, so a set latch only ends at the wakeup reset.
static bool deepSleepInProgress = false;
static unsigned long lastInputTime = 0;

// Screens that block auto-sleep can hold one static image for as long as they
// run. Once input stops, power the panel down as sleep does; the next paint wakes it.
// The EEGO A4 does this on every screen, as its stock firmware does: its panel
// fuzzes and shows earlier screens when left powered. Its driver times the
// power-off itself, 500 ms after the last refresh, whatever the input does.
static void idleDisplayWhileAwake() {
  if (!BoardConfig::isEegoA4() && (!activityManager.preventAutoSleep() || millis() - lastInputTime < 30000)) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (lock.ownsLock()) display.controllerIdle();
}

// A silent restart is internal maintenance, so the light must come back exactly
// as the user left it. SETTINGS.frontlightOn is the saved preference and
// legitimately diverges from the live state (a wake with Restore Light on Wake
// off leaves the light off while the saved "was on" preference is kept), so
// carry the live state across the reboot instead of re-deriving it from
// settings. Cleared with the magic in setup().
static void armSilentReboot(const uint32_t target) {
  silentRebootTarget = target;
  silentRebootPayload = Frontlight.isOn() ? SILENT_REBOOT_LIGHT_ON : 0;
  if (mappedInputManager.suppressPowerAfterRestart()) silentRebootPayload |= SILENT_REBOOT_SUPPRESS_POWER;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
}

// Returns instead of rebooting when sleep supersedes the reboot; callers keep
// running in that case.
static void silentRestartTo(const uint32_t target, const char* targetName, const bool popup = true) {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
#if CROSSFADE_AUDIO
  background::shutdown();
#endif
  armSilentReboot(target);
  LOG_DBG("MAIN", "Silent restart (target=%s)", targetName);
  // E-ink retains the previous frame until the target's first paint lands
  // (~2-3s). Without an overlay, users don't see the reboot and fire input
  // through to the new activity. On Home, Select on the default
  // selectorIndex=0 opens the most-recent book, looking like a trampoline back
  // to the reader they just exited.
  // popup false: the screen already says it is busy (Home's tiles read "Updating"), and stays as it is.
  if (popup) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void silentRestart() {
#if CROSSFADE_AUDIO
  // 6o: a Wi-Fi screen is being left. Its record brings the device back to where it was opened from, and plays on
  // what it paused (network/NetSession.h, "Wi-Fi pages").
  if (!deepSleepInProgress) net::holdBeforeRestart();
#endif
  silentRestartTo(SILENT_REBOOT_TARGET_HOME, "home");
}

void silentRestartQuiet() { silentRestartTo(SILENT_REBOOT_TARGET_HOME, "home, no popup", false); }

// 6o: these two go to a place of their own; what a Wi-Fi screen paused is carried along and played on.
void silentRestartToReader() {
#if CROSSFADE_AUDIO
  if (!deepSleepInProgress) net::holdBeforeTargetRestart();
#endif
  silentRestartTo(SILENT_REBOOT_TARGET_READER, "reader");
}

void silentRestartToSettings() {
#if CROSSFADE_AUDIO
  if (!deepSleepInProgress) net::holdBeforeTargetRestart();
#endif
  silentRestartTo(SILENT_REBOOT_TARGET_SETTINGS, "settings");
}

void silentRestartToUsbDrive() { silentRestartTo(SILENT_REBOOT_TARGET_USB_DRIVE, "usb-drive"); }

void silentRestartToJoinNetwork() {
  if (deepSleepInProgress) return;
#if FREEINK_CAP_TOUCH
  // A software reset would cycle touch/frontlight rails; those boards proceed
  // into Join Network without the fresh-heap reboot (return, don't stop WiFi —
  // this runs on the way *in*, unlike the exit-time silentRestart()).
  if (BoardConfig::hasTouch()) return;
#endif
  armSilentReboot(SILENT_REBOOT_TARGET_JOIN_NETWORK);
  LOG_DBG("MAIN", "Silent restart (target=join-network)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void restartToHomeAfterStorageHandoff() {
  if (deepSleepInProgress) return;  // sleeping supersedes the storage handoff reboot
  armSilentReboot(SILENT_REBOOT_TARGET_HOME);
  LOG_DBG("MAIN", "Restart after storage handoff (target=home)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  handoffUsbOtgToSerialJtag();
  ESP.restart();
}

void toggleFrontlight() {
  if (!Frontlight.present()) return;
  const bool lightOn = !Frontlight.isOn();
  Frontlight.setOn(lightOn);
  SETTINGS.frontlightOn = lightOn ? 1 : 0;
  SETTINGS.saveToFile();
  LOG_INF("LIGHT", "Frontlight toggled %s", lightOn ? "on" : "off");
}

// Applies the slide switch's position to the bound function at boot, on each
// change, and when its binding changes; the physical position stays the source
// of truth, as on stock.
// adoptOnly: take the position as already applied, and change nothing. For the start after a quiet restart, which
// brings the light back as it was: with the light switched on from the screen and the slide switch in its off
// position, applying the position here turned the light off again (5h: a dark screen after a Wi-Fi restart).
void handleSlideSwitch(const bool adoptOnly = false) {
  static int appliedAction = -1;
  static int appliedOn = -1;
  if (!gpio.hasToggleSwitch()) return;
  if (adoptOnly) {
    appliedAction = SETTINGS.slideSwitchAction;
    appliedOn = static_cast<int>(gpio.isToggleSwitchOn());
    return;
  }
  // Compare the position, not the change edge: transfer loops poll input and
  // clear the edge before this runs.
  const bool on = gpio.isToggleSwitchOn();
  if (appliedAction == SETTINGS.slideSwitchAction && appliedOn == static_cast<int>(on)) return;
  appliedAction = SETTINGS.slideSwitchAction;
  appliedOn = on;
  switch (SETTINGS.slideSwitchAction) {
    case CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE:
      if ((SETTINGS.screenInverted != 0) == on) return;
      SETTINGS.screenInverted = on ? 1 : 0;
      break;
    case CrossPointSettings::SLIDE_SWITCH_TOUCH_CONTROLS:
      if ((SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) == on) return;
      SETTINGS.touchReaderControls = on ? CrossPointSettings::TOUCH_READER_ON : CrossPointSettings::TOUCH_READER_OFF;
      break;
    default:
      // Also compare the saved state: setup() lit the light from the switch
      // without updating it.
      if (!Frontlight.present() || (Frontlight.isOn() == on && (SETTINGS.frontlightOn != 0) == on)) return;
      Frontlight.setOn(on);
      SETTINGS.frontlightOn = on ? 1 : 0;
      break;
  }
  SETTINGS.saveToFile();
  activityManager.requestUpdate();
  LOG_INF("SWITCH", "Slide switch %s", on ? "on" : "off");
}

// Bluetooth page turner (lib/BlePageTurner): what the module may ask of this firmware. The module
// owns the radio; loop() tells it what is on screen, and the screen changes and sleep ask it to stop.
namespace pageturner {
std::atomic<bool> holdsCpu{false};

bleturner::Heap heap() {
  const auto h = HalMemory::getInternalHeap();
  return {h.freeBytes, h.largestBlockBytes};
}

// Runs on the radio's start task. Only TRIES the render lock: the render task can hold it through a
// chapter build that is waiting for this very radio.
bool releaseCaches() {
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return false;
  fontCacheManager.releaseSdFontCaches();
  return true;
}

bool deliver(const bleturner::Action action) {
  switch (action) {
    case bleturner::Action::NextPage:
      return activityManager.remoteTurn(true, false);
    case bleturner::Action::PrevPage:
      return activityManager.remoteTurn(false, false);
    case bleturner::Action::NextChapter:
      return activityManager.remoteTurn(true, true);
    case bleturner::Action::PrevChapter:
      return activityManager.remoteTurn(false, true);
    case bleturner::Action::Confirm:
      return activityManager.remoteClick(RemoteButton::Confirm);
    case bleturner::Action::Back:
      return activityManager.remoteClick(RemoteButton::Back);
    case bleturner::Action::ReaderMenu:
      return activityManager.remoteShortcut(true);
    case bleturner::Action::SaveQuote:
      return activityManager.remoteShortcut(false);
    case bleturner::Action::None:
      return false;
  }
  return false;
}

bool yieldForRadio() { return true; }        // the reader keeps no parser alive between pages
bool fileTransferActive() { return false; }  // file transfer is a screen of its own: the radio is off there
void restartIntoBook() { silentRestartToReader(); }

// The radio needs a steady clock while it is up or changing state.
void holdFullSpeed(const bool hold) {
  holdsCpu.store(hold);
  if (hold) powerManager.setPowerSaving(false);
}

void log(const bool error, const char* format, va_list args) {
#ifdef ENABLE_SERIAL_LOG
  if (!error && LOG_LEVEL < 1) return;
  char line[160];
  vsnprintf(line, sizeof(line), format, args);
  logPrintf(error ? "ERR" : "INF", "BLE", "%s", line);
#else
  (void)error;
  (void)format;
  (void)args;
#endif
}

const bleturner::Host host{heap,          releaseCaches, deliver, yieldForRadio, fileTransferActive, restartIntoBook,
                           holdFullSpeed, log,           nullptr};
}  // namespace pageturner

constexpr char SLEEP_FRAME_FILE[] = "/.crosspoint/sleep_frame.bin";

static void saveSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForWrite("SLP", SLEEP_FRAME_FILE, file)) return;
  file.write(renderer.getFrameBuffer(), renderer.getBufferSize());
  file.close();
}

static bool loadSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForRead("SLP", SLEEP_FRAME_FILE, file)) return false;
  const size_t bufferSize = display.getBufferSize();
  const size_t bytesRead = file.read(display.getFrameBuffer(), bufferSize);
  file.close();
  if (bytesRead != bufferSize) {
    Storage.remove(SLEEP_FRAME_FILE);
    return false;
  }
  Storage.remove(SLEEP_FRAME_FILE);
  return true;
}

// Set while a sleep is in progress once its WiFi join has failed.
static bool sleepJoinFailed = false;

// The saved networks to try at sleep, best first, at most two. One saved
// network is tried directly. With several, a scan finds which are in range:
// the last-used one comes first, then the strongest. The scan costs a few
// seconds but avoids waiting out the join deadline on a network that is not there.
static std::vector<WifiCredential> pickSleepNetworks() {
  std::vector<WifiCredential> picked;
  if (WIFI_STORE.getCredentialCount() <= 1) {
    if (auto only = WIFI_STORE.getCredentialAt(0)) picked.push_back(std::move(*only));
    return picked;
  }
  const std::string last = WIFI_STORE.getLastConnectedSsid();
  std::vector<std::pair<int32_t, WifiCredential>> inRange;
  const int16_t found = WiFi.scanNetworks();
  for (int16_t i = 0; i < found; i++) {
    auto cred = WIFI_STORE.findCredential(WiFi.SSID(i).c_str());
    if (!cred) continue;
    // A network can be listed once per access point; keep its strongest entry.
    const int32_t rssi = cred->ssid == last ? INT32_MAX : WiFi.RSSI(i);
    const auto same = std::find_if(inRange.begin(), inRange.end(),
                                   [&](const auto& entry) { return entry.second.ssid == cred->ssid; });
    if (same == inRange.end()) {
      inRange.emplace_back(rssi, std::move(*cred));
    } else if (rssi > same->first) {
      same->first = rssi;
    }
  }
  WiFi.scanDelete();
  for (size_t i = 0; i < inRange.size() && i < 2; i++) {
    const auto best = std::max_element(inRange.begin(), inRange.end(),
                                       [](const auto& a, const auto& b) { return a.first < b.first; });
    picked.push_back(std::move(best->second));
    best->first = INT32_MIN;  // taken
  }
  return picked;
}

// Joins a saved network for work done on the way into sleep.
// Bounded by a 10-second deadline per network, two networks at most, and
// skipped below 20% battery; every reason
// for not connecting is logged, because sleep itself never reports a failure.
static bool joinWifiForSleep(const bool showPopup) {
  if (WiFi.status() == WL_CONNECTED) return true;
  // Plugin delivery and book sync both call this; a failed join is not repeated in the same sleep.
  if (sleepJoinFailed) return false;
  sleepJoinFailed = true;
  // A failed reading is not a low battery: only a known low level skips the join.
  uint16_t battery = 0;
  if (!powerManager.readBatteryPercentage(battery)) {
    LOG_INF("SLP", "Battery level unreadable; joining WiFi anyway");
  } else if (battery < 20) {
    LOG_INF("SLP", "Sleep WiFi join skipped: battery %u%% is below 20%%", battery);
    return false;
  }
  // Sleep can be the first WiFi use since boot or deep-sleep wake.
  WIFI_STORE.loadFromFile();
  if (showPopup) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  if (!net::wifiMayStart()) {  // 6n
    LOG_INF("SLP", "Sleep WiFi join skipped: too little internal memory");
    return false;
  }
  WiFi.mode(WIFI_STA);
  const std::vector<WifiCredential> networks = pickSleepNetworks();
  if (networks.empty()) {
    LOG_INF("SLP", "Sleep WiFi join skipped: no saved network in range");
    return false;
  }
  // A network can be in range and still refuse the join (changed password, weak
  // signal), so a second saved network gets one attempt.
  // Same preparation as the WiFi screen's connect: no SDK-stored network, a
  // clean station state after the scan, and the strongest access point of a
  // network that has several.
  WiFi.persistent(false);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  for (const WifiCredential& network : networks) {
    LOG_INF("SLP", "Joining %s", network.ssid.c_str());
    WiFi.disconnect(true, true);
    delay(100);
#if CROSSFADE_AUDIO
    net::applyWifiHostname();  // as the Wi-Fi screen's join: the router lists CrossFade-Reader-<MAC>
#endif
    WiFi.begin(network.ssid.c_str(), network.password.c_str());
    const unsigned long joinDeadline = millis() + 10000;
    while (WiFi.status() != WL_CONNECTED && millis() < joinDeadline) {
      delay(100);
    }
    if (WiFi.status() == WL_CONNECTED) break;
    LOG_INF("SLP", "Join of %s timed out (status %d)", network.ssid.c_str(), static_cast<int>(WiFi.status()));
  }
  if (WiFi.status() != WL_CONNECTED) return false;
  // Modem sleep can stall requests for seconds; the radio is torn down right after this work.
  WiFi.setSleep(false);
  trustedtime::startSync();  // snap the clock floor while the network is up
  sleepJoinFailed = false;
  return true;
}

// Plugin-event delivery on the way into deep sleep. sleep.enter is delivered
// now — over the live connection, or by bringing WiFi up when a plugin
// subscribes (e.g. fetching a fresh /sleep.bmp so THIS sleep shows it — the
// drain runs before goToSleep() renders the sleep screen). The connect path
// is bounded (join deadline + drain event budget), skipped on low battery,
// and sleep is never blocked on the network: a failed join or delivery just
// sleeps with the previous image and the queued events retry on the next
// drain (at-least-once). The caller's WiFi shutdown tears the radio down
// either way. Deferrable events already queued (reader.exit) ride along in
// the same drain.
static void deliverSleepPluginEvents(const bool allowNetwork) {
  // Activity-owned state must be queued before sleep.enter and before this
  // same-sleep drain. The hook is idempotent with ordinary activity teardown.
  activityManager.prepareForSleep();

  // Sleeping straight out of a book is the common flow, but the reader's own
  // reader.exit only fires later, inside goToSleep() — after this drain. Carry
  // the book and progress on sleep.enter itself so a sync handler bound to it
  // pushes current progress on THIS connection, not the next one.
  pluginevents::Var vars[3];
  size_t varCount = 0;
  char percent[8];
  char endPercent[8];
  const ScreenshotInfo info = activityManager.getScreenshotInfo();
  if (info.readerType != ScreenshotInfo::ReaderType::None && !APP_STATE.openEpubPath.empty()) {
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    vars[varCount++] = {"book", APP_STATE.openEpubPath.c_str()};
    vars[varCount++] = {"percent", percent};
    vars[varCount++] = {"end_percent", endPercent};
  }
  pluginevents::emit(pluginevents::Event::SleepEnter, vars, varCount);
  if (!allowNetwork) {
    LOG_INF("SLP", "Sleep events not delivered: network not allowed");
    return;
  }
  if (WiFi.status() == WL_CONNECTED) {
    pluginevents::drain(&renderer);
    return;
  }
  // Any connect-flagged queued event justifies the join, not only
  // sleep.enter: reader.session is queued while reading and delivered on this
  // same sleep, and a progress-sync plugin usually subscribes to it alone.
  if (!pluginevents::wantsConnectAny()) {
    LOG_INF("SLP", "Sleep events not delivered: no queued event asks for a connection");
    return;
  }
  if (joinWifiForSleep(true)) pluginevents::drain(&renderer);
}

// Sync On Sleep: syncs the book the reader was showing. Runs after the sleep
// screen is up, so the reader's memory is free and nothing is drawn afterwards.
static void syncBookOnSleep(const bool allowNetwork) {
  if (!syncEngine::sleepSyncPending()) return;
  if (!allowNetwork) {
    LOG_INF("SLP", "Sync on sleep skipped: network not allowed");
    return;
  }
#if FREEINK_DEVICE_PICCO
  // The USB charge strip redraws from the framebuffer, which the sync borrows.
  if (gpio.isUsbConnected()) {
    LOG_INF("SLP", "Sync on sleep skipped on USB power");
    return;
  }
#endif
  if (!joinWifiForSleep(false)) return;
  {
    RenderLock lock;
    GfxRenderer::FrameBufferLoan loan(renderer);
    if (!syncEngine::prepareSleepSync()) return;
  }
  // Other boards run the network without the render lock, as the manual sync does.
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  RenderLock lock;
  GfxRenderer::FrameBufferLoan loan(renderer);
#endif
  syncEngine::syncOnSleep();
}

#if FREEINK_DEVICE_PICCO
// Charge strip along the bottom of the retained sleep screen.
static void drawSleepChargeStrip(const bool charging, const uint16_t percent) {
  RenderLock lock;
  const int h = renderer.getLineHeight(SMALL_FONT_ID) + 12;
  const int y = renderer.getScreenHeight() - h;
  renderer.fillRect(0, y, renderer.getScreenWidth(), h, false);
  char text[48];
  snprintf(text, sizeof(text), "%s  %u%%", charging ? tr(STR_CHARGING) : tr(STR_CHARGED), percent);
  renderer.drawCenteredText(SMALL_FONT_ID, y + 6, text);
  if (!renderer.displayRetainedGrayscaleOverlay(0, y, renderer.getScreenWidth(), h)) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

// Shows the charge strip while the power HAL holds sleep on USB power, and
// removes it again if USB goes away. Returns true when the power button ended
// the hold.
static bool holdSleepWhileUsbPowered() {
  if (!gpio.isUsbConnected()) return false;
  // Keep the sleep frame so unplugging can remove the strip. 48 KB of PSRAM,
  // freed when the hold ends.
  const size_t frameSize = renderer.getBufferSize();
  auto* const sleepFrame = static_cast<uint8_t*>(heap_caps_malloc(frameSize, MALLOC_CAP_SPIRAM));
  if (sleepFrame) memcpy(sleepFrame, renderer.getFrameBuffer(), frameSize);
  const bool buttonPressed = powerManager.holdWhileUsbPowered(gpio, drawSleepChargeStrip);
  if (!buttonPressed) {
    RenderLock lock;
    if (sleepFrame) memcpy(renderer.getFrameBuffer(), sleepFrame, frameSize);
    const int h = renderer.getLineHeight(SMALL_FONT_ID) + 12;
    const int y = renderer.getScreenHeight() - h;
    if (!renderer.displayRetainedGrayscaleOverlay(0, y, renderer.getScreenWidth(), h, true) && sleepFrame) {
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    }
  }
  heap_caps_free(sleepFrame);
  return buttonPressed;
}
#endif

#if CROSSFADE_AUDIO
// 6n: the tiles sleep screen with a clock. The full sleep cannot redraw (waking from it is a restart), so the reader
// light-sleeps instead, a minute at a time, as it already does on USB power; each minute the screen is drawn again.
namespace crossfade::sleephub {
bool ticks() {
  if (!selected() || !HalPowerManager::hasTimedSleep()) return false;
  return gpio.isUsbConnected() || powerManager.getBatteryPercentage() >= kTickMinBattery;
}
}  // namespace crossfade::sleephub

// The tiles' data while the reader sleeps: the arrivals every quarter of an hour, everything else of Weather, the
// calendars and the reading with them on the hour. Its own short Wi-Fi join (as the work on the way into sleep
// does it: nothing plays here, the earbud link is down, and the wake that ends this sleep is a restart anyway).
// Skipped when nothing set up would be fetched, and under 20% on battery (joinWifiForSleep()). Podcasts are not
// fetched here.
static void refreshTilesData(const bool all) {
  const uint8_t what = all ? cf::cosmos::kFetchAll : cf::cosmos::kFetchArrivals;
  cf::cosmos::load();
  if (!cf::cosmos::wantsNetwork(what)) return;
  const uint32_t t0 = millis();
  sleepJoinFailed = false;
  const bool joined = joinWifiForSleep(false);
  int result = -1;
  if (joined) result = static_cast<int>(cf::cosmos::fetchConnected(what));
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  audio::log::line("tiles sleep: %s refresh, %s, result %d, %lu ms", all ? "hourly" : "arrivals",
                   joined ? "joined" : "no Wi-Fi", result, static_cast<unsigned long>(millis() - t0));
}

// Holds the sleep while the tiles screen ticks. True: the power button ended it (still down; the caller's full
// sleep wakes straight back up through the usual power-button path). False: the battery ran low; the screen was
// drawn once more without its clock and the full sleep follows.
static bool holdTilesSleep() {
  namespace hub = crossfade::sleephub;
  const uint32_t startedMs = millis();
  const unsigned startedPct = powerManager.getBatteryPercentage();
  uint32_t minutes = 0;
  bool first = true;
  for (;;) {
    // To just past the next minute; a clock that is not set still ticks once a minute.
    const time_t now = time(nullptr);
    const uint64_t us = (60 - static_cast<uint64_t>(now % 60)) * 1000000ULL + 300000ULL;
    if (powerManager.lightSleepFor(us, first)) {
      audio::log::line("tiles sleep: power button after %lu min; battery %u%% -> %u%%%s", static_cast<unsigned long>(minutes),
                       startedPct, static_cast<unsigned>(powerManager.getBatteryPercentage()),
                       gpio.isUsbConnected() ? " (USB power)" : "");
      audio::log::flush();
      return true;
    }
    first = false;
    minutes++;
    const bool go = hub::ticks();
    {
      RenderLock lock;
      display.setInverted(false);
      // A clean refresh every half hour against ghosting, and for the last frame. Not when a tile changed: a
      // transit tile's next departures change every minute or two at a busy stop, and each one flashed the screen.
      const bool clean = !go || minutes % 30 == 0;
      hub::draw(renderer, hub::layoutSetting(), false, go);
      renderer.displayBuffer(clean ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
      display.controllerIdle();  // the panel powered down until the next minute
    }
    if (go && minutes % 15 == 0) refreshTilesData(minutes % 60 == 0);  // the next minute's draw shows it
    // The cost of the minute redraw, for the record: a line every quarter of an hour.
    if (minutes % 15 == 0 || !go) {
      audio::log::line("tiles sleep: %lu min, awake %lu ms in all; battery %u%% -> %u%%%s%s", static_cast<unsigned long>(minutes),
                       static_cast<unsigned long>(millis() - startedMs), startedPct,
                       static_cast<unsigned>(powerManager.getBatteryPercentage()), gpio.isUsbConnected() ? " (USB power)" : "",
                       go ? "" : "; low battery, full sleep");
      audio::log::flush();  // nothing else writes the log out while the reader sleeps
    }
    if (!go) return false;
  }
}

// Set while the screen sleep hands over to the full sleep (it ended): no second screen sleep.
static bool audioFullSleepForced = false;
// The screen sleep just woke: the auto-sleep counts start again from now (no input reached them meanwhile).
static bool audioJustWoke = false;
#endif

// Enter deep sleep mode
void enterDeepSleep(bool fromTimeout = false) {
#if CROSSFADE_AUDIO
  // Sound playing: the screen sleeps and the sound goes on (apps/AudioSleep.h). It hands over to this full sleep
  // once the sound has stopped or the sleep timer has run out.
  if (!audioFullSleepForced && apps::audio_sleep::wanted()) {
    apps::audio_sleep::enter(fromTimeout);
    return;
  }
#endif
  HalPowerManager::Lock powerLock;  // Ensure we are at normal CPU frequency for sleep preparation
#if CROSSFADE_AUDIO
  background::shutdown();
#endif
#if CROSSFADE_AUDIO
  // After a screen sleep the screen in front is its blank one: keep what it saved about the reader.
  if (!audioFullSleepForced)
#endif
    APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();

  // Light off first: plugin delivery and Sync On Sleep below can hold the device
  // awake for a long time. SETTINGS.frontlightOn keeps the preference for wake.
  Frontlight.setOn(false);

  // Sleep may end in a power-off (battery death, latch); persist the clock
  // floor now so a later cold boot resumes from it.
  trustedtime::note();

  // Stop Bluetooth before plugin delivery can start WiFi; a timeout defers delivery.
  deepSleepInProgress = true;
  const bool bluetoothStopped = bleturner::beforeSleep(2000);
  if (!bluetoothStopped) LOG_ERR("SLP", "Bluetooth did not stop; deferring sleep-event delivery");
  sleepJoinFailed = false;
  deliverSleepPluginEvents(bluetoothStopped);

  const bool isQuickResumeSleep =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);
  // Every sleep mode leaves a complete retained frame on the e-ink panel. Keep
  // it visible until the first useful reader or home paint replaces it.
  APP_STATE.showBootScreen = false;

  APP_STATE.saveToFile();

  activityManager.goToSleep(fromTimeout);

  if (isQuickResumeSleep) {
    saveSleepFrameBuffer();
  } else if (Storage.exists(SLEEP_FRAME_FILE)) {
    // A stale Quick Resume frame must not replace the selected sleep screen during wake.
    Storage.remove(SLEEP_FRAME_FILE);
  }

  syncBookOnSleep(bluetoothStopped);

  // Tear down WiFi so the modem power domain isn't held alive across deep sleep.
  // Wake from deep sleep is effectively a chip reset, so no state needs to survive.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }

  bool wakeOnHeldButton = false;
  bool tiltAsleep = false;
#if CROSSFADE_AUDIO
  const bool tilesTick = crossfade::sleephub::ticks();
#else
  const bool tilesTick = false;
#endif
  if (tilesTick) {
#if CROSSFADE_AUDIO
    // The tilt sensor is not needed while the tiles screen ticks, and that can last for hours.
    halTiltSensor.deepSleep();
    tiltAsleep = true;
    wakeOnHeldButton = holdTilesSleep();
#endif
  } else {
#if FREEINK_DEVICE_PICCO
    wakeOnHeldButton = holdSleepWhileUsbPowered();
#endif
  }

  if (!tiltAsleep) halTiltSensor.deepSleep();
  display.deepSleep();
  Storage.prepareForDeepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  powerManager.startDeepSleep(gpio, wakeOnHeldButton);
}

void setupDisplayAndFonts(bool seamless = false) {
#if !FREEINK_MCU_C3
  // C3 resolves its controller in HalGPIO::begin() before SPI claims the
  // display pins. X4 Pro skips that C3-only path, so probe here before
  // display.begin() selects and initializes its panel driver.
  static bool controllerResolved = false;
  if (!controllerResolved) {
    controllerResolved = true;
    if (freeink::applyXteinkDisplayController()) {
      LOG_DBG("MAIN", "Panel controller: UltraChip UC81xx variant detected");
    }
  }
#endif

  display.begin(seamless);
  renderer.begin();
  // 7a-24: the device secret (NVS) read, or made, here on the main task: the render task's stack is in PSRAM
  // (ActivityManager.cpp), where an NVS read or write (the flash cache off) must not happen, and a protected book's
  // cover drawn there would otherwise ask for it first. Kept in RAM from now on (DeviceSecret.cpp).
  {
    uint8_t secret[32];
    deviceSecret(secret);
    memset(secret, 0, sizeof(secret));
  }
#if CROSSFADE_AUDIO_LE
  // rc2: the remembered earbuds (NVS) read here as well, for the same reason. The link reads them at its first
  // status() before its task runs, and Settings' Audio row and Settings > Audio ask that on the render task (rc1: the
  // crash on opening Settings after a wake). Read once per start-up; every later status() answers from RAM.
  if (audio::LeLink* link = audio::defaultLeLink()) {
    audio::LeLinkStatus st;
    link->status(st);
  }
#endif
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");
  memcensus::step("screen, renderer, activity manager");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  // 8a: what the reading font lacks comes from the reader's fallback font at the same size (nothing is loaded until a
  // page needs it; none without vector fonts).
  notosans14FontFamily.setReaderFallback(readerfallback::family(14));
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
#ifndef OMIT_FONTS
  notosans12FontFamily.setReaderFallback(readerfallback::family(12));
  notosans16FontFamily.setReaderFallback(readerfallback::family(16));
  notosans18FontFamily.setReaderFallback(readerfallback::family(18));
  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
#endif  // OMIT_FONTS
  renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
  renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
  renderer.insertFont(SMALL_FONT_ID, smallFontFamily);
#if CROSSFADE_AUDIO
  cf::registerFonts(renderer, &smallFontFamily, &ui10FontFamily, &ui12FontFamily);
  cf::installGreys(renderer);
#endif

  sdFontSystem.begin(renderer, smallFontFamily, ui10FontFamily, ui12FontFamily);

  LOG_DBG("MAIN", "Fonts setup");
  memcensus::step("fonts");
}

#if CF_CARD_INSTALLER && CF_TEST_TOOLS
void startConsoleUpdate(const char* words) {
  cardupdate::ConsoleRequest request;
  if (!cardupdate::parseConsole(words, request)) {
    logSerial.printf(
        "[CARDUPD] CMD:UPDATE URL <http(s) address> [<sha256>] | CMD:UPDATE FILE </path/on/card> [<sha256>]\n");
    return;
  }
  if (!cardupdate::possible()) {
    logSerial.printf("[CARDUPD] this reader cannot update by way of the card (app slot, factory slot or installer)\n");
    return;
  }
  cardupdate::Source source;
  (request.fromCard ? source.cardPath : source.url) = request.where;
  source.haveSha = request.haveSha;
  memcpy(source.sha, request.sha, sizeof(source.sha));
  source.version = "console";
  // The address itself is logged once, without its user and password, when the download starts (CardUpdater.cpp).
  LOG_INF("CARDUPD", "console: update from %s%s%s", request.fromCard ? "card file " : "an address",
          request.fromCard ? request.where : "", request.haveSha ? ", with its SHA-256" : "");
  activityManager.pushActivity(std::make_unique<OtaUpdateActivity>(renderer, mappedInputManager, std::move(source)));
}
#endif

void setup() {
  BoardConfig::holdPowerRails();

#ifdef ENABLE_SERIAL_LOG
#ifdef CROSSPOINT_WAIT_FOR_USB_SERIAL
  // Development builds preserve reliable early CDC logs; release builds let
  // enumeration proceed asynchronously so users do not pay this startup cost.
  delay(250);
#endif
  Serial.begin(115200);
#if LOG_SERIAL_HAS_TX_TIMEOUT
  logSerial.setTxTimeoutMs(1);  // This is a load-bearing 1. Do not modify.
#endif
#endif
#if CROSSFADE_AUDIO
  // The boot log opens with the firmware's own name and version; CrossPoint's is its base.
  LOG_INF("MAIN", "Starting CrossFade version %s", cf::about::crossfadeVersion());
  LOG_INF("MAIN", "CrossPoint base version %s", cf::about::crosspointVersion());
#endif
  memcensus::step("start of setup");  // 6t-1: [MEMSTEP] lines, development builds only (util/MemCensus.h)

  HalSystem::begin();
  // checkPanic() clears the watchdog capture marker after a successful SD
  // dump, so retain the boot classification for the later activity route.
  const bool rebootedFromPanic = HalSystem::isRebootFromPanic();

  // Read-and-clear so a panic later in setup() doesn't loop into silent reboot.
  // Bound the target range too — RTC_NOINIT memory is uninitialized on cold boot.
  const bool isSilentReboot = (silentRebootMagic == SILENT_REBOOT_MAGIC);
  const uint32_t snapshotTarget =
      (isSilentReboot && silentRebootTarget <= SILENT_REBOOT_TARGET_MAX) ? silentRebootTarget : 0;
  const bool silentRebootLightOn = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_LIGHT_ON) != 0;
  const bool suppressRestartPower = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_SUPPRESS_POWER) != 0;
  silentRebootMagic = 0;
  silentRebootTarget = 0;
  silentRebootPayload = 0;

  gpio.begin();
  powerManager.begin();
  memcensus::step("system, buttons, power");

  // Board TX-power ceiling. It can only be set once WiFi has started, so it is
  // applied on every STA/AP start rather than at each place that brings WiFi up.
  if (BoardConfig::ACTIVE.wifiMaxTxPower != 0) {
    const auto applyTxCap = [](arduino_event_id_t, arduino_event_info_t) {
      const esp_err_t err = esp_wifi_set_max_tx_power(static_cast<int8_t>(BoardConfig::ACTIVE.wifiMaxTxPower));
      if (err != ESP_OK) LOG_ERR("WIFI", "TX power cap failed: %d", err);
    };
    WiFi.onEvent(applyTxCap, ARDUINO_EVENT_WIFI_STA_START);
    WiFi.onEvent(applyTxCap, ARDUINO_EVENT_WIFI_AP_START);
  }

  const auto wakeupReason = gpio.getWakeupReason();
  // Sample the wake hold now — a click wake is released within milliseconds of
  // boot — but defer the sleep-or-boot decision until SETTINGS is loaded below:
  // click-to-wake is a setting, and an X4 battery power-off cuts all power, so
  // only SD state survives to the next boot.
  // The Metalio boots after the button is released, so it skips the check.
  const bool wakeHoldVerified = wakeupReason != HalGPIO::WakeupReason::PowerButton || BoardConfig::isMetalioEInk4() ||
                                gpio.verifyPowerButtonWakeup();
  // EEGO A4: a power-button wake needs the button held until 400 ms after boot
  // unless a click is set to wake. Sampled here, at the deadline; the decision
  // waits for SETTINGS like the one above. A released button ends the wait.
  constexpr unsigned long EEGO_WAKE_HOLD_MS = 400;
  bool eegoWakeHeld = true;
  if (BoardConfig::isEegoA4() && wakeupReason == HalGPIO::WakeupReason::PowerButton) {
    while (millis() < EEGO_WAKE_HOLD_MS && gpio.isPowerButtonPhysicallyPressed()) delay(5);
    eegoWakeHeld = gpio.isPowerButtonPhysicallyPressed();
  }

  // X4 Pro and X4 Classic both map BTN_UP to GPIO0 — an ESP32-S3 boot strap — so
  // gate recovery on the non-strap Down key (GPIO7) to avoid a stuck-in-recovery loop.
  const auto recoveryButton = (BoardConfig::isX4Pro() || BoardConfig::isX4Classic()) ? MappedInputManager::Button::Down
                                                                                     : MappedInputManager::Button::Up;
  // The Picco has no second app slot to flash into (partitions_picco.csv).
  const bool recoveryFirmwareMode = wakeupReason == HalGPIO::WakeupReason::PowerButton && !BoardConfig::isPaperMono() &&
                                    !BoardConfig::isPicco() && mappedInputManager.isPressed(recoveryButton);

  halTiltSensor.begin();
  halClock.begin();
  memcensus::step("tilt sensor, clock");

#if FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
  LOG_INF("MAIN", "Hardware detect: %s", gpio.deviceIsX3() ? "X3" : "X4");
#else
  LOG_INF("MAIN", "Device: %s", BoardConfig::ACTIVE.name);
#endif

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
  if (!Storage.begin()) {
    LOG_ERR("MAIN", "SD card initialization failed");
    setupDisplayAndFonts(isSilentReboot);
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  HalSystem::checkPanic();

  // 7a-23: the card's four content folders (the transfer pages' destinations, CrossPointWebServer.cpp), made when
  // missing so a new card shows them at first start. The apps still make theirs on use; there is no /radio.
  for (const char* dir : {"/books", "/music", "/audiobooks", "/podcasts"}) {
    if (!Storage.exists(dir)) Storage.mkdir(dir);
  }

  APP_STATE.loadFromFile();
  // 5j: the last run was reset while a book was loading: that book is not "open" (ReaderOpenGuard.h).
  if (readerOpenGuard::takeInterrupted() && !APP_STATE.openEpubPath.empty()) {
    LOG_INF("MAIN", "A reset cut a book's loading short: not reopened");
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }
  LOG_INF("STORE", "SD card: %lu MB", static_cast<unsigned long>(Storage.sdTotalBytes() / (1024ull * 1024ull)));
  // 7b: what the card installer left after an update by way of the card (network/CardUpdater.h).
  const cardupdate::BootReport cardUpdateReport = cardupdate::takeBootReport();
  memcensus::step("SD card, app state");
  const bool isSleepWake = wakeupReason == HalGPIO::WakeupReason::PowerButton;
  const bool isPersistedSleepWake = isSleepWake && !APP_STATE.showBootScreen;

  if (recoveryFirmwareMode) {
    LOG_INF("MAIN", "Recovery firmware mode (%s + POWER held at boot)",
            (BoardConfig::isX4Pro() || BoardConfig::isX4Classic()) ? "DOWN" : "UP");
  }

  SETTINGS.loadFromFile();
  // Push the saved timezone's POSIX rule into the clock (migrating the legacy
  // UTC-offset setting on first boot after the update).
  timezones::applyToClock();
  RECENT_BOOKS.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  KOREADER_STORE.loadFromFile();
  OPDS_STORE.loadFromFile();
  OPDS_TOKENS.loadFromFile();
  LCP_PASSPHRASES.loadFromFile();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  pluginevents::refreshSubscriptions();
  memcensus::step("settings and stores");
  // Seed the system clock from the battery-backed RTC: on RTC boards it is the
  // only real clock across power-off, and time() is what plugin event
  // timestamps, TLS and file dates read. Placed before trustedtime::init(),
  // whose floor restore vetoes a lagging RTC and restores the floor instead.
  struct tm rtcLocal;
  if (halClock.localTime(rtcLocal)) {
    // localTime() renders the RTC's UTC epoch under the TZ rule applied above,
    // so mktime() inverts it exactly (tm_isdst included).
    trustedtime::adopt(static_cast<int64_t>(mktime(&rtcLocal)));
    LOG_INF("CLK", "RTC clock read: %04d-%02d-%02d %02d:%02d", rtcLocal.tm_year + 1900, rtcLocal.tm_mon + 1,
            rtcLocal.tm_mday, rtcLocal.tm_hour, rtcLocal.tm_min);
  }
  // Restore the monotonic clock floor before anything reads time() (event
  // timestamps, loan-expiry checks).
  trustedtime::init();
  bleturner::begin(pageturner::host, SETTINGS.ble);
  memcensus::step("clock floor, page turner");

  switch (wakeupReason) {
    case HalGPIO::WakeupReason::PowerButton:
      // With Short Power Button Press = Sleep, a single click wakes on any
      // device; otherwise the button must still be held (ghost-wake debounce).
      // Picco: plugging in USB pulses the wake line; power on, as stock does.
      if (!wakeHoldVerified && SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::SLEEP &&
          !(FREEINK_DEVICE_PICCO && gpio.isUsbConnected())) {
        LOG_DBG("MAIN", "Power-button wake not held through verification, sleeping");
        Storage.prepareForDeepSleep();
        powerManager.startDeepSleep(gpio);
      }
      if (!eegoWakeHeld && SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::SLEEP) {
        LOG_DBG("MAIN", "Power-button wake released before %lu ms, sleeping", EEGO_WAKE_HOLD_MS);
        Storage.prepareForDeepSleep();
        powerManager.startDeepSleep(gpio);
      }
      break;
    case HalGPIO::WakeupReason::AfterUSBPower:
      // Most devices return to sleep after a USB-powered cold boot.
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
#if FREEINK_DEVICE_X4PRO || FREEINK_DEVICE_X4CLASSIC || FREEINK_DEVICE_PAPERMONO || FREEINK_DEVICE_EEGO_A4 || \
    FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_PICCO
      // X4 Pro must stay awake so USB Serial/JTAG remains available after leaving
      // USB Drive and reconnecting the cable. Paper Mono has no armable GPIO wake
      // (its button is behind the PMIC). Metalio also needs native USB available
      // after a USB-powered boot, as does the Picco. EEGO A4's post-flash reset reads as
      // POWERON (native-USB), so a flash would otherwise be misclassified as a
      // USB-power cold boot and sleep. Sleeping any of these here would strand
      // the device in a USB-replug boot loop (or sleep right after a flash).
      break;
#else
      Storage.prepareForDeepSleep();
      powerManager.startDeepSleep(gpio);
      break;
#endif
    case HalGPIO::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case HalGPIO::WakeupReason::Other:
    default:
      break;
  }

  // Restore the light only after accepting the wake, so rejected wakes stay dark.
  // Brightness and warmth are always restored. A normal wake starts with the
  // light off unless Restore Light on Wake is enabled; silent maintenance
  // reboots replay the live state captured at restart, so they neither go dark
  // nor light up against the user's wake preference. A slide switch bound to
  // the light decides it from its position instead.
  const bool restoreLightOn = isSilentReboot ? silentRebootLightOn
                              : slideSwitchOwnsLight()
                                  ? gpio.isToggleSwitchOn()
                                  : (SETTINGS.frontlightOn != 0 && SETTINGS.frontlightRestoreOnWake != 0);
  Frontlight.begin(SETTINGS.frontlightBrightness, SETTINGS.frontlightWarmth, restoreLightOn);
  memcensus::step("front light");
  // No light to toggle: drop the action so single clicks do not wait for a double click.
  if (!Frontlight.present() && SETTINGS.doublePwrBtn == CrossPointSettings::PWR_FRONTLIGHT) {
    SETTINGS.doublePwrBtn = CrossPointSettings::IGNORE;
  }

#if !CROSSFADE_AUDIO
  LOG_DBG("MAIN", "Starting CrossPoint version " CROSSPOINT_VERSION);
#endif

  // Apply a switch moved during sleep before the first paint, so the wake
  // screen does not draw in the old night mode and then repaint.
  handleSlideSwitch(/*adoptOnly=*/isSilentReboot);

  // Resolve the single boot-presentation decision. Skipping the splash also
  // skips the panel-clearing pass and the X3 initial-full-sync arming (see
  // HalDisplay::begin), so the first paint is FAST_REFRESH (~500ms) over the
  // retained frame and input dispatches against a visible UI.
  // Only a verified deep-sleep wake may use the one-shot persisted flag.
  // Otherwise a stale flag could suppress the splash on a cold boot.
  const BootResume resume = isSilentReboot         ? BootResume::Silent
                            : isPersistedSleepWake ? BootResume::SplashlessWake
                                                   : BootResume::Splash;
  bool allowFastInitialReaderRefresh = false;
  bool needsWakeRefresh = false;

  setupDisplayAndFonts(resume != BootResume::Splash);

  switch (resume) {
    case BootResume::Silent:
      // Splash skipped: the routing block below picks the target activity; the
      // panel keeps showing the pre-reboot popup until that first paint lands.
      break;
    case BootResume::SplashlessWake:
      // One-shot flag: re-arm the splash for the next ordinary boot. Save
      // before any painting so a hang in the blocking paint path can't strand
      // us in a splashless-with-no-frame loop on the next boot.
      APP_STATE.showBootScreen = true;
      APP_STATE.saveToFile();
      if (Storage.exists(SLEEP_FRAME_FILE) && loadSleepFrameBuffer()) {
        if (gpio.deviceIsX3()) {
          // begin() clears the X3 controller RAM, so restore the saved frame as
          // the baseline for the first reader paint without refreshing the panel.
          renderer.cleanupGrayscaleWithFrameBuffer();
          allowFastInitialReaderRefresh = true;
        }
      } else {
        // With the fading fix the X3 wake refresh is not promoted to HALF, and
        // controller RAM is white; clean the retained sleep image on the first Home paint.
        needsWakeRefresh = true;
      }
      break;
    case BootResume::Splash:
      activityManager.goToBoot();
#if CROSSFADE_AUDIO
      // A cold start: the boot screen (painted by now) stays up for its minimum time. The start-up goes on under
      // it; only the first screen's paint waits. A quiet restart and a wake from sleep show no boot screen.
      activityManager.holdPaintsUntil(millis() + cf::boot::kBootSplashMinMs);
      LOG_INF("MAIN", "Boot screen up: held for %lu ms", static_cast<unsigned long>(cf::boot::kBootSplashMinMs));
#endif
      break;
  }

  // Output polarity is resolved per render by ActivityManager (night mode
  // inverts only the reading surfaces), so nothing to restore here.

#if CROSSFADE_AUDIO
  // CrossFade 5i: the record a Wi-Fi session left before its quiet restart (network/NetSession.h) is taken and
  // cleared here, before anything acts on it. Any other kind of start-up discards it.
  net::boot(resume == BootResume::Silent && !rebootedFromPanic && !recoveryFirmwareMode);
#endif

#if FREEINK_CAP_USB_MSC
  UsbDriveActivity::reportLastExit();
#endif

  if (recoveryFirmwareMode) {
    // Skip normal home/reader routing: jump straight into the SD firmware picker.
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
  } else if (rebootedFromPanic) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (cardUpdateReport.showFailure) {
    // 7b: an update by way of the card did not install; the reader runs the firmware it had. Back goes Home.
    activityManager.replaceActivity(
        std::make_unique<OtaUpdateActivity>(renderer, mappedInputManager, cardUpdateReport));
#if CROSSFADE_AUDIO
  } else if (const net::WifiPage wifiPage = net::takeBootWifiPage(); wifiPage != net::WifiPage::None) {
    // 6o: a Wi-Fi page asked for this restart (too little memory for Wi-Fi after the earbuds): straight into it.
    switch (wifiPage) {
      case net::WifiPage::Calibre:
        activityManager.goToFileTransferAt(NetworkMode::CONNECT_CALIBRE);
        break;
      case net::WifiPage::Hotspot:
        activityManager.goToFileTransferAt(NetworkMode::CREATE_HOTSPOT);
        break;
      case net::WifiPage::PluginHub:
        activityManager.goToPlugins(net::bootShow());
        break;
      case net::WifiPage::Plugins:
        activityManager.goToPlugins();
        break;
      case net::WifiPage::Catalogs:
        activityManager.goToBrowser();
        break;
      // Settings pages: the section, which opens the row by itself (SettingsActivity::openOnEnter()).
      case net::WifiPage::FontDownload:
        SettingsActivity::openOnEnter(SettingAction::DownloadFonts);
        activityManager.goToSettings(SettingsSection::Reader);
        break;
      case net::WifiPage::FirmwareUpdate:
        SettingsActivity::openOnEnter(SettingAction::CheckForUpdates);
        activityManager.goToSettings(SettingsSection::General);
        break;
      case net::WifiPage::WifiSettings:
        SettingsActivity::openOnEnter(SettingAction::Network);
        activityManager.goToSettings(SettingsSection::Network);
        break;
      case net::WifiPage::ClockSettings:
        SettingsActivity::openOnEnter(SettingAction::ClockSettings);
        activityManager.goToSettings(SettingsSection::General);
        break;
      case net::WifiPage::KOReaderSettings:
        SettingsActivity::openOnEnter(SettingAction::KOReaderSync);
        activityManager.goToSettings(SettingsSection::Network);
        break;
      case net::WifiPage::Reader:
        if (APP_STATE.openEpubPath.empty()) {
          activityManager.goHome();
        } else {
          activityManager.goToReader(APP_STATE.openEpubPath);
        }
        break;
      default:
        activityManager.goToFileTransferAt(NetworkMode::JOIN_NETWORK);
        break;
    }
#endif
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
             !APP_STATE.openEpubPath.empty()) {
    activityManager.goToReader(APP_STATE.openEpubPath);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_JOIN_NETWORK) {
    // Rebooted on the way *into* File Transfer > Join Network for a fresh heap;
    // resume that flow directly instead of landing on home.
    activityManager.goToJoinNetwork();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_SETTINGS) {
    // Back out of the WiFi rows and the user is where they left off, not on Home.
    activityManager.goToSettings(SettingsSection::Network);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_USB_DRIVE) {
    activityManager.goToUsbDrive(/*afterRestart=*/true);
#if CROSSFADE_AUDIO
  } else if (net::bootHas() && net::bootScreen() == net::Screen::Settings) {
    // 6o: a Wi-Fi screen opened from Settings was left: back on that section.
    const uint8_t section = net::bootArg();
    activityManager.goToSettings(section < static_cast<uint8_t>(SettingsSection::End)
                                     ? static_cast<SettingsSection>(section)
                                     : SettingsSection::Network);
  } else if (net::bootHas() && net::bootScreen() == net::Screen::Library) {
    // ... or from the Library: back on it, at the place it was left.
    activityManager.goToLibrary(/*returnToPlace=*/true);
  } else if (net::bootHas() && net::bootScreen() == net::Screen::Audiobooks) {
    // 7a-21: the quiet restart when the last download finished, made in Audiobooks: back into it.
    if (!apps::audio_apps::open("audiobooks")) activityManager.goHome();
  } else if (net::bootHas() && net::bootScreen() == net::Screen::Podcasts) {
    // A Wi-Fi session started in Podcasts: back into it, as Home's own row opens it (the app replaces the screen;
    // its Back goes Home). The other screens are reached through Home (it opens the Weather or Calendar page).
    if (!apps::audio_apps::open("podcasts")) activityManager.goHome();
#endif
  } else if (resume == BootResume::Silent) {
    // target == home (or reader with no open book): land on home — don't fall
    // through to the sleep-wake "resume reader" logic, which fires on stale
    // openEpubPath + lastSleepFromReader from a prior session.
    activityManager.goHome();
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             mappedInputManager.isPressed(MappedInputManager::Button::Back) || APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    activityManager.goHome(HomeMenuItem::NONE, needsWakeRefresh);
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path, allowFastInitialReaderRefresh);
  }

  if (resume == BootResume::Silent) {
    // Wait for the first paint before dispatching input. A boot-time
    // confirm edge could otherwise open the most recent book before Home is visible.
    activityManager.requestUpdateAndWait();
    // Absorb any button held at this point into currentState as a non-edge:
    // two gpio.update() calls separated by > InputManager's 5ms debounce
    // transition the held bit through lastDebounceTime into currentState
    // without setting pressedEvents, so the first loop()'s own gpio.update()
    // sees state == currentState and emits nothing.
    gpio.update();
    delay(10);
    gpio.update();
  }
#if CROSSFADE_AUDIO
  // After a Wi-Fi session's restart: what was playing goes on (the play brings the earbuds back from their bonds).
  net::bootResume();
  // Or, after a restart for the earbuds with nothing to play: they are connected.
  net::bootConnectEarbuds();
#endif

  mappedInputManager.beginPowerInput(!isSilentReboot || suppressRestartPower, mappedInputManager.isPowerHeld());
  allowSleepAt = millis() + (isSilentReboot ? 0 : 2000);
  memcensus::step("end of setup (first screen chosen)");
  memcensus::brief("start-up");  // 7a-20: where the heap's blocks sit before anything has run
}

#if CF_TEST_TOOLS && !defined(SIMULATOR)
// CMD:EPDWIN <step> [x y w h [flag]]: can the panel's controller refresh just a small rectangle? A development probe
// of the Picco SE0400NQW47's 0x83 window (freeink-sdk Ssd2677Driver::debugWindowProbe), one step per command so the
// screen can be looked at and photographed in between:
//   1 baseline: the normal full-frame mode3 refresh, the rectangle inverted
//   2 window = the rectangle (flag 01 by default), only its bytes sent: it should turn back
//   3 the same (flag 00 by default): it should invert again; with flag 01 it is the white -> black test
//   4 "to black" stripes written beside the rectangle without a refresh, then a window refresh of it (flag: 1 or 0,
//     default 1): a stripe that darkens means the window does not limit what is driven
//   6 cycle: N (default 4) times a window invert then a window restore, each with the flag (default 1), timing each
//     refresh; ends restored: CMD:EPDWIN 6 [x y w h [flag [N]]]
//   5 clean-up: the init window back and a full repaint of the screen
// Coordinates are panel pixels as the controller scans them (800 x 480 landscape rows, not the screen as held), x and
// w multiples of 8. The rectangle is the one given last; at first 48 x 44 mid-panel, about one key. Every step holds
// the render lock; the rails stay on after 1-4. Other panels, and screens with gray on them, are refused.
static void epdWindowProbe(const char* args) {
  static uint16_t rect[4] = {376, 218, 48, 44};
  int v[7] = {0, rect[0], rect[1], rect[2], rect[3], -1, 4};  // flag -1: the step's default
  const int got = sscanf(args, "%d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
  if (got != 1 && got != 5 && got != 6 && got != 7) {
    logSerial.printf("[EPDWIN] usage: CMD:EPDWIN <step 1-6> [x y w h [flag 1|0 [cycles, step 6, 1-12]]]  "
                     "(flag default: step 2 = 1, step 3 = 0, step 4 = 1, step 6 = 1)\n");
    return;
  }
  if (got >= 5) {
    for (int i = 1; i <= 4; i++) {
      if (v[i] < 0 || v[i] > 2000) {
        logSerial.printf("[EPDWIN] not a rectangle: %d %d %d %d\n", v[1], v[2], v[3], v[4]);
        return;
      }
    }
    for (int i = 0; i < 4; i++) rect[i] = static_cast<uint16_t>(v[i + 1]);
  }
  freeink::PanelWindowProbe p;
  p.step = static_cast<uint8_t>(v[0] < 0 || v[0] > 255 ? 0 : v[0]);
  p.x = rect[0];
  p.y = rect[1];
  p.w = rect[2];
  p.h = rect[3];
  p.flag = v[5] < 0 ? (p.step == 3 ? 0x00 : 0x01) : (v[5] ? 0x01 : 0x00);
  p.cycles = static_cast<uint8_t>(v[6] < 1 ? 1 : v[6] > 12 ? 12 : v[6]);
  static const char* const kSteps[] = {"?", "baseline (full frame, mode3)", "window (restore)",
                                       "window (invert again)", "stripes, then window", "clean-up",
                                       "cycle (window invert + restore)"};
  logSerial.printf("[EPDWIN] step %u, %s: flag %02X, rectangle x %u y %u w %u h %u", static_cast<unsigned>(p.step),
                   kSteps[p.step <= 6 ? p.step : 0], static_cast<unsigned>(p.flag), static_cast<unsigned>(p.x),
                   static_cast<unsigned>(p.y), static_cast<unsigned>(p.w), static_cast<unsigned>(p.h));
  if (p.step == 6) logSerial.printf(", %u cycles", static_cast<unsigned>(p.cycles));
  logSerial.printf("\n");
  bool ran;
  bool repainted = false;
  unsigned long repaintMs = 0;
  {
    RenderLock lock;
    ran = display.debugWindowProbe(p);
    // Step 5: the frame the screen should show, as a full refresh that first cleans the glass (the driver was told
    // the glass is unknown), so the driver's old plane is true again.
    if (ran && p.step == 5 && display.getFrameBuffer()) {
      const unsigned long t0 = millis();
      display.displayBuffer(HalDisplay::FULL_REFRESH, true);
      repaintMs = millis() - t0;
      repainted = true;
    }
  }
  if (!ran) {
    logSerial.printf("[EPDWIN] step %u not run: %s\n", static_cast<unsigned>(p.step), p.note);
    return;
  }
  if (p.windowSent) {
    unsigned b[9];
    for (int i = 0; i < 9; i++) b[i] = p.window[i];
    logSerial.printf("[EPDWIN] 0x83 sent: %02X %02X %02X %02X %02X %02X %02X %02X %02X (x %u..%u, gates %u..%u, "
                     "flag %02X), then the init value again\n",
                     b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], (b[0] << 8) | b[1], (b[2] << 8) | b[3],
                     (b[4] << 8) | b[5], (b[6] << 8) | b[7], b[8]);
  }
  for (unsigned i = 0; i < p.stripeCount; i++) {
    logSerial.printf("[EPDWIN] stripe %u: x %u y %u w %u h %u\n", i + 1, static_cast<unsigned>(p.stripes[i][0]),
                     static_cast<unsigned>(p.stripes[i][1]), static_cast<unsigned>(p.stripes[i][2]),
                     static_cast<unsigned>(p.stripes[i][3]));
  }
  for (uint8_t i = 0; i < p.burstCount; i++) {
    logSerial.printf("[EPDWIN] data, %s: %lu bytes, pack %lu us, SPI %lu us\n", p.bursts[i].what,
                     static_cast<unsigned long>(p.bursts[i].bytes), static_cast<unsigned long>(p.bursts[i].packUs),
                     static_cast<unsigned long>(p.bursts[i].spiUs));
  }
  if (p.refreshed) {
    logSerial.printf("[EPDWIN] refresh mode3: LUT 535 bytes %lu us, power on %lu ms, BUSY %lu ms\n",
                     static_cast<unsigned long>(p.lutUs), static_cast<unsigned long>(p.powerOnMs),
                     static_cast<unsigned long>(p.busyMs));
  }
  for (uint8_t i = 0; i < p.cycleRefreshes; i++) {
    logSerial.printf("[EPDWIN] cycle refresh %u (%s): SPI %lu us, BUSY %lu ms\n", i + 1, (i & 1) ? "restore" : "invert",
                     static_cast<unsigned long>(p.cycleSpiUs[i]), static_cast<unsigned long>(p.cycleBusyMs[i]));
  }
  if (p.cycleRefreshes)
    logSerial.printf("[EPDWIN] cycle total: %u refreshes, %lu ms\n", static_cast<unsigned>(p.cycleRefreshes),
                     static_cast<unsigned long>(p.cycleTotalMs));
  if (repainted) logSerial.printf("[EPDWIN] full repaint (clean, then full): %lu ms\n", repaintMs);
  logSerial.printf("[EPDWIN] step %u done: %s\n", static_cast<unsigned>(p.step), p.note);
}
#endif

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = millis();
  static unsigned long lastMemPrint = 0;

  gpio.setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  mappedInputManager.update();

  // Bluetooth page turner, before the USB drive's early return: a card handed to USB stops the radio
  // before anything else.
  bleturner::Scene scene{};
  // Home counts only for builds whose radio may start there (the S3 profile, RadioPolicy.h).
  const bool homeShown = activityManager.isForegroundHomeShown();
  const bool remoteContext = activityManager.isRemoteReaderContext();
  scene.where = remoteContext ? bleturner::Where::Reader
                : homeShown   ? bleturner::Where::Home
                              : bleturner::Where::Elsewhere;
  scene.visit = activityManager.visit();
  scene.pageShown = homeShown || remoteContext;
  scene.storageBusy = activityManager.requiresExclusiveStorageLoop();
  scene.wifiOn = WiFi.getMode() != WIFI_MODE_NULL;
#if CROSSFADE_AUDIO_LE
  // One Bluetooth stack, two users: while the earbud link holds or wants the radio, the page turner is off (told
  // the card is busy, which stops its radio and keeps it from starting), and the link hears when it is down.
  const bool earbudsHoldRadio = leaudio::radioClaimed();
  if (earbudsHoldRadio) scene.storageBusy = true;
#endif
  const bool remoteActed = bleturner::tick(scene);
#if CROSSFADE_AUDIO_LE
  if (earbudsHoldRadio) {
    const auto turner = bleturner::status();
    leaudio::pageTurnerDown(!turner.running && !turner.starting && !turner.stopping);
  }
#endif

  if (activityManager.requiresExclusiveStorageLoop()) {
    // USB Drive handed the raw SD card to the host. Do not run screenshots,
    // sleep, shortcuts, or normal navigation while its filesystem is detached.
    activityManager.loop();
    if (gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() || remoteActed) {
      lastInputTime = millis();
    }
    idleDisplayWhileAwake();
    if (activityManager.preventAutoSleep()) {
      powerManager.setPowerSaving(false);
      delay(10);
    } else {
      // No host is active, so a slower loop is safe. The activity itself times
      // out the raw-storage handoff rather than entering deep sleep detached.
      powerManager.setPowerSaving(true);
      delay(50);
    }
    return;
  }

#if CROSSFADE_AUDIO
  // After the exclusive-storage return: services may use the SD card.
  background::tick();
  // While the screen sleeps with sound on, its own loop runs instead of the rest (input, sleep, navigation).
  switch (apps::audio_sleep::loop()) {
    case apps::audio_sleep::Pass::Asleep:
      radio::Service::get().loop();  // a station's stream is read on, and its song reaches the sleep screen
      return;
    case apps::audio_sleep::Pass::Woke:
      lastInputTime = millis();
      audioJustWoke = true;
      return;
    case apps::audio_sleep::Pass::FullSleep:
      audioFullSleepForced = true;
      enterDeepSleep(apps::audio_sleep::fromTimeout());
      audioFullSleepForced = false;
      return;
    case apps::audio_sleep::Pass::Off:
      break;
  }
#endif

  // After the exclusive-storage return: it saves settings to the SD card.
  handleSlideSwitch();
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());

  // Under the render lock, so a step never overlaps the themes' gauge reads.
  static bool gaugeCapacityPending = true;
  if (gaugeCapacityPending) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock()) gaugeCapacityPending = BatteryMonitor::loadDesignCapacity();
  }

  renderer.setFadingFix(SETTINGS.fadingFix && CrossPointSettings::fadingFixSupported());

  // The ROM console does not depend on Arduino USB CDC's connection state.
  if ((Serial || FREEINK_LOG_TRANSPORT == FREEINK_LOG_TRANSPORT_ROM_PRINTF) && millis() - lastMemPrint >= 10000) {
    const auto heap = HalMemory::getInternalHeap();
    LOG_INF("MEM", "Free: %zu bytes, Total: %zu bytes, Min Free: %zu bytes, MaxAlloc: %zu bytes", heap.freeBytes,
            heap.totalBytes, heap.minFreeBytes, heap.largestBlockBytes);
#ifdef BOARD_HAS_PSRAM
    const auto psram = HalMemory::getPsramHeap();
    LOG_INF("MEM", "PSRAM: Free: %zu bytes, Total: %zu bytes, Min Free: %zu bytes, MaxAlloc: %zu bytes",
            psram.freeBytes, psram.totalBytes, psram.minFreeBytes, psram.largestBlockBytes);
#endif
    lastMemPrint = millis();
  }

  // Handle incoming serial commands,
  // nb: we use logSerial from logging to avoid deprecation warnings
  if (logSerial.available() > 0) {
    String line = logSerial.readStringUntil('\n');
    if (line.startsWith("CMD:")) {
      String cmd = line.substring(4);
      cmd.trim();
      if (cmd == "SCREENSHOT") {
        const uint32_t bufferSize = display.getBufferSize();
        logSerial.printf("SCREENSHOT_START:%d\n", bufferSize);
        uint8_t* buf = display.getFrameBuffer();
        logSerial.write(buf, bufferSize);
        logSerial.printf("SCREENSHOT_END\n");
      }
#if CROSSFADE_AUDIO && CF_TEST_TOOLS  // test commands: development builds only (audio/AudioConfig.h)
      // CMD:GREY ONE|TWO|DITHER: how the CrossFade screens' greys are drawn, until the next restart (CfGfx.h).
      // CMD:FADE EIGHTHS|SIX|PAIRS: the Home words of the Fade theme (7a-23: EIGHTHS, the 4x4 pattern "F", by default).
      if (cmd.startsWith("FADE")) {
        using cf::home::MenuFade;
        const MenuFade fade = cmd.endsWith("EIGHTHS") ? MenuFade::Eighths
                              : cmd.endsWith("SIX")   ? MenuFade::Six
                                                      : MenuFade::Pairs;
        cf::home::setMenuFade(fade);
        logSerial.printf("[CF] Home words: %s (takes effect on the next Home drawn)\n",
                         fade == MenuFade::Eighths ? "eighths, the 4x4 pattern F"
                         : fade == MenuFade::Six   ? "six steps"
                                                   : "pairs");
      }
      if (cmd.startsWith("WIPE")) {
        cf::home::setCarouselWipe(cmd.endsWith("ON"));
        logSerial.printf("[CF] carousel wipe: %s\n", cmd.endsWith("ON") ? "on" : "off");
      }
      if (cmd.startsWith("GREY")) {
        const cf::GreyMode mode = cmd.endsWith("TWO")      ? cf::GreyMode::TwoPass
                                  : cmd.endsWith("DITHER") ? cf::GreyMode::Dither
                                                           : cf::GreyMode::OnePass;
        cf::setGreyMode(mode);
        logSerial.printf("[CF] greys: %s (takes effect on the next screen drawn)\n",
                         mode == cf::GreyMode::TwoPass ? "two passes" : mode == cf::GreyMode::Dither ? "dither" : "one pass");
      }
      // CMD:MEMMAP: tasks and internal RAM blocks, and what changed since the last one (util/MemCensus.h), 6t-1.
      if (cmd == "MEMMAP") memcensus::print();
#endif
#if CF_TEST_TOOLS && !defined(SIMULATOR)
      // CMD:EPDWIN <step> [x y w h [flag]]: the panel window probe (epdWindowProbe above).
      if (cmd.startsWith("EPDWIN")) epdWindowProbe(cmd.substring(6).c_str());
#endif
#if CF_TEST_TOOLS
      // CMD:KBD MODE stock|one|area: how the on-screen keyboard shows a key press, until restart, to compare them by
      // feel (KeyboardEntryActivity::KeyFeedback): stock = upstream CrossPoint (a full refresh at finger-down and
      // another for the letter), one = a full refresh per key at lift, area = the key at finger-down and the letter
      // at lift, each in its own small-area refresh (the default where the panel can).
      if (cmd.startsWith("KBD")) {
        String mode = cmd.substring(3);
        mode.trim();
        if (mode.startsWith("MODE")) mode = mode.substring(4);
        mode.trim();
        if (mode.equalsIgnoreCase("stock")) {
          KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::Stock);
        } else if (mode.equalsIgnoreCase("one")) {
          KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::One);
        } else if (mode.equalsIgnoreCase("area")) {
          KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::Area);
        } else {
          logSerial.printf("[KBD] usage: CMD:KBD MODE stock|one|area\n");
        }
      }
#endif
#if CF_CARD_INSTALLER && CF_TEST_TOOLS
      // CMD:UPDATE URL <address> [<sha256>] | FILE <path> [<sha256>]: an update by way of the card from anywhere,
      // whatever its version, on the update screens (network/CardUpdatePlan.h), 7b. Best started from Home.
      if (cmd.startsWith("UPDATE")) startConsoleUpdate(cmd.substring(6).c_str());
#endif
    }
#if CROSSFADE_AUDIO_LE && CF_TEST_TOOLS
    // CMD:TXPWR <dBm>: the earbud links' transmit power (9, 12, 15, 18 or 20; 0, 3, 6 too), until the next restart.
    if (line.startsWith("CMD:TXPWR")) {
      String v = line.substring(9);
      v.trim();
      const int dbm = v.toInt();
      if (!leaudio::setTxPower(dbm)) logSerial.printf("[LEA] CMD:TXPWR %s: not a level (0 3 6 9 12 15 18 20)\n", v.c_str());
    }
    // CMD:WIFITEST [<http url>] | BURST ON|OFF | STOP: 6t, a radio stream over Wi-Fi beside the earbud stream.
    if (line.startsWith("CMD:WIFITEST")) wifitest::command(line.substring(12).c_str());
    // CMD:RADIO <words>: the radio from the cable (radio/RadioConsole.h), 7a-5.
    if (line.startsWith("CMD:RADIO")) radio::console(line.substring(9).c_str());
#endif
#if CROSSFADE_AUDIO_LE && CF_TEST_TOOLS  // test sessions only: development builds (audio/AudioConfig.h)
    // "LEA <command>": the earbud link's console for test sessions (LEA ? lists the commands).
    if (line.length() >= 3 && line.substring(0, 3).equalsIgnoreCase("LEA") &&
        (line.length() == 3 || line[3] == ' ' || line[3] == '\r')) {
      String args = line.substring(3);
      args.trim();
      leaudio::consoleLine(args.c_str());
    }
#endif
  }
#if CROSSFADE_AUDIO_LE && CF_TEST_TOOLS
  wifitest::loop();  // 6t test: nothing unless CMD:WIFITEST started it
#endif
#if CROSSFADE_AUDIO
  radio::Service::get().loop();  // 7a: the station that plays (nothing while none does)
#endif

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = millis();
#if CROSSFADE_AUDIO
  if (audioJustWoke) {
    audioJustWoke = false;
    lastActivityTime = millis();
  }
#endif
  const bool userInput = gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() ||
                         halTiltSensor.hadActivity() || remoteActed || radio::consoleAwake();
  if (userInput) lastInputTime = millis();
  idleDisplayWhileAwake();
  if (userInput || activityManager.preventAutoSleep()) {
    lastActivityTime = millis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
  }

  static bool screenshotButtonsReleased = true;
  static bool screenshotComboActive = false;
  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.isPressed(HalGPIO::BTN_DOWN)) {
    mappedInputManager.resetPowerButtonInput();
    screenshotComboActive = true;
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      mappedInputManager.consumePowerGesture();
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return;
  }
  if (screenshotComboActive) {
    mappedInputManager.resetPowerButtonInput();
    if (gpio.isPressed(HalGPIO::BTN_POWER)) return;
    if (gpio.wasReleased(HalGPIO::BTN_POWER)) {
      screenshotButtonsReleased = true;
      screenshotComboActive = false;
      return;
    }
    screenshotButtonsReleased = true;
    screenshotComboActive = false;
  }

  if (mappedInputManager.wasPowerReleaseConsumed()) {
    mappedInputManager.resetPowerButtonInput();
    if (!mappedInputManager.powerSleepRequested()) return;
  }

  if (loopStartTime < allowSleepAt && BoardConfig::isPaperMono()) {
    // The PMIC wake click can arrive after setup. Drop it before it can outlast the sleep guard.
    mappedInputManager.resetPowerButtonInput();
  } else if (mappedInputManager.powerSleepClick()) {
    enterDeepSleep();
    return;
  }
  const bool powerDoubleClickEnabled =
      CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE;

  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
#if CROSSFADE_AUDIO
  // Sound playing keeps the device up (the player's background service), so auto-sleep never fired while it played.
  // No input for the auto-sleep time now starts the screen sleep: the sound goes on, the screen and light go off.
  // Not over a screen that keeps the device up for its own work (a transfer, the keyboard).
  if (sleepTimeoutMs > 0 && millis() - lastInputTime >= sleepTimeoutMs && apps::audio_sleep::wanted() &&
      !activityManager.activityPreventsAutoSleep()) {
    LOG_DBG("SLP", "Auto-sleep with sound on after %lu ms without input: screen sleep", sleepTimeoutMs);
    enterDeepSleep(true);
    return;
  }
#endif
#if CROSSFADE_AUDIO
  // 7a-20: the heap's tidy-up after the radio's Wi-Fi, at an idle moment on Home (network/NetSession.h).
  net::restartTick(activityManager.isForegroundHomeShown(), millis() - lastInputTime);
#endif
  if (sleepTimeoutMs > 0 && millis() - lastActivityTime >= sleepTimeoutMs) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterDeepSleep(true);
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // With a double-click action and SLEEP, a press still within the click window is a
  // double-click candidate — let it be released and evaluated above instead
  // of sleeping on button-down.
  const bool awaitingClickWindow = powerDoubleClickEnabled &&
                                   SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP &&
                                   gpio.getPowerButtonHeldTime() <= PowerButtonClickInput::MAX_CLICK_HOLD_MS;

  if (!awaitingClickWindow && millis() >= allowSleepAt && mappedInputManager.powerSleepRequested()) {
    // If the screenshot combination is potentially being pressed, don't sleep
    if (gpio.isPressed(HalGPIO::BTN_DOWN)) {
      return;
    }
    LOG_DBG("MAIN", "Power button held %lums, sleeping", gpio.getPowerButtonHeldTime());
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // A completed long hold stays consumed even when sleep is temporarily blocked.
  if (mappedInputManager.wasPowerReleaseConsumed()) return;

#if FREEINK_DEVICE_PAPERMONO
  // Paper Mono reports the PMIC power button as a one-tick click, so the held
  // path above cannot fire. With the default Ignore action, retain the normal
  // power-button meaning and shut down; explicit alternate bindings still win.
  if ((SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP ||
       SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::IGNORE) &&
      loopStartTime >= allowSleepAt && mappedInputManager.wasPowerSingleClick()) {
    enterDeepSleep();
    return;
  }
#endif

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::ToggleFrontlight) {
    toggleFrontlight();
  }
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::Refresh ||
      (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
       mappedInputManager.wasPowerSingleClick())) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  // Not while reading: there a repaint is a full page re-render (visible
  // flash, the AA pass re-running, and a frontlight dip under the refresh
  // load); the reader's status bar picks the charging state up on the next
  // page turn instead.
  if (gpio.wasUsbStateChanged() && !activityManager.isReaderActivity()) {
    activityManager.requestUpdate();
  }

  const unsigned long activityStartTime = millis();
  activityManager.loop();
  const unsigned long activityDuration = millis() - activityStartTime;
  // Time blocked in the activity (e.g. a synchronous download) is not idle
  // time, so it is not counted toward auto-sleep.
  lastActivityTime += activityDuration;
#if CROSSFADE_AUDIO
  lastInputTime += activityDuration;  // the screen sleep with sound on counts from input the same way
#endif

  const unsigned long loopDuration = millis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  }

  bool skipLoopDelay = false;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      // Let rendering advance without treating lock contention as idle.
      delay(10);
      return;
    }
    skipLoopDelay = activityManager.skipLoopDelay();
  }

  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (skipLoopDelay) {
    powerManager.setPowerSaving(false);  // Make sure we're at full performance when skipLoopDelay is requested
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else {
    if (millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS && !pageturner::holdsCpu.load()) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
      // Sleep in short slices and wake the poll as soon as a button contact closes.
      // InputManager commits a press only when two consecutive polls agree, so a
      // press shorter than one 50 ms sleep could land in a single sample and be lost.
      const unsigned long idleStart = millis();
      while (millis() - idleStart < 50) {
        delay(10);
        if (gpio.rawInputActive()) break;
      }
    } else {
      // Short delay to prevent tight loop while still being responsive
      delay(10);
    }
  }
}
