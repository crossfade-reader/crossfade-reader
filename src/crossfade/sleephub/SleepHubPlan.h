#pragma once

// The tiles sleep screen's rules, without drawing, the card or translations (the host tests build this file:
// test/sleephub): which tiles are shown and in what order, how the Tiles layout arranges them, how a column of
// tiles is fitted into the room between the header and the logo, which transit departures are still to come, how
// the clock is written, and where the header's parts sit on a screen of any size.

#include <cstddef>
#include <cstdint>

namespace crossfade::sleephub::plan {

// --- Which tiles -------------------------------------------------------------------------------------------------

enum class Tile : uint8_t { Weather, Calendar, Horoscope, Transit, Podcasts };
constexpr int kTileCount = 5;

// The order tiles are taken in: Settings > Display > App set-up's rows (City, Calendars, Horoscope, Transit stops),
// which is also the order of More > Apps' four pages; Podcasts has no set-up row and comes last.
constexpr Tile kOrder[kTileCount] = {Tile::Weather, Tile::Calendar, Tile::Horoscope, Tile::Transit, Tile::Podcasts};

constexpr int kMaxTiles = 4;  // the Tiles layout: the lead tile, then up to four
// The Wide layout: every tile that has data, as many as fit the room (wideColumn()); 6p: it was three whatever the
// room, so with Weather, Calendar and Horoscope set the transit board never came in, over a third of the screen empty.
constexpr int kMaxWideTiles = kTileCount;

// The tiles that have something to show (have[] by Tile), in kOrder, at most `max`. A tile without data is left
// out, and the ones after it move up. Returns the count.
int choose(const bool have[kTileCount], int max, Tile out[]);

// How the Tiles layout arranges n tiles: Small (half the width, two to a row) or Wide (a row of its own). Four: two
// rows of two. Three: a row of two, then the third across the width. Two or one: each across the width.
enum class Shape : uint8_t { Small, Wide };
void shapes(int n, Shape out[]);
// The rows the Tiles layout makes of n tiles (a row of two Small tiles, or one Wide tile).
int rowCount(int n);

// --- Fitting a column into the room ------------------------------------------------------------------------------

// A block of the column (the lead tile, a row of tiles): the height it asks for and the least it can make do with.
struct Block {
  int natural = 0;
  int least = 0;
};
// Fits blocks top down into `room` with `gap` between them: each gets its natural height when all fit; else the
// blocks give up height toward their least, the last first; blocks that still do not fit are left out from the
// end. heights[] gets each shown block's height. Returns how many are shown.
int stack(const Block* blocks, int n, int gap, int room, int* heights);

// The Wide layout's column: the tiles that have data (have[], by Tile) in kOrder, each at the natural height blocks[]
// (by Tile; a tile without data is not looked at) asks for. 6p round 7: no tile is shortened to let another in: when
// they do not all fit at their natural heights, a whole tile is left out and the rest tried again, Horoscope first,
// then Podcasts, then the last of kOrder still shown. Only a single tile that is taller than the room on its own
// gives up spare height (stack()). out[] gets the tiles shown, in kOrder, heights[] their heights (kTileCount each).
// Returns how many are shown.
int wideColumn(const bool have[kTileCount], const Block blocks[kTileCount], int gap, int room, Tile out[],
               int heights[]);

// --- Transit -----------------------------------------------------------------------------------------------------

// The departures still to come at `now` (UTC seconds): the indexes of the first `max` whose time is now or later.
// times: soonest first. now 0 (no clock): none, as no time can be trusted then. Returns the count.
int departuresLeft(const uint32_t* times, int count, uint32_t now, int max, uint8_t* out);

// --- Weather -----------------------------------------------------------------------------------------------------

// The first of the coming hours that brings rain or snow, when it is dry now: hours[] are the hours' starts (UTC),
// soonest first, wet[] whether each is a wet one. An hour that has ended by `now` is passed over. -1: none (or it
// is wet now).
int firstWetAfter(const uint32_t* hourStart, const bool* wet, int n, uint32_t now, bool wetNow);

// --- The clock ---------------------------------------------------------------------------------------------------

// "8:15"; with the 12-hour clock "12:45" (no am / pm: the digits alone); the 24-hour clock "23:45", "0:05" (the hour
// without a leading zero, as the rest of CrossFade writes times).
void clockText(int hour, int minute, bool twelveHour, char* out, size_t cap);
// The widest the clock can be in a format, from each digit's advance and the colon's (any unit). The header keeps
// room for it so that the day's name keeps its size all day.
int widestClock(const int digitW[10], int colonW, bool twelveHour);
// The first of `count` candidate widths (largest face first) that fits in `room`; -1 when none does.
int firstFit(const int* widths, int count, int room);

// --- The screen --------------------------------------------------------------------------------------------------

// Where things sit on a screen w x h. The design is the Picco's 480 x 800 (the mock-up's own measures); a taller
// screen is drawn larger by Home's rule (ui::scaleFor, CfScale.h): 540 x 960 at 1.2 with the text one size up,
// 552 x 768 at 1.0 (the room under the tiles shrinks instead).
struct Frame {
  int w = 480;
  int h = 800;
  int milli = 1000;  // the scale in thousandths
  int fontStep = 0;  // Inter sizes added to the design's
  int side = 28;     // margin at the left and right
  int gap = 12;      // between tiles
  int batteryBase = 50;
  int dayBase = 112;     // the day's name
  int clockBase = 144;   // the clock's digits and the date under the day's name
  int headGap = 12;      // least space between the day and date and the clock
  int contentTop = 168;  // the first tile's top
  int footBottom = 784;  // the logo's lower edge
  int footGap = 16;      // least space between the last tile and the logo
  // A 480 x 800 measure at this scale.
  int px(int v) const { return v >= 0 ? (v * milli + 500) / 1000 : -((-v * milli + 500) / 1000); }
  int innerW() const { return w - 2 * side; }
  // The room for tiles from contentTop down to the logo (logoH tall) and its gap.
  int room(int logoH) const { return footBottom - logoH - footGap - contentTop; }
};
Frame frameFor(int w, int h);

}  // namespace crossfade::sleephub::plan
