#pragma once

// The calendar's two screens, for whoever wires them into Home and Settings:
//
//   startActivityForResult(cf::calendar::makeCalendarPage(renderer, mappedInput), ...);     // the agenda
//   startActivityForResult(cf::calendar::makeSettingsPage(renderer, mappedInput), ...);     // Settings > Calendars
//
// Both have an Update button. The Wi-Fi session belongs to someone else, so the button only calls the handler set
// here; the handler is expected to bring Wi-Fi up, call cf::calendar::fetchAll() (CalendarData.h) and return when it
// is done (it runs on the main task; the page shows "Updating…" meanwhile and repaints after). With no handler set
// the button does nothing.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <memory>

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace cf::calendar {

using UpdateHandler = void (*)();
void setUpdateHandler(UpdateHandler handler);
UpdateHandler updateHandler();

// backLabel: the word after the back chevron ("Home", "Display"); nullptr = those two. startDay: the agenda opens at
// that day (days after today; the next day with events when it has none); 0 or less: at today. updateOnOpen: the
// page runs its Update by itself when it opens (after a Wi-Fi session's restart that came before its jobs).
std::unique_ptr<Activity> makeCalendarPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const char* backLabel = nullptr, int startDay = 0,
                                           bool updateOnOpen = false);
std::unique_ptr<Activity> makeSettingsPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const char* backLabel = nullptr);

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
