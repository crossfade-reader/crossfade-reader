#pragma once

// The tiles sleep screen (SleepHub.h) as the sleep code sees it: whether it is the chosen sleep screen, which of
// its two layouts, and whether its clock can tick.

#include "CrossPointSettings.h"
#include "crossfade/settings/CfSleepChoices.h"
#include "crossfade/sleephub/SleepHub.h"

namespace crossfade::sleephub {

// 6q: Wide is the Tiles screen's layout setting (sleepTilesLayout), no longer a sleep screen of its own; a saved
// Wide tiles loads as Tiles with the Wide layout (CfSleepChoices.h), and is still read as that here.
inline bool selected() {
  return SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TILES ||
         SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::WIDE_TILES;
}
inline Layout layoutSetting() {
  return SETTINGS.sleepTilesLayout == cf::sleep::kLayoutWide ||
                 SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::WIDE_TILES
             ? Layout::Wide
             : Layout::Tiles;
}

// On battery the minute redraw stops under this charge: the screen is drawn once more without its clock and the
// reader goes into the full sleep.
constexpr unsigned kTickMinBattery = 15;

// The sleep about to begin keeps redrawing (a clock that moves): the screen is chosen, this reader can sleep on a
// timer, and it is on USB power or has charge to spare. False: draw once, without the clock. (main.cpp)
bool ticks();

}  // namespace crossfade::sleephub
