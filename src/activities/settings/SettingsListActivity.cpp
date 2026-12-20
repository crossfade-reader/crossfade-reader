#include "SettingsListActivity.h"

#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "SettingsActivity.h"
#if CROSSFADE_AUDIO
#include "apps/audioui/AudioSettingsActivity.h"
#include "audio/AudioDevice.h"
#include "audio/AudioIcon.h"
#include "crossfade/settings/CfAudioSettingsActivity.h"
#include "crossfade/settings/CfSettingsView.h"
#include "crossfade/ui/CfTheme.h"
#endif
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"

namespace fui = freeink::ui;

namespace {
constexpr int16_t ICON_SIZE = 32;
// Row icons, indexed by SettingsSection.
// clang-format off
constexpr const freeink::Icon* SECTION_ICONS[SETTINGS_SECTION_COUNT] = {
    &icon_settings_32, &icon_smartphone_32, &icon_book_open_32, &icon_pointer_32, &icon_library_32, &icon_wifi_32,
#if CROSSFADE_AUDIO
    &audio::kHeadphonesIcon32,
#endif
};
// clang-format on
}  // namespace

#if CROSSFADE_AUDIO
// Audio, the last section, is listed only where the audio apps run.
int SettingsListActivity::listCount() const {
  return static_cast<int>(SETTINGS_SECTION_COUNT) - (audio::deviceSupported() ? 0 : 1);
}
#endif

SettingsListActivity::SettingsListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const SettingsSection openSection)
    : UiListActivity("SettingsList", renderer, mappedInput), pendingSection(openSection) {}

void SettingsListActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

void SettingsListActivity::onExit() {
  UiListActivity::onExit();
  UITheme::getInstance().reload();  // Re-apply theme in case it was changed
}

void SettingsListActivity::loop() {
  if (pendingSection != SettingsSection::End) {
    const SettingsSection section = pendingSection;
    pendingSection = SettingsSection::End;
    openSection(section);
    return;
  }
  UiListActivity::loop();
}

// Rebuilds row labels; call when entering and after a section returns (the
// UI language may have changed).
void SettingsListActivity::rebuildRows() {
  for (size_t i = 0; i < SETTINGS_SECTION_COUNT; ++i) {
    auto& item = rowItems_[i];
    item.label = I18N.get(SETTINGS_SECTION_TITLES[i]);
    item.icon = fui::bitmapFromIcon(*SECTION_ICONS[i]);
    item.actionValue = static_cast<int16_t>(i);
  }
}

void SettingsListActivity::buildScreen(UiScreen& screen) {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    cf::settings::drawRoot(renderer, cfHits_, listCount(), cfRoot_);
    return;
  }
#endif
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
#if CROSSFADE_AUDIO
  props.count = static_cast<uint16_t>(listCount());
#else
  props.count = static_cast<uint16_t>(rowItems_.size());
#endif
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // Rows are as tall as a label plus a small second line, giving the icons air.
  const auto& theme = screen.theme();
  const int16_t textHeight = static_cast<int16_t>(screen.target().lineHeight(theme.bodyText.font) +
                                                  screen.target().lineHeight(theme.smallText.font));
  const int16_t paddingY = mappedInput.hasTouch() ? theme.listTouchRowPaddingY : theme.listRowPaddingY;
  props.rowHeight = static_cast<int16_t>(std::max<int16_t>(textHeight, ICON_SIZE) + 2 * paddingY);
  syncListViewport(screen, props);
  screen.list(props);
}

void SettingsListActivity::activateIndex(const int index) {
  // The section screen replaces this one; a lingering flash would gray an
  // unrelated element on return.
  app.clearTapFlash();
  openSection(static_cast<SettingsSection>(index));
}

void SettingsListActivity::openSection(const SettingsSection section) {
  nav.selected = static_cast<int>(section);
#if CROSSFADE_AUDIO
  {
    // The keys' ring is on this section's row when it comes back (8a).
    RenderLock lock(*this);
    cfRoot_.focus = static_cast<int>(section);
    cfRoot_.follow = true;
  }
#endif
#if CROSSFADE_AUDIO
  // Audio has a screen of its own (its rows follow the earbud link); the other sections are SettingsActivity's.
  std::unique_ptr<Activity> activity;
  if (section == SettingsSection::Audio && cf::active())
    activity = makeUniqueNoThrow<cf::settings::CfAudioSettingsActivity>(renderer, mappedInput);
  else if (section == SettingsSection::Audio)
    activity = makeUniqueNoThrow<apps::audioui::AudioSettingsActivity>(renderer, mappedInput);
  else
    activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, section);
#else
  auto activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, section);
#endif
  if (!activity) {
    LOG_ERR("SETTINGS", "OOM: SettingsActivity");
    return;
  }
  startActivityForResult(std::move(activity), [this](const ActivityResult&) {
    rebuildRows();
    // A theme change inside the section must restyle this screen too.
    resetUi();
    requestUpdate();
  });
}

void SettingsListActivity::onBackButton() { onGoHome(); }

#if CROSSFADE_AUDIO
bool SettingsListActivity::handleCustomInput() {
  if (!cf::active()) return false;
  if (cf::ui::focusShown()) {
    // A reader without a touchscreen: the keys move the ring over the rows (8a). Back is the base's.
    using Kind = cf::settings::SectionView::Action;
    const auto act = cf::settings::rootKeys(mappedInput, listCount(), cfRoot_);
    if (act.kind == Kind::Activate && act.row >= 0 && act.row < listCount()) {
      activateIndex(act.row);
    } else if (act.kind == Kind::Repaint) {
      requestUpdate();
    }
    return act.kind != Kind::None;
  }
  const int row = cf::settings::rootTap(mappedInput, cfHits_);
  if (row >= 0 && row < listCount()) {
    activateIndex(row);
    return true;
  }
  // No selection is shown: the footer, the side buttons and swipes turn the page when the rows take more than one
  // (at the larger text sizes); Confirm would only open a selection the user cannot see.
  int step = row == cf::settings::kRootFooter ? 2 : 0;
  bool pressed = step != 0;
  ButtonNavigator::onNextPress([&] {
    pressed = true;
    step = 1;
  });
  ButtonNavigator::onPreviousPress([&] {
    pressed = true;
    step = -1;
  });
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    pressed = true;
    step = swipe == MappedInputManager::SwipeDir::Up ? 1 : -1;
  }
  if (step != 0) {
    bool moved = false;
    {
      RenderLock lock(*this);
      const int pages = cfRoot_.pages;
      const int before = cfRoot_.page;
      cfRoot_.page = step == 2 ? (before + 1 < pages ? before + 1 : 0) : std::max(0, std::min(pages - 1, before + step));
      moved = cfRoot_.page != before;
    }
    if (moved) requestUpdate();
  }
  return pressed || mappedInput.wasReleased(MappedInputManager::Button::Confirm);
}
#endif

void SettingsListActivity::drawChrome() {
#if CROSSFADE_AUDIO
  if (cf::active()) return;
#endif
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Version rides in the header's trailing label slot: the footer position
  // conflicts with button hints on non-touch devices.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_SETTINGS_TITLE), CROSSPOINT_VERSION);
}
