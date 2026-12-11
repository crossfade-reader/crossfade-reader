// Host tests for the tiles sleep screen's rules (src/crossfade/sleephub/SleepHubPlan.h): which tiles are shown and in
// what order, how the Tiles layout arranges them when some are missing, how the column is fitted into the room,
// which transit departures are left, how the clock is written, and that the header's widest case fits beside the
// clock on the three approved screens (480 x 800, 552 x 768, 540 x 960), measured with the built-in fonts' own glyph
// advances. Built and run by test/sleephub/run_host_tests.sh.

#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "crossfade/sleephub/SleepHubPlan.h"

// The faces the header uses, for their glyph advances (the arrays only; nothing is drawn). Their generated
// initializers leave the last fields to their defaults.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wunused-variable"
#include "builtinFonts/inter_11_semibold.h"
#include "builtinFonts/inter_12_semibold.h"
#include "builtinFonts/inter_13_bold.h"
#include "builtinFonts/inter_14_bold.h"
#include "builtinFonts/inter_15_bold.h"
#include "builtinFonts/inter_16_bold.h"
#include "builtinFonts/interdisplay_16_extrabold.h"
#include "builtinFonts/interdisplay_18_extrabold.h"
#include "builtinFonts/interdisplay_40_digits.h"
#pragma clang diagnostic pop

using namespace crossfade::sleephub::plan;

namespace {

// A text's advance in a built-in font: the glyphs' 12.4 advances summed and rounded, as the renderer steps them
// (without kerning, which moves these words by a pixel or two; the tests keep a margin for it).
int advance(const EpdFontData& font, const char* s, const int tracking = 0) {
  int32_t fp = 0;
  int glyphs = 0;
  for (const char* p = s; *p; ++p) {
    const uint32_t cp = static_cast<unsigned char>(*p);
    for (uint32_t i = 0; i < font.intervalCount; ++i) {
      const EpdUnicodeInterval& iv = font.intervals[i];
      if (cp >= iv.first && cp <= iv.last) {
        fp += font.glyph[iv.offset + (cp - iv.first)].advanceX;
        ++glyphs;
        break;
      }
    }
  }
  return fp4::toPixel(fp) + (glyphs > 1 ? tracking * (glyphs - 1) : 0);
}

constexpr int kColonW = 19;  // the clock's drawn colon (SleepHub.cpp)
constexpr int kKerning = 4;  // the margin kept for kerning the tests do not apply

// The header's day faces, largest first, as SleepHub.cpp drawHeader() lists them at the screen's font step: the two
// display faces, then bold 16 down to 13 pt, then semibold 12 and 11 pt (one size up at fontStep 1, capped at the
// ladder's end).
int dayWidth(const int face, const int fontStep, const char* s) {
  const EpdFontData* bold[4] = {&inter_13_bold, &inter_14_bold, &inter_15_bold, &inter_16_bold};
  const EpdFontData* semi[2] = {&inter_11_semibold, &inter_12_semibold};
  switch (face) {
    case 0:
      return advance(interdisplay_18_extrabold, s);
    case 1:
      return advance(interdisplay_16_extrabold, s);
    case 2:
    case 3:
    case 4:
    case 5: {
      const int pt = 16 - (face - 2) + fontStep;
      return advance(*bold[(pt > 16 ? 16 : pt) - 13], s);
    }
    default: {
      const int pt = 12 - (face - 6) + fontStep;
      return advance(*semi[(pt > 12 ? 12 : pt) - 11], s);
    }
  }
}

int clockMax(const bool twelveHour) {
  int digitW[10];
  for (int d = 0; d < 10; ++d) {
    const char s[2] = {static_cast<char>('0' + d), 0};
    digitW[d] = advance(interdisplay_40_digits, s);
  }
  return widestClock(digitW, kColonW, twelveHour);
}

}  // namespace

// --- Which tiles, in what order ---------------------------------------------------------------------------------

TEST(Choose, AllFiveTakeTheAppSetUpOrder) {
  const bool have[kTileCount] = {true, true, true, true, true};
  Tile out[kMaxTiles];
  ASSERT_EQ(choose(have, kMaxTiles, out), 4);
  EXPECT_EQ(out[0], Tile::Weather);
  EXPECT_EQ(out[1], Tile::Calendar);
  EXPECT_EQ(out[2], Tile::Horoscope);
  EXPECT_EQ(out[3], Tile::Transit);
  // The Wide layout takes every one that has data (wideColumn() then fits them into the room).
  Tile all[kTileCount];
  ASSERT_EQ(choose(have, kMaxWideTiles, all), 5);
  EXPECT_EQ(all[3], Tile::Transit);
  EXPECT_EQ(all[4], Tile::Podcasts);
}

TEST(Choose, MissingTilesAreLeftOutAndTheRestMoveUp) {
  // The mock-up's four: no horoscope set up, so Podcasts comes in after Transit.
  const bool mock[kTileCount] = {true, true, false, true, true};
  Tile out[kMaxTiles];
  ASSERT_EQ(choose(mock, kMaxTiles, out), 4);
  EXPECT_EQ(out[2], Tile::Transit);
  EXPECT_EQ(out[3], Tile::Podcasts);
  const bool some[kTileCount] = {false, true, false, true, true};
  ASSERT_EQ(choose(some, kMaxTiles, out), 3);
  EXPECT_EQ(out[0], Tile::Calendar);
  EXPECT_EQ(out[1], Tile::Transit);
  EXPECT_EQ(out[2], Tile::Podcasts);
  const bool none[kTileCount] = {};
  EXPECT_EQ(choose(none, kMaxTiles, out), 0);
}

// --- Tiles growing into the room of the missing ones --------------------------------------------------------------

TEST(Shapes, FourAreTwoRowsOfTwo) {
  Shape s[4];
  shapes(4, s);
  for (const Shape x : s) EXPECT_EQ(x, Shape::Small);
  EXPECT_EQ(rowCount(4), 2);
}

TEST(Shapes, OfThreeTheLastTakesTheWholeWidth) {
  Shape s[3];
  shapes(3, s);
  EXPECT_EQ(s[0], Shape::Small);
  EXPECT_EQ(s[1], Shape::Small);
  EXPECT_EQ(s[2], Shape::Wide);
  EXPECT_EQ(rowCount(3), 2);
}

TEST(Shapes, TwoOrOneAreEachAcrossTheWidth) {
  Shape s[2];
  shapes(2, s);
  EXPECT_EQ(s[0], Shape::Wide);
  EXPECT_EQ(s[1], Shape::Wide);
  EXPECT_EQ(rowCount(2), 2);
  shapes(1, s);
  EXPECT_EQ(s[0], Shape::Wide);
  EXPECT_EQ(rowCount(1), 1);
  EXPECT_EQ(rowCount(0), 0);
}

// --- Fitting the column ------------------------------------------------------------------------------------------

TEST(Stack, AllAtTheirOwnHeightWhenTheyFit) {
  const Block b[3] = {{150, 150}, {140, 140}, {140, 140}};
  int h[3];
  ASSERT_EQ(stack(b, 3, 12, 454, h), 3);
  EXPECT_EQ(h[0], 150);
  EXPECT_EQ(h[2], 140);
}

TEST(Stack, TheLastGivesUpHeightFirst) {
  const Block b[3] = {{150, 150}, {150, 112}, {222, 106}};
  int h[3];
  // 546 asked; 500 of room: the transit rows give 46.
  ASSERT_EQ(stack(b, 3, 12, 500, h), 3);
  EXPECT_EQ(h[1], 150);
  EXPECT_EQ(h[2], 176);
  // 400: the transit tile at its least (106), the weather down to 120.
  ASSERT_EQ(stack(b, 3, 12, 400, h), 3);
  EXPECT_EQ(h[2], 106);
  EXPECT_EQ(h[1], 120);
}

TEST(Stack, WhatStillDoesNotFitIsLeftOutFromTheEnd) {
  const Block b[3] = {{150, 150}, {140, 140}, {140, 140}};
  int h[3];
  EXPECT_EQ(stack(b, 3, 12, 400, h), 2);
  EXPECT_EQ(stack(b, 3, 12, 160, h), 1);
  EXPECT_EQ(stack(b, 3, 12, 100, h), 0);
}

// --- The Wide layout's column ------------------------------------------------------------------------------------

namespace {
// The Wide tiles' measures on the Picco's screen (SleepHub.cpp's Need, at 480 x 800): natural and least heights.
const Block kWideNeeds[kTileCount] = {
    {152, 122},  // Weather, with the line of what comes
    {112, 86},   // Calendar, with "then ..."
    {162, 112},  // Horoscope, three lines
    {222, 106},  // Transit, three departures
    {120, 108},  // Podcasts, with the other shows
};
}  // namespace

TEST(WideColumn, AllFiveFit) {
  const bool have[kTileCount] = {true, true, true, true, true};
  Tile out[kTileCount];
  int h[kTileCount];
  // Room for every tile at its natural height: all five, in the App set-up order, none shortened.
  ASSERT_EQ(wideColumn(have, kWideNeeds, 12, 820, out, h), 5);
  for (int i = 0; i < kTileCount; ++i) {
    EXPECT_EQ(out[i], kOrder[i]);
    EXPECT_EQ(h[i], kWideNeeds[static_cast<int>(kOrder[i])].natural);
  }
}

TEST(WideColumn, HoroscopeGoesFirstThenPodcastsNoTileIsShortened) {
  const bool have[kTileCount] = {true, true, true, true, true};
  Tile out[kTileCount];
  int h[kTileCount];
  // 700: the five would need 816; without Horoscope the other four need 642: they show, each at its full height.
  ASSERT_EQ(wideColumn(have, kWideNeeds, 12, 700, out, h), 4);
  EXPECT_EQ(out[0], Tile::Weather);
  EXPECT_EQ(out[1], Tile::Calendar);
  EXPECT_EQ(out[2], Tile::Transit);
  EXPECT_EQ(out[3], Tile::Podcasts);
  EXPECT_EQ(h[2], 222);  // the transit board keeps its three departures
  EXPECT_EQ(h[3], 120);
  // The Picco's room (577 under the smaller logo): Podcasts goes too; Weather, Calendar and Transit at full height.
  ASSERT_EQ(wideColumn(have, kWideNeeds, 12, 577, out, h), 3);
  EXPECT_EQ(out[2], Tile::Transit);
  EXPECT_EQ(h[0], 152);
  EXPECT_EQ(h[2], 222);
}

TEST(WideColumn, TheFourthDoesNotFit) {
  const bool have[kTileCount] = {true, true, true, true, true};
  Tile out[kTileCount];
  int h[kTileCount];
  // 380: after Horoscope and Podcasts, Weather, Calendar and Transit need 510; the last of them, Transit, goes, and
  // Weather and Calendar show at their full heights (none shortened to keep the transit board in).
  ASSERT_EQ(wideColumn(have, kWideNeeds, 12, 380, out, h), 2);
  EXPECT_EQ(out[0], Tile::Weather);
  EXPECT_EQ(out[1], Tile::Calendar);
  EXPECT_EQ(h[0], 152);
  EXPECT_EQ(h[1], 112);
  // The four the owner set (Weather, Calendar, Horoscope, Transit) in the Picco's room: Horoscope left out.
  const bool four[kTileCount] = {true, true, true, true, false};
  ASSERT_EQ(wideColumn(four, kWideNeeds, 12, 577, out, h), 3);
  EXPECT_EQ(out[2], Tile::Transit);
}

TEST(WideColumn, ATileWithoutDataIsSkipped) {
  // No horoscope set up: the transit board and Podcasts move up, and all four fit.
  const bool have[kTileCount] = {true, true, false, true, true};
  Tile out[kTileCount];
  int h[kTileCount];
  ASSERT_EQ(wideColumn(have, kWideNeeds, 12, 650, out, h), 4);
  EXPECT_EQ(out[0], Tile::Weather);
  EXPECT_EQ(out[1], Tile::Calendar);
  EXPECT_EQ(out[2], Tile::Transit);
  EXPECT_EQ(out[3], Tile::Podcasts);
  EXPECT_EQ(h[2], 222);
  const bool none[kTileCount] = {};
  EXPECT_EQ(wideColumn(none, kWideNeeds, 12, 650, out, h), 0);
}

TEST(WideColumn, OnlyALoneTileTooTallGivesUpLines) {
  // The transit board alone in 150: it keeps the room it can (its later departures go), the last resort.
  const bool transit[kTileCount] = {false, false, false, true, false};
  Tile out[kTileCount];
  int h[kTileCount];
  ASSERT_EQ(wideColumn(transit, kWideNeeds, 12, 150, out, h), 1);
  EXPECT_EQ(out[0], Tile::Transit);
  EXPECT_EQ(h[0], 150);
  // Not even its least fits: nothing.
  EXPECT_EQ(wideColumn(transit, kWideNeeds, 12, 100, out, h), 0);
}

// --- Transit -----------------------------------------------------------------------------------------------------

TEST(Departures, ThoseThatHavePassedAreDropped) {
  const uint32_t t[5] = {1000, 1300, 1600, 1900, 2200};
  uint8_t out[3];
  ASSERT_EQ(departuresLeft(t, 5, 1400, 3, out), 3);
  EXPECT_EQ(out[0], 2);  // 1000 and 1300 have gone
  EXPECT_EQ(out[1], 3);
  EXPECT_EQ(out[2], 4);
  ASSERT_EQ(departuresLeft(t, 5, 1600, 3, out), 3);
  EXPECT_EQ(out[0], 2);                              // due this second: still shown
  EXPECT_EQ(departuresLeft(t, 5, 2201, 3, out), 0);  // all gone: the tile is left out
}

TEST(Departures, NoneWithoutAClock) {
  const uint32_t t[2] = {1000, 1300};
  uint8_t out[3];
  EXPECT_EQ(departuresLeft(t, 2, 0, 3, out), 0);
}

// --- Weather -----------------------------------------------------------------------------------------------------

TEST(Weather, TheFirstWetHourStillToCome) {
  const uint32_t start[4] = {3600, 7200, 10800, 14400};
  const bool wet[4] = {true, false, true, true};
  EXPECT_EQ(firstWetAfter(start, wet, 4, 3000, false), 0);
  EXPECT_EQ(firstWetAfter(start, wet, 4, 7300, false), 2);  // the first hour is over
  EXPECT_EQ(firstWetAfter(start, wet, 4, 3000, true), -1);  // wet now: nothing "from"
  const bool dry[4] = {};
  EXPECT_EQ(firstWetAfter(start, dry, 4, 3000, false), -1);
}

// --- The clock ---------------------------------------------------------------------------------------------------

TEST(Clock, TwelveAndTwentyFourHours) {
  char s[8];
  clockText(8, 15, true, s, sizeof(s));
  EXPECT_STREQ(s, "8:15");
  clockText(0, 5, true, s, sizeof(s));
  EXPECT_STREQ(s, "12:05");
  clockText(12, 45, true, s, sizeof(s));
  EXPECT_STREQ(s, "12:45");
  clockText(13, 0, true, s, sizeof(s));
  EXPECT_STREQ(s, "1:00");
  clockText(23, 45, false, s, sizeof(s));
  EXPECT_STREQ(s, "23:45");
  clockText(0, 5, false, s, sizeof(s));
  EXPECT_STREQ(s, "0:05");
  clockText(8, 15, false, s, sizeof(s));
  EXPECT_STREQ(s, "8:15");
}

TEST(Clock, WidestIsTheWidestOfEveryTime) {
  // Brute force over every time of each format, with the 84 px digits.
  for (const bool twelve : {true, false}) {
    int widest = 0;
    for (int h = 0; h < 24; ++h) {
      for (int m = 0; m < 60; ++m) {
        char s[8];
        clockText(h, m, twelve, s, sizeof(s));
        int w = 0;
        for (const char* p = s; *p; ++p) {
          const char d[2] = {*p, 0};
          w += *p == ':' ? kColonW : advance(interdisplay_40_digits, d);
        }
        if (w > widest) widest = w;
      }
    }
    EXPECT_EQ(clockMax(twelve), widest);
  }
  EXPECT_GT(clockMax(false), clockMax(true));  // "20:44" is wider than "10:44"
}

// --- The screens -------------------------------------------------------------------------------------------------

TEST(Frame, TheThreeScreens) {
  const Frame a = frameFor(480, 800);
  EXPECT_EQ(a.milli, 1000);
  EXPECT_EQ(a.side, 28);
  EXPECT_EQ(a.contentTop, 168);
  EXPECT_EQ(a.footBottom, 784);
  const Frame b = frameFor(552, 768);  // wider, shorter: not scaled
  EXPECT_EQ(b.milli, 1000);
  EXPECT_EQ(b.fontStep, 0);
  EXPECT_EQ(b.innerW(), 496);
  const Frame c = frameFor(540, 960);
  EXPECT_EQ(c.milli, 1200);
  EXPECT_EQ(c.fontStep, 1);
  EXPECT_EQ(c.side, 34);
}

TEST(Frame, TheDesignedColumnsFitEveryScreen) {
  constexpr int kLogoH = 23;  // the logo at the foot (6p: 3/4 of the 31 it was)
  for (const auto& size : {std::pair<int, int>{480, 800}, {552, 768}, {540, 960}}) {
    const Frame f = frameFor(size.first, size.second);
    int h[3];
    // Tiles: the lead tile and two rows of small tiles.
    const Block tiles[3] = {{f.px(150), f.px(150)}, {f.px(140), f.px(140)}, {f.px(140), f.px(140)}};
    EXPECT_EQ(stack(tiles, 3, f.gap, f.room(kLogoH), h), 3) << size.first << "x" << size.second;
    // Three tiles, the third a three-row transit board across the width.
    const Block three[3] = {{f.px(150), f.px(150)}, {f.px(140), f.px(140)}, {f.px(222), f.px(106)}};
    EXPECT_EQ(stack(three, 3, f.gap, f.room(kLogoH), h), 3);
    EXPECT_EQ(h[2], f.px(222));
    // Wide: the transit board, the weather and the calendar, each at its full height.
    const Block wide[3] = {{f.px(222), f.px(106)}, {f.px(152), f.px(122)}, {f.px(108), f.px(86)}};
    EXPECT_EQ(stack(wide, 3, f.gap, f.room(kLogoH), h), 3);
    EXPECT_EQ(h[0], f.px(222));
  }
}

// "Wednesday" beside the widest clock of each format ("20:44", "10:44"; the owner's "12:45" and "23:45" are narrower)
// on each screen: some day face fits, and it keeps clear of the clock.
TEST(Header, TheWidestCaseFitsOnEveryScreen) {
  for (const auto& size : {std::pair<int, int>{480, 800}, {552, 768}, {540, 960}}) {
    const Frame f = frameFor(size.first, size.second);
    for (const bool twelve : {true, false}) {
      const int clockW = clockMax(twelve);
      const int room = f.innerW() - clockW - f.headGap;
      int widths[8];
      for (int i = 0; i < 8; ++i) widths[i] = dayWidth(i, f.fontStep, "Wednesday") + kKerning;
      const int face = firstFit(widths, 8, room);
      ASSERT_GE(face, 0) << size.first << "x" << size.second << (twelve ? " 12h" : " 24h");
      EXPECT_LE(widths[face] + f.headGap + clockW, f.innerW());
      // At least the bold 14 pt face (29 px; the date under it is 23 px): the name stays large. The 24-hour clock on
      // the Picco is the one case that needs it; the 12-hour clock keeps bold 15 pt or larger.
      EXPECT_LE(face, twelve ? 3 : 4) << size.first << "x" << size.second << (twelve ? " 12h" : " 24h");
    }
  }
}

TEST(Header, TheMockUpsDayKeepsTheDisplayFace) {
  // "Tuesday" with the 12-hour clock on the Picco: the mock-up's own heavy face.
  const Frame f = frameFor(480, 800);
  const int room = f.innerW() - clockMax(true) - f.headGap;
  int widths[8];
  for (int i = 0; i < 8; ++i) widths[i] = dayWidth(i, f.fontStep, "Tuesday") + kKerning;
  EXPECT_EQ(firstFit(widths, 8, room), 0);
}

TEST(Header, TheLongestDateFitsBesideTheClock) {
  for (const auto& size : {std::pair<int, int>{480, 800}, {552, 768}, {540, 960}}) {
    const Frame f = frameFor(size.first, size.second);
    const int room = f.innerW() - clockMax(false) - f.headGap;
    const EpdFontData& date = f.fontStep ? inter_12_semibold : inter_11_semibold;
    EXPECT_LE(advance(date, "30 September") + kKerning, room) << size.first << "x" << size.second;
  }
}
