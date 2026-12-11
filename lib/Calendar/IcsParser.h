#pragma once

// A streaming iCalendar (.ics, RFC 5545) reader that keeps only what a small screen shows: the events of a window of
// days, as Occurrences on the device's clock (CalEvents.h).
//
// Feeds run to several megabytes with years of history, so the text is never held: feed() takes it in pieces of any
// size, works line by line (folded lines joined, CRLF or LF) and keeps one event at a time. An event outside the
// window costs nothing once its END:VEVENT is read. The object itself is about 25 KB; allocate it once (in PSRAM on
// the device) rather than on a stack.
//
// Read: VEVENT with SUMMARY, LOCATION, DTSTART, DTEND, DURATION, STATUS (CANCELLED events are left out), UID, RRULE
// (CalRecur.h), EXDATE and RECURRENCE-ID (an event carrying one replaces that one occurrence of the repeating event
// with the same UID, wherever in the file it comes); VTIMEZONE (STANDARD / DAYLIGHT with TZOFFSETFROM, TZOFFSETTO,
// DTSTART and a yearly RRULE); X-WR-CALNAME. Everything else is skipped, as is anything malformed.
//
// Times: a UTC time (ending in Z) or one with TZID= is converted to the device's clock through LocalOffset. TZID=
// uses the feed's own VTIMEZONE when one with that name was read BEFORE the event, else the built-in table
// (CalZones.h); when neither knows the zone the time is shown as written (taken as the device's own), counted in
// Stats::unknownZoneTimes and its zone named in Stats::unknownZones. Floating times and all-day dates are the device's own by definition.
//
// Not read: RDATE, RANGE=THISANDFUTURE on RECURRENCE-ID, VTODO / VJOURNAL / VFREEBUSY, alarms, attendees.

#include <cstddef>
#include <cstdint>

#include "CalEvents.h"
#include "CalRecur.h"
#include "CalZones.h"

namespace cal {

// Seconds the device's clock is ahead of UTC at a UTC time (daylight saving included).
using LocalOffset = int32_t (*)(int64_t utc, void* context);

struct IcsStats {
  bool sawCalendar = false;      // BEGIN:VCALENDAR was read: the text is a calendar at all
  bool sawEnd = false;           // and END:VCALENDAR: it is whole
  uint32_t events = 0;           // VEVENT blocks read
  uint32_t added = 0;            // occurrences put in the list (before the list's own cap)
  uint32_t cancelled = 0;        // events left out as STATUS:CANCELLED
  uint32_t malformed = 0;        // events left out: no usable DTSTART
  uint32_t badLines = 0;         // property values that could not be read (the property was ignored)
  uint32_t longLines = 0;        // lines longer than the line buffer (cut)
  uint32_t unknownZoneTimes = 0;  // events whose TZID no one could resolve (shown on the device's clock)
  uint32_t unsupportedRules = 0;  // repeating events with a rule not handled (only their first date is shown)
  uint32_t overridden = 0;       // occurrences replaced or removed by a RECURRENCE-ID event
  // The zones no one could resolve, by name (the first few), and on how many events each.
  static constexpr int kMaxUnknownZones = 4;
  struct UnknownZone {
    char id[64] = {};
    uint32_t events = 0;
  };
  UnknownZone unknownZones[kMaxUnknownZones];
  uint8_t unknownZoneCount = 0;
};

// One occurrence as it was put in the list, for a log: its time as the feed wrote it ("2026-12-04 11:00
// America/New_York", "2026-12-04 16:00 Z", "2026-12-04 11:00 (no zone)", "2026-12-04 (all day)"), the instant in
// UTC when it is one (hasUtc), and its start on the device's clock (wall seconds).
using OccurrenceTrace = void (*)(void* context, const char* written, bool hasUtc, int64_t utc, int64_t deviceWall);

class IcsParser {
 public:
  static constexpr int kLineMax = 1024;

  // Occurrences touching [windowStart, windowStart + windowDays days) are added to `out` with `calendar` as their
  // subscription index. windowStart is a midnight on the device's clock (wall seconds).
  IcsParser(EventList& out, int64_t windowStart, int windowDays, LocalOffset localOffset, void* context,
            uint8_t calendar);

  // Reports the first `count` occurrences added (none by default).
  void setTrace(OccurrenceTrace trace, void* context, int count) {
    trace_ = trace;
    traceContext_ = context;
    traceLeft_ = count;
  }

  void feed(const char* data, size_t length);
  // After the last piece: reads the last line and applies the RECURRENCE-ID replacements.
  void finish();

  const IcsStats& stats() const { return stats_; }
  // The feed's X-WR-CALNAME ("" when it has none).
  const char* calendarName() const { return calendarName_; }

 private:
  enum class Kind : uint8_t { None, Date, Floating, Utc, Zoned };
  struct Stamp {
    int64_t wall = 0;
    Kind kind = Kind::None;
    int8_t zone = -1;  // Zoned: index into zones_
  };
  struct Excluded {
    int64_t slot;
    int32_t day;
    bool dateOnly;
  };
  struct Override {
    uint32_t uid;
    int64_t slot;
    int32_t day;
    bool dateOnly;
  };
  struct Draft {
    static constexpr int kMaxExcluded = 96;
    bool cancelled = false;
    bool hasRule = false;
    bool hasDuration = false;
    Stamp start;
    Stamp end;
    Stamp recurrenceId;
    int64_t duration = 0;
    uint32_t uid = 0;
    RRule rule;
    Excluded excluded[kMaxExcluded];
    uint8_t excludedCount = 0;
    char title[sizeof(Occurrence::title)] = {};
    char location[sizeof(Occurrence::location)] = {};
  };
  enum class Block : uint8_t { Outside, Calendar, Event, Zone, Observance, Other };

  void line();
  void property(const char* name, const char* params, const char* value);
  void eventProperty(const char* name, const char* params, const char* value);
  void zoneProperty(const char* name, const char* value);
  void endEvent();
  void endObservance();
  bool readStamp(const char* params, const char* value, Stamp& out, bool countUnknown);
  int zoneIndex(const char* tzid);
  // UTC for an instant; the wall time itself for a floating or all-day value.
  int64_t slotOf(const Stamp& stamp) const;
  int64_t deviceWall(const Stamp& like, int64_t slot) const;
  void addOccurrence(int64_t startWall, int32_t slotDay, uint8_t flags);
  static bool recurVisit(void* context, int32_t day);
  bool excludedAt(int64_t slot, int32_t day) const;

  // A long-lived calendar names many zones (travel, invitations): each VTIMEZONE block and each built-in zone
  // used takes one place.
  static constexpr int kMaxZones = 40;
  static constexpr int kMaxOverrides = 160;

  EventList& out_;
  int64_t windowStart_;
  int64_t windowEnd_;
  LocalOffset localOffset_;
  void* context_;
  uint8_t calendar_;
  OccurrenceTrace trace_ = nullptr;
  void* traceContext_ = nullptr;
  int traceLeft_ = 0;
  IcsStats stats_;

  // Line assembly.
  char line_[kLineMax];
  int lineLength_ = 0;
  bool lineCut_ = false;
  bool atLineStart_ = true;
  bool haveLine_ = false;

  // Where in the file we are.
  Block block_ = Block::Outside;
  Block otherReturn_ = Block::Outside;
  int otherDepth_ = 0;

  Draft draft_;
  int64_t draftLength_ = 0;  // the event being added: its length in seconds
  Zone zones_[kMaxZones];
  bool zoneFromFeed_[kMaxZones] = {};
  int zoneCount_ = 0;
  Zone zoneDraft_;
  Observance observanceDraft_;
  bool observanceHasFrom_ = false;
  bool observanceHasTo_ = false;
  bool observanceHasStart_ = false;
  Override overrides_[kMaxOverrides];
  int overrideCount_ = 0;
  char calendarName_[32] = {};
  int32_t scratch_[kRecurScratch];
};

// Copies an .ics text value into out, unescaped (\n and \N become a space, \, \; \\ their character), with control
// characters as spaces, runs of spaces as one, ends trimmed, cut on a UTF-8 character boundary to fit.
void unescapeText(const char* value, char* out, size_t cap);

}  // namespace cal
