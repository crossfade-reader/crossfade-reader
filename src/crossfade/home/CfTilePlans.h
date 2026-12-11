#pragma once

// What the Transit and Horoscope tiles show, worked out from their data: which stop and direction each page of a
// Transit tile holds, which of a stop's fetched arrivals are still to come, how a line and its direction are
// written, and how many pages the Large Horoscope tile takes. No drawing, no card, no translations: the host tests
// build this file (test/crossfade_ui).

#include <cstddef>
#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::home::tiles {

// --- Transit -----------------------------------------------------------------------------------------------------

// One page of a Transit tile: a stop (0 or 1) and which way.
struct StopPage {
  uint8_t stop = 0;
  bool other = false;  // the stop's other direction (the subway's other platform, a London line's other bound)
};
constexpr int kStopPages = 4;
// The pages a sideways swipe turns through. The Transit tile (first 0): each stop that is set up, the first stop
// first, then each one's other direction where the data holds it, so one swipe goes from the first stop to the
// second. The Second Transit tile (first 1): its own stop, then its other direction. Returns the count (0 when the
// tile's own stop is not set up).
int stopPages(int first, const bool configured[2], const bool hasOther[2], StopPage out[kStopPages]);

// A stop's fetched arrivals against the time now.
enum class ArrivalState : uint8_t {
  None,    // the answer held no arrival for the stop's line and platform
  Live,    // some are still to come
  Passed,  // it held some, and every one has gone by: the data is out of date, not the trains absent
};
struct Upcoming {
  static constexpr int kMax = 3;
  ArrivalState state = ArrivalState::None;
  uint8_t count = 0;        // arrivals to show, soonest first
  uint8_t index[kMax] = {};  // each one's place in the fetched list (for its line)
  uint32_t at[kMax] = {};    // UTC
  int16_t minutes[kMax] = {};  // whole minutes from now; 0: due
  uint8_t gone = 0;          // fetched arrivals that have passed
};
// An arrival counts as gone 30 s after its time. times: soonest first. now 0 (no clock, no feed time): every
// arrival is still to come, and minutes are 0.
void upcoming(const uint32_t* times, int count, uint32_t now, int max, Upcoming& out);

// What a Transit tile says for a stop (Transit-TileStates.dc.html). The first that holds, top to bottom.
enum class StopState : uint8_t {
  NotSetUp,      // "Not set up", "Set up ›"
  Updating,      // a fetch is running: "Updating"
  Failed,        // the last fetch did not bring this stop and nothing fetched is still to come: "Tap to retry",
                 // "Could not update"
  NeverFetched,  // "Tap to load"
  Fresh,         // the arrivals, "Updated 3:15" (after a failed fetch: "Could not update" in its place)
  Passed,        // every fetched train has gone ("Tap to refresh"), or the answer held none (noneSoon: "None soon");
                 // "Updated 3:15"
};
StopState stopState(bool configured, bool updating, bool fetched, bool failed, ArrivalState arrivals);
// A fetched stop with no train left to show: true when the answer listed none for it ("None soon"), false when the
// trains it listed have all gone by ("Tap to refresh"). After a failed fetch it is not taken as none. listed: the
// arrivals the answer held for what is shown (a direction on the tile, both on the Transit page).
inline bool noneSoon(const int listed, const bool failed) { return listed == 0 && !failed; }

// The line as a tile names it: the feed's own name where it is the same word ("victoria" -> "Victoria"), else the
// line with its first letter raised ("F", "Central"); "" for a stop that takes every line.
void lineName(const char* line, const char* feedRoute, char* out, size_t cap);
// Where a direction heads. London's is its platform word ("Northbound"); the subway's is "to Manhattan" (toFormat
// "to %s"), or "Northbound" / "Southbound" for a stop typed with only N or S.
void directionText(bool london, const char* towards, const char* toFormat, char* out, size_t cap);
// Whether a direction's name is a word for the way itself ("Northbound", "Inbound", "Outbound"), which a tile
// writes as it is, and not a place ("Manhattan", "Grand Central"), which it writes as "to ...".
bool boundWord(const char* towards);

// --- Horoscope ---------------------------------------------------------------------------------------------------

// The Large Horoscope tile's pages.
struct SignPlan {
  uint8_t pages = 1;
  // true: the whole reading and the five scores share page 1, and page 2 (when there are transits) lists the
  // transits. false with 3 pages: the day's line and the overall score, more of the reading, the five scores.
  bool compact = false;
};
// For today's personal reading (the tile has pages only with one). readingLines: the lines the whole reading takes
// across the tile. roomLines: the lines that fit on page 1 over the five scores. Both are measured with the tile's
// own font.
SignPlan signPlan(int readingLines, int roomLines, int transitCount);

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
