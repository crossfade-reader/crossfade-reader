// Pure controls: volume steps, wheel scrubbing, side-button repeat and the
// sleep-screen key rules (header-only code, no Arduino).
#include <Controls.h>
#include <gtest/gtest.h>

#include <vector>

#include "../../src/apps/KeyRepeat.h"

using namespace audio;

TEST(Volume, StepsOnAFiveGrid) {
  EXPECT_EQ(steppedVolume(20, 5), 25);
  EXPECT_EQ(steppedVolume(20, -5), 15);
  EXPECT_EQ(steppedVolume(23, 5), 25);   // off-grid snaps up
  EXPECT_EQ(steppedVolume(23, -5), 20);  // and down
  EXPECT_EQ(steppedVolume(100, 5), 100);
  EXPECT_EQ(steppedVolume(0, -5), 0);
  EXPECT_EQ(steppedVolume(3, -5), 0);
  EXPECT_EQ(steppedVolume(98, 5), 100);
  EXPECT_EQ(steppedVolume(-7, 5), 5);
  EXPECT_EQ(steppedVolume(140, -5), 95);
  EXPECT_EQ(steppedVolume(40, 0), 40);
  int v = 0;
  for (int i = 0; i < 25; i++) v = steppedVolume(v, 5);
  EXPECT_EQ(v, 100);
}

TEST(Scrub, StepFollowsSongLength) {
  EXPECT_EQ(scrubStepMs(240000), 5000u);    // 4 min: 5 s a step
  EXPECT_EQ(scrubStepMs(60000), 5000u);     // never under 5 s
  EXPECT_EQ(scrubStepMs(3600000), 75000u);  // an hour: 75 s
}

TEST(Scrub, TargetStaysInsideTheSong) {
  EXPECT_EQ(scrubTarget(60000, 3, 240000), 75000u);
  EXPECT_EQ(scrubTarget(60000, -3, 240000), 45000u);
  EXPECT_EQ(scrubTarget(4000, -3, 240000), 0u);
  EXPECT_EQ(scrubTarget(230000, 12, 240000), 239000u);
  EXPECT_EQ(scrubTarget(0, 2, 500), 0u);
}

namespace {
using Step = KeyRepeat::Step;
}  // namespace

TEST(KeyRepeat, OneStepThenRepeatsWhileHeld) {
  KeyRepeat k;
  int steps = 0;
  steps += k.update(true, true, 1000) == Step::Press;
  EXPECT_EQ(steps, 1);
  for (uint32_t t = 1010; t < 1000 + KeyRepeat::kDelayMs; t += 10) steps += k.update(false, true, t) != Step::None;
  EXPECT_EQ(steps, 1);  // nothing during the delay
  for (uint32_t t = 1000 + KeyRepeat::kDelayMs; t <= 1000 + KeyRepeat::kDelayMs + 3 * KeyRepeat::kIntervalMs; t += 10)
    steps += k.update(false, true, t) == Step::Repeat;
  EXPECT_EQ(steps, 5);  // the first repeat, then one each interval
  EXPECT_EQ(k.update(false, false, 3000), Step::None);
  EXPECT_EQ(k.update(false, false, 5000), Step::None);
}

TEST(KeyRepeat, ATapIsOneStepAndAStallNeedsFreshEvidence) {
  KeyRepeat k;
  EXPECT_EQ(k.update(true, false, 100), Step::Press);  // pressed and released in one sample
  EXPECT_EQ(k.update(false, false, 110), Step::None);
  EXPECT_EQ(k.update(true, true, 200), Step::Press);
  EXPECT_EQ(k.update(false, true, 5000), Step::None);  // first sample after a stall: no step
  int repeats = 0;
  for (uint32_t t = 5010; t <= 5000 + KeyRepeat::kIntervalMs; t += 10) {  // seen held again, sample after sample
    const Step s = k.update(false, true, t);
    if (t < 5000 + KeyRepeat::kIntervalMs) EXPECT_EQ(s, Step::None);  // the wait starts again
    repeats += s == Step::Repeat;
  }
  EXPECT_EQ(repeats, 1);
  k.cancel();
  EXPECT_EQ(k.update(false, true, 5400), Step::None);
}

TEST(RedrawCoalescer, ABurstOfKeysIsOneRefreshWithTheLatestValue) {
  RedrawCoalescer c;
  EXPECT_FALSE(c.take());
  int volume = 20;
  int drawn = -1;
  int refreshes = 0;
  // A refresh takes 650 ms; keys arrive every 150 ms and are applied at once.
  bool busy = false;
  uint32_t busyUntil = 0;
  for (uint32_t t = 0; t < 3000; t += 10) {
    if (t < 1500 && t % 150 == 0) {
      volume = steppedVolume(volume, 5);  // never waits for the screen
      c.note();
    }
    if (busy && t >= busyUntil) busy = false;
    if (!busy && c.take()) {  // tick(): only while no frame is being drawn
      drawn = volume;
      refreshes++;
      busy = true;
      busyUntil = t + 650;
    }
  }
  EXPECT_EQ(volume, 70);    // ten keys, ten steps
  EXPECT_EQ(drawn, 70);     // the last refresh shows the final value
  EXPECT_LE(refreshes, 4);  // not one per key
  EXPECT_FALSE(c.pending());
}

// c.9.9: Now Playing's times move every 5 s while a song plays (c.9.8: only when the minute changed).
TEST(NowPlayingTimes, RedrawnEachFiveSecondsNotEachMinute) {
  EXPECT_FALSE(timesDue(0, 4999, 5000));
  EXPECT_TRUE(timesDue(0, 5000, 5000));
  EXPECT_TRUE(timesDue(4999, 5000, 5000));
  EXPECT_FALSE(timesDue(61000, 64999, 5000));
  EXPECT_TRUE(timesDue(70000, 64000, 5000));  // a seek back
  EXPECT_FALSE(timesDue(0, 100000, 0));       // no cadence, no redraws
  // A 4-minute song: 48 redraws, not 4.
  int redraws = 0;
  uint32_t drawn = 0;
  for (uint32_t pos = 0; pos <= 240000; pos += 100) {
    if (timesDue(drawn, pos, 5000)) {
      redraws++;
      drawn = pos;
    }
  }
  EXPECT_EQ(redraws, 48);
}

// c.9.10: Power while the screen sleeps with sound on. Long press 400 ms, frames every 20 ms.
namespace {
struct SleepPowerRun {
  SleepPower p;
  uint32_t now = 0;
  int toggles = 0;
  int wakes = 0;
  // `ms` of Power down (or up), read every 20 ms; hw: the capture's own held time is reported.
  void frames(const bool down, const uint32_t ms, const bool hw = true, const uint32_t heldBefore = 0) {
    for (uint32_t t = 0; t < ms; t += 20) {
      now += 20;
      step(down, false, down && hw ? heldBefore + t + 20 : 0);
    }
  }
  void release(const uint32_t hwHeld) {
    now += 20;
    step(false, true, hwHeld);
  }
  void step(const bool down, const bool released, const uint32_t hwHeld) {
    const auto e = p.update(down, released, hwHeld, now, 400);
    if (e == SleepPower::Event::PlayPause) toggles++;
    if (e == SleepPower::Event::Wake) wakes++;
  }
};
}  // namespace

TEST(SleepPower, ThePressThatAskedForSleepNeverWakesOrPauses) {
  // The c.9.9 fault: sleep began at 400 ms of a hold, Power still down; its release woke the screen.
  SleepPowerRun r;
  r.p.begin();
  r.frames(true, 2000, true, 400);  // held on for 2 s more: far past the long-press time
  EXPECT_FALSE(r.p.armed());
  r.release(2400);
  EXPECT_TRUE(r.p.armed());
  r.frames(false, 1000);
  EXPECT_EQ(r.wakes, 0);
  EXPECT_EQ(r.toggles, 0);
}

TEST(SleepPower, AReleaseDuringTheSleepScreensDrawIsIgnoredToo) {
  // Let go while the screen was being drawn: the first frame read afterwards shows Power up with the release edge.
  SleepPowerRun r;
  r.p.begin();
  r.release(900);
  EXPECT_EQ(r.wakes + r.toggles, 0);
  EXPECT_TRUE(r.p.armed());
}

TEST(SleepPower, SleepByTimeoutArmsAtOnce) {
  SleepPowerRun r;
  r.p.begin();
  r.frames(false, 20);
  EXPECT_TRUE(r.p.armed());
}

TEST(SleepPower, AShortPressIsPlayPauseOnItsRelease) {
  SleepPowerRun r;
  r.p.begin();
  r.frames(false, 100);
  r.frames(true, 160);
  EXPECT_EQ(r.toggles, 0);  // nothing while it is down
  r.release(160);
  EXPECT_EQ(r.toggles, 1);
  EXPECT_EQ(r.wakes, 0);
  EXPECT_EQ(r.p.heldMs(), 160u);
  r.frames(false, 200);
  r.frames(true, 100);
  r.release(100);
  EXPECT_EQ(r.toggles, 2);  // and again: play
  EXPECT_EQ(r.wakes, 0);
}

TEST(SleepPower, AHoldWakesOnceWhileStillDownAndItsReleaseIsNothing) {
  SleepPowerRun r;
  r.p.begin();
  r.frames(false, 100);
  r.frames(true, 380);
  EXPECT_EQ(r.wakes, 0);
  r.frames(true, 20, true, 380);
  EXPECT_EQ(r.wakes, 1);
  // Were the same object asked again (it is not: the screen is awake), the rest of the hold and its release are
  // nothing: no second wake, no pause.
  r.frames(true, 1000, true, 400);
  r.release(1400);
  EXPECT_EQ(r.wakes, 1);
  EXPECT_EQ(r.toggles, 0);
}

TEST(SleepPower, FramesReadLateAfterAStalledLoopKeepTheCapturesHoldTime) {
  // The loop was drawing for 1.5 s; a 900 ms hold happened meanwhile and its frames are read 20 ms apart.
  SleepPowerRun r;
  r.p.begin();
  r.frames(false, 40);
  r.now += 1500;
  r.step(true, false, 300);
  EXPECT_EQ(r.wakes, 0);
  r.now += 20;
  r.step(true, false, 600);
  EXPECT_EQ(r.wakes, 1);  // by the capture's 600 ms, not the loop's 20 ms
  // And a whole short press inside one late frame (down and up before the loop read anything): play / pause.
  SleepPowerRun q;
  q.p.begin();
  q.frames(false, 40);
  q.release(120);
  EXPECT_EQ(q.toggles, 1);
  // Without the capture's figure (the simulator), the loop's own clock measures the hold.
  SleepPowerRun s;
  s.p.begin();
  s.frames(false, 40);
  s.frames(true, 400, false);  // first seen down at 0 ms: 380 ms by the last of these frames
  EXPECT_EQ(s.wakes, 0);
  s.frames(true, 20, false);
  EXPECT_EQ(s.wakes, 1);
}

// c.9.10.1: the side buttons while the screen sleeps. Up = 0, Down = 1.
namespace {
struct SideKeysRun {
  SleepSideKeys k;
  KeyRepeat rep[2];
  int volume = 50;
  int skips = 0;  // +1 next, -1 previous, summed
  int undone = 0;
  int before[2] = {50, 50};
  uint32_t now = 1000;
  // One sample: which buttons are down; edges are worked out here, repeats by KeyRepeat as in the firmware.
  bool was[2] = {false, false};
  void sample(const bool up, const bool down) {
    const bool held[2] = {up, down};
    for (int b = 0; b < 2; b++) {
      const auto step = rep[b].update(held[b] && !was[b], held[b], now);
      was[b] = held[b];
      const auto a = k.update(b, step == KeyRepeat::Step::Press, step == KeyRepeat::Step::Repeat, now);
      const int dir = b == 0 ? 1 : -1;
      if (a == SleepSideKeys::Action::Volume) {
        before[b] = volume;
        volume = steppedVolume(volume, dir * 5);
      } else if (a == SleepSideKeys::Action::VolumeRepeat) {
        volume = steppedVolume(volume, dir * 5);
      } else if (a == SleepSideKeys::Action::UndoAndSkip) {
        volume = before[b];
        undone++;
        skips += dir;
      }
    }
  }
  void run(const bool up, const bool down, const uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 20) {
      sample(up, down);
      now += 20;
    }
  }
  void tap(const int button, const uint32_t downMs = 60) { run(button == 0, button == 1, downMs); }
  void idle(const uint32_t ms) { run(false, false, ms); }
};
}  // namespace

TEST(SleepSideKeys, ASinglePressIsOneVolumeStepAtOnce) {
  SideKeysRun r;
  r.k.begin();
  r.sample(true, false);
  EXPECT_EQ(r.volume, 55);  // on the press itself, not after the double-press window
  r.now += 20;
  r.tap(0, 40);
  r.idle(1000);
  r.tap(1);
  EXPECT_EQ(r.volume, 50);
  EXPECT_EQ(r.skips, 0);
  EXPECT_EQ(r.undone, 0);
}

TEST(SleepSideKeys, ADoublePressSkipsAndTakesTheVolumeStepBack) {
  SideKeysRun r;
  r.k.begin();
  r.tap(0);
  EXPECT_EQ(r.volume, 55);
  r.idle(120);
  r.tap(0);
  EXPECT_EQ(r.volume, 50);  // as before the first press
  EXPECT_EQ(r.skips, 1);
  EXPECT_EQ(r.undone, 1);
  r.idle(1000);
  r.tap(1);
  r.idle(120);
  r.tap(1);
  EXPECT_EQ(r.volume, 50);
  EXPECT_EQ(r.skips, 0);  // one next, one previous
  // At the top of the range the step did nothing; taking it back still leaves 100 %.
  SideKeysRun top;
  top.volume = 100;
  top.k.begin();
  top.tap(0);
  top.idle(100);
  top.tap(0);
  EXPECT_EQ(top.volume, 100);
  EXPECT_EQ(top.skips, 1);
}

TEST(SleepSideKeys, TheWindowIs400MsFromPressToPress) {
  SideKeysRun in;
  in.k.begin();
  in.tap(0, 60);
  in.idle(340);  // the second press 400 ms after the first
  in.tap(0);
  EXPECT_EQ(in.skips, 1);
  SideKeysRun out;
  out.k.begin();
  out.tap(0, 60);
  out.idle(360);  // 420 ms: two single presses
  out.tap(0);
  EXPECT_EQ(out.skips, 0);
  EXPECT_EQ(out.volume, 60);
}

TEST(SleepSideKeys, AHoldRepeatsTheVolumeAndIsNeverADoublePress) {
  SideKeysRun r;
  r.k.begin();
  r.run(true, false, 1000);  // press, then repeats from 400 ms every 150 ms
  EXPECT_EQ(r.skips, 0);
  EXPECT_EQ(r.volume, 75);  // the press, then 4 repeats in the first second
  // Let go and press again at once: the hold was not a first press.
  r.idle(60);
  r.tap(0);
  EXPECT_EQ(r.skips, 0);
  EXPECT_EQ(r.volume, 80);
  // A double press whose second press is held on: one skip, no volume repeats from that hold.
  r.idle(1000);
  r.tap(0);
  r.idle(100);
  r.run(true, false, 1500);
  EXPECT_EQ(r.skips, 1);
  EXPECT_EQ(r.volume, 80);
}

TEST(SleepSideKeys, UpThenDownIsTwoSinglePresses) {
  SideKeysRun r;
  r.k.begin();
  r.tap(0);
  r.idle(100);
  r.tap(1);
  EXPECT_EQ(r.skips, 0);
  EXPECT_EQ(r.volume, 50);  // up 5, down 5
  // Up, Down, Up quickly: the Down between them breaks the pair.
  r.idle(100);
  r.tap(0);
  EXPECT_EQ(r.skips, 0);
  EXPECT_EQ(r.volume, 55);
}

TEST(SleepSideKeys, QuickPressesInARowAreDoublesInPairs) {
  SideKeysRun r;
  r.k.begin();
  for (int i = 0; i < 4; i++) {
    r.tap(0);
    r.idle(100);
  }
  EXPECT_EQ(r.skips, 2);  // press 3 starts a new pair
  EXPECT_EQ(r.volume, 50);
  r.tap(0);  // a fifth: a single step, unless a sixth follows
  EXPECT_EQ(r.volume, 55);
  EXPECT_EQ(r.skips, 2);
}

// 6q: a cover thumbnail is whole when the file holds every row its header promises. The simulator's decoder
// stand-in left scaled covers as the 62-byte header alone (232 x 232, 1 bit: 29 bytes a row padded to 32, top-down).
namespace {
std::vector<uint8_t> bmpHeader(const int32_t width, const int32_t height, const uint16_t bits) {
  std::vector<uint8_t> h(62, 0);
  const auto put32 = [&h](const int at, const uint32_t v) {
    for (int i = 0; i < 4; ++i) h[at + i] = static_cast<uint8_t>(v >> (8 * i));
  };
  h[0] = 'B';
  h[1] = 'M';
  put32(10, 62);
  put32(14, 40);
  put32(18, static_cast<uint32_t>(width));
  put32(22, static_cast<uint32_t>(height));
  h[26] = 1;
  h[28] = static_cast<uint8_t>(bits);
  return h;
}
}  // namespace

TEST(CoverThumbnail, AHeaderWithoutItsRowsIsNotWhole) {
  const auto h = bmpHeader(232, -232, 1);
  EXPECT_FALSE(thumbnailWhole(h.data(), h.size(), 62));             // the blank covers on the simulator's card
  EXPECT_TRUE(thumbnailWhole(h.data(), h.size(), 62 + 32 * 232));   // 7486 bytes: every row
  EXPECT_FALSE(thumbnailWhole(h.data(), h.size(), 62 + 32 * 231));  // one row short
  EXPECT_TRUE(thumbnailWhole(h.data(), h.size(), 62 + 32 * 232 + 2));  // a writer's padding at the end is fine
  // Bottom-up (positive height) and two bits a pixel (the book covers' kind) count the same way.
  const auto up = bmpHeader(141, 212, 2);
  EXPECT_TRUE(thumbnailWhole(up.data(), up.size(), 62 + 36 * 212));
  EXPECT_FALSE(thumbnailWhole(up.data(), up.size(), 62 + 36 * 211));
}

TEST(CoverThumbnail, WhatIsNotABitmapHeaderIsNotWhole) {
  auto h = bmpHeader(232, -232, 1);
  EXPECT_FALSE(thumbnailWhole(h.data(), 20, 7486));  // too short to say
  EXPECT_FALSE(thumbnailWhole(nullptr, 0, 7486));
  h[0] = 'X';
  EXPECT_FALSE(thumbnailWhole(h.data(), h.size(), 7486));
  const auto empty = bmpHeader(0, 232, 1);
  EXPECT_FALSE(thumbnailWhole(empty.data(), empty.size(), 7486));
}

// c.9.10.2: cover work and the audio ring (8 s: 1,536,000 bytes on the Picco).
TEST(CoverGate, CardWorkOnlyWithTheRingThreeQuartersFullWhileSoundPlays) {
  const uint32_t cap = 1536000;
  EXPECT_EQ(CoverGate::gateBytes(cap), 1152000u);    // 6 s
  EXPECT_TRUE(CoverGate::open(true, 1523680, cap));  // the ring as it rests on the device
  EXPECT_TRUE(CoverGate::open(true, 1152000, cap));
  EXPECT_FALSE(CoverGate::open(true, 1151996, cap));
  // c10.log: the job began with about 4.2 s in the ring (the old gate was 4 s); a 3.6 s hold of the card, then
  // 1.2 s more, emptied it. That ring does not open the gate now.
  EXPECT_FALSE(CoverGate::open(true, 4200 * 192, cap));
  // And with the gate's 6 s, the same 3.6 s hold leaves 2.4 s: no gap.
  EXPECT_GT(CoverGate::gateBytes(cap) / 192, 3578u + 1202u);
  // Paused or stopped: no sound to protect.
  EXPECT_TRUE(CoverGate::open(false, 0, cap));
}

TEST(CoverGate, AStepWaitsForTheRingThenIsPutOffNotForced) {
  const uint32_t cap = 1536000;
  // Just after a skip the ring is flushed: wait.
  EXPECT_EQ(CoverGate::decide(true, 36864, cap, 0), CoverGate::Decision::Wait);
  EXPECT_EQ(CoverGate::decide(true, 900000, cap, 3000), CoverGate::Decision::Wait);
  // It refilled: go, however long that took.
  EXPECT_EQ(CoverGate::decide(true, 1200000, cap, 3020), CoverGate::Decision::Go);
  EXPECT_EQ(CoverGate::decide(true, 1200000, cap, 60000), CoverGate::Decision::Go);
  // It did not, in 6 s: the cover is put off.
  EXPECT_EQ(CoverGate::decide(true, 900000, cap, 5980), CoverGate::Decision::Wait);
  EXPECT_EQ(CoverGate::decide(true, 900000, cap, 6000), CoverGate::Decision::PutOff);
  // A ring that refills at twice real time from empty reaches the gate in 6 s of sound / (2 - 1) = 6 s; the
  // decoder on the device is far faster (c10.log: 0% to 3% decode load), so the wait is a second or two.
  uint32_t ring = 0, waited = 0;
  while (CoverGate::decide(true, ring, cap, waited) == CoverGate::Decision::Wait) {
    ring += 20 * 192 * 7;  // 8x decode, 1x played
    waited += 20;
  }
  EXPECT_EQ(CoverGate::decide(true, ring, cap, waited), CoverGate::Decision::Go);
  EXPECT_LT(waited, 1000u);
}

// 7a-6: a station plays from memory its reader task fills. The player says Playing while it connects and the ring is
// empty; a cover (a logo at a size Home asks for) went into 6 s waits that could only run out, again and again.
TEST(CoverGate, AStationPlaysFromMemorySoCoversDoNotWaitForTheRing) {
  const uint32_t cap = 1536000;
  EXPECT_FALSE(CoverGate::guards(true, true));
  EXPECT_EQ(CoverGate::decide(CoverGate::guards(true, true), 0, cap, 0), CoverGate::Decision::Go);
  EXPECT_TRUE(CoverGate::open(CoverGate::guards(true, true), 0, cap));
  // Sound from the card is guarded as before; paused or stopped, nothing is.
  EXPECT_TRUE(CoverGate::guards(true, false));
  EXPECT_EQ(CoverGate::decide(CoverGate::guards(true, false), 0, cap, 0), CoverGate::Decision::Wait);
  EXPECT_FALSE(CoverGate::guards(false, false));
  EXPECT_FALSE(CoverGate::guards(false, true));
}

TEST(SleepHints, ShownOnTheFirstThreeSleepsThenNeverAgain) {
  uint8_t stored = 0;  // a settings file from before c.9.10.2 has 0 here
  int shown = 0;
  for (int sleep = 0; sleep < 10; sleep++) {
    if (sleepHintsDue(stored)) shown++;
    stored = sleepHintsCounted(stored);
  }
  EXPECT_EQ(shown, 3);
  EXPECT_EQ(stored, 3);              // it stops there: nothing to save on later sleeps
  EXPECT_FALSE(sleepHintsDue(200));  // a spoiled byte: no hints, no wrap back to showing them
  EXPECT_EQ(sleepHintsCounted(200), 3);
}

TEST(SleepScreen, RedrawnForASongChapterOrPauseNotForTimeOrVolume) {
  SleepShown shown;
  shown.source = 2;
  shown.playing = true;
  shown.index = 3;
  shown.item = 0x1234;
  SleepShown now = shown;
  EXPECT_EQ(sleepChange(shown, now), SleepChange::None);  // position, volume: not in it
  now.playing = false;
  EXPECT_EQ(sleepChange(shown, now), SleepChange::Paused);
  EXPECT_EQ(sleepChange(now, shown), SleepChange::Playing);
  now.index = 4;
  now.item = 0x9999;
  EXPECT_EQ(sleepChange(shown, now), SleepChange::Item);  // a new song while pausing: one redraw shows both
  now = shown;
  now.item = 0x5555;  // same queue place, other texts (a chapter title inside one file)
  EXPECT_EQ(sleepChange(shown, now), SleepChange::Item);
}

// c.9.9: the wheel. A frame takes about 700 ms (draw, then the fast refresh: 90 + 346 + 150 ms in c8.log); steps
// come every 120 ms while the ring turns for 2 s. c.9.8 drew nothing until the finger rested; now frames follow
// each other while it turns, the last one shows the last step, and every frame that showed a step is measured.
TEST(WheelFrames, FramesFollowATurningWheelAndShowTheLastStep) {
  WheelFrames w;
  int cursor = 0;
  int drawnCursor = -1;
  int frames = 0;
  int measured = 0;
  bool asked = false;
  bool busy = false;
  uint32_t busyUntil = 0;
  uint32_t firstShownAt = 0;
  for (uint32_t t = 0; t < 4000; t += 10) {
    if (busy && t >= busyUntil) {
      busy = false;
      uint32_t total = 0;
      uint32_t waited = 0;
      if (w.takeDone(t, total, waited)) {  // tick() / handleTouch() with the screen free
        measured++;
        EXPECT_LE(waited, total);
        EXPECT_LE(total, 1500u);  // never more than about two frames behind
      }
    }
    if (t < 2000 && t % 120 == 0) {
      cursor++;
      if (w.step(t)) asked = true;  // handleTouch(Move) returns true: requestUpdate()
    }
    if (asked && !busy) {  // the render task draws (it waits while a frame is on screen)
      asked = false;
      w.drawn(t);
      drawnCursor = cursor;
      frames++;
      if (firstShownAt == 0) firstShownAt = t + 700;
      busy = true;
      busyUntil = t + 700;
    }
  }
  EXPECT_EQ(drawnCursor, cursor);  // the last frame shows the last step
  EXPECT_GE(frames, 3);            // frames while the ring turned (c.9.8: none until it rested)
  EXPECT_LE(frames, 5);            // not one per step
  EXPECT_EQ(measured, frames);
  EXPECT_LE(firstShownAt, 800u);  // the first step is on screen after one frame
  EXPECT_FALSE(w.frameAsked());
}

TEST(WheelFrames, AFrameForAnotherReasonAlsoShowsAndMeasuresTheStep) {
  WheelFrames w;
  EXPECT_TRUE(w.step(100));
  EXPECT_FALSE(w.step(150));  // asked already
  w.drawn(400);               // e.g. the volume card's frame
  uint32_t total = 0;
  uint32_t waited = 0;
  EXPECT_TRUE(w.takeDone(1000, total, waited));
  EXPECT_EQ(total, 900u);
  EXPECT_EQ(waited, 300u);
  EXPECT_FALSE(w.takeDone(1100, total, waited));  // once per frame
  w.drawn(1200);                                  // a frame with no step in it: nothing to measure
  EXPECT_FALSE(w.takeDone(1900, total, waited));
  EXPECT_TRUE(w.step(2000));  // the next step asks again
}
