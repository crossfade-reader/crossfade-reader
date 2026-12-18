#include "network/NetSession.h"
#include "audio/AudioConfig.h"  // CF_TEST_TOOLS
#include "AudioSettingsActivity.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>

#include "I18nKeys.h"
#include "MappedInputManager.h"
#include "activities/util/ConfirmationActivity.h"
#include "apps/AudioApps.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "audio/AudioSettings.h"
#include "components/UITheme.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#include "audio/LeStatusLine.h"
#include "leaudio/LeAudioRadio.h"
#endif

namespace fui = freeink::ui;

namespace apps::audioui {

namespace {

enum class Row : int16_t { Output, Volume, TestSound, Earbuds, Forget, Music, AudioCheck };

// The starting volumes offered, in percent of the earphones' range.
constexpr uint8_t kVolumes[] = {10, 15, 20, 25, 30, 40};
constexpr uint8_t kVolumeCount = sizeof(kVolumes) / sizeof(kVolumes[0]);

// The entry at or just above `volume` (a saved value between two steps).
uint8_t volumeIndex(const uint8_t volume) {
  for (uint8_t i = 0; i < kVolumeCount; i++) {
    if (kVolumes[i] >= volume) return i;
  }
  return kVolumeCount - 1;
}

bool earbudsOutput() {
  return audio::Output::earbudsFor(audio::settings().output);
}

#if CROSSFADE_AUDIO_LE
// The earbud link's status in a word or two. Why it is so is in the log (the link's own reasons are not shown).
const char* lineText(const audio::LeLinkStatus& st, const audio::LeLine line) {
  switch (line) {
    case audio::LeLine::Unavailable:
      return st.lowMemory ? tr(STR_AUDIO_LE_NO_MEMORY) : tr(STR_AUDIO_LE_UNAVAILABLE);
    case audio::LeLine::NotConnected:
      return tr(STR_AUDIO_LE_NOT_CONNECTED);
    case audio::LeLine::Looking:
      return tr(STR_AUDIO_LE_LOOKING);
    case audio::LeLine::Connecting:
      return tr(STR_AUDIO_LE_CONNECTING);
    case audio::LeLine::Connected:
      return tr(STR_AUDIO_LE_CONNECTED);
    case audio::LeLine::ConnectedLeft:
      return tr(STR_AUDIO_LE_CONNECTED_LEFT);
    case audio::LeLine::ConnectedRight:
      return tr(STR_AUDIO_LE_CONNECTED_RIGHT);
    case audio::LeLine::Failed:
      return tr(STR_AUDIO_LE_FAILED);
    case audio::LeLine::WifiOff:
      return tr(STR_STATE_OFF);
    case audio::LeLine::Reconnecting:
      return tr(STR_AUDIO_LE_RECONNECTING);
    case audio::LeLine::Lost:
      return tr(STR_AUDIO_LE_LOST);
  }
  return "";
}

const char* budText(const audio::LeBudWord word) {
  switch (word) {
    case audio::LeBudWord::NotConnected:
      return tr(STR_AUDIO_LE_BUD_NONE);
    case audio::LeBudWord::Searching:
      return tr(STR_AUDIO_LE_BUD_SEARCHING);
    case audio::LeBudWord::Connecting:
      return tr(STR_AUDIO_LE_BUD_CONNECTING);
    case audio::LeBudWord::Connected:
      return tr(STR_AUDIO_LE_BUD_CONNECTED);
    case audio::LeBudWord::Playing:
      return tr(STR_AUDIO_LE_BUD_PLAYING);
    case audio::LeBudWord::NotFound:
      return tr(STR_AUDIO_LE_BUD_NOT_FOUND);
    case audio::LeBudWord::Failed:
      return tr(STR_AUDIO_LE_BUD_FAILED);
  }
  return "";
}

std::string hintText(const audio::LeLinkStatus& st, const audio::LeHint hint) {
  switch (hint) {
    case audio::LeHint::None:
      break;
    case audio::LeHint::Sides: {
      char line[96];
      snprintf(line, sizeof(line), tr(STR_AUDIO_LE_SIDES_FORMAT), budText(audio::leBudWord(st, audio::leLeftLane(st))),
               budText(audio::leBudWord(st, audio::leRightLane(st))));
      return line;
    }
    case audio::LeHint::OpenCase:
      return tr(STR_AUDIO_LE_HINT_CASE);
    case audio::LeHint::WifiStopped:
      break;  // 5i: a Wi-Fi session hands the link back by itself; nothing to say
    case audio::LeHint::LowMemory:
      return tr(STR_AUDIO_LE_HINT_MEMORY);
    case audio::LeHint::Stuck:
      return tr(STR_AUDIO_LE_HINT_STUCK);
  }
  return "";
}
#endif

}  // namespace

const char* AudioSettingsActivity::headerTitle() const { return tr(STR_AUDIO); }

void AudioSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  refresh();
  requestUpdate();
}

AudioSettingsActivity::Shown AudioSettingsActivity::read() const {
  Shown s;
  s.output = earbudsOutput() ? tr(STR_AUDIO_OUTPUT_LE) : tr(STR_AUDIO_OUTPUT_USB);
  char volume[8];
  snprintf(volume, sizeof(volume), "%u%%", kVolumes[volumeIndex(audio::settings().musicStartVolume)]);
  s.volume = volume;
#if CROSSFADE_AUDIO_LE
  if (audio::LeLink* link = audio::defaultLeLink()) {
    audio::LeLinkStatus st;
    link->status(st);
    const audio::LeLine line = audio::leStatusLine(st);
    s.earbuds = lineText(st, line);
    s.earbudsNote = hintText(st, audio::leStatusHint(st, line));
    s.earbudsAction = static_cast<int>(audio::leRowAction(line));
    s.earbudsEnabled = line != audio::LeLine::WifiOff;
  }
#endif
  return s;
}

void AudioSettingsActivity::refresh() {
  RenderLock lock(*this);
  shown = read();
  rows.clear();
  const auto add = [this](const char* label, const Row code, const char* heading = nullptr) -> fui::ListItem& {
    fui::ListItem row;
    row.label = label;
    row.actionValue = static_cast<int16_t>(code);
    row.sectionHeading = heading;
    rows.push_back(row);
    return rows.back();
  };
  rows.reserve(7);
  add(tr(STR_AUDIO_OUTPUT), Row::Output, tr(STR_AUDIO_SECTION_OUTPUT)).value = shown.output.c_str();
  add(tr(STR_AUDIO_START_VOLUME_MUSIC), Row::Volume).value = shown.volume.c_str();
#if CF_TEST_TOOLS  // a test tool: development builds only (audio/AudioConfig.h)
  add(tr(STR_AUDIO_TEST_SOUND), Row::TestSound);
#endif
#if CROSSFADE_AUDIO_LE
  {
    const auto action = static_cast<audio::LeRowAction>(shown.earbudsAction);
    auto& earbuds = add(action == audio::LeRowAction::Disconnect ? tr(STR_AUDIO_LE_DISCONNECT)
                        : action == audio::LeRowAction::Cancel   ? tr(STR_CANCEL)
                                                                 : tr(STR_CONNECT),
                        Row::Earbuds, tr(STR_AUDIO_SECTION_EARBUDS));
    earbuds.value = shown.earbuds.c_str();
    if (!shown.earbudsNote.empty()) earbuds.subtitle = shown.earbudsNote.c_str();
    earbuds.enabled = shown.earbudsEnabled;
    add(tr(STR_AUDIO_LE_FORGET), Row::Forget).enabled = shown.earbudsEnabled;
  }
#endif
  add(tr(STR_APP_MUSIC), Row::Music, tr(STR_AUDIO_SECTION_MORE));
#if CF_TEST_TOOLS  // Audio Check is a test tool: development builds only (audio/AudioConfig.h)
  add(tr(STR_APP_AUDIO_CHECK), Row::AudioCheck);
#endif
  if (nav.selected >= static_cast<int>(rows.size())) nav.selected = static_cast<int>(rows.size()) - 1;
}

void AudioSettingsActivity::loop() {
  UiListActivity::loop();
  if (optionPopup.isActive() || millis() - lastPollMs < 300) return;
  lastPollMs = millis();
  if (read() == shown) return;  // an e-ink repaint only when something shown has changed
  // The earbud link moves through several steps in a few seconds while it connects; status repaints come at most
  // every 2 s (the page turner's screen holds its own back in the same way).
  if (millis() - lastStatusRepaintMs < 2000) return;
  lastStatusRepaintMs = millis();
  refresh();
  requestUpdate();
}

bool AudioSettingsActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void AudioSettingsActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void AudioSettingsActivity::pickVolume() {
  std::vector<std::string> options;
  options.reserve(kVolumeCount);
  for (const uint8_t v : kVolumes) {
    char label[8];
    snprintf(label, sizeof(label), "%u%%", v);
    options.emplace_back(label);
  }
  optionPopup.show(StrId::STR_AUDIO_START_VOLUME_MUSIC, std::move(options),
                   volumeIndex(audio::settings().musicStartVolume), [this](const int index) {
                     audio::settings().musicStartVolume = kVolumes[index >= 0 && index < kVolumeCount ? index : 0];
                     audio::saveSettings();
                     refresh();
                   });
}

void AudioSettingsActivity::askForget() {
#if CROSSFADE_AUDIO_LE
  auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_AUDIO_LE_FORGET_CONFIRM),
                                                              tr(STR_AUDIO_LE_FORGET_BODY), "", tr(STR_FORGET_BUTTON));
  if (!confirmation) {
    LOG_ERR("AUDIO", "OOM: forget earbuds confirmation");
    return;
  }
  startActivityForResult(std::move(confirmation), [this](const ActivityResult& result) {
    if (!result.isCancelled) {
      if (audio::LeLink* link = audio::defaultLeLink()) link->forget();
    }
    refresh();
    requestUpdate();
  });
#endif
}

void AudioSettingsActivity::activateIndex(const int index) {
  if (optionPopup.isActive()) return;
  if (index < 0 || index >= static_cast<int>(rows.size()) || !rows[index].enabled) return;
  nav.selected = index;
  app.clearTapFlash();
  switch (static_cast<Row>(rows[index].actionValue)) {
    case Row::Output:
      // Two values: a tap changes it, as on the other settings screens. Bluetooth LE only where the build has it.
      if (audio::Output::routeAvailable(audio::OutputRoute::LeAudio) &&
          audio::Output::routeAvailable(audio::OutputRoute::Usb))
        audio::Player::get().setOutputRoute(earbudsOutput() ? audio::OutputRoute::Usb : audio::OutputRoute::LeAudio);
      break;
    case Row::Volume:
      pickVolume();
      requestUpdate();
      return;
    case Row::TestSound:
#if CF_TEST_TOOLS
      audio::Player::get().playTestSound();
#endif
      break;
    case Row::Earbuds:
#if CROSSFADE_AUDIO_LE
      // Look for the earbuds, connect and pair them; or stop looking; or let them go and switch the link off.
      // Neither changes the output chosen above.
      if (static_cast<audio::LeRowAction>(shown.earbudsAction) == audio::LeRowAction::Connect) {
        // After wired audio: a quiet restart, then the earbuds are connected (it does not return).
        net::restartForEarbuds(net::EarbudsAsk::Connect, net::Screen::Home);
        leaudio::connectAndPair();
      } else
        leaudio::off();
#endif
      break;
    case Row::Forget:
      askForget();
      return;
    case Row::Music:
      audio_apps::openOver(*this, "music");
      return;
    case Row::AudioCheck:
#if CF_TEST_TOOLS
      audio_apps::openOver(*this, "audiocheck");
#endif
      return;
  }
  lastStatusRepaintMs = millis();
  refresh();
  requestUpdate();
}

void AudioSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.rowProvider = [](void* ctx, const uint16_t index, fui::ListItem& item) {
    item = static_cast<AudioSettingsActivity*>(ctx)->rows[index];
    // UiListActivity dispatches row indices; the rows keep their own codes.
    item.actionValue = static_cast<int16_t>(index);
  };
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(rows.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;               // air between the value and the row edge, as on the settings screens
  syncListViewport(screen, props);
  screen.list(props);
}

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
