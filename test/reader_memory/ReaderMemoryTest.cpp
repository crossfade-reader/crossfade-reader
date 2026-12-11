// 5i host tests: the background chapter build's pacing next to audio (src/activities/reader/BackgroundIndexPolicy.h)
// and the table behind psram::Scope (lib/Memory/PsramAlloc.h).
#include <PsramAlloc.h>
#include <activities/reader/BackgroundIndexPolicy.h>
#include <gtest/gtest.h>

#include <vector>

using bgindex::decide;
using bgindex::Inputs;
using bgindex::Step;

namespace {
Inputs quiet() {
  Inputs in;
  in.internalFree = 80 * 1024;
  in.internalLargest = 40 * 1024;
  return in;
}
Inputs streaming() {
  Inputs in;
  in.playing = true;
  in.earbuds = true;
  in.internalFree = 24692;  // the logged figure with the earbud link up
  in.internalLargest = 12 * 1024;
  in.ringPercent = 90;
  in.sinceStepMs = 1000;
  return in;
}
}  // namespace

TEST(BackgroundIndex, FullSpeedWhenNothingPlays) {
  EXPECT_EQ(decide(quiet()), Step::Full);
  Inputs in = quiet();
  in.internalFree = 4000;  // no earbud link: internal RAM is not this policy's business
  in.internalLargest = 1000;
  EXPECT_EQ(decide(in), Step::Full);
  in.ringPercent = 0;  // an empty ring means nothing while nothing plays
  EXPECT_EQ(decide(in), Step::Full);
}

TEST(BackgroundIndex, OneStepAtATimeWhileSoundPlays) {
  Inputs in = streaming();
  EXPECT_EQ(decide(in), Step::One);
  in.sinceStepMs = bgindex::kGapMs - 1;
  EXPECT_EQ(decide(in), Step::Wait);
  in.sinceStepMs = bgindex::kGapMs;
  EXPECT_EQ(decide(in), Step::One);
  // wired playback, no earbud link: paced for the card all the same
  in = streaming();
  in.earbuds = false;
  in.internalFree = 4000;
  EXPECT_EQ(decide(in), Step::One);
}

TEST(BackgroundIndex, TheAudioRingSetsTheGap) {
  Inputs in = streaming();
  in.ringPercent = bgindex::kRingEasyPercent - 1;  // getting low: the long gap
  in.sinceStepMs = bgindex::kGapMs;
  EXPECT_EQ(decide(in), Step::Wait);
  in.sinceStepMs = bgindex::kGapLowMs;
  EXPECT_EQ(decide(in), Step::One);
  in.ringPercent = bgindex::kRingWaitPercent - 1;  // the decoder is behind: the card is its alone
  in.sinceStepMs = 60000;
  EXPECT_EQ(decide(in), Step::Wait);
  in.ringPercent = bgindex::kRingWaitPercent;
  EXPECT_EQ(decide(in), Step::One);
}

TEST(BackgroundIndex, StopsAtTheEarbudMemoryMargin) {
  Inputs in = streaming();
  in.internalFree = bgindex::kPauseInternalFree - 1;
  EXPECT_EQ(decide(in), Step::LowMemory);
  in = streaming();
  in.internalLargest = bgindex::kPauseInternalLargest - 1;
  EXPECT_EQ(decide(in), Step::LowMemory);
  // the link is up but paused: still guarded (the next play needs the room), otherwise full speed
  in = streaming();
  in.playing = false;
  EXPECT_EQ(decide(in), Step::Full);
  in.internalFree = 21000;
  EXPECT_EQ(decide(in), Step::LowMemory);
  // the margin sits above what a stream start needs and below the resting figure with the link up
  EXPECT_GT(bgindex::kPauseInternalFree, 20480u);
  EXPECT_GT(bgindex::kPauseInternalLargest, 8192u);
  EXPECT_LT(bgindex::kPauseInternalFree, 24692u);
}

TEST(BackgroundIndex, TheSwitchHoldsTheBuildUntilAudioStops) {
  EXPECT_TRUE(bgindex::kBackgroundIndexWhileStreaming);  // the shipped setting
  Inputs in = streaming();
  EXPECT_EQ(decide(in, false), Step::Hold);
  in.playing = false;
  EXPECT_EQ(decide(in, false), Step::Full);
  EXPECT_EQ(decide(quiet(), false), Step::Full);
  EXPECT_FALSE(bgindex::paced(Step::Full));
  EXPECT_TRUE(bgindex::paced(Step::One));
  EXPECT_TRUE(bgindex::paced(Step::Wait));
  EXPECT_TRUE(bgindex::paced(Step::Hold));
  EXPECT_TRUE(bgindex::paced(Step::LowMemory));
}

TEST(PsramScope, OnlyTheTaskInsideAScopeIsRouted) {
  psram::ScopeTable t;
  int a = 0, b = 0;
  EXPECT_FALSE(t.anyActive());
  EXPECT_FALSE(t.active(&a));
  EXPECT_TRUE(t.enter(&a));
  EXPECT_TRUE(t.active(&a));
  EXPECT_FALSE(t.active(&b));  // another task allocating meanwhile is not touched
  t.leave(&a);
  EXPECT_FALSE(t.active(&a));
  EXPECT_FALSE(t.anyActive());
}

TEST(PsramScope, ScopesNest) {
  psram::ScopeTable t;
  int a = 0;
  EXPECT_TRUE(t.enter(&a));
  EXPECT_TRUE(t.enter(&a));  // Section::buildSomeMore inside Epub::load, say
  t.leave(&a);
  EXPECT_TRUE(t.active(&a));
  t.leave(&a);
  EXPECT_FALSE(t.active(&a));
}

TEST(PsramScope, AFullTableLeavesTheExtraTaskOnTheNormalHeap) {
  psram::ScopeTable t;
  int tasks[psram::ScopeTable::kSlots + 1] = {};
  for (int i = 0; i < psram::ScopeTable::kSlots; i++) EXPECT_TRUE(t.enter(&tasks[i]));
  int* extra = &tasks[psram::ScopeTable::kSlots];
  EXPECT_FALSE(t.enter(extra));
  EXPECT_FALSE(t.active(extra));
  t.leave(extra);  // harmless: it never entered
  for (int i = 0; i < psram::ScopeTable::kSlots; i++) EXPECT_TRUE(t.active(&tasks[i]));
  t.leave(&tasks[1]);
  EXPECT_TRUE(t.enter(extra));  // the freed slot is taken
  EXPECT_TRUE(t.active(extra));
  EXPECT_FALSE(t.active(&tasks[1]));
}

TEST(PsramScope, OffTheDeviceItIsThePlainHeap) {
  EXPECT_FALSE(psram::kRouted);
  psram::Scope scope;
  EXPECT_FALSE(psram::scopeActive());
  void* p = psram::alloc(100);
  ASSERT_NE(p, nullptr);
  p = psram::grow(p, 5000);
  ASSERT_NE(p, nullptr);
  free(p);
  std::vector<int, psram::Allocator<int>> v;
  for (int i = 0; i < 1000; i++) v.push_back(i);
  EXPECT_EQ(v[999], 999);
  EXPECT_GT(psram::bulkHeap().freeBytes, 1024u * 1024u);  // gates that ask it pass on the host
}

// 5j: the "a book is loading" mark in RTC memory (activities/reader/ReaderOpenGuard.h) replaces the state save the
// reader made on entry.
#include "activities/reader/ReaderOpenGuard.h"

TEST(ReaderOpenGuard, AResetDuringALoadIsSeenAtTheNextStart) {
  EXPECT_TRUE(readerOpenGuard::interrupted(readerOpenGuard::kOpening, false));  // a crash, a watchdog, a brown-out
}

TEST(ReaderOpenGuard, TheFirmwaresOwnRestartIsNotACrash) {
  // "Restart into this book" and the quiet restarts save the state they want before they restart.
  EXPECT_FALSE(readerOpenGuard::interrupted(readerOpenGuard::kOpening, true));
}

TEST(ReaderOpenGuard, NoMarkOrPowerOnNoiseIsNothing) {
  EXPECT_FALSE(readerOpenGuard::interrupted(0, false));           // the page was drawn, or the reader was left
  EXPECT_FALSE(readerOpenGuard::interrupted(0xA5A5A5A5u, false));  // RTC memory after a power-on
  EXPECT_FALSE(readerOpenGuard::interrupted(0xFFFFFFFFu, false));
}
