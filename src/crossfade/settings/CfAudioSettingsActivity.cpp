#include "CfAudioSettingsActivity.h"
#include "audio/AudioConfig.h"  // CF_TEST_TOOLS

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/util/ConfirmationActivity.h"
#include "apps/AudioApps.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "audio/AudioSettings.h"
#if CROSSFADE_AUDIO_LE
#include "CfAudioDevicesActivity.h"
#include "audio/LeAudioLink.h"
#include "leaudio/LeAudioRadio.h"
#include "network/NetSession.h"
#endif
#include "CfPaginate.h"
#include "util/ButtonNavigator.h"

namespace cf::settings {

namespace {

// The starting volumes offered (as AudioSettingsActivity).
constexpr uint8_t kVolumes[] = {10, 15, 20, 25, 30, 40};
constexpr int kVolumeCount = sizeof(kVolumes) / sizeof(kVolumes[0]);

int volumeIndex(const uint8_t v) {
  for (int i = 0; i < kVolumeCount; ++i) {
    if (kVolumes[i] >= v) return i;
  }
  return kVolumeCount - 1;
}

bool earbudsRoute() {
  return audio::Output::earbudsFor(audio::settings().output);
}

const char* statusWord(const CardStatus s) {
  switch (s) {
    case CardStatus::Connected:
    case CardStatus::OneSide:
      return tr(STR_CF_CONNECTED);
    case CardStatus::Looking:
      return tr(STR_CF_LOOKING);
    case CardStatus::Connecting:
      return tr(STR_CF_CONNECTING);
    case CardStatus::Reconnecting:
      return tr(STR_CF_RECONNECTING);
    case CardStatus::NotConnected:
      return tr(STR_CF_NOT_CONNECTED);
    case CardStatus::NotFound:
      return tr(STR_CF_NOT_FOUND);
    case CardStatus::Failed:
      return tr(STR_CF_COULD_NOT_CONNECT);
    case CardStatus::WifiOff:
      return tr(STR_STATE_OFF);
    case CardStatus::Unavailable:
      return tr(STR_CF_UNAVAILABLE);
  }
  return "";
}

// 6q: the status for the pair; with one earbud connected, what the other is doing after it ("Connected · Right not
// found"). The card wraps it under the name where the two do not fit one line.
const char* cardStatusText(const EarbudsCard& c, char* out, const size_t cap) {
  const char* word = statusWord(c.status);
  if (c.status != CardStatus::OneSide || c.other == OtherBud::None) {
    snprintf(out, cap, "%s", word);
    return out;
  }
  char half[96] = {};
  switch (c.other) {
    case OtherBud::Connecting:
      snprintf(half, sizeof(half), "%s", tr(STR_CF_CONNECTING));
      break;
    case OtherBud::NotFound:
      snprintf(half, sizeof(half), tr(STR_CF_SIDE_NOT_FOUND_FORMAT), c.otherIsRight ? tr(STR_CF_RIGHT) : tr(STR_CF_LEFT));
      break;
    case OtherBud::Failed:
      snprintf(half, sizeof(half), "%s", tr(STR_CF_COULD_NOT_CONNECT));
      break;
    case OtherBud::None:
      break;
  }
  snprintf(out, cap, "%s \xC2\xB7 %s", word, half);
  return out;
}

const char* buttonLabel(const CardButton b) {
  switch (b) {
    case CardButton::Connect:
      // 6q: the card's own word for it, written out in every language ("Подключить"; STR_CONNECT is CrossPoint's
      // button-hint word, cut short where those hints are narrow).
      return tr(STR_CF_LE_CONNECT);
    case CardButton::Cancel:
      return tr(STR_CANCEL);
    case CardButton::Disconnect:
      return tr(STR_AUDIO_LE_DISCONNECT);
    case CardButton::Find:
      return tr(STR_CF_LE_FIND);
    case CardButton::None:
      break;
  }
  return nullptr;
}

#if CROSSFADE_AUDIO_LE
// Why the chosen device cannot be used, in a few words (the log has the full reason).
const char* refusalWords(const audio::LeRefusal r) {
  switch (r) {
    case audio::LeRefusal::NoLc3:
      return tr(STR_CF_LE_NO_LC3);
    case audio::LeRefusal::No48k:
      return tr(STR_CF_LE_NEEDS_48K);
    case audio::LeRefusal::No10ms:
      return tr(STR_CF_LE_NEEDS_10MS);
    case audio::LeRefusal::FrameSize:
      return tr(STR_CF_LE_FRAME_SIZE);
    case audio::LeRefusal::Passkey:
      return tr(STR_CF_LE_PASSKEY);
    case audio::LeRefusal::NotPairable:
      return tr(STR_CF_LE_NOT_PAIRING);
    case audio::LeRefusal::None:
      break;
  }
  return "";
}
#endif

}  // namespace

namespace {
// The earbud link's status (no name: nothing chosen, or no link in this build).
audio::LeLinkStatus leStatus() {
  audio::LeLinkStatus st;
#if CROSSFADE_AUDIO_LE
  if (audio::LeLink* link = audio::defaultLeLink()) link->status(st);
#endif
  return st;
}

void notConnectedWords(const audio::LeLinkStatus& st, char* out, const size_t cap) {
  switch (leNaming(st)) {
    case LeNaming::Pair:
      snprintf(out, cap, "%s", tr(STR_CF_PAIR_NOT_CONNECTED));
      break;
    case LeNaming::Device:
      snprintf(out, cap, tr(STR_CF_DEVICE_NOT_CONNECTED_FORMAT), st.name);
      break;
    case LeNaming::LeAudio:
      snprintf(out, cap, "%s", tr(STR_CF_EARBUDS_NOT_CONNECTED));
      break;
  }
}
}  // namespace

const char* leNotConnectedNote(char* out, const size_t cap) {
  notConnectedWords(leStatus(), out, cap);
  return out;
}

const char* leOutputName(char* out, const size_t cap) {
  const audio::LeLinkStatus st = leStatus();
  switch (leNaming(st)) {
    case LeNaming::Pair:
      snprintf(out, cap, "%s", tr(STR_AUDIO_OUTPUT_EARBUDS));
      break;
    case LeNaming::Device:
      snprintf(out, cap, "%s", st.name);
      break;
    case LeNaming::LeAudio:
      snprintf(out, cap, "%s", tr(STR_CF_BLUETOOTH_EARBUDS));
      break;
  }
  return out;
}

void audioSummary(char* out, const size_t cap) {
#if CROSSFADE_AUDIO_LE
  audio::LeLinkStatus st;
  audio::LeLink* link = audio::defaultLeLink();
  if (link) link->status(st);
  // The words follow the device (leNaming): a pair is "earbuds", a single device goes by its name, nothing known is
  // LE Audio.
  const LeNaming naming = leNaming(st);
  switch (summarizeAudio(earbudsRoute(), link ? &st : nullptr)) {
    case AudioSummary::EarbudsConnected:
      if (naming == LeNaming::LeAudio) {
        snprintf(out, cap, "%s", tr(STR_CF_EARBUDS_CONNECTED));
      } else if (naming == LeNaming::Device) {
        snprintf(out, cap, tr(STR_CF_DEVICE_CONNECTED_FORMAT), st.name);
      } else {
        snprintf(out, cap, "%s \xC2\xB7 %s", tr(STR_CF_PAIR_CONNECTED), st.name);
      }
      return;
    case AudioSummary::EarbudsLooking:
      if (naming == LeNaming::LeAudio) {
        snprintf(out, cap, "%s", tr(STR_CF_EARBUDS_LOOKING));
      } else if (naming == LeNaming::Device) {
        snprintf(out, cap, tr(STR_CF_DEVICE_LOOKING_FORMAT), st.name);
      } else {
        snprintf(out, cap, "%s", tr(STR_CF_PAIR_LOOKING));
      }
      return;
    case AudioSummary::EarbudsNotConnected:
      // The players' note's words, with a pair's name after them.
      notConnectedWords(st, out, cap);
      if (naming == LeNaming::Pair) {
        const size_t n = strlen(out);
        snprintf(out + n, cap - n, " \xC2\xB7 %s", st.name);
      }
      return;
    case AudioSummary::EarbudsOff:
      snprintf(out, cap, "%s", tr(STR_CF_EARBUDS_OFF));
      return;
    case AudioSummary::Wired:
      break;
  }
#endif
  snprintf(out, cap, "%s", tr(STR_AUDIO_OUTPUT_USB));
}

bool CfAudioSettingsActivity::Shown::operator==(const Shown& o) const {
  if (earbudsRoute != o.earbudsRoute || volume != o.volume || linkOutdoor != o.linkOutdoor) return false;
#if CROSSFADE_AUDIO_LE
  if (strcmp(name, o.name) != 0 || saved != o.saved || single != o.single) return false;
  const EarbudsCard &a = card, &b = o.card;
  return a.status == b.status && a.button == b.button && a.showSides == b.showSides && a.left == b.left &&
         a.right == b.right && a.forgettable == b.forgettable && a.refusal == b.refusal && a.wired == b.wired &&
         a.other == b.other && a.otherIsRight == b.otherIsRight && strcmp(why, o.why) == 0;
#else
  return true;
#endif
}

CfAudioSettingsActivity::Shown CfAudioSettingsActivity::read() const {
  Shown s;
  s.earbudsRoute = earbudsRoute();
  s.volume = kVolumes[volumeIndex(audio::settings().musicStartVolume)];
  s.linkOutdoor = audio::settings().earbudLink == 1;
#if CROSSFADE_AUDIO_LE
  if (audio::LeLink* link = audio::defaultLeLink()) {
    audio::LeLinkStatus st;
    link->status(st);
    snprintf(s.name, sizeof(s.name), "%s", st.name);
    s.saved = st.saved && st.name[0];
    s.single = st.single;
    s.card = describeEarbuds(st, !s.earbudsRoute);
    // The radio cannot start: the link's own short reason goes under the name (6c: not on the wired output's card).
    if (s.card.status == CardStatus::Unavailable && !s.card.wired) snprintf(s.why, sizeof(s.why), "%s", st.why);
    // The device cannot be used: why, in a few words.
    else if (s.card.refusal != audio::LeRefusal::None) snprintf(s.why, sizeof(s.why), "%s", refusalWords(s.card.refusal));
  }
#endif
  return s;
}

void CfAudioSettingsActivity::refresh() {
  const Shown now = read();
  RenderLock lock(*this);
  shown_ = now;
}

void CfAudioSettingsActivity::onEnter() {
  Activity::onEnter();
  refresh();
  requestUpdate();
}

void CfAudioSettingsActivity::pickVolume() {
  std::vector<std::string> options;
  options.reserve(kVolumeCount);
  for (const uint8_t v : kVolumes) {
    char label[8];
    snprintf(label, sizeof(label), "%u%%", v);
    options.emplace_back(label);
  }
  popup_.show(StrId::STR_CF_STARTING_VOLUME, std::move(options), volumeIndex(audio::settings().musicStartVolume),
              [this](const int index) {
                audio::settings().musicStartVolume = kVolumes[index >= 0 && index < kVolumeCount ? index : 0];
                audio::saveSettings();
                refresh();
              });
  requestUpdate();
}

// 6j: Earbud link. Indoor is the full-quality stream; Outdoor the one that holds up with the reader in a far pocket.
void CfAudioSettingsActivity::pickLinkMode() {
#if CROSSFADE_AUDIO_LE
  std::vector<std::string> options;
  options.reserve(2);
  options.emplace_back(tr(STR_CF_LINK_INDOOR_LONG));
  options.emplace_back(tr(STR_CF_LINK_OUTDOOR_LONG));
  popup_.show(StrId::STR_CF_EARBUD_LINK, std::move(options), audio::settings().earbudLink == 1 ? 1 : 0,
              [this](const int index) {
                const uint8_t want = index == 1 ? 1 : 0;
                if (audio::settings().earbudLink != want) {
                  audio::settings().earbudLink = want;
                  audio::saveSettings();
                  leaudio::linkModeChanged();  // connected earbuds are let go and connected again with it
                }
                lastRepaint_ = millis();
                refresh();
              });
  requestUpdate();
#endif
}

void CfAudioSettingsActivity::askForget() {
#if CROSSFADE_AUDIO_LE
  char heading[64];
  snprintf(heading, sizeof(heading), tr(STR_CF_FORGET_DEVICE_FORMAT), shown_.name);
  auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, heading,
                                                              tr(STR_AUDIO_LE_FORGET_BODY), "", tr(STR_FORGET_BUTTON));
  if (!confirmation) {
    LOG_ERR("CFAUDIO", "OOM: forget confirmation");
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

void CfAudioSettingsActivity::openDevices() {
#if CROSSFADE_AUDIO_LE
  // After wired audio the earbuds' radio has no memory to start with (as for Connect): a quiet restart comes back
  // to this screen. It does not return then. 6c: not while the wired output is chosen: the list only shows then.
  if (shown_.earbudsRoute) net::restartForEarbuds(net::EarbudsAsk::Connect, net::Screen::AudioSettings);
  auto devices = makeUniqueNoThrow<CfAudioDevicesActivity>(renderer, mappedInput);
  if (!devices) {
    LOG_ERR("CFAUDIO", "OOM: device list");
    return;
  }
  startActivityForResult(std::move(devices), [this](const ActivityResult&) {
    lastRepaint_ = millis();
    refresh();
    requestUpdate();
  });
#endif
}

void CfAudioSettingsActivity::deviceButton() {
#if CROSSFADE_AUDIO_LE
  switch (shown_.card.button) {
    case CardButton::Find:
      openDevices();
      return;
    case CardButton::Connect:
      // After wired audio the earbuds' radio has no memory to start with: a quiet restart comes back here with the
      // output on the earbuds and connects (network/NetPlan.h, "Wired, then earbuds"). It does not return.
      net::restartForEarbuds(net::EarbudsAsk::Connect, net::Screen::AudioSettings);
      // Connecting does not change the output chosen above (as the stock screen).
      leaudio::connectAndPair();
      break;
    case CardButton::Cancel:
    case CardButton::Disconnect:
      leaudio::off();
      break;
    case CardButton::None:
      return;
  }
  lastRepaint_ = millis();
  refresh();
  requestUpdate();
#endif
}

void CfAudioSettingsActivity::chooseOutput(const bool earbuds) {
  if (earbuds == earbudsRoute() || !audio::Output::routeAvailable(audio::OutputRoute::LeAudio)) return;
  // The earbuds after wired audio: a quiet restart comes back here on the earbuds (it does not return).
  if (earbuds) net::restartForEarbuds(net::EarbudsAsk::Select, net::Screen::AudioSettings);
  audio::Player::get().setOutputRoute(earbuds ? audio::OutputRoute::LeAudio : audio::OutputRoute::Usb);
  refresh();
  requestUpdate();
}

void CfAudioSettingsActivity::onHit(const ui::Hit& hit) {
  switch (hit.id) {
    case HitOutput:
      chooseOutput(hit.value == 1);
      return;
    case HitVolume:
      pickVolume();
      return;
    case HitDeviceButton:
      deviceButton();
      return;
    case HitForget:
      askForget();
      return;
    case HitDevices:
      openDevices();
      return;
    case HitLinkMode:
      pickLinkMode();
      return;
    case HitTestSound:
#if CF_TEST_TOOLS
      audio::Player::get().playTestSound();
#endif
      return;
    case HitAudioCheck:
#if CF_TEST_TOOLS
      apps::audio_apps::openOver(*this, "audiocheck");
#endif
      return;
    case HitFooter:
      turnPage(2);
      return;
    default:
      return;
  }
}

bool CfAudioSettingsActivity::skipTarget(const ui::Hit& hit, const void*) {
  return hit.id == HitFooter || (hit.id == HitOutput && hit.value != 0);
}

bool CfAudioSettingsActivity::keys() {
  bool onOutput = false;
  {
    RenderLock lock(*this);
    ui::Hit hit{};
    onOutput = focus_.focus().current(hit) && hit.id == HitOutput;
  }
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, !onOutput, &page_, &pages_);
  switch (p.kind) {
    case ui::FocusPass::Kind::Moved:
      requestUpdate();
      return true;
    case ui::FocusPass::Kind::Side:
      // The Output control: the option on that side of the chosen one (right to left the first is at the right).
      if (onOutput) {
        const int target = (earbudsRoute() ? 1 : 0) + p.step;
        if (target == 0 || target == 1) chooseOutput(target == 1);
      }
      return true;
    case ui::FocusPass::Kind::Tap:
      // Confirm on the Output control picks the other option, as a tap on it does.
      onHit(p.hit.id == HitOutput ? ui::Hit{0, 0, 0, 0, HitOutput, static_cast<int16_t>(earbudsRoute() ? 0 : 1)}
                                  : p.hit);
      return true;
    case ui::FocusPass::Kind::Back:
    case ui::FocusPass::Kind::None:
      break;
  }
  return false;
}

void CfAudioSettingsActivity::turnPage(const int step) {
  bool moved = false;
  {
    RenderLock lock(*this);
    const int before = page_;
    page_ = step == 2 ? (page_ + 1 < pages_ ? page_ + 1 : 0) : std::max(0, std::min(pages_ - 1, page_ + step));
    moved = page_ != before;
  }
  if (moved) requestUpdate();
}

void CfAudioSettingsActivity::loop() {
  if (popup_.isActive()) {
    popup_.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (ui::focusShown() && keys()) return;
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    ui::Hit hit{};
    bool found = false;
    {
      RenderLock lock(*this);
      if (const ui::Hit* h = hits_.find(tx, ty)) {
        hit = *h;
        found = true;
      }
    }
    if (found) {
      haptic_feedback::touchAction();
      onHit(hit);
      return;
    }
  }
  // Screens, when the page takes more than one: a vertical swipe or the side buttons (keys alone: keys()).
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    turnPage(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
    return;
  }
  bool turned = false;
  if (!ui::focusShown()) {
    ButtonNavigator::onNextPress([&] {
      turnPage(1);
      turned = true;
    });
    ButtonNavigator::onPreviousPress([&] {
      turnPage(-1);
      turned = true;
    });
  }
  if (turned) return;
  // The link changes on its own while it connects: repaint when what is shown differs, at most every 2 s.
  if (millis() - lastPoll_ < 300) return;
  lastPoll_ = millis();
  const Shown now = read();
  if (now == shown_ || millis() - lastRepaint_ < 2000) return;
  lastRepaint_ = millis();
  {
    RenderLock lock(*this);
    shown_ = now;
  }
  requestUpdate();
}

void CfAudioSettingsActivity::render(RenderLock&&) {
  // Keys (8a): under a popup the page is drawn again without its ring, so that only the popup's shows (as the Library
  // and Settings do).
  const bool keysUnderPopup = ui::focusShown() && popup_.isActive();
  if (!keysUnderPopup && popup_.processRender(renderer, mappedInput)) return;
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  const int headerBottom = ui::pageHeader(renderer, ui::kBackTop, tr(STR_SETTINGS_TITLE), tr(STR_AUDIO));
  const int w = ui::contentW();
  const Face segFace = face::bodyStrong();
  const int segH = std::max(56, lineBox(segFace) + 24);

  // The page's blocks, each as tall as its text at the chosen size; a screen at a time when they do not all fit
  // (the larger text sizes), as the other Settings pages.
  enum Block : uint8_t { Output, Volume, Card, Link, Devices, Forget, TestSound, AudioCheck };
  struct Item {
    Block block;
    int height;
    StrId label;  // the section label above it, or STR_NONE_OPT
    int padTop, padBottom;
  };
  constexpr int kMaxItems = 8;
  Item items[kMaxItems];
  int n = 0;
  const bool bothRoutes = audio::Output::routeAvailable(audio::OutputRoute::LeAudio) &&
                          audio::Output::routeAvailable(audio::OutputRoute::Usb);
  const char* outputValue = shown_.earbudsRoute ? tr(STR_CF_BLUETOOTH_EARBUDS) : tr(STR_AUDIO_OUTPUT_USB);
  char volume[8];
  snprintf(volume, sizeof(volume), "%u%%", shown_.volume);
  items[n++] = {Output, bothRoutes ? segH : ui::valueRowHeight(renderer, tr(STR_AUDIO_OUTPUT), outputValue),
                StrId::STR_AUDIO_SECTION_OUTPUT, 22, 8};
  items[n++] = {Volume, ui::valueRowHeight(renderer, tr(STR_CF_STARTING_VOLUME), volume), StrId::STR_NONE_OPT, 0, 0};
#if CROSSFADE_AUDIO_LE
  const EarbudsCard& c = shown_.card;
  const bool whyLine = shown_.why[0] && !c.showSides;
  const char* cardTitle = shown_.saved ? shown_.name : tr(STR_CF_BLUETOOTH_EARBUDS);
  // Under the name: the sides (a dot and the side each), or why the device cannot be used, wrapped (6q: never cut).
  const Face noteFace = face::body();
  const int noteW = ui::contentW() - 4 - 36;
  const int whyLines = whyLine ? std::max(1, wrapLines(renderer, noteFace, shown_.why, noteW, 3)) : 0;
  const int noteH = c.showSides ? lineBox(noteFace) : whyLines * lineBox(noteFace);
  int noteTop = 0;
  char statusText[160];
  cardStatusText(c, statusText, sizeof(statusText));
  const auto drawCard = [&](const int y, const bool measure, int& btnY) {
    return c.wired ? ui::card(renderer, y, cardTitle, nullptr, tr(STR_CF_LE_SWITCH_TO_CONNECT), nullptr, btnY, measure,
                              false, false, true)
                   : ui::card(renderer, y, cardTitle, statusText, nullptr, buttonLabel(c.button), btnY, measure, false,
                              false, false, noteH, &noteTop);
  };
  int measureBtn = 0;
  const char* linkValue = shown_.linkOutdoor ? tr(STR_CF_LINK_OUTDOOR) : tr(STR_CF_LINK_INDOOR);
  const bool forget = shown_.card.forgettable && shown_.saved;
  items[n++] = {Card, drawCard(0, true, measureBtn), StrId::STR_CF_BLUETOOTH_EARBUDS, 24, 8};
  // 6j: the earbud link, Indoor or Outdoor, under the device it applies to.
  items[n++] = {Link, ui::valueRowHeight(renderer, tr(STR_CF_EARBUD_LINK), linkValue), StrId::STR_NONE_OPT, 0, 0};
  if (shown_.card.status != CardStatus::WifiOff) {
    items[n++] = {Devices, ui::chevronRowHeight(renderer, tr(STR_CF_LE_DEVICES), nullptr), StrId::STR_NONE_OPT, 0, 0};
  }
  if (forget) {
    items[n++] = {Forget, ui::chevronRowHeight(renderer, tr(STR_CF_FORGET_DEVICE), nullptr), StrId::STR_NONE_OPT, 0,
                  0};
  }
#endif
#if CF_TEST_TOOLS  // Test sound and Audio Check are test tools: development builds only (audio/AudioConfig.h)
  items[n++] = {TestSound, ui::chevronRowHeight(renderer, tr(STR_CF_TEST_SOUND), nullptr),
                StrId::STR_AUDIO_SECTION_MORE, 24, 0};
  items[n++] = {AudioCheck, ui::chevronRowHeight(renderer, tr(STR_APP_AUDIO_CHECK), nullptr), StrId::STR_NONE_OPT, 0,
                0};
#endif
  PageRow rows[kMaxItems];
  StrId heading = StrId::STR_NONE_OPT;
  for (int i = 0; i < n; ++i) {
    const bool starts = items[i].label != StrId::STR_NONE_OPT;
    if (starts) heading = items[i].label;
    rows[i] = PageRow{items[i].height, items[i].padTop + lineBox(face::label()) + items[i].padBottom, starts};
    if (!starts) items[i].label = heading;  // a screen that continues the section shows its label again
  }
  int starts[4];
  pages_ = paginate(rows, n, headerBottom, headerBottom, ui::screenH() - 8, ui::footerTop() - 4, starts, 4);
  page_ = std::max(0, std::min(page_, pages_ - 1));
  const int from = starts[page_];
  const int to = page_ + 1 < pages_ ? starts[page_ + 1] : n;

  int y = headerBottom;
  for (int i = from; i < to; ++i) {
    const Item& it = items[i];
    if (i == from || rows[i].startsSection) {
      // The padding the section's first row asks for (a continued section on a new screen: its first row's).
      const Item& first = rows[i].startsSection ? it : items[i];
      y = ui::sectionLabel(renderer, y, first.padTop ? first.padTop : 22, first.padBottom, I18N.get(it.label));
    }
    const bool separator = i + 1 < to && !rows[i + 1].startsSection;
    const int h = it.height;
    switch (it.block) {
      case Output:
        if (bothRoutes) {
          const char* labels[2] = {tr(STR_AUDIO_OUTPUT_USB), tr(STR_CF_BLUETOOTH_EARBUDS)};
          int segX[3];
          ui::segmented(renderer, ui::kSide, y, w, h, labels, 2, shown_.earbudsRoute ? 1 : 0, segFace, segX);
          ringBoxes_.add(ui::kSide - ui::kFocusOut, y - ui::kFocusOut, w + 2 * ui::kFocusOut, h + 2 * ui::kFocusOut,
                         HitOutput, 0);
          for (int k = 0; k < 2; ++k) {
            int sx = 0;
            int sw = 0;
            ui::segmentSpan(segX, 2, k, sx, sw);
            hits_.add(sx, y, sw, h, HitOutput, k);
          }
        } else {
          ui::valueRow(renderer, y, h, tr(STR_AUDIO_OUTPUT), outputValue, true);
        }
        break;
      case Volume:
        ui::valueRow(renderer, y, h, tr(STR_CF_STARTING_VOLUME), volume, true);
        hits_.add(ui::kSide, y, w, h, HitVolume);
        break;
#if CROSSFADE_AUDIO_LE
      case Card: {
        // The card's note line carries the two sides; drawn over the card's note area below.
        // Nothing remembered: the card is the way in ("Bluetooth LE Audio", Not connected, Connect), with no name.
        // The radio cannot start: the status word, and the link's own short reason on the line under the name. The
        // button stays (Connect tries again).
        // 6c: the wired output is chosen: the card greyed, its one line in place of the status, the sides and the
        // button.
        int btnY = 0;
        drawCard(y, false, btnY);
        const int lineTop = noteTop;
        if (whyLine) {
          wrapText(renderer, noteFace, ui::kSide + 2 + 18, baseline(noteFace, lineTop), noteW, lineBox(noteFace),
                   shown_.why, 3, kInk, true);
        }
        if (c.showSides) {
          // 6q (owner): each earbud is its dot and its side alone, the dot filled while it is connected; the words
          // for the pair are the card's status. (The side's own word, "Right · Connecting", was cut on the device.)
          const Face sf = noteFace;
          const int innerX = ui::kSide + 2 + 18;
          const int colW = (w - 4 - 36 - 12) / 2;
          const int base = baseline(sf, lineTop);
          const int dotR = std::max(7, sf.cssPx * 7 / 19);
          // The left bud's column stays at the left; right to left each column has its dot at its right end.
          const bool rtlText = rtl();
          for (int side = 0; side < 2; ++side) {
            const int x = innerX + side * (colW + 12);
            const bool dot = side == 0 ? c.leftDot : c.rightDot;
            const int cy = lineTop + lineBox(sf) / 2;
            const int dx = rtlText ? x + colW - dotR : x + dotR;
            disc(renderer, dx, cy, dotR, true);
            if (!dot) disc(renderer, dx, cy, dotR - 2, false);
            const int gap = 2 * dotR + 10;
            ui::textStart(renderer, sf, rtlText ? x : x + gap, colW - gap, base,
                          side == 0 ? tr(STR_CF_LEFT) : tr(STR_CF_RIGHT), kInk, colW - gap);
          }
        }
        if (btnY) {
          hits_.add(ui::kSide, btnY, w, ui::buttonHeight(), HitDeviceButton);
          ringBoxes_.add(ui::cardButtonX() - ui::kFocusOut, btnY - ui::kFocusOut, ui::cardButtonW() + 2 * ui::kFocusOut,
                         ui::buttonHeight() + 2 * ui::kFocusOut, HitDeviceButton);
        }
        break;
      }
      case Link:
        ui::valueRow(renderer, y, h, tr(STR_CF_EARBUD_LINK), linkValue, true);
        hits_.add(ui::kSide, y, w, h, HitLinkMode);
        break;
      case Devices:
        ui::chevronRow(renderer, y, h, tr(STR_CF_LE_DEVICES), nullptr, separator);
        hits_.add(ui::kSide, y, w, h, HitDevices);
        break;
      case Forget:
        ui::chevronRow(renderer, y, h, tr(STR_CF_FORGET_DEVICE), nullptr, separator);
        hits_.add(ui::kSide, y, w, h, HitForget);
        break;
#endif
      case TestSound:
        ui::chevronRow(renderer, y, h, tr(STR_CF_TEST_SOUND), nullptr, separator);
        hits_.add(ui::kSide, y, w, h, HitTestSound);
        break;
      case AudioCheck:
        ui::chevronRow(renderer, y, h, tr(STR_APP_AUDIO_CHECK), nullptr, false);
        hits_.add(ui::kSide, y, w, h, HitAudioCheck);
        break;
      default:
        break;
    }
    y += h;
  }
  if (pages_ > 1) {
    ui::pageFooter(renderer, page_, pages_, page_ + 1 < pages_ ? tr(STR_CF_MORE_SETTINGS) : tr(STR_CF_FIRST_PAGE));
    hits_.add(ui::mx(ui::screenW() / 2, ui::screenW() / 2), ui::footerTop() + 2, ui::screenW() / 2, 52, HitFooter);
  }
  if (keysUnderPopup) {
    popup_.processRender(renderer, mappedInput);
    return;
  }
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO
