#pragma once

#include <cstdint>

#include "CosmosEphemeris.h"

// What the sky does next, kept between days (and across sleeps, on the card)
// so each search runs once: a planet's next station is looked for again only
// once it has passed, sign changes are scanned a day further each day, and
// the next eclipse of each kind is found only when the last one known falls
// inside the window. A cold start (no cache, or the clock moved back) costs a
// couple of seconds on the X3; an ordinary day almost nothing.
//
// Plain data with no pointers: the caller saves it as bytes and checks
// kSkyCacheVersion on load.
namespace cosmos::ephemeris {

constexpr uint32_t kSkyCacheVersion = 1;
// How far ahead stations are looked for. The Sky page wants a retrograde's end
// (up to about five months off) and stations within two months.
constexpr int kStationAheadDays = 200;
// Sign changes are kept this far ahead.
constexpr int kIngressAheadDays = 60;
// Eclipses are kept this far ahead.
constexpr int kEclipseAheadDays = 183;

struct SkyCache {
  uint32_t version = kSkyCacheVersion;
  int64_t updatedAt = 0;  // UTC of the last refresh; 0 when empty.

  struct PlanetStations {
    uint8_t retrograde = 0;  // At updatedAt.
    int64_t previous = 0;    // The station before updatedAt (0: unknown, more than kStationAheadDays back).
    int64_t next = 0;        // The station after updatedAt (0: none before searchedTo).
    int64_t searchedTo = 0;  // UTC up to which `next` was looked for.
  };
  PlanetStations planets[kPlanetCount];

  static constexpr int kMaxIngress = 32;
  Ingress ingress[kMaxIngress] = {};  // Soonest first, none before updatedAt.
  uint8_t ingressCount = 0;
  int64_t ingressScannedTo = 0;

  static constexpr int kMaxEclipses = 8;
  Eclipse eclipses[kMaxEclipses] = {};  // Soonest first; each kind's last may lie past the window.
  uint8_t eclipseCount = 0;
};

// Brings the cache up to `now`: the planets' stations always, sign changes
// and eclipses too when `skyPage` (only the Sky page shows them, and they are
// the dearer half). Returns true when it changed (save it).
bool refresh(SkyCache& cache, int64_t now, bool skyPage);

// The home screen's events from a refreshed cache: retrograde planets, each
// planet's next station within windowDays, and the next new or full moon.
SkyEvents eventsFrom(const SkyCache& cache, int64_t now, int windowDays);

}  // namespace cosmos::ephemeris
