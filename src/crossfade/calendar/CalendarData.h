#pragma once

// The read-only calendar for CrossFade: events from up to six subscribed .ics feeds, for the days ahead.
//
// Subscriptions are lines of /data/calendars.txt on the card: an address (https:// or webcal://), or
// "Name = address"; blank lines and lines starting with # are ignored. A calendar with no name given shows the
// feed's own (X-WR-CALNAME), else "Calendar 1", "Calendar 2"...
//
// Reading: the functions below copy plain data out under a lock and do no card I/O, so they are cheap and safe from
// the render task. "Today" is taken from the clock on every call, so days move on without a fetch and past days
// drop out by themselves. version() changes whenever what they return may have changed through a fetch or a
// settings change (not when the day changes): keep the last value and repaint when it differs.
//
// Fetching happens only when asked: fetchAll() downloads every calendar that is switched on, over a Wi-Fi connection
// the CALLER has already brought up, and stores what it parsed on the card. It never starts or stops Wi-Fi and never
// restarts the device.
//
// Times are on the device's own clock (Settings > Clock: time zone and daylight saving), whatever zone the feed
// wrote them in. The parsing, recurrence rules and time zone handling are lib/Calendar (host-tested).
//
// Files on the card:
//   /data/calendars.txt                    the subscriptions (written by the user; only read here). /calendars.txt
//                                          is taken too when the first is missing
//   /.crosspoint/crossfade/calendar-status.txt   how the last update went, calendar by calendar (so the pages can
//                                          say after the restart that ends a Wi-Fi session)
//   /.crosspoint/crossfade/calendar.txt    days to show, calendars switched off, names learned from the feeds
//   /.crosspoint/crossfade/calendar.bin    the events of the last fetch
//   /.crosspoint/crossfade/calendar.tmp    a download in progress (removed after)

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

namespace cf::calendar {

constexpr int kMaxCalendars = 6;
constexpr int kMaxEvents = 400;  // kept from a fetch, over all calendars (the nearest ones when there are more)

struct DateTime {
  int16_t year = 0;
  uint8_t month = 0;    // 1-12
  uint8_t day = 0;      // 1-31
  uint8_t hour = 0;     // 0-23
  uint8_t minute = 0;
  uint8_t weekday = 0;  // 0 Monday ... 6 Sunday
};

// How an event sits in the day eventsOn() lists it under (an event that spans days is listed on each).
enum class Part : uint8_t {
  Whole,   // starts and ends that day
  First,   // starts that day and runs past midnight
  Middle,  // covers the whole day
  Last,    // began on an earlier day and ends that day
};

struct Event {
  char title[72] = {};
  char location[56] = {};   // "" when none
  char calendar[24] = {};   // the calendar's name
  DateTime start;           // local
  DateTime end;             // local; an all-day event's end is the day AFTER its last day (midnight)
  bool allDay = false;      // an all-day event
  bool wholeDay = false;    // eventsOn(): show as "All day" on that day (allDay, or Part::Middle)
  Part part = Part::Whole;  // eventsOn() only
};

enum class FetchResult : uint8_t {
  Ok,              // every calendar switched on was fetched
  Partial,         // some were; the others keep the events they had
  Failed,          // none could be fetched: everything stays as it was
  NotConfigured,   // no subscriptions file, or no address in it
  NothingEnabled,  // every calendar is switched off
  NoClock,         // the device does not know the date
  LowMemory,       // too little internal RAM for a TLS connection now
  Busy,            // a fetch is already running
};

// --- Loading ----------------------------------------------------------------------------------------------------

// Reads the subscriptions, the settings and the saved events from the card, once (later calls return at once). Main
// task. Every function below calls it itself except the readers (configured(), eventsOn(), next(), today(),
// version(), the texts), which return "nothing" until it has run: call it early, e.g. in Home's onEnter.
void load();
// Reads /data/calendars.txt again (the file may have been changed over USB or file transfer). Main task; the pages
// call it when they open, fetchAll() calls it itself.
void reloadSubscriptions();

// --- Reading (any task, no I/O) -----------------------------------------------------------------------------------

// A subscriptions file with at least one address exists.
bool configured();
// Today on the device's clock; false when the device does not know the date (then nothing below returns events).
bool today(DateTime& out);
// The events on the day `dayOffsetFromToday` days after today (0 = today), of the calendars switched on: all-day
// first, then by start. Returns how many were written (at most max). Days beyond the fetched window are empty.
int eventsOn(int dayOffsetFromToday, Event* out, int max);
// The event to show as "next", within 7 days: the earliest timed event of today that has not ended; failing that
// an all-day event of today; failing that the first event of the coming days. False when there is none.
bool next(Event& out);
// Changes whenever the events or the settings change. 0 before load().
uint32_t version();
// How many days ahead are shown and fetched: 7, 14, 30 or 60 (30 unless changed). Events exist for today and that
// many days after it, counted from the day of the last fetch.
int windowDays();
// When the events were last fetched: "Today 17:16", "Yesterday 9:02", "30 Nov 17:16" ("5:16 pm" style with the
// 12-hour clock setting), "Never". Translated. The pointer stays valid; the text is rewritten by the next call.
const char* lastUpdateText();
// True when the events were last fetched today (for a short "Updated 17:16").
bool updatedToday();
// The time of the last fetch alone ("17:16", "5:16 pm"); "" when never.
const char* lastUpdateTimeText();
// The last fetchAll()'s outcome as a short line: "" after a clean fetch (or none since the device started),
// "Work: not updated", "Could not update", "Clock not set: not updated"... Translated; valid as lastUpdateText().
const char* resultText();
FetchResult lastResult();
// Event times of the last fetch whose time zone neither the feed nor the built-in table described; they are shown
// as if written in the device's zone.
uint32_t unknownZoneTimes();
// True while fetchAll() runs.
bool fetching();
// The last fetch that brought events: false when there never was one. at: when, on the device's clock; ageMinutes:
// how long ago that is (0 without a clock, or when the clock is behind it).
bool lastFetch(DateTime& at, int32_t& ageMinutes);
// The names of the calendars switched on, in file order, as one line ("Home · Work"). Returns how many there are.
int enabledCalendars(char* names, int cap);

// --- The calendars (Settings > Calendars) ---------------------------------------------------------------------------

int calendarCount();
// The name shown for calendar `index` (0-based, in file order) and whether it is switched on; false past the end.
bool calendarInfo(int index, char* name, int nameCap, bool& enabled);
// Main task: saved at once. A calendar switched off is hidden at once and skipped by the next fetch; one switched
// on shows its events from the next fetch.
void setCalendarEnabled(int index, bool enabled);
// 7, 14, 30 or 60 (anything else is taken as 30). Main task: saved at once. A longer window fills at the next fetch.
void setWindowDays(int days);

// --- What was found (Settings > Calendars says it) ----------------------------------------------------------------------

// The subscriptions file as it was last read.
enum class FileState : uint8_t {
  Ok,            // read (linesNotRead may still be above 0)
  Missing,       // no calendars.txt (nearMiss: a file that looks like it was meant, "calendars.txt.rtf")
  NotPlainText,  // a rich-text document
  Unreadable,    // there, but it could not be read (empty, or over 8 KB)
};
struct FileStatus {
  FileState state = FileState::Missing;
  int lines = 0;         // lines that are not blank or comments
  int accepted = 0;
  int linesNotRead = 0;
  char nearMiss[32] = {};
};
void fileStatus(FileStatus& out);
// One plain line for the page when the file has a problem: "No calendars.txt on the card", "calendars.txt is not
// plain text", "calendars.txt: 1 line not read"; "" when all of it was read. Translated; valid as lastUpdateText().
const char* fileStatusText();

// How calendar `index` came out of the last update.
enum class CalendarState : uint8_t {
  NotFetched,     // no update since it was added
  Fetched,        // events: how many it has in the window
  CouldNotFetch,  // no answer, an error, or an answer cut short; it keeps the events it had
  NotACalendar,   // an answer that is not an .ics calendar (a sign-in page, an error text)
};
bool calendarStatus(int index, CalendarState& state, int& events);
// "12 events", "Could not fetch", "Not a calendar", "Not fetched yet". Translated.
void calendarStatusText(int index, char* out, int cap);

// --- Fetching ---------------------------------------------------------------------------------------------------

// Downloads and parses every calendar switched on, blocking the caller (a download of a few MB takes as long as the
// connection needs; parsing follows from the card). MAIN TASK ONLY, and only with Wi-Fi already connected: it does
// not start, stop or check Wi-Fi, and never restarts the device. Each feed goes to a temporary file on the card and
// is parsed from there as a stream. A calendar that fails keeps the events it had; when all fail nothing changes.
// The result is kept for lastResult() / resultText().
// keepGoing (7b2, optional): asked before each calendar and as one comes in; false stops the fetch there. A calendar cut
// short is never taken (its temporary file goes), the ones not reached keep their events and states, and the ones that
// came are kept (Partial). Stopped before any came: nothing changes, Busy is returned.
FetchResult fetchAll(bool (*keepGoing)(void* context) = nullptr, void* context = nullptr);
// For the Wi-Fi session: an update was asked for, but the session could not get on the network, so fetchAll() never
// ran. Kept as "Could not update" (and every calendar switched on as CouldNotFetch) when calendars are set up.
void noteNotFetched();

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
