#pragma once

// The pure parts of the Transit set-up screens (TransitSetupActivity): how the systems are laid out on pages, the
// stop a chosen station, line and direction make, and the words a set-up stop is listed by. No drawing, no SD
// card: host-tested in test/cosmos.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <TransitStations.h>
#include <TransitSystems.h>

#include <cstddef>
#include <cstdint>

#include "CosmosModel.h"

namespace cf::cosmos::setup {

// One line of the Systems screen: a label ("NEAR NEW YORK", "EUROPE") or a system.
struct SystemItem {
  const ::cosmos::transit::SystemInfo* info = nullptr;  // nullptr: a label
  bool near = false;                                    // the label is the "near" one
  ::cosmos::transit::Region region = ::cosmos::transit::Region::NorthAmerica;
  uint8_t page = 0;
};
constexpr int kMaxSystemItems = 64;  // 41 systems and a label for each group on each page it runs over

// The systems in the order the screen lists them: those near the place first (when there is a place and any is
// near), then the others by region, each group under its label. Laid out on pages of `room` px with rows of
// `row` px and labels of `label` px (the label's gap above it included): each group follows the one before it on
// the same page, its label starting a new page only when fewer than two of its rows would fit under it there, and
// a group that runs over a page has its label again on the next. Returns the item count; pages gets the page count.
int planSystems(bool hasPlace, float latitude, float longitude, int room, int row, int label, SystemItem* out,
                int max, int& pages);

// The stop for a station's line and direction (and the line's other direction when it has exactly two).
void makeStop(const ::cosmos::transit::SystemInfo& info, const ::cosmos::transit::StationInfo& station,
              const ::cosmos::transit::LineInfo& line, const ::cosmos::transit::DirectionInfo& direction,
              const ::cosmos::transit::DirectionInfo* other, Stop& out);

// A set-up stop as the Transit screen lists it: "New York Subway · Times Sq-42 St" and "N · Astoria-Ditmars Blvd".
void slotTitle(const Stop& stop, char* out, size_t cap);
void slotDetail(const Stop& stop, char* out, size_t cap);

}  // namespace cf::cosmos::setup

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
