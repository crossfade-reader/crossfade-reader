#pragma once

// What the tiles sleep screen shows, as plain text and numbers: read from the apps' saved data on the device
// (SleepHubRead.cpp), or made up in the simulator (SleepHubSim.cpp). Drawing (SleepHub.cpp) works from this alone,
// and the "has anything changed" check hashes it. About 3 KB: allocated in PSRAM for one draw, never on the stack.

#include <cstdint>

#include "SleepHubPlan.h"

namespace crossfade::sleephub {

struct Header {
  bool haveDate = false;  // the device knows the date and time
  uint8_t weekday = 0;    // 0 Sunday .. 6 Saturday (struct tm)
  uint8_t day = 1;        // 1-31
  uint8_t month = 0;      // 0 January .. 11
  uint8_t hour = 0;
  uint8_t minute = 0;
  bool twelveHour = false;
  int8_t battery = -1;  // percent; -1 unknown
  bool charging = false;
  bool showPercent = true;
};

// The lead tile: the book being read, or what plays.
struct Lead {
  enum class Kind : uint8_t { None, Book, Playing };
  Kind kind = Kind::None;
  char title[160] = {};
  char line1[96] = {};     // the author; what plays: the artist, author or show
  char line2[96] = {};     // what plays: the album, the chapter or the episode's date
  int8_t percent = -1;     // the book: how far it is read; -1 unknown
  char chapter[72] = {};   // the book: the chapter at the saved place ("" unknown)
  char picture[192] = {};  // a thumbnail BMP on the card: the book's cover or the art; "" none
};

struct WeatherTile {
  bool on = false;
  int16_t temperature = 0;
  int16_t high = 0;
  int16_t low = 0;
  char words[32] = {};    // the condition ("Clear")
  char soon[48] = {};     // "Rain from 4 pm"; "" when nothing changes soon
  char days[3][24] = {};  // "Wed 52°": the next days' highs
  uint8_t dayCount = 0;
};

struct CalendarTile {
  bool on = false;
  char day[24] = {};   // "" for today, "Tomorrow", "Wed"
  char time[16] = {};  // the next event's start ("10:30"), "Now", "All day"
  char title[72] = {};
  uint8_t more = 0;  // events after it on the same day
  struct Next {
    char when[16] = {};
    char title[72] = {};
  };
  Next next[2];  // the first two of them
  uint8_t nextCount = 0;
};

struct TransitTile {
  bool on = false;
  char stop[40] = {};
  char towards[40] = {};  // where the stop's trains head ("Northgate", "Northbound")
  struct Departure {
    char time[12] = {};  // "8:42", by the device's clock setting
    char line[12] = {};  // the departure's line as the feed names it ("N"); "" none
  };
  Departure departures[3];
  uint8_t count = 0;
};

struct PodcastsTile {
  bool on = false;
  uint16_t fresh = 0;       // new (not played) episodes
  char title[160] = {};     // the newest one's title
  char show[96] = {};       // its show
  char length[24] = {};     // "42 min"; "" unknown
  char others[2][64] = {};  // the other shows with new episodes, newest first
  uint8_t otherCount = 0;
};

struct HoroscopeTile {
  bool on = false;
  char sign[32] = {};       // the sign the reading names, or its theme
  char lines[3][256] = {};  // the day's lines, longest first (a tile keeps the first that fits)
  uint8_t lineCount = 0;
};

struct Data {
  Header header;
  Lead lead;
  WeatherTile weather;
  CalendarTile calendar;
  HoroscopeTile horoscope;
  TransitTile transit;
  PodcastsTile podcasts;

  bool has(const plan::Tile t) const {
    switch (t) {
      case plan::Tile::Weather:
        return weather.on;
      case plan::Tile::Calendar:
        return calendar.on;
      case plan::Tile::Horoscope:
        return horoscope.on;
      case plan::Tile::Transit:
        return transit.on;
      case plan::Tile::Podcasts:
        return podcasts.on;
    }
    return false;
  }
};

struct ReadOptions {
  bool lead = true;      // the lead tile is shown (the Tiles layout)
  bool playing = false;  // and is what plays, when something does
  int coverH = 126;      // the lead tile's cover height: the book's thumbnail is looked for at this size first
  int artSide = 126;     // and the art's side
  bool mayMake = false;  // a book's thumbnail that is not on the card yet may be made (slow; never while sound plays)
};

// Fills `out` from the apps' saved data (SleepHubRead.cpp). Never fetches; may read small files from the card (and
// with mayMake write the book's thumbnail).
void read(Data& out, const ReadOptions& options);

#ifdef SIMULATOR
// Simulator only (SleepHubSim.cpp): made-up content in place of read() while a sample is chosen. True when it filled
// `out`.
bool simSample(Data& out, const ReadOptions& options);
#endif

}  // namespace crossfade::sleephub
