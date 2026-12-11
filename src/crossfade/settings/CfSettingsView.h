#pragma once

// The CrossFade Settings pages (Settings-*.dc.html) over the firmware's own settings: SettingsListActivity and
// SettingsActivity keep the rows, values and everything a row does (SettingsList, CrossPointSettings, their popups
// and sub-screens); while the CrossFade theme is on they hand drawing and touch to these hooks.
//
//  * arrange() regroups a section's rows as the mock-ups do (some move between sections: Sleep after and Quick
//    resume to General, the inline text settings to Reader, the Controls groups onto one page, Plugins to Library,
//    the page turner to Controls). Rows the layout does not name stay on their section's page under "More", so
//    every setting stays reachable.
//  * SectionView draws a section page (large title, grey section labels, value / switch / segmented rows, cards),
//    splits long ones into screens ("1 of 2"), and turns a tap into "activate row i" for SettingsActivity, which
//    then does what a list tap did.

#include <cstdint>
#include <string>
#include <vector>

#include "activities/settings/SettingsSection.h"
#include "audio/AudioConfig.h"
#include "crossfade/ui/CfUi.h"

class GfxRenderer;
class MappedInputManager;
struct SettingInfo;

namespace cf::settings {

#if CROSSFADE_AUDIO

// SettingsActivity::rebuildSettings: this section's rows, regrouped. `all` is the full list getSettingsList() made
// (the rows already moved into `settings` are moved-from; the rest are intact).
void arrange(SettingsSection section, std::vector<SettingInfo>& settings, std::vector<SettingInfo>& all);

class SectionView {
 public:
  struct Action {
    enum Kind : uint8_t { None, Activate, Repaint, Consumed };
    Kind kind = None;
    int row = -1;
  };

  // From SettingsActivity::buildScreen (render task): the whole page, header included.
  void draw(const GfxRenderer& r, SettingsSection section, const std::vector<SettingInfo>& settings,
            const std::vector<std::string>& values);
  // From SettingsActivity::handleCustomInput (main task).
  Action input(const MappedInputManager& in, const std::vector<SettingInfo>& settings);
  void resetPage() { page_ = 0; }

 private:
  enum HitId : int16_t { HitRow = 1, HitSegment, HitBar, HitLightSwitch, HitFooter };
  ui::HitTable hits_;
  int page_ = 0;
  int pages_ = 1;
  int barX_ = 0;
  int barW_ = 1;
};

// SettingsListActivity (the Settings root): rows General .. Audio with their grey lines, as tall as their text, a
// page at a time when they do not all fit. page is the main task's ask (under the render lock); pages the render's.
struct RootView {
  int page = 0;
  int pages = 1;
};
void drawRoot(const GfxRenderer& r, ui::HitTable& hits, int rowCount, RootView& view);
// The row a tap on the root page hit, kRootFooter for the footer's "Next page", or -1.
constexpr int kRootFooter = -2;
int rootTap(const MappedInputManager& in, const ui::HitTable& hits);

#endif

}  // namespace cf::settings
