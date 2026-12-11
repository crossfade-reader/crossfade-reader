#include "CfLightSchedule.h"

#include <initializer_list>

namespace cf::light {

namespace {

int wrapDay(const int minute) { return ((minute % 1440) + 1440) % 1440; }

uint8_t mix(const int from, const int to, const int at, const int span) {
  return static_cast<uint8_t>(from + ((to - from) * at + (to > from ? span / 2 : -span / 2)) / span);
}

Level between(const Level& from, const Level& to, const int at, const int span) {
  return Level{mix(from.brightness, to.brightness, at, span), mix(from.warmth, to.warmth, at, span)};
}

}  // namespace

Plan planFor(int sunrise, int sunset) {
  constexpr int kHalf = kRamp / 2;
  // Not a usable day: the fixed hours.
  if (sunrise < 0 || sunset < 0 || sunrise >= 1440 || sunset >= 1440 || sunset - sunrise < 2 * kRamp) {
    sunrise = kFixedSunrise;
    sunset = kFixedSunset;
  }
  // The ramps stay inside the day and in order: a midsummer sunrise before 00:30 or sunset after 22:00 counts as
  // that time.
  if (sunrise < kHalf) sunrise = kHalf;
  if (sunset > 22 * 60) sunset = 22 * 60;
  if (sunset - sunrise < 2 * kRamp) sunset = sunrise + 2 * kRamp;
  int night = sunset + kRamp + kHalf;
  if (night < kNightTime) night = kNightTime;
  if (night > 1440 - kHalf) night = 1440 - kHalf;
  return Plan{sunrise - kHalf, sunrise + kHalf, sunset - kHalf, sunset + kHalf, night - kHalf, night + kHalf};
}

Level levelAt(const int minuteOfDay, const int sunrise, const int sunset) {
  const int m = wrapDay(minuteOfDay);
  const Plan p = planFor(sunrise, sunset);
  if (m < p.dawnStart) return kNight;
  if (m < p.dawnEnd) return between(kNight, kDay, m - p.dawnStart, p.dawnEnd - p.dawnStart);
  if (m < p.duskStart) return kDay;
  if (m < p.duskEnd) return between(kDay, kEvening, m - p.duskStart, p.duskEnd - p.duskStart);
  if (m < p.nightStart) return kEvening;
  if (m < p.nightEnd) return between(kEvening, kNight, m - p.nightStart, p.nightEnd - p.nightStart);
  return kNight;
}

int minutesToBoundary(const int minuteOfDay, const int sunrise, const int sunset) {
  const int m = wrapDay(minuteOfDay);
  const Plan p = planFor(sunrise, sunset);
  for (const int start : {p.dawnStart, p.duskStart, p.nightStart}) {
    if (start > m) return start - m;
  }
  return p.dawnStart + 1440 - m;  // tomorrow's dawn
}

Step step(Follower& f, const Live& live, const int64_t localMinute, const int sunrise, const int sunset,
          const bool fresh) {
  Step s;
  const int minuteOfDay = static_cast<int>(((localMinute % 1440) + 1440) % 1440);
  s.level = levelAt(minuteOfDay, sunrise, sunset);
  if (fresh || !f.started) {
    f.started = true;
    f.holding = false;
    s.apply = true;
    s.turnOn = true;
    return s;
  }
  if (f.holding) {
    if (localMinute < f.holdUntil) return s;
    f.holding = false;
    s.apply = true;
    s.turnOn = true;
    return s;
  }
  if (!(live == f.applied)) {
    // Changed by hand since the schedule last set it.
    f.holding = true;
    f.holdUntil = localMinute + minutesToBoundary(minuteOfDay, sunrise, sunset);
    return s;
  }
  s.apply = s.level != f.applied.level;
  return s;
}

void applied(Follower& f, const Live& live) { f.applied = live; }

}  // namespace cf::light
