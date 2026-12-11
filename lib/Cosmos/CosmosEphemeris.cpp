#include "CosmosEphemeris.h"

#include <algorithm>
#include <cmath>

#include "CosmosPluto.h"
#include "third_party/astronomy/astronomy.h"

namespace cosmos::ephemeris {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRad = kPi / 180.0;
constexpr int64_t kJ2000Unix = 946728000;  // 2000-01-01 12:00 UTC.
constexpr int64_t kHour = 3600;
constexpr int64_t kDay = 86400;
// Bisection stops within this of the moment (stations and sign changes).
constexpr int64_t kSettle = 15 * 60;

double norm360(double degrees) {
  degrees = std::fmod(degrees, 360.0);
  return degrees < 0 ? degrees + 360.0 : degrees;
}

// Signed degrees from a to b in (-180, 180].
double signedDelta(const double a, const double b) {
  double delta = std::fmod(b - a, 360.0);
  if (delta > 180.0) delta -= 360.0;
  if (delta <= -180.0) delta += 360.0;
  return delta;
}

astro_time_t timeOf(const int64_t utc) {
  return Astronomy_TimeFromDays(static_cast<double>(utc - kJ2000Unix) / 86400.0);
}

int64_t unixOf(const astro_time_t& time) { return static_cast<int64_t>(std::llround(time.ut * 86400.0)) + kJ2000Unix; }

// Pluto: the series in CosmosPluto.h gives its heliocentric J2000 ecliptic
// position; light time and aberration make it apparent, as Astronomy Engine
// does for the other planets (its own Pluto integrator needs more memory
// than the X3 has to spare).
astro_vector_t plutoHelioEqj(const double tt, const astro_time_t& at) {
  const double T = tt / 36525.0;
  const double J = (34.35 + 3034.9057 * T) * kRad;
  const double S = (50.08 + 1222.1138 * T) * kRad;
  const double P = (238.96 + 144.96 * T) * kRad;
  double lon = pluto::kLon0 + 144.96 * T + pluto::kLonFit;
  double lat = pluto::kLat0;
  double rad = pluto::kRad0;
  for (const auto& term : pluto::kTerms) {
    const double a = term.j * J + term.s * S + term.p * P;
    const double s = std::sin(a);
    const double c = std::cos(a);
    lon += term.lonA * s + term.lonB * c;
    lat += term.latA * s + term.latB * c;
    rad += term.radA * s + term.radB * c;
  }
  const double cl = std::cos(lon * kRad), sl = std::sin(lon * kRad);
  const double cb = std::cos(lat * kRad), sb = std::sin(lat * kRad);
  const double xe = rad * cb * cl, ye = rad * cb * sl, ze = rad * sb;
  // J2000 ecliptic to J2000 equator.
  constexpr double kObliquity = 23.4392911 * kRad;
  const double ce = std::cos(kObliquity), se = std::sin(kObliquity);
  astro_vector_t v;
  v.status = ASTRO_SUCCESS;
  v.x = xe;
  v.y = ye * ce - ze * se;
  v.z = ye * se + ze * ce;
  v.t = at;
  return v;
}

constexpr double kLightAuPerDay = 173.1446326846693;

// Bodies by index: 0 Sun, 1 Moon, 2 + Planet.
constexpr astro_body_t kBodies[10] = {BODY_SUN,     BODY_MOON,   BODY_MERCURY, BODY_VENUS,   BODY_MARS,
                                      BODY_JUPITER, BODY_SATURN, BODY_URANUS,  BODY_NEPTUNE, BODY_PLUTO};
constexpr int kPlutoIndex = 9;

astro_vector_t helioAt(const int body, const astro_time_t& at) {
  if (body == kPlutoIndex) return plutoHelioEqj(at.tt, at);
  if (body == 0) {
    astro_vector_t sun{};
    sun.status = ASTRO_SUCCESS;
    sun.t = at;
    return sun;
  }
  return Astronomy_HelioVector(kBodies[body], at);
}

// The geocentric position of a body seen `light` days after it left: the
// body and the Earth both backdated (moving the Earth back stands in for
// aberration), as Astronomy_GeoVector(ABERRATION) does.
astro_vector_t geoVectorFor(const int body, const astro_time_t& time, const double light) {
  const astro_time_t back = Astronomy_AddDays(time, -light);
  const astro_vector_t target = helioAt(body, back);
  const astro_vector_t earth = Astronomy_HelioVector(BODY_EARTH, back);
  astro_vector_t geo{};
  geo.x = target.x - earth.x;
  geo.y = target.y - earth.y;
  geo.z = target.z - earth.z;
  geo.status = ASTRO_SUCCESS;
  geo.t = time;
  return geo;
}

double lightDaysOf(const astro_vector_t& geo) {
  return std::sqrt(geo.x * geo.x + geo.y * geo.y + geo.z * geo.z) / kLightAuPerDay;
}

// The apparent geocentric position. Searches look at one body at nearby
// moments, so the light time is carried over from the last look and worked
// out again until it settles to `tolerance` days: usually two heliocentric
// vectors a look, where Astronomy Engine takes three or four rounds of two.
double gLightDays[10] = {};  // The last light time worked out for each body.

astro_vector_t geoVector(const int body, const astro_time_t& time) {
  constexpr double kTolerance = 30.0 / 86400.0;
  double light = gLightDays[body];
  astro_vector_t geo{};
  for (int round = 0; round < 6; ++round) {
    geo = geoVectorFor(body, time, light);
    const double next = lightDaysOf(geo);
    const bool settled = std::fabs(next - light) < kTolerance;
    light = next;
    if (settled) break;
  }
  gLightDays[body] = light;
  return geo;
}

// The equator-of-J2000 to true-ecliptic-of-date turn, kept for six hours
// (precession and nutation move it well under a tenth of an arcsecond in
// that time); working it out costs as much as a planet's position.
const astro_rotation_t& eclipticTurn(const astro_time_t& time) {
  static astro_rotation_t turn{};
  static double bucket = NAN;
  const double at = std::floor(time.tt * 4.0);
  if (at != bucket) {
    astro_time_t middle = Astronomy_TerrestrialTime((at + 0.5) / 4.0);
    turn = Astronomy_Rotation_EQJ_ECT(&middle);
    bucket = at;
  }
  return turn;
}

// The longitude of a geocentric vector in the frame `r` turns to.
double longitudeIn(const astro_vector_t& geo, const astro_rotation_t& r) {
  const double x = r.rot[0][0] * geo.x + r.rot[1][0] * geo.y + r.rot[2][0] * geo.z;
  const double y = r.rot[0][1] * geo.x + r.rot[1][1] * geo.y + r.rot[2][1] * geo.z;
  return norm360(std::atan2(y, x) / kRad);
}

// Apparent geocentric longitude, true ecliptic of date, degrees.
double longitudeAt(const int body, const astro_time_t& time) {
  if (body == 1) {
    const astro_vector_t moon = Astronomy_GeoMoon(time);
    if (moon.status != ASTRO_SUCCESS) return 0;
    return norm360(Astronomy_Ecliptic(moon).elon);
  }
  return longitudeIn(geoVector(body, time), eclipticTurn(time));
}

double longitudeAt(const int body, const int64_t utc) { return longitudeAt(body, timeOf(utc)); }

int planetBody(const Planet planet) { return 2 + static_cast<int>(planet); }

// Degrees a day, from an hour either side. Near a station Neptune moves a
// few hundredths of an arcsecond in those two hours, so both looks share one
// light time (two light times half a minute apart move the Earth enough to
// shift a station by hours; one shared light time, even minutes out, only
// offsets both looks alike) and each is turned into its own moment's frame
// (the frame's drift, precession and nutation, is part of the motion an
// ephemeris reports).
double motionAt(const Planet planet, const int64_t utc) {
  const int body = planetBody(planet);
  const double light = gLightDays[body];
  const astro_vector_t first = geoVectorFor(body, timeOf(utc - kHour), light);
  const astro_vector_t second = geoVectorFor(body, timeOf(utc + kHour), light);
  gLightDays[body] = lightDaysOf(second);
  return signedDelta(norm360(Astronomy_Ecliptic(first).elon), norm360(Astronomy_Ecliptic(second).elon)) * 12.0;
}

bool retrogradeAt(const Planet planet, const int64_t utc) { return motionAt(planet, utc) < 0; }

// Days between samples when looking for a station: shorter than any
// retrograde or direct spell (Mercury's shortest is about 20 days, Venus's 40,
// Mars's 58, Jupiter's 118), so none is stepped over.
int stationStep(const Planet planet) {
  switch (planet) {
    case Planet::Mercury:
      return 4;
    case Planet::Venus:
      return 7;
    case Planet::Mars:
      return 10;
    case Planet::Jupiter:
      return 15;
    default:
      return 20;
  }
}

// The most a planet's daily motion changes in a day (degrees a day a day),
// half as much again as the largest seen 2026-2031: a planet moving m degrees
// a day cannot stand still for at least m / this many days, so a search
// can stride that far.
double motionChangeLimit(const Planet planet) {
  static constexpr double kLimit[kPlanetCount] = {0.30, 0.063, 0.021, 0.005, 0.0029, 0.0014, 0.0009, 0.00075};
  return kLimit[static_cast<int>(planet)];
}

// Where f crosses zero between lo and hi (f(lo) and f(hi) of opposite
// signs), to within kSettle: false position with the Illinois tweak, which
// takes about a third of the looks of halving for these smooth curves.
template <typename F>
int64_t settle(int64_t lo, double flo, int64_t hi, double fhi, F f) {
  int side = 0;
  while ((hi > lo ? hi - lo : lo - hi) > kSettle) {
    int64_t at = lo + static_cast<int64_t>(static_cast<double>(hi - lo) * flo / (flo - fhi));
    // Keep the guess inside, a little in from either end.
    const int64_t span = hi > lo ? hi - lo : lo - hi;
    const int64_t margin = std::min<int64_t>(kSettle / 4, span / 8);
    const int64_t low = std::min(lo, hi) + margin;
    const int64_t high = std::max(lo, hi) - margin;
    at = std::max(low, std::min(high, at));
    const double fat = f(at);
    if ((fat < 0) == (flo < 0)) {
      lo = at;
      flo = fat;
      if (side == -1) fhi /= 2;
      side = -1;
    } else {
      hi = at;
      fhi = fat;
      if (side == 1) flo /= 2;
      side = 1;
    }
    if (fat == 0) return at;
  }
  return lo + (hi - lo) / 2;
}

// The first station within maxDays of `from` in `direction`, given the
// planet's state at `from`; 0 when there is none.
int64_t scanStation(const Planet planet, const int64_t from, const int direction, const int maxDays,
                    const bool retroFrom) {
  const int step = stationStep(planet);
  const int dir = direction < 0 ? -1 : 1;
  const int64_t limit = from + dir * static_cast<int64_t>(maxDays) * kDay;
  int64_t previous = from;
  double previousMotion = motionAt(planet, from);
  for (;;) {
    // Stride by the usual step, or further while the planet is moving too
    // fast to stop sooner.
    const double stride = std::max<double>(step, std::fabs(previousMotion) / motionChangeLimit(planet));
    int64_t at = previous + dir * static_cast<int64_t>(stride * static_cast<double>(kDay));
    if ((at - limit) * dir > 0) at = limit;
    const double motion = motionAt(planet, at);
    if ((motion < 0) != retroFrom) {
      return settle(previous, previousMotion, at, motion, [planet](const int64_t t) { return motionAt(planet, t); });
    }
    if (at == limit) return 0;
    previous = at;
    previousMotion = motion;
  }
}

// Days between samples for sign changes: the most a body moves in a step
// stays well under a sign.
int ingressStep(const int body) {
  switch (body) {
    case 0:
      return 5;  // Sun, a degree a day.
    case 2:
      return 3;  // Mercury, up to 2.2 degrees a day.
    case 3:
      return 4;  // Venus.
    case 4:
      return 6;  // Mars.
    default:
      return 10;
  }
}

EclipseKind kindOf(const astro_eclipse_kind_t kind) {
  switch (kind) {
    case ECLIPSE_TOTAL:
      return EclipseKind::Total;
    case ECLIPSE_ANNULAR:
      return EclipseKind::Annular;
    case ECLIPSE_PENUMBRAL:
      return EclipseKind::Penumbral;
    default:
      return EclipseKind::Partial;
  }
}

}  // namespace

uint8_t signOf(const double longitude) {
  const int sign = static_cast<int>(norm360(longitude) / 30.0);
  return static_cast<uint8_t>(sign > 11 ? 11 : sign);
}

MoonPhase phaseOf(double elongation) {
  elongation = norm360(elongation);
  if (elongation < 12.0 || elongation >= 348.0) return MoonPhase::New;
  if (elongation < 78.0) return MoonPhase::WaxingCrescent;
  if (elongation < 102.0) return MoonPhase::FirstQuarter;
  if (elongation < 168.0) return MoonPhase::WaxingGibbous;
  if (elongation < 192.0) return MoonPhase::Full;
  if (elongation < 258.0) return MoonPhase::WaningGibbous;
  if (elongation < 282.0) return MoonPhase::LastQuarter;
  return MoonPhase::WaningCrescent;
}

Sky compute(const int64_t utcSeconds) {
  const astro_time_t time = timeOf(utcSeconds);
  Sky sky{};
  sky.sunLongitude = longitudeAt(0, time);
  sky.moonLongitude = longitudeAt(1, time);
  sky.mercuryLongitude = longitudeAt(planetBody(Planet::Mercury), time);
  sky.venusLongitude = longitudeAt(planetBody(Planet::Venus), time);
  sky.moonElongation = norm360(sky.moonLongitude - sky.sunLongitude);
  const double lit = (1.0 - std::cos(sky.moonElongation * kRad)) / 2.0;
  sky.moonIllumination = static_cast<uint8_t>(std::lround(lit * 100.0));
  sky.phase = phaseOf(sky.moonElongation);
  return sky;
}

double planetLongitude(const Planet planet, const int64_t utcSeconds) {
  return longitudeAt(planetBody(planet), utcSeconds);
}

double dailyMotion(const Planet planet, const int64_t utcSeconds) { return motionAt(planet, utcSeconds); }

SkyEvents skyEvents(const int64_t utcSeconds, const int windowDays) {
  SkyEvents events;
  for (int p = 0; p < kPlanetCount; ++p) {
    const auto planet = static_cast<Planet>(p);
    const bool retroNow = retrogradeAt(planet, utcSeconds);
    if (retroNow) events.retrograde |= static_cast<uint8_t>(1u << p);
    const int64_t at = scanStation(planet, utcSeconds, 1, windowDays, retroNow);
    if (at == 0) continue;
    Station& station = events.stations[events.stationCount++];
    station.planet = planet;
    station.retrograde = !retroNow;
    station.at = at;
  }
  // Soonest first.
  for (int i = 1; i < events.stationCount; ++i) {
    for (int j = i; j > 0 && events.stations[j].at < events.stations[j - 1].at; --j) {
      const Station swap = events.stations[j];
      events.stations[j] = events.stations[j - 1];
      events.stations[j - 1] = swap;
    }
  }
  events.nextLunar = nextLunarPhase(utcSeconds);
  return events;
}

LunarPhase nextLunarPhase(const int64_t utcSeconds) {
  // Waxing (elongation under 180): the full moon comes first.
  const astro_angle_result_t now = Astronomy_MoonPhase(timeOf(utcSeconds));
  return nextPhase(utcSeconds, now.status == ASTRO_SUCCESS && now.angle < 180.0);
}

int64_t findStation(const Planet planet, const int64_t utcSeconds, const int direction, const int maxDays) {
  return scanStation(planet, utcSeconds, direction, maxDays, retrogradeAt(planet, utcSeconds));
}

LunarPhase nextPhase(const int64_t utcSeconds, const bool full) {
  LunarPhase phase;
  phase.full = full;
  const astro_search_result_t found = Astronomy_SearchMoonPhase(full ? 180.0 : 0.0, timeOf(utcSeconds), 40.0);
  phase.at = found.status == ASTRO_SUCCESS ? unixOf(found.time) : 0;
  return phase;
}

int64_t nextQuarter(const int64_t utcSeconds, const bool last) {
  const astro_search_result_t found = Astronomy_SearchMoonPhase(last ? 270.0 : 90.0, timeOf(utcSeconds), 40.0);
  return found.status == ASTRO_SUCCESS ? unixOf(found.time) : 0;
}

int signChanges(const int64_t utcSeconds, const int days, Ingress* out, const int max) {
  int count = 0;
  for (int index = 0; index < kIngressBodyCount; ++index) {
    const int body = index == 0 ? 0 : index + 1;  // Skip the Moon.
    const int step = ingressStep(body);
    int64_t before = utcSeconds;
    double beforeLon = longitudeAt(body, before);
    for (int day = step;; day += step) {
      const int64_t at = utcSeconds + static_cast<int64_t>(std::min(day, days)) * kDay;
      const double lon = longitudeAt(body, at);
      const uint8_t from = signOf(beforeLon);
      if (signOf(lon) != from) {
        // The boundary crossed: the start of the next sign, or of this one
        // when moving backwards.
        const uint8_t to = signOf(lon);
        const bool backwards = to == (from + 11) % 12;
        const double boundary = 30.0 * (backwards ? from : (from + 1) % 12);
        const auto past = [body, boundary](const int64_t t) { return signedDelta(boundary, longitudeAt(body, t)); };
        const int64_t crossed =
            settle(before, signedDelta(boundary, beforeLon), at, signedDelta(boundary, lon), past);
        if (count < max) {
          Ingress& ingress = out[count++];
          ingress.body = static_cast<uint8_t>(index);
          ingress.sign = to;
          ingress.retrograde = backwards;
          ingress.at = crossed;
        }
      }
      if (day >= days) break;
      before = at;
      beforeLon = lon;
    }
  }
  // Soonest first.
  for (int i = 1; i < count; ++i) {
    for (int j = i; j > 0 && out[j].at < out[j - 1].at; --j) {
      const Ingress swap = out[j];
      out[j] = out[j - 1];
      out[j - 1] = swap;
    }
  }
  return count;
}

bool nextEclipse(const bool solar, const int64_t utcSeconds, Eclipse& out) {
  const astro_time_t from = timeOf(utcSeconds);
  if (solar) {
    const astro_global_solar_eclipse_t e = Astronomy_SearchGlobalSolarEclipse(from);
    if (e.status != ASTRO_SUCCESS) return false;
    out.solar = true;
    out.kind = kindOf(e.kind);
    out.at = unixOf(e.peak);
    out.sign = signOf(longitudeAt(0, e.peak));
    return true;
  }
  const astro_lunar_eclipse_t e = Astronomy_SearchLunarEclipse(from);
  if (e.status != ASTRO_SUCCESS) return false;
  out.solar = false;
  out.kind = kindOf(e.kind);
  out.at = unixOf(e.peak);
  out.sign = signOf(longitudeAt(1, e.peak));
  return true;
}

int eclipses(const int64_t utcSeconds, const int days, Eclipse* out, const int max) {
  const int64_t end = utcSeconds + static_cast<int64_t>(days) * kDay;
  int count = 0;
  for (astro_lunar_eclipse_t e = Astronomy_SearchLunarEclipse(timeOf(utcSeconds));
       e.status == ASTRO_SUCCESS && unixOf(e.peak) <= end && count < max; e = Astronomy_NextLunarEclipse(e.peak)) {
    Eclipse& eclipse = out[count++];
    eclipse.solar = false;
    eclipse.kind = kindOf(e.kind);
    eclipse.at = unixOf(e.peak);
    eclipse.sign = signOf(longitudeAt(1, e.peak));
  }
  for (astro_global_solar_eclipse_t e = Astronomy_SearchGlobalSolarEclipse(timeOf(utcSeconds));
       e.status == ASTRO_SUCCESS && unixOf(e.peak) <= end && count < max;
       e = Astronomy_NextGlobalSolarEclipse(e.peak)) {
    Eclipse& eclipse = out[count++];
    eclipse.solar = true;
    eclipse.kind = kindOf(e.kind);
    eclipse.at = unixOf(e.peak);
    eclipse.sign = signOf(longitudeAt(0, e.peak));
  }
  for (int i = 1; i < count; ++i) {
    for (int j = i; j > 0 && out[j].at < out[j - 1].at; --j) {
      const Eclipse swap = out[j];
      out[j] = out[j - 1];
      out[j - 1] = swap;
    }
  }
  return count;
}

}  // namespace cosmos::ephemeris
