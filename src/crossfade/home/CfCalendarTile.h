#pragma once

// What the Calendar tile shows, worked out from the calendar's events (CalTile-*.dc.html): which state the tile is
// in, which events are still to come and which is in progress ("Now"), the one event a Small tile shows, the events
// a Wide tile pages through, the words for when an event is, and how many rows of the Large tile's agenda fit its
// box. No drawing, no card, no translations: the host tests build this file (test/crossfade_ui).

#include <cstddef>
#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::home::tiles {

// What the tile says. The first that holds, top to bottom.
enum class CalState : uint8_t {
  NotSetUp,      // no calendar address on the card: "Not set up", "Set up ›"
  Updating,      // a fetch is running: "Updating"
  Failed,        // the last fetch brought nothing and no stored event is still to come: "Tap to retry"
  NeverFetched,  // calendars listed, nothing fetched yet: "Tap to load"
  Nothing,       // fetched, and no event in the days ahead: "Nothing coming up"
  Events,        // the events (after a failed fetch with "Could not update" in the head)
};
CalState calState(bool configured, bool updating, bool fetched, bool failed, bool haveEvents);
// A tap on the tile in this state fetches ("Tap to load", "Tap to retry"). No other state does.
inline bool calTapFetches(const CalState s) { return s == CalState::NeverFetched || s == CalState::Failed; }

// A moment on the device's own clock as whole minutes (any fixed origin: only differences and order are used).
int64_t calMinutes(int year, int month, int day, int hour, int minute);

// How an event stands against the clock.
enum class CalPhase : uint8_t {
  Ended,   // over: it drops off the tile
  Now,     // in progress
  Ahead,   // still to start
  AllDay,  // an all-day event (or the middle day of a longer one): neither "Now" nor ended while its day lasts
};
// An event that starts and ends at the same minute counts as ahead until that minute, then as ended.
CalPhase calPhase(bool wholeDay, int64_t start, int64_t end, int64_t now);

// One event still to come, as the picks below need it.
struct CalSlot {
  uint8_t day = 0;  // days after today that it is listed under
  CalPhase phase = CalPhase::Ahead;
};
// The event a Small tile shows, of slots in the calendar's order (by day; within a day all-day first, then by
// start), ended ones already left out: today's first timed event (in progress or ahead); failing that today's
// first all-day event; failing that the first event of a later day. -1 when there is none.
int calSmallPick(const CalSlot* slots, int count);

// The Wide tile's pages, one event each: today's all-day events first, then the next four others.
constexpr int kCalWideTimed = 4;
constexpr int kCalWidePages = 6;
// Fills out[] with the slots' indexes, in order. Returns the count (at most kCalWidePages).
int calWidePages(const CalSlot* slots, int count, uint8_t out[kCalWidePages]);

// The words for a day and a time. The caller gives its translations and the times already written by the clock
// setting ("11:00 am", "17:16").
struct CalWords {
  const char* now = "Now";
  const char* allDay = "All day";
  const char* tomorrow = "Tomorrow";
};
// The Small tile's large line: "Now", "11:00 am", "All day", "Tomorrow", "Wed 3:15 pm" (an all-day event of a
// later day: "Wed").
void calSmallWhen(const CalSlot& slot, const char* start, const char* weekday, const CalWords& words, char* out,
                  size_t cap);
// The Wide tile's last line: "11:00 am – 12:00 pm · Work", "Now · 11:00 am – 12:00 pm · Work", "All day · Astro",
// "Tomorrow · 9:05 am – 11:40 am · Gmail", "Sat 5 Dec · All day · Astro". date: the event's day ("Sat 5 Dec").
void calWideWhen(const CalSlot& slot, const char* start, const char* end, const char* date, const char* calendar,
                 const CalWords& words, char* out, size_t cap);

// The Large tile's agenda: a day's rows, then a rule, the next day's heading and its rows, as far as the box goes.
struct CalAgenda {
  uint8_t rows = 0;      // rows of the page's own day
  bool heading = false;  // the next day's heading is shown
  uint8_t nextRows = 0;  // rows under it (at least one when the heading is shown)
  int16_t height = 0;    // what all of it takes: never more than the room
};
// room: the height under the tile's head. dayCount: events of the page's day (0: one row says there are none);
// nextCount: events of the next day that has some. A heading is never shown without a row under it.
CalAgenda calAgenda(int room, int rowHeight, int headingHeight, int dayCount, int nextCount);

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
