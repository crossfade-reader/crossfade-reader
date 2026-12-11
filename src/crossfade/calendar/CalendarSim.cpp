// Simulator only (picco-sim): the "open calendar" / "open calendar-settings" / "open boot" / "open sleep" command of the screenshot scripts
// (sim/host/src/SimShot.cpp). Temporary: until Home and Settings lead to the calendar's pages, the simulator has no
// other way to them. Not part of the firmware.

#ifdef SIMULATOR

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstring>
#include <memory>

#include "CalendarPages.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace cf::calendar {

bool simOpen(const char* page) {
  std::unique_ptr<Activity> activity;
  if (strcmp(page, "calendar") == 0) {
    activity = makeCalendarPage(renderer, mappedInputManager);
  } else if (strcmp(page, "calendar-settings") == 0) {
    activity = makeSettingsPage(renderer, mappedInputManager);
  } else if (strcmp(page, "boot") == 0) {
    // The boot screen is gone before a script's first step: shown again for a shot.
    activityManager.goToBoot();
    return true;
  } else if (strcmp(page, "sleep") == 0) {
    // The sleep screen as the settings have it (the simulator does not go to sleep after it).
    activityManager.goToSleep(false);
    return true;
  }
  if (!activity) return false;
  activityManager.pushActivity(std::move(activity));
  return true;
}

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO

#endif  // SIMULATOR
