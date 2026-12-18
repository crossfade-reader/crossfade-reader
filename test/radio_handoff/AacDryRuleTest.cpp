// Host tests for when a station in HE-AAC falls back to plain decode because the earphones keep running dry while
// the station's sound is there (src/audio/AacDryRule.h, 7a-13).
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include "audio/AacDryRule.h"

namespace aacdry = audio::aacdry;

namespace {

// HE-AAC at 48 kHz out: 2048 frames a unit, 42666 us of sound.
constexpr uint32_t kUnitUs = 42666;

// Feeds units of sound from `fromMs` (wall time since the first frame, moving with the sound) for `soundMs`, the dry
// count rising by `dryPerSecond`; returns the first non-zero answer (and the wall time it came at).
struct Run {
  aacdry::Watch watch;
  uint32_t dry = 0;     // the output's count
  uint32_t wallMs = 0;  // since the first frame
  uint32_t carryUs = 0;

  uint32_t feed(const uint32_t soundMs, const uint32_t dryPerSecond, const uint32_t bufferedMs, const uint32_t codecUs,
                uint32_t& percent, uint32_t* atMs = nullptr) {
    const uint32_t units = soundMs * 1000 / kUnitUs;
    for (uint32_t i = 0; i < units; i++) {
      carryUs += kUnitUs;
      wallMs += carryUs / 1000;
      const uint32_t before = dry;
      dry = before + (dryPerSecond * (carryUs / 1000) + 500) / 1000;
      carryUs %= 1000;
      const uint32_t got = watch.unit(kUnitUs, codecUs, wallMs, dry, bufferedMs, percent);
      if (got) {
        if (atMs) *atMs = wallMs;
        return got;
      }
    }
    return 0;
  }
};

}  // namespace

// 7a-12's station: dry 48 times a second with 168 KB (some 28 s) of the station buffered: plain decode within about
// 3 s of sound (the first second left out, then one window of 2 s).
TEST(AacDryRule, EarphonesDryWithTheStationBufferedSwitchToPlain) {
  Run r;
  uint32_t percent = 0;
  uint32_t at = 0;
  const uint32_t dry = r.feed(10000, 48, 28000, 25600, percent, &at);
  EXPECT_GT(dry, aacdry::kDryMax);
  EXPECT_GE(at, aacdry::kSettleMs + aacdry::kWindowMs);
  EXPECT_LE(at, aacdry::kSettleMs + aacdry::kWindowMs + 200);
  EXPECT_EQ(percent, 60u);  // 25.6 ms of codec time for 42.7 ms of sound
}

// The bar: more than 20 in a window, so 20 is not enough and 21 is.
TEST(AacDryRule, MoreThanTwentyInTwoSecondsIsNeeded) {
  uint32_t percent = 0;
  {
    aacdry::Watch w;
    EXPECT_EQ(w.unit(kUnitUs, 1000, 1000, 100, 9000, percent), 0u);  // opens the window at a count of 100
    uint32_t got = 0;
    for (uint32_t sound = 0; sound < 2000000 && got == 0; sound += kUnitUs) {
      got = w.unit(kUnitUs, 1000, 1100, 120, 9000, percent);  // 20 more
    }
    EXPECT_EQ(got, 0u);
  }
  {
    aacdry::Watch w;
    w.unit(kUnitUs, 1000, 1000, 100, 9000, percent);
    uint32_t got = 0;
    for (uint32_t sound = 0; sound < 2100000 && got == 0; sound += kUnitUs) {
      got = w.unit(kUnitUs, 1000, 1100, 121, 9000, percent);  // 21 more
    }
    EXPECT_EQ(got, 21u);
  }
}

// The stream's first second is left out: the earbuds' start may run dry many times.
TEST(AacDryRule, TheStartIsLeftOut) {
  aacdry::Watch w;
  uint32_t percent = 0;
  uint32_t dry = 0;
  // 0.99 s of wall time with a burst of 500 dry spells while the decoder fills the ring far faster than real time.
  for (uint32_t ms = 0; ms < 990; ms += 10) {
    dry += 5;
    EXPECT_EQ(w.unit(kUnitUs, 1000, ms, dry, 9000, percent), 0u);
  }
  // Then a quiet stream: nothing.
  Run r;
  r.watch = w;
  r.dry = dry;
  r.wallMs = 1000;
  EXPECT_EQ(r.feed(20000, 0, 9000, 1000, percent), 0u);
}

// A station that comes too slowly runs dry too: plain decode would not help it, so its buffer must hold over 3 s.
TEST(AacDryRule, AStationShortOfSoundDoesNotSwitch) {
  uint32_t percent = 0;
  Run low;
  EXPECT_EQ(low.feed(20000, 48, 3000, 25600, percent), 0u);
  Run empty;
  EXPECT_EQ(empty.feed(20000, 48, 0, 25600, percent), 0u);
  Run enough;
  EXPECT_GT(enough.feed(20000, 48, 3100, 25600, percent), 0u);
}

// A dry spell now and then (a Wi-Fi burst) is not the decoder's fault.
TEST(AacDryRule, ADrySpellNowAndThenIsNotEnough) {
  uint32_t percent = 0;
  Run r;
  EXPECT_EQ(r.feed(120000, 5, 20000, 30000, percent), 0u);
}

// The output's count only grows, and may wrap.
TEST(AacDryRule, TheCountMayWrap) {
  aacdry::Watch w;
  uint32_t percent = 0;
  w.unit(kUnitUs, 1000, 1000, 0xFFFFFFF0u, 9000, percent);
  uint32_t got = 0;
  for (uint32_t sound = 0; sound < 2100000 && got == 0; sound += kUnitUs) {
    got = w.unit(kUnitUs, 1000, 1100, 0x00000010u, 9000, percent);  // 32 later, across the wrap
  }
  EXPECT_EQ(got, 32u);
}
