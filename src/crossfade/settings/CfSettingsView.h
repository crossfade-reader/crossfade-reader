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
//  * On a reader without a touchscreen (8a, crossfade/ui/CfFocus.h) the keys' ring marks one row: Up/Down move it a
//    row and the screen follows; Confirm does what a tap on the row does; Left/Right step a segmented row's choice or
//    a level bar, and on any other row turn the screen, as on the lists.

#include <cstdint>
#include <string>
#include <vector>

#include "activities/settings/SettingsSection.h"
#include "audio/AudioConfig.h"
#include "crossfade/ui/CfFocus.h"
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
  // Keys: whether draw() rings the focused row (not under a popup, which has its own ring). Render task.
  void showRing(const bool shown) { ringShown_ = shown; }

 private:
  enum HitId : int16_t { HitRow = 1, HitSegment, HitBar, HitLightSwitch, HitFooter };
  // The keys (8a): None for Back (the screen's own), else what the key did.
  Action keys(const MappedInputManager& in, const std::vector<SettingInfo>& settings);
  ui::HitTable hits_;
  int page_ = 0;
  int pages_ = 1;
  int barX_ = 0;
  int barW_ = 1;
  // The keys' row (settings index), and what draw() was asked to do with it: bring its screen into view (follow_),
  // or put it on the first row of the screen a key turned to (toFirst_). Render task and main task, under the lock.
  ui::FocusKeys keys_;
  int focus_ = 0;
  bool follow_ = true;
  bool toFirst_ = false;
  bool ringShown_ = true;
  static constexpr int kMaxKinds = 64;
  uint8_t kinds_[kMaxKinds] = {};  // each row's look (Kind in the .cpp), as draw() last worked it out
};

// SettingsListActivity (the Settings root): rows General .. Audio with their grey lines, as tall as their text, a
// page at a time when they do not all fit. page is the main task's ask (under the render lock); pages the render's.
// Keys (8a): focus is the ringed row; follow and toFirst as SectionView's.
struct RootView {
  int page = 0;
  int pages = 1;
  int focus = 0;
  bool follow = true;
  bool toFirst = false;
  ui::FocusKeys keys;
};
void drawRoot(const GfxRenderer& r, ui::HitTable& hits, int rowCount, RootView& view);
// The row a tap on the root page hit, kRootFooter for the footer's "Next page", or -1.
constexpr int kRootFooter = -2;
int rootTap(const MappedInputManager& in, const ui::HitTable& hits);
// The keys on the root page (8a): Activate (a row), Repaint, Consumed, or None for Back (the screen's own).
SectionView::Action rootKeys(const MappedInputManager& in, int rowCount, RootView& view);

#endif

}  // namespace cf::settings
