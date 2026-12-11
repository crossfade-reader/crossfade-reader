#pragma once

#include <I18n.h>

#include <array>

#include "SettingsSection.h"
#include "activities/UiListActivity.h"
#if CROSSFADE_AUDIO
#include "crossfade/settings/CfSettingsView.h"
#include "crossfade/ui/CfUi.h"
#endif

// Settings root: one row per SettingsSection, each opening a
// SettingsActivity with that group's settings.
class SettingsListActivity final : public UiListActivity {
  // Section opened on the first loop pass (End = none), e.g. returning to
  // Network after the Wi-Fi rows' silent restart.
  SettingsSection pendingSection;

  std::array<freeink::ui::ListItem, SETTINGS_SECTION_COUNT> rowItems_{};

  void rebuildRows();
  void openSection(SettingsSection section);

#if CROSSFADE_AUDIO
  int listCount() const override;
#else
  int listCount() const override { return static_cast<int>(SETTINGS_SECTION_COUNT); }
#endif
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  void drawChrome() override;
#if CROSSFADE_AUDIO
  // CrossFade theme: rows drawn and tapped by cf::settings::drawRoot / rootTap.
  bool handleCustomInput() override;
  cf::ui::HitTable cfHits_;
  cf::settings::RootView cfRoot_;
#endif

 public:
  explicit SettingsListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                SettingsSection openSection = SettingsSection::End);
  void onEnter() override;
  const char* backTitle() const override { return tr(STR_SETTINGS_TITLE); }
  void onExit() override;
  void loop() override;
};
