#pragma once

#include <cstdint>

// The sky, computed on the device (no network). Positions come from
// Astronomy Engine (third_party/astronomy, MIT; VSOP87 planets and a full
// lunar theory, good to about an arcminute) and, for Pluto, a Meeus-form
// series fitted to Swiss Ephemeris (CosmosPluto.h). Longitudes are apparent,
// geocentric and tropical (true ecliptic and equinox of date), as almanacs
// and Swiss Ephemeris give them; checked against Swiss Ephemeris for
// 2026-2031 by scripts/cosmos_sky_check.cpp.
//
// Each position costs about a millisecond on the X3 (no floating-point
// unit), and a search tens to hundreds of them, so callers keep the results:
// CosmosSkyCache.h holds stations, sign changes and eclipses across days.
//
// Signs are tropical: 0 = Aries ... 11 = Pisces.
namespace cosmos::ephemeris {

enum class MoonPhase : uint8_t {
  New,
  WaxingCrescent,
  FirstQuarter,
  WaxingGibbous,
  Full,
  WaningGibbous,
  LastQuarter,
  WaningCrescent,
};

struct Sky {
  double sunLongitude;      // Geocentric ecliptic longitude, degrees [0, 360).
  double moonLongitude;     // Geocentric, degrees [0, 360).
  double mercuryLongitude;  // Geocentric, degrees [0, 360).
  double venusLongitude;    // Geocentric, degrees [0, 360).
  double moonElongation;    // Moon minus Sun longitude, degrees [0, 360).
  uint8_t moonIllumination;  // Lit fraction of the disc, percent.
  MoonPhase phase;
};

// Positions at a UTC instant (seconds since 1970-01-01).
Sky compute(int64_t utcSeconds);

// Zodiac sign (0-11) of an ecliptic longitude.
uint8_t signOf(double longitude);

// --- Sky events (retrogrades, stations, new and full moons) -----------------

enum class Planet : uint8_t { Mercury, Venus, Mars, Jupiter, Saturn, Uranus, Neptune, Pluto };
constexpr int kPlanetCount = 8;

// Geocentric ecliptic longitude of a planet at a UTC instant, degrees.
double planetLongitude(Planet planet, int64_t utcSeconds);

// Apparent daily motion (degrees per day, negative when retrograde).
double dailyMotion(Planet planet, int64_t utcSeconds);

struct Station {
  Planet planet;
  bool retrograde;  // true: turns retrograde; false: turns direct.
  int64_t at;       // UTC seconds, to within about 15 minutes.
};

struct LunarPhase {
  bool full;   // true: full moon; false: new moon.
  int64_t at;  // UTC seconds, to within a minute.
};

struct SkyEvents {
  uint8_t retrograde = 0;  // Bit (1 << planet) for each planet retrograde now.
  Station stations[kPlanetCount] = {};
  uint8_t stationCount = 0;  // Next station of each planet within the window, soonest first.
  LunarPhase nextLunar{};    // The next new or full moon.
};

// Events from utcSeconds onward: which planets are retrograde, each planet's
// next station within windowDays, and the next new or full moon. Steps of four
// days (Mercury) to twenty (Saturn onward), then bisection: under a second on
// the X3, so run it once a day.
SkyEvents skyEvents(int64_t utcSeconds, int windowDays = 30);

// The nearest station of a planet from utcSeconds, forward (direction 1) or
// back (-1), within maxDays; 0 when there is none.
int64_t findStation(Planet planet, int64_t utcSeconds, int direction, int maxDays);

// The next new (full false) or full moon after utcSeconds.
LunarPhase nextPhase(int64_t utcSeconds, bool full);

// The next first quarter (last false) or last quarter after utcSeconds (UTC seconds; 0 when the search failed).
int64_t nextQuarter(int64_t utcSeconds, bool last);

// Whichever new or full moon comes next after utcSeconds.
LunarPhase nextLunarPhase(int64_t utcSeconds);

// Phase name for a Moon-Sun elongation. The four principal phases cover about
// a day either side of the exact moment.
MoonPhase phaseOf(double elongation);

// --- Sign changes and eclipses (for the Sky page) ---------------------------

// The Sun and the planets: index 0 is the Sun, 1 + Planet for the rest. The
// Moon changes sign every two and a half days, so it is left out.
constexpr int kIngressBodyCount = 1 + kPlanetCount;

struct Ingress {
  uint8_t body;      // 0 Sun, 1 + Planet.
  uint8_t sign;      // The sign entered.
  bool retrograde;   // Entered backwards (the previous sign again).
  int64_t at;        // UTC seconds, to within about 15 minutes.
};

// Sign changes of the Sun and planets from utcSeconds over the next `days`,
// soonest first; returns how many were written (at most `max`).
int signChanges(int64_t utcSeconds, int days, Ingress* out, int max);

enum class EclipseKind : uint8_t { Penumbral, Partial, Annular, Total };

struct Eclipse {
  bool solar;        // true: solar; false: lunar.
  EclipseKind kind;  // Lunar: penumbral, partial or total. Solar: partial, annular or total.
  uint8_t sign;      // The Sun's sign (solar) or the Moon's (lunar) at the peak.
  int64_t at;        // UTC of the peak.
};

// Solar and lunar eclipses (anywhere on Earth) from utcSeconds over the next
// `days`, soonest first; returns how many were written (at most `max`).
int eclipses(int64_t utcSeconds, int days, Eclipse* out, int max);

// The first solar (or lunar) eclipse after utcSeconds; false when the search
// fails.
bool nextEclipse(bool solar, int64_t utcSeconds, Eclipse& out);

}  // namespace cosmos::ephemeris
