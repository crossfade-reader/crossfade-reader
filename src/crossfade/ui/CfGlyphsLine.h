#pragma once

// What to draw for a train line on a Transit tile, worked out from the data (no bitmaps, no drawing here: the host
// tests build this file; cf::glyph::lineMark in CfGlyphs.h draws it).
//
// New York subway: the route's letter or number, white in a black disc ("A", "6"; an express "6X" is the "6", the
// shuttles are "S", the Staten Island Railway "SI").
// London: the line's name, white in a black bar ("Victoria"), or its three-letter short name where the full name
// does not fit ("VIC"). A line this table does not know gets its first three letters.
// Every other system (the railroads, the light rails): the plain mark, the line's short code, white in a black bar
// ("BAB", "RED", "U1"), so that no Transit tile is without one.

#include <cstdint>

namespace cf::glyph {

struct LineMark {
  enum class Shape : uint8_t { None, Disc, Bar };
  Shape shape = Shape::None;
  char text[5] = {};   // the disc's letter(s), or the bar's short name
  char full[20] = {};  // the bar's full name ("Hammersmith & City"); empty for a disc
};

// style: cosmos::transit::MarkStyle's number (1 the New York subway's disc, 3 London's bar, 4 the plain bar).
// line: the line the stop was set up for ("F", "victoria"; for the plain bar its short code, "BAB"); when empty (a
// stop that takes every line), feedRoute: the next arrival's line as the feed names it. Shape::None when neither
// names a line, or for a style not in this list.
LineMark lineMark(int style, const char* line, const char* feedRoute);

}  // namespace cf::glyph
