#pragma once

// The front light schedule (Settings > Display > Front light schedule): the brightness and warmth for a time of
// day, and when a change made by hand gives way to it again. Pure: no clock, no light, no settings; the host tests
// build this file (test/crossfade_ui). CfLightAuto.cpp applies it on the device.
//
// The day has three levels and three one-hour ramps between them:
//   day      bright and cool        from half an hour after sunrise to half an hour before sunset
//   evening  dimmer and warmer      from half an hour after sunset to half an hour before the night's time
//   night    low and fully warm     from half an hour after the night's time to half an hour before sunrise
// (never off). The night's time is 22:00, or an hour and a half after a late sunset. Sunrise and sunset come from the
// weather place when the Cosmos cache has them, else they are 07:00 and 19:00.

#include <cstdint>

namespace cf::light {

struct Level {
  uint8_t brightness = 0;  // percent
  uint8_t warmth = 0;      // percent: 0 cool .. 100 warm
  bool operator==(const Level& o) const { return brightness == o.brightness && warmth == o.warmth; }
  bool operator!=(const Level& o) const { return !(*this == o); }
};

constexpr Level kDay{70, 25};
constexpr Level kEvening{40, 70};
constexpr Level kNight{10, 100};

constexpr int kFixedSunrise = 7 * 60;  // minutes after midnight
constexpr int kFixedSunset = 19 * 60;
constexpr int kNightTime = 22 * 60;
constexpr int kRamp = 60;  // minutes, half before and half after each of the three times

// The six times of a day the curve turns at, minutes after midnight, in order.
struct Plan {
  int dawnStart, dawnEnd;    // night -> day
  int duskStart, duskEnd;    // day -> evening
  int nightStart, nightEnd;  // evening -> night
};
// sunrise / sunset: local minutes after midnight, or -1 when unknown (then both are the fixed hours; so are a pair
// that is not a day: a polar day or night, or a sunset before the sunrise).
Plan planFor(int sunrise, int sunset);

// The level at a local minute of the day (0..1439; others wrap).
Level levelAt(int minuteOfDay, int sunrise, int sunset);

// Minutes from then to the next boundary: the start of the next ramp (dawn, dusk or night). 1..1440.
int minutesToBoundary(int minuteOfDay, int sunrise, int sunset);

// --- Following the schedule, and a change made by hand ----------------------------------------------------------

// The light as it is: what the panel, the Display page, the slide switch or a tile last left.
struct Live {
  Level level;
  bool on = false;
  bool operator==(const Live& o) const { return level == o.level && on == o.on; }
};

struct Follower {
  bool started = false;
  Live applied;           // what the schedule last set, as read back from the light
  bool holding = false;   // a change made by hand is kept
  int64_t holdUntil = 0;  // local minutes since 1970: the boundary that ends it
};

struct Step {
  bool apply = false;   // set the light to `level`
  bool turnOn = false;  // and switch it on (the start, a wake, the end of a hold)
  Level level;
};

// One look at the light. localMinute: local minutes since 1970 (the minute of the day is its remainder by 1440).
// fresh: the device started, woke, or the schedule was switched on: the schedule applies whatever was held.
// A light that is not as the schedule left it was changed by hand: that is kept until the next boundary, then the
// schedule applies again. After applying a Step the caller records the light with applied().
Step step(Follower& f, const Live& live, int64_t localMinute, int sunrise, int sunset, bool fresh);
void applied(Follower& f, const Live& live);

}  // namespace cf::light
