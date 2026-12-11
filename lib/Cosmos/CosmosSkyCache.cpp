#include "CosmosSkyCache.h"

#include <algorithm>

namespace cosmos::ephemeris {
namespace {

constexpr int64_t kDay = 86400;
// Away longer than this, or the clock moved back: start again.
constexpr int64_t kStaleAfter = 45 * kDay;

// A planet worked out from scratch: its state now, the station that began a
// retrograde, and the next station.
void freshPlanet(SkyCache::PlanetStations& p, const Planet planet, const int64_t now) {
  p = SkyCache::PlanetStations{};
  p.retrograde = dailyMotion(planet, now) < 0 ? 1 : 0;
  p.next = findStation(planet, now, 1, kStationAheadDays);
  p.searchedTo = now + kStationAheadDays * kDay;
  if (p.retrograde) p.previous = findStation(planet, now, -1, kStationAheadDays);
}

// A planet carried forward: past a station, the state flips and the next one
// is looked for (a day after, clear of the station's own quarter hour); with
// none found yet, the search goes on as far as the window now reaches.
bool carryPlanet(SkyCache::PlanetStations& p, const Planet planet, const int64_t now) {
  bool changed = false;
  while (p.next != 0 && now >= p.next) {
    p.retrograde = p.retrograde ? 0 : 1;
    p.previous = p.next;
    const int64_t from = p.previous + kDay;
    p.next = findStation(planet, from, 1, kStationAheadDays);
    p.searchedTo = from + kStationAheadDays * kDay;
    changed = true;
  }
  const int64_t wanted = now + kStationAheadDays * kDay;
  if (p.next == 0 && p.searchedTo < wanted - 30 * kDay) {
    // Searched in steps of a month or more, not a day at a time.
    const int days = static_cast<int>((wanted - p.searchedTo) / kDay);
    p.next = findStation(planet, p.searchedTo, 1, days);
    p.searchedTo = wanted;
    changed = true;
  }
  return changed;
}

bool refreshIngress(SkyCache& c, const int64_t now) {
  bool changed = false;
  // Drop what has happened.
  int keep = 0;
  for (int i = 0; i < c.ingressCount; ++i) {
    if (c.ingress[i].at >= now) c.ingress[keep++] = c.ingress[i];
  }
  changed = changed || keep != c.ingressCount;
  c.ingressCount = static_cast<uint8_t>(keep);
  if (c.ingressScannedTo < now) {
    c.ingressCount = 0;
    c.ingressScannedTo = now;
    changed = true;
  }
  const int64_t wanted = now + kIngressAheadDays * kDay;
  if (c.ingressScannedTo < wanted) {
    // Whole days, rounded up, so the window is always covered.
    const int days = static_cast<int>((wanted - c.ingressScannedTo + kDay - 1) / kDay);
    Ingress found[SkyCache::kMaxIngress];
    const int n = signChanges(c.ingressScannedTo, days, found, SkyCache::kMaxIngress);
    for (int i = 0; i < n && c.ingressCount < SkyCache::kMaxIngress; ++i) c.ingress[c.ingressCount++] = found[i];
    std::sort(c.ingress, c.ingress + c.ingressCount, [](const Ingress& a, const Ingress& b) { return a.at < b.at; });
    c.ingressScannedTo += static_cast<int64_t>(days) * kDay;
    changed = true;
  }
  return changed;
}

bool refreshEclipses(SkyCache& c, const int64_t now) {
  bool changed = false;
  int keep = 0;
  for (int i = 0; i < c.eclipseCount; ++i) {
    if (c.eclipses[i].at >= now) c.eclipses[keep++] = c.eclipses[i];
  }
  changed = changed || keep != c.eclipseCount;
  c.eclipseCount = static_cast<uint8_t>(keep);
  const int64_t wanted = now + kEclipseAheadDays * kDay;
  for (const bool solar : {false, true}) {
    // The last of this kind known; searching on from it until one lies past
    // the window, so the window is always covered.
    int64_t last = 0;
    for (int i = 0; i < c.eclipseCount; ++i) {
      if (c.eclipses[i].solar == solar) last = std::max(last, c.eclipses[i].at);
    }
    while (last <= wanted && c.eclipseCount < SkyCache::kMaxEclipses) {
      Eclipse e{};
      if (!nextEclipse(solar, last == 0 ? now : last + kDay, e)) break;
      c.eclipses[c.eclipseCount++] = e;
      last = e.at;
      changed = true;
    }
  }
  std::sort(c.eclipses, c.eclipses + c.eclipseCount, [](const Eclipse& a, const Eclipse& b) { return a.at < b.at; });
  return changed;
}

}  // namespace

bool refresh(SkyCache& cache, const int64_t now, const bool skyPage) {
  if (now <= 0) return false;
  const bool cold = cache.version != kSkyCacheVersion || cache.updatedAt == 0 || now < cache.updatedAt ||
                    now - cache.updatedAt > kStaleAfter;
  bool changed = cold;
  if (cold) {
    cache = SkyCache{};
    for (int p = 0; p < kPlanetCount; ++p) freshPlanet(cache.planets[p], static_cast<Planet>(p), now);
  } else {
    for (int p = 0; p < kPlanetCount; ++p) {
      changed = carryPlanet(cache.planets[p], static_cast<Planet>(p), now) || changed;
    }
  }
  if (skyPage) {
    changed = refreshIngress(cache, now) || changed;
    changed = refreshEclipses(cache, now) || changed;
  }
  if (changed || now / kDay != cache.updatedAt / kDay) {
    cache.updatedAt = now;
    changed = true;
  }
  return changed;
}

SkyEvents eventsFrom(const SkyCache& cache, const int64_t now, const int windowDays) {
  SkyEvents events;
  for (int p = 0; p < kPlanetCount; ++p) {
    const auto& planet = cache.planets[p];
    if (planet.retrograde) events.retrograde |= static_cast<uint8_t>(1u << p);
    if (planet.next == 0 || planet.next < now || planet.next - now > static_cast<int64_t>(windowDays) * kDay) continue;
    Station& station = events.stations[events.stationCount++];
    station.planet = static_cast<Planet>(p);
    station.retrograde = !planet.retrograde;
    station.at = planet.next;
  }
  std::sort(events.stations, events.stations + events.stationCount,
            [](const Station& a, const Station& b) { return a.at < b.at; });
  events.nextLunar = nextLunarPhase(now);
  return events;
}

}  // namespace cosmos::ephemeris
