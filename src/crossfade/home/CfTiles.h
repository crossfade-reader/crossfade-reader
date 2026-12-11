#pragma once

// The Tiles Home theme's grid: what each tile holds, where it sits, what a widget tile says, and how a tile is
// drawn. Home (CfHomeActivity) owns the screen; Settings > Display > Home tiles (CfHomeTilesActivity) edits the
// layout.
//
// The grid is two columns and five rows under the Continue block. A tile is Small (one cell), Wide (a whole row)
// or Large (two rows, full width). Tiles are packed in list order. A tile holds a section of the device (Books,
// Music, ...) or a widget (the date, the weather, ...). More and Settings can be moved but never removed: they
// are the way to everything that is not on Home.

#include <cstddef>
#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

class GfxRenderer;

namespace cf::home::tiles {

enum class Kind : uint8_t {
  None = 0,
  // Sections.
  Books = 1,
  Music,
  Audiobooks,
  Podcasts,
  More,
  Settings,
  // Widgets. The numbers are what a saved layout holds: they never change. 27 (Sun), 28 (Air and UV) and
  // 33 (Your reading) were widgets once: the weather tile and page show the Sun, the air and the UV now, and the
  // reading is the last part of the Horoscope page. A saved layout that holds one loads without it.
  DateTime = 20,
  LeAudio = 21,
  NewEpisodes = 22,  // "Podcasts": the new episodes
  FrontLight = 23,
  Todo = 24,
  Focus = 25,
  Weather = 26,
  Moon = 29,
  Sign = 30,  // "Horoscope"
  Stop1 = 31,
  Stop2 = 32,
  Calendar = 34,  // the next events (CfCalendarTile.h)
};

enum class Size : uint8_t { Small = 1, Wide = 2, Large = 4 };

struct Entry {
  Kind kind = Kind::None;
  Size size = Size::Small;
};

constexpr int kMaxEntries = 10;
constexpr int kRows = 5;
constexpr int kCells = kRows * 2;

struct Layout {
  Entry e[kMaxEntries];
  uint8_t count = 0;
};

// The saved layout (loaded on first use; the six sections when nothing is saved).
Layout& layout();
void save();
// Cells the layout's tiles take together (Small 1, Wide 2, Large 4).
int cellsUsed(const Layout& l);
// Makes a layout read from the card safe: kinds this build does not have (and the three retired widgets) and
// repeated entries beyond the list are dropped, a size a kind does not come in becomes Small, and More and Settings
// are put back if they are missing.
void repair(Layout& l);
// The six sections, as when nothing is saved.
void defaults(Layout& l);

inline bool isSection(const Kind k) { return k >= Kind::Books && k <= Kind::Settings; }
inline bool isWidget(const Kind k) { return k >= Kind::DateTime; }
// More and Settings: movable, never removed or replaced.
inline bool isFixed(const Kind k) { return k == Kind::More || k == Kind::Settings; }
// The tile's name (a section's name, a widget's name in the chooser).
const char* name(Kind k);
// Sizes a kind comes in, as a bit set of Size values. Sections are Small only.
uint8_t sizesFor(Kind k);
// A widget whose data comes over Wi-Fi (marked in the chooser: it does not update while LE Audio is connected).
bool needsWifi(Kind k);
// Every kind the chooser offers, sections first. Returns the count.
int allKinds(Kind* out, int max);

// The grid's measures. The width follows the screen; kGridW and kColW are the Picco's (480 px wide); a larger
// screen's Home scales the row height and the gap (CfScale.h).
constexpr int kGridX = 32;
constexpr int kGap = 10;
constexpr int kTileH = 98;
constexpr int kGridW = 480 - 2 * kGridX;
constexpr int kColW = (kGridW - kGap) / 2;  // 203

// Where a tile landed: its index in the layout, its box on the screen, and the grid's row height (kTileH on the
// Picco; a Large tile is two of them and a gap).
struct Placed {
  int index;
  int x, y, w, h;
  int cellH = kTileH;
};
// Packs the layout from `top` down, in a grid gridW wide from x = kGridX (the screen's width less 2 kGridX; kGridW on
// the Picco), rows tileH high with gap between (a larger screen's Home scales both, CfScale.h). Tiles that do not
// fit the five rows are left out. Returns the count.
int place(const Layout& l, int top, Placed* out, int max, int gridW, int tileH = kTileH, int gap = kGap);

// What a tile shows. A section has only its label. A widget has a small label, one large line and one small line;
// a Large widget may add up to five rows (a list). The Large weather, to-do, Moon and Horoscope tiles and the Wide
// Podcasts tile are drawn from their data by draw() itself (R2-*.dc.html); for them content() gives the page count
// and what to say when there is nothing to show (`plain`).
struct Content {
  char label[40] = {};
  char big[64] = {};
  char small[96] = {};
  char rows[5][64] = {};  // plain lines under the two (a Large tile)
  uint8_t nRows = 0;
  int8_t symbol = -1;  // a weather symbol (glyph::Wx) to draw before the large line; -1: none
  uint8_t pages = 1;  // more than 1: a sideways swipe turns the page, and "2/3" shows in the corner
  bool plain = true;  // false: a tile with its own drawing
};
// Fills `out` for this tile and page (wrapped into its pages). Cheap; safe on the render task.
void content(const Entry& e, int page, Content& out);

// Draws one tile in its box.
void draw(const GfxRenderer& r, const Placed& p, const Entry& e, const Content& c, int page);

// While Home fetches over Wi-Fi the tiles that depend on it say "Updating".
void setUpdating(bool on);

// Whether a Transit tile's own stop is set up (a tap on one that is not opens Home widgets).
bool stopTileSetUp(Kind k);

// What a tap on the Calendar tile does, as the tile stands on this page.
enum class CalendarTap : uint8_t {
  SetUp,  // "Set up ›": to Settings > Calendars
  Fetch,  // "Tap to load", "Tap to retry"
  Open,   // the Calendar page, at `day`
};
CalendarTap calendarTap(const Entry& e, int page, int& day);

// The show folder of the new episode the Podcasts tile shows on this page. False: none.
bool podcastShowAt(int page, char* folder, size_t cap);

// A tap on a widget that the tile handles itself (the front light: on or off). True when it did.
bool tapWidget(Kind k);

// The Wide Podcasts tile pages through this many of the newest new episodes.
constexpr int kEpisodePages = 4;
// Pages of the Wide Podcasts tile for `fresh` new episodes (1 when there is none: the tile then says so).
int episodePages(int fresh);
// An episode's length: "42 min", "1 h 5 min" (minFormat "%d min", hoursFormat "%d h %d min"); "" when unknown.
void durationText(uint32_t seconds, const char* minFormat, const char* hoursFormat, char* out, size_t cap);
// "Show · 25 Nov · 42 min": the parts that are not empty, with a middle dot between.
void joinParts(const char* a, const char* b, const char* c, char* out, size_t cap);

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
