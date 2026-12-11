#pragma once

// The stops the firmware carried before 5m (New York and London only), kept for what was saved from them: since
// 5m a stop is chosen from its system's station list on the SD card (TransitSetupActivity), and upgrade() below
// turns a stop saved by an older build into that form. Ported from WriteInk's src/cosmos/CosmosStations (the NYC
// bus entries left out with the buses).
// NYC subway parent stop IDs are from MTA's GTFS static stops.txt; TfL ids are NaPTAN StopPoint ids (TfL Unified
// API). Facts (identifiers and station names), not copied code: see the report on the cosmos-data branch.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>

#include "CosmosModel.h"

namespace cf::cosmos::stations {

struct Station {
  ::cosmos::transit::System system;
  const char* id;     // GTFS parent stop, TfL naptan id
  const char* name;   // as a tile shows it
  // Space-separated routes / TfL line ids stopping here. A TfL line carries its platforms' bound after a colon:
  // ":NS" Northbound / Southbound, ":EW" Eastbound / Westbound (each line's own, as TfL's arrivals name them).
  const char* lines;
  const char* first;  // subway: direction 1 ("N") and what it heads for
  const char* firstTowards;
  const char* second;  // direction 2
  const char* secondTowards;
};

// One line at a station with its two directions (platform words and what each heads for).
struct Line {
  char line[16] = {};
  const char* first = "";
  const char* firstTowards = "";
  const char* second = "";
  const char* secondTowards = "";
};

int count(::cosmos::transit::System system);
int lineCount(const Station& station);
// The index-th line of a station (0 .. lineCount - 1).
Line lineAt(const Station& station, int index);
// The index-th station of a system (0 .. count - 1); the first station of the list when out of range.
const Station& at(::cosmos::transit::System system, int index);
// The bundled entry for a stop, or nullptr when it was typed.
const Station* find(const Stop& stop);

// Fills a stop from a bundled station: its first line and first direction (upgraded).
void apply(Stop& stop, const Station& station);
// A stop saved before 5m (a system number, an id, a line and a direction) made whole in the 5m form, so that it
// keeps working with no set-up: its system by what the id and line say (the Staten Island Railway, the DLR, the
// Overground, the Elizabeth line and the trams were "NYC subway" or "London" before), the subway's platform ids
// and feed, the line's mark, and the other direction. Does nothing to a stop already in the 5m form. Safe to call
// again.
void upgrade(Stop& stop);
// The other direction's "towards" for a bundled stop (its line's other direction; "" when typed or unknown).
const char* otherTowards(const Stop& stop);

// The platform word of a London stop's other direction ("Northbound" -> "Southbound", "Eastbound" -> "Westbound"),
// bundled or typed; "" for any other stop, or one with no bound chosen (it takes every platform already).
const char* otherPlatform(const Stop& stop);

}  // namespace cf::cosmos::stations

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
