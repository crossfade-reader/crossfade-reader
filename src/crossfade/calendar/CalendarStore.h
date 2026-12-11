#pragma once

// The calendar's state and files, for the other files of this folder (the fetcher and the two pages). The public
// read API is CalendarData.h.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <CalEvents.h>
#include <CalSubscriptions.h>

#include <cstddef>
#include <cstdint>

#include "CalendarData.h"

namespace cf::calendar::store {

// Now on the device's clock, as wall seconds (lib/Calendar's CalTime.h); false without a clock.
bool nowWall(int64_t& wall);
// Seconds the device's clock is ahead of UTC at a UTC time (the lib/Calendar LocalOffset callback).
int32_t localOffset(int64_t utc, void* context);
// Where localOffset() takes the device's zone from (CalendarStore.cpp, "Time on the device"), and its name.
enum class ZoneSource : uint8_t { Chosen, PlaceZone, PlaceOffset, None };
ZoneSource zoneSource(char* name, size_t cap);

// "17:16" or "5:16 pm", by Settings > Clock.
void formatTime(int hour, int minute, char* out, size_t cap);

// What a fetch works from, copied under the lock.
struct Plan {
  cal::Subscription subs[kMaxCalendars];
  bool enabled[kMaxCalendars] = {};
  int count = 0;
  int days = 30;
};
void plan(Plan& out);

// Copies the saved events of the calendar with this id that still touch [windowStart, windowEnd) into `into`, as
// calendar `index` (for a calendar whose download failed). Returns how many.
int keepOld(uint32_t calendarId, uint8_t index, cal::EventList& into, int64_t windowStart, int64_t windowEnd);

// A finished fetch: the events replace the saved ones (file and memory), names the feeds gave are remembered for
// calendars with no name of their own, and version() moves. False when the events file could not be written (the
// new events still show until the next start).
bool commit(const Plan& plan, const cal::Occurrence* items, int count, int64_t fetchedAtWall,
            const char feedNames[kMaxCalendars][24], uint32_t unknownZoneTimes);

// How each calendar of the plan came out of this fetch (by its place in the plan); events: in the window. Kept with
// the next setResult().
void setStatus(const Plan& plan, int index, CalendarState state, int events);

void setFetching(bool on);
// Keeps the outcome for lastResult() / resultText(), in memory and on the card (calendar-status.txt, with the
// calendars' states); failedName: the first calendar that failed (Partial).
void setResult(FetchResult result, const char* failedName);

}  // namespace cf::calendar::store

#endif  // CROSSFADE_AUDIO
