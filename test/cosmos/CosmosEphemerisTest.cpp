#include <gtest/gtest.h>

#include "CosmosEphemeris.h"

namespace {

using cosmos::ephemeris::compute;
using cosmos::ephemeris::MoonPhase;
using cosmos::ephemeris::phaseOf;
using cosmos::ephemeris::signOf;

int64_t days(int year, unsigned month, unsigned day) {
  year -= month <= 2 ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + doe - 719468;
}

int64_t utc(int year, unsigned month, unsigned day, int hour, int minute) {
  return days(year, month, day) * 86400 + hour * 3600 + minute * 60;
}

enum Sign { Aries, Taurus, Gemini, Cancer, Leo, Virgo, Libra, Scorpio, Sagittarius, Capricorn, Aquarius, Pisces };

double angleDiff(double a, double b) {
  double d = a - b;
  while (d > 180) d -= 360;
  while (d < -180) d += 360;
  return d < 0 ? -d : d;
}

}  // namespace

// Meeus, Astronomical Algorithms, example 47.a: 1992 April 12, 0h TD,
// apparent longitude 133.163 degrees (TD is about 59 s ahead of UT then).
TEST(CosmosEphemeris, MoonLongitudeMatchesMeeusExample) {
  const auto sky = compute(utc(1992, 4, 12, 0, 0) - 59);
  EXPECT_LT(angleDiff(sky.moonLongitude, 133.163), 0.3);
  EXPECT_EQ(signOf(sky.moonLongitude), Leo);
}

// Meeus example 33.a: Venus on 1992 December 20, 0h TD, longitude 313.08.
TEST(CosmosEphemeris, VenusLongitudeMatchesMeeusExample) {
  const auto sky = compute(utc(1992, 12, 20, 0, 0) - 59);
  EXPECT_LT(angleDiff(sky.venusLongitude, 313.08), 0.2);
  EXPECT_EQ(signOf(sky.venusLongitude), Aquarius);
}

// New moon of the total solar eclipse, 2024 April 8 18:21 UT, at 19.2 Aries.
TEST(CosmosEphemeris, NewMoonAtTheApril2024Eclipse) {
  const auto sky = compute(utc(2024, 4, 8, 18, 21));
  EXPECT_EQ(sky.phase, MoonPhase::New);
  EXPECT_LE(sky.moonIllumination, 1);
  EXPECT_EQ(signOf(sky.moonLongitude), Aries);
  EXPECT_LT(angleDiff(sky.sunLongitude, 19.2), 0.3);
}

// Full moons (USNO): 2024 April 23 23:49 UT in Scorpio; 2025 March 14
// 06:55 UT (total lunar eclipse) in Virgo.
TEST(CosmosEphemeris, FullMoons) {
  const auto april = compute(utc(2024, 4, 23, 23, 49));
  EXPECT_EQ(april.phase, MoonPhase::Full);
  EXPECT_GE(april.moonIllumination, 99);
  EXPECT_EQ(signOf(april.moonLongitude), Scorpio);

  const auto march = compute(utc(2025, 3, 14, 6, 55));
  EXPECT_EQ(march.phase, MoonPhase::Full);
  EXPECT_EQ(signOf(march.moonLongitude), Virgo);
}

// First quarter 2025 January 6 23:56 UT (half lit, in Aries).
TEST(CosmosEphemeris, FirstQuarter) {
  const auto sky = compute(utc(2025, 1, 6, 23, 56));
  EXPECT_EQ(sky.phase, MoonPhase::FirstQuarter);
  EXPECT_NEAR(sky.moonIllumination, 50, 2);
  EXPECT_EQ(signOf(sky.moonLongitude), Aries);
}

// At Mercury's conjunctions it shares the Sun's longitude: inferior
// conjunction 2024 April 11 (Aries), superior 2024 June 14 (Gemini).
TEST(CosmosEphemeris, MercuryAtConjunctions) {
  const auto inferior = compute(utc(2024, 4, 11, 23, 0));
  EXPECT_LT(angleDiff(inferior.mercuryLongitude, inferior.sunLongitude), 1.0);
  EXPECT_EQ(signOf(inferior.mercuryLongitude), Aries);

  const auto superior = compute(utc(2024, 6, 14, 15, 0));
  EXPECT_LT(angleDiff(superior.mercuryLongitude, superior.sunLongitude), 1.0);
  EXPECT_EQ(signOf(superior.mercuryLongitude), Gemini);
}

// The mock-up's date: three days before the 2026 November 9 new moon.
TEST(CosmosEphemeris, WaningCrescentBeforeNewMoon) {
  const auto sky = compute(utc(2026, 11, 6, 12, 0));
  EXPECT_EQ(sky.phase, MoonPhase::WaningCrescent);
  EXPECT_LT(sky.moonIllumination, 20);
}

TEST(CosmosEphemeris, SignsAndPhaseBoundaries) {
  EXPECT_EQ(signOf(0.0), Aries);
  EXPECT_EQ(signOf(29.999), Aries);
  EXPECT_EQ(signOf(30.0), Taurus);
  EXPECT_EQ(signOf(359.9), Pisces);
  EXPECT_EQ(signOf(-1.0), Pisces);
  EXPECT_EQ(phaseOf(350), MoonPhase::New);
  EXPECT_EQ(phaseOf(45), MoonPhase::WaxingCrescent);
  EXPECT_EQ(phaseOf(180), MoonPhase::Full);
  EXPECT_EQ(phaseOf(270), MoonPhase::LastQuarter);
  EXPECT_EQ(phaseOf(300), MoonPhase::WaningCrescent);
}

// Sky events for 7 Nov 2026 (Swiss Ephemeris, UTC): Mercury turns direct 13 Nov
// 15:54, Venus 14 Nov 00:28, Saturn 10 Dec 23:31, Neptune 12 Dec 22:17;
// Jupiter turns retrograde 13 Dec 00:57; Uranus is retrograde (since
// September) and Pluto direct (since 16 Oct); new moon 9 Nov 07:02.
TEST(CosmosEphemeris, SkyEventsNovember2026) {
  using cosmos::ephemeris::Planet;
  const int64_t now = utc(2026, 11, 7, 12, 0);
  const auto events = cosmos::ephemeris::skyEvents(now, 40);
  const auto bit = [](Planet p) { return static_cast<uint8_t>(1u << static_cast<int>(p)); };
  EXPECT_TRUE(events.retrograde & bit(Planet::Mercury));
  EXPECT_TRUE(events.retrograde & bit(Planet::Venus));
  EXPECT_FALSE(events.retrograde & bit(Planet::Mars));
  EXPECT_FALSE(events.retrograde & bit(Planet::Jupiter));
  EXPECT_TRUE(events.retrograde & bit(Planet::Saturn));
  EXPECT_TRUE(events.retrograde & bit(Planet::Uranus));
  EXPECT_TRUE(events.retrograde & bit(Planet::Neptune));
  EXPECT_FALSE(events.retrograde & bit(Planet::Pluto));

  const auto find = [&](Planet p) -> const cosmos::ephemeris::Station* {
    for (int i = 0; i < events.stationCount; ++i) {
      if (events.stations[i].planet == p) return &events.stations[i];
    }
    return nullptr;
  };
  const auto* mercury = find(Planet::Mercury);
  ASSERT_NE(mercury, nullptr);
  EXPECT_FALSE(mercury->retrograde);
  EXPECT_NEAR(static_cast<double>(mercury->at), static_cast<double>(utc(2026, 11, 13, 15, 54)), 3600);
  const auto* venus = find(Planet::Venus);
  ASSERT_NE(venus, nullptr);
  EXPECT_FALSE(venus->retrograde);
  EXPECT_NEAR(static_cast<double>(venus->at), static_cast<double>(utc(2026, 11, 14, 0, 28)), 3600);
  const auto* saturn = find(Planet::Saturn);
  ASSERT_NE(saturn, nullptr);
  EXPECT_FALSE(saturn->retrograde);
  EXPECT_NEAR(static_cast<double>(saturn->at), static_cast<double>(utc(2026, 12, 10, 23, 31)), 3600);
  const auto* jupiter = find(Planet::Jupiter);
  ASSERT_NE(jupiter, nullptr);
  EXPECT_TRUE(jupiter->retrograde);
  EXPECT_NEAR(static_cast<double>(jupiter->at), static_cast<double>(utc(2026, 12, 13, 0, 57)), 3600);
  const auto* neptune = find(Planet::Neptune);
  ASSERT_NE(neptune, nullptr);
  EXPECT_FALSE(neptune->retrograde);
  EXPECT_NEAR(static_cast<double>(neptune->at), static_cast<double>(utc(2026, 12, 12, 22, 17)), 3600);
  // Soonest first.
  for (int i = 1; i < events.stationCount; ++i) EXPECT_LE(events.stations[i - 1].at, events.stations[i].at);

  EXPECT_FALSE(events.nextLunar.full);
  EXPECT_NEAR(static_cast<double>(events.nextLunar.at), static_cast<double>(utc(2026, 11, 9, 7, 2)), 600);
}

// Mars turns retrograde 11 Jan 2027; the full moon after 9 Nov 2026 is 24 Nov.
TEST(CosmosEphemeris, MarsStationAndFullMoon) {
  using cosmos::ephemeris::Planet;
  const auto events = cosmos::ephemeris::skyEvents(utc(2026, 12, 20, 0, 0), 30);
  bool found = false;
  for (int i = 0; i < events.stationCount; ++i) {
    if (events.stations[i].planet != Planet::Mars) continue;
    found = true;
    EXPECT_TRUE(events.stations[i].retrograde);
    EXPECT_NEAR(static_cast<double>(events.stations[i].at), static_cast<double>(utc(2027, 1, 11, 0, 0)), 1.5 * 86400);
  }
  EXPECT_TRUE(found);
  const auto full = cosmos::ephemeris::skyEvents(utc(2026, 11, 10, 0, 0), 1);
  EXPECT_TRUE(full.nextLunar.full);
  EXPECT_NEAR(static_cast<double>(full.nextLunar.at), static_cast<double>(utc(2026, 11, 24, 15, 0)), 0.75 * 86400);
}

// Sign changes (Swiss Ephemeris): the Sun enters Sagittarius 22 Nov 2026
// 07:23 UTC and Mars enters Virgo 25 Nov 23:37.
TEST(CosmosEphemeris, SignChangesLateNovember2026) {
  cosmos::ephemeris::Ingress out[16];
  const int n = cosmos::ephemeris::signChanges(utc(2026, 11, 15, 0, 0), 14, out, 16);
  ASSERT_EQ(n, 2);
  EXPECT_EQ(out[0].body, 0);
  EXPECT_EQ(out[0].sign, Sagittarius);
  EXPECT_FALSE(out[0].retrograde);
  EXPECT_NEAR(static_cast<double>(out[0].at), static_cast<double>(utc(2026, 11, 22, 7, 23)), 3600);
  EXPECT_EQ(out[1].body, 1 + static_cast<int>(cosmos::ephemeris::Planet::Mars));
  EXPECT_EQ(out[1].sign, Virgo);
  EXPECT_NEAR(static_cast<double>(out[1].at), static_cast<double>(utc(2026, 11, 25, 23, 37)), 3600);
}

// Eclipses of 2026: total solar 12 Aug 17:46 UTC in Leo; partial lunar
// 28 Aug 04:13 in Pisces.
TEST(CosmosEphemeris, EclipsesAugust2026) {
  using cosmos::ephemeris::EclipseKind;
  cosmos::ephemeris::Eclipse out[4];
  const int n = cosmos::ephemeris::eclipses(utc(2026, 8, 1, 0, 0), 31, out, 4);
  ASSERT_EQ(n, 2);
  EXPECT_TRUE(out[0].solar);
  EXPECT_EQ(out[0].kind, EclipseKind::Total);
  EXPECT_EQ(out[0].sign, Leo);
  EXPECT_NEAR(static_cast<double>(out[0].at), static_cast<double>(utc(2026, 8, 12, 17, 46)), 3600);
  EXPECT_FALSE(out[1].solar);
  EXPECT_EQ(out[1].kind, EclipseKind::Partial);
  EXPECT_EQ(out[1].sign, Pisces);
  EXPECT_NEAR(static_cast<double>(out[1].at), static_cast<double>(utc(2026, 8, 28, 4, 13)), 3600);
}
