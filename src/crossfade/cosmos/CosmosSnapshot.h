#pragma once

// The public structs of CosmosData.h made from the State, and what updateLocal() computes: pure functions, no
// locks, no I/O, no translations (the word fields are left empty; CosmosStore.cpp fills them). Host-tested in
// test/cosmos.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>

#include "CosmosData.h"
#include "CosmosModel.h"

namespace cf::cosmos::snapshot {

Condition conditionOf(int wmoCode);

// clock12: the day's sentence names hours as "2 pm" (else "14:00").
bool makeWeather(const State& s, bool clock12, Weather& out);
bool makeSun(const State& s, Sun& out);
bool makeAir(const State& s, Air& out);
bool makeMoon(const State& s, Moon& out);
bool makeSky(const State& s, Sky& out);
bool makeArrivals(const State& s, int stop, Arrivals& out);
// As makeArrivals, for a stop with nothing fetched too (cosmos::stop()): true when the stop is set up.
bool makeStop(const State& s, int stop, Arrivals& out);
// localDay: today's local day number, or 0 when unknown. A reading for another day is not shown (a daily reading
// read the next day would mislead); without a clock the last one is.
bool makeReading(const State& s, int32_t localDay, Reading& out);
// The sign a reading names ("leo", any case) as 0 Aries ... 11 Pisces; Reading::kNoSign for anything else.
uint8_t signOfKey(const char* key);
// What makeReading() would do for that day, and why.
ReadingState readingState(const State& s, int32_t localDay);
// After reading.bin was read into s.reading (ok: the file was there and this build's): a valid reading gets its
// summary, anything else leaves no reading. Returns whether a reading is held.
bool adoptReading(State& s, bool ok);

// The reading as the Horoscope page shows it under YOUR READING: the theme, the paragraph (or the first blurb when
// there is none) and the tip, each a paragraph of its own; those that are empty are left out.
struct ReadingText {
  static constexpr int kParts = 3;
  const char* parts[kParts] = {};
  int count = 0;
  char tip[200] = {};
};
// tipFormat: "Tip: %s". The parts point into `r` and `out`: both must outlive their use.
void readingText(const Reading& r, const char* tipFormat, ReadingText& out);

// A transit's name as a line of text: the API's "Venus Trine Natal True Node" as "Venus trine natal True Node".
void transitTitle(const char* label, char* out, size_t cap);

bool configured(const State& s, Kind kind);
uint32_t fetchedAt(const State& s, Kind kind);

// updateLocal()'s work for a trusted UTC now and its local day: brings the stations cache up to date, and recomputes
// the positions, events and next new and full moons when 15 minutes have passed, the day changed, or the cache moved.
// skyChanged: the stations cache changed (save it). Returns true when `local` changed.
bool computeLocal(LocalSky& local, ::cosmos::ephemeris::SkyCache& skyCache, int64_t nowUtc, int32_t localDay,
                  bool& skyChanged);

}  // namespace cf::cosmos::snapshot

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
