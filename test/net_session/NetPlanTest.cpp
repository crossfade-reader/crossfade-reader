// Host tests for a Wi-Fi session's pure parts (src/network/NetPlan.h).
// test/net_session/run_host_tests.sh

#include <gtest/gtest.h>

#include "network/NetPlan.h"

using namespace net;

// --- Joining a saved network ---------------------------------------------------------------------------------------

TEST(NetJoin, TwentySecondsEachTwoNetworksAtMost) {
  EXPECT_EQ(kJoinTimeoutMs, 20000u);
  EXPECT_EQ(kMaxJoinTries, 2);
}

// The strongest saved network in range goes first, whichever was joined last time.
TEST(NetJoin, TheStrongestGoesFirstThenTheNext) {
  const char* ssids[] = {"Cafe", "Home", "Office"};
  const int32_t rssi[] = {-80, -55, -67};
  int out[kMaxJoinTries] = {-1, -1};
  ASSERT_EQ(joinOrder(ssids, rssi, 3, out, kMaxJoinTries), 2);
  EXPECT_EQ(out[0], 1);  // Home, -55
  EXPECT_EQ(out[1], 2);  // Office, -67; Cafe is not tried
}

// A network heard on several access points is tried once, at its strongest sighting.
TEST(NetJoin, ANetworkOnSeveralAccessPointsIsTriedOnce) {
  const char* ssids[] = {"Home", "Office", "Home", "Home"};
  const int32_t rssi[] = {-82, -70, -48, -90};
  int out[kMaxJoinTries] = {-1, -1};
  ASSERT_EQ(joinOrder(ssids, rssi, 4, out, kMaxJoinTries), 2);
  EXPECT_EQ(out[0], 2);  // Home at -48
  EXPECT_EQ(out[1], 1);  // then Office, not Home again
}

TEST(NetJoin, OneOrNoNetworkInRange) {
  const char* one[] = {"Home", "Home"};
  const int32_t oneRssi[] = {-60, -75};
  int out[kMaxJoinTries] = {-1, -1};
  ASSERT_EQ(joinOrder(one, oneRssi, 2, out, kMaxJoinTries), 1);
  EXPECT_EQ(out[0], 0);
  EXPECT_EQ(joinOrder(one, oneRssi, 0, out, kMaxJoinTries), 0);
}

// Equal signals keep the scan's order; a missing name is passed over.
TEST(NetJoin, EqualSignalsKeepTheScanOrder) {
  const char* ssids[] = {nullptr, "B", "A"};
  const int32_t rssi[] = {-30, -60, -60};
  int out[kMaxJoinTries] = {-1, -1};
  ASSERT_EQ(joinOrder(ssids, rssi, 3, out, kMaxJoinTries), 2);
  EXPECT_EQ(out[0], 1);
  EXPECT_EQ(out[1], 2);
}

// --- When a job may start -----------------------------------------------------------------------------------------

TEST(NetPolicy, ATapRunsAtOnceEvenOverMusic) {
  EXPECT_TRUE(startFor(Trigger::User, true) == Start::Now);
  EXPECT_TRUE(startFor(Trigger::User, false) == Start::Now);
}

TEST(NetPolicy, AnAutomaticRefreshNeverInterruptsPlayback) {
  EXPECT_TRUE(startFor(Trigger::Auto, true) == Start::Later);
  EXPECT_TRUE(startFor(Trigger::Auto, false) == Start::Now);
}

TEST(NetPending, AnAutomaticJobWaitsWhileSomethingPlays) {
  Pending p;
  p.add(kJobWidgets, Trigger::Auto);
  EXPECT_EQ(p.due(true), 0);
  EXPECT_EQ(p.due(false), kJobWidgets);
}

TEST(NetPending, ASessionTakesEverythingThatWaits) {
  Pending p;
  p.add(kJobWidgets, Trigger::Auto);
  p.add(kJobDownloads, Trigger::Auto);
  EXPECT_EQ(p.due(true), 0);
  p.add(kJobFeeds, Trigger::User);  // Update in Podcasts, music playing
  EXPECT_EQ(p.due(true), kJobWidgets | kJobFeeds | kJobDownloads);
  p.clear();
  EXPECT_EQ(p.all(), 0);
}

TEST(NetPending, AJobAskedByHandIsNotMadeAutomaticAgain) {
  Pending p;
  p.add(kJobWidgets, Trigger::User);
  p.add(kJobWidgets, Trigger::Auto);
  EXPECT_EQ(p.user(), kJobWidgets);
  EXPECT_EQ(p.due(true), kJobWidgets);
  p.clear(kJobWidgets);
  EXPECT_EQ(p.due(false), 0);
}

TEST(NetPending, UnknownBitsAreDropped) {
  Pending p;
  p.add(0xF8, Trigger::User);
  EXPECT_EQ(p.all(), 0);
}

// --- The download queue -------------------------------------------------------------------------------------------

TEST(NetQueue, NothingPlayingTheFirstTapDownloadsAtOnce) {
  DownloadQueue q;
  EXPECT_TRUE(q.tap("show-a", 7, false) == DownloadQueue::Tap::Starts);
  EXPECT_TRUE(q.contains("show-a", 7));
  EXPECT_FALSE(q.waiting("show-a", 7));
  DownloadRef r{};
  EXPECT_TRUE(q.next(r));
  EXPECT_EQ(r.id, 7u);
  EXPECT_STREQ(r.folder, "show-a");
}

TEST(NetQueue, WhilePlayingTheFirstTapWaitsAndTheSecondDownloadsNow) {
  DownloadQueue q;
  EXPECT_TRUE(q.tap("show-a", 7, true) == DownloadQueue::Tap::Waits);
  EXPECT_TRUE(q.waiting("show-a", 7));
  EXPECT_FALSE(q.anyReady());
  DownloadRef r{};
  EXPECT_FALSE(q.next(r));
  EXPECT_TRUE(q.tap("show-a", 7, true) == DownloadQueue::Tap::Starts);
  EXPECT_FALSE(q.waiting("show-a", 7));
  EXPECT_TRUE(q.anyReady());
  EXPECT_TRUE(q.tap("show-a", 7, true) == DownloadQueue::Tap::Unchanged);
  EXPECT_EQ(q.count(), 1);
}

TEST(NetQueue, WaitingRowsStartWhenPlaybackStops) {
  DownloadQueue q;
  q.tap("show-a", 1, true);
  q.tap("show-b", 2, true);
  EXPECT_FALSE(q.anyReady());
  q.releaseAll();
  DownloadRef r{};
  EXPECT_TRUE(q.next(r));
  EXPECT_EQ(r.id, 1u);  // oldest first
}

TEST(NetQueue, MoreRowsTappedWhileOneRunsJoinTheSameSession) {
  DownloadQueue q;
  q.tap("show-a", 1, false);
  q.tap("show-a", 2, false);
  q.tap("show-b", 2, false);  // the same id in another show is another episode
  EXPECT_EQ(q.count(), 3);
  DownloadRef r{};
  EXPECT_TRUE(q.next(r));
  EXPECT_EQ(r.id, 1u);
  q.remove(r.folder, r.id);
  EXPECT_TRUE(q.next(r));
  EXPECT_EQ(r.id, 2u);
  EXPECT_STREQ(r.folder, "show-a");
  q.remove(r.folder, r.id);
  EXPECT_TRUE(q.next(r));
  EXPECT_STREQ(r.folder, "show-b");
  q.remove(r.folder, r.id);
  EXPECT_TRUE(q.empty());
  EXPECT_FALSE(q.next(r));
}

TEST(NetQueue, AReadyRowBehindAWaitingOneStillStarts) {
  DownloadQueue q;
  q.tap("show-a", 1, true);
  q.tap("show-a", 2, true);
  q.tap("show-a", 2, true);  // the second tap on row 2: now
  DownloadRef r{};
  EXPECT_TRUE(q.next(r));
  EXPECT_EQ(r.id, 2u);
}

TEST(NetQueue, FullAtEight) {
  DownloadQueue q;
  for (uint32_t i = 0; i < static_cast<uint32_t>(kMaxDownloads); i++) {
    EXPECT_TRUE(q.tap("s", i + 1, false) == DownloadQueue::Tap::Starts);
  }
  EXPECT_TRUE(q.tap("s", 99, false) == DownloadQueue::Tap::Full);
  EXPECT_EQ(q.count(), kMaxDownloads);
  EXPECT_TRUE(q.tap("s", 3, false) == DownloadQueue::Tap::Unchanged);  // one already there is not "full"
}

TEST(NetQueue, RestoredFromTheRecordEverythingStarts) {
  DownloadRef refs[2] = {};
  snprintf(refs[0].folder, sizeof(refs[0].folder), "show-a");
  refs[0].id = 4;
  snprintf(refs[1].folder, sizeof(refs[1].folder), "show-b");
  refs[1].id = 5;
  DownloadQueue q;
  q.tap("old", 1, true);
  q.restore(refs, 2);
  EXPECT_EQ(q.count(), 2);
  EXPECT_FALSE(q.contains("old", 1));
  EXPECT_FALSE(q.waiting("show-b", 5));
  EXPECT_TRUE(q.anyReady());
}

// --- Memory and restarts ------------------------------------------------------------------------------------------

TEST(NetMemory, EnoughMemoryJoinsNow) {
  Memory m;
  m.freeInternal = 114424;  // a clean start (5i hardware run); joined it left 64300 / 31732 and TLS worked
  m.largestInternal = 69620;
  EXPECT_TRUE(planBefore(m, false) == Before::Join);
  m.freeInternal = kJoinMinFree;
  m.largestInternal = kJoinMinLargest;
  EXPECT_TRUE(planBefore(m, false) == Before::Join);
}

TEST(NetMemory, ShortMemoryRestartsFirst) {
  Memory m;
  m.freeInternal = 52000;  // a book open and the USB host running
  m.largestInternal = 30000;
  EXPECT_TRUE(planBefore(m, false) == Before::RestartFirst);
  m.freeInternal = kJoinMinFree - 1;
  m.largestInternal = 70000;
  EXPECT_TRUE(planBefore(m, false) == Before::RestartFirst);
}

TEST(NetMemory, AFragmentedHeapRestartsFirst) {
  Memory m;
  m.freeInternal = 110000;
  m.largestInternal = 14000;
  EXPECT_TRUE(planBefore(m, false) == Before::RestartFirst);
  m.largestInternal = kJoinMinLargest - 1;
  EXPECT_TRUE(planBefore(m, false) == Before::RestartFirst);
}

TEST(NetMemory, AfterMusicAndTheEarbudLinkTheSessionRestartsFirst) {
  // 5i hardware run: this passed 85000 / 32000, joined with 49280 / 14324 left, and the download failed for memory.
  Memory m;
  m.freeInternal = 87860;
  m.largestInternal = 34804;
  EXPECT_TRUE(planBefore(m, false) == Before::RestartFirst);
}

TEST(NetMemory, TheJoinRequirementLeavesTheTlsFloorAfterWhatJoiningCost) {
  // The clean start's join took 50124 bytes of free memory.
  EXPECT_GE(kJoinMinFree - (114424u - 64300u), kTlsMinFree);
}

TEST(NetMemory, WhatJoinedOverMusicOnTheDeviceJoinsWithoutARestart) {
  // 6n hardware run: both of these joined and left the TLS floor (51300 / 30708 and 53508 / 31732). Until 6n the
  // 60000 asked of the largest block sent every one of them through a restart first.
  Memory m;
  m.freeInternal = 102000;
  m.largestInternal = 53236;
  EXPECT_TRUE(planBefore(m, false) == Before::Join);
  m.freeInternal = 104152;
  m.largestInternal = 34804;
  EXPECT_TRUE(planBefore(m, false) == Before::Join);
  // What a session over music found with the earbud link down.
  m.freeInternal = 98000;
  m.largestInternal = 59380;
  EXPECT_TRUE(planBefore(m, false) == Before::Join);
}

TEST(NetMemory, AJoinThatLeavesTooLittleStillRestartsFirst) {
  // The lower floor's safety net: the check after the join.
  Memory joined;
  joined.freeInternal = 49280;
  joined.largestInternal = 14324;
  EXPECT_TRUE(planJoined(joined, false, 0) == Joined::RestartFirst);
}

// --- Wi-Fi pages --------------------------------------------------------------------------------------------------

TEST(NetHold, APageRestartsIntoItselfOnce) {
  EXPECT_TRUE(holdMayRestart(WifiPage::FileTransfer, false));
  EXPECT_TRUE(holdMayRestart(WifiPage::PluginHub, false));
  EXPECT_FALSE(holdMayRestart(WifiPage::Calibre, true));   // the start-up made for it: never a second one
  EXPECT_FALSE(holdMayRestart(WifiPage::None, false));     // a screen that did not say which it is
}

TEST(NetHold, TheRecordIntoThePageIsValidAndCarriesWhatPlayed) {
  Held what;
  what.kind = ResumeKind::Album;
  what.key = textKey("/Music/a/b.flac");
  what.positionMs = 61000;
  Intent slot;
  holdIntent(slot, WifiPage::PluginHub, Screen::More, what, "hub");
  sealIntent(slot);
  Intent in;
  ASSERT_TRUE(takeIntent(slot, in));
  EXPECT_EQ(in.phase, static_cast<uint8_t>(Phase::Hold));
  EXPECT_EQ(in.arg, static_cast<uint8_t>(WifiPage::PluginHub));
  EXPECT_EQ(in.screen, static_cast<uint8_t>(Screen::More));
  EXPECT_EQ(in.resumeKind, static_cast<uint8_t>(ResumeKind::Album));
  EXPECT_EQ(in.resumePositionMs, 61000u);
  EXPECT_EQ(in.hops, 1);
  EXPECT_TRUE(strcmp(in.show, "hub") == 0);
  EXPECT_FALSE(intentValid(slot));  // taken once
}

TEST(NetHold, ARecordIntoNoPageIsRefused) {
  Intent a;
  holdIntent(a, WifiPage::None, Screen::Home, Held{}, "");
  sealIntent(a);
  EXPECT_FALSE(intentValid(a));
  holdIntent(a, WifiPage::Hotspot, Screen::Home, Held{}, "");
  a.arg = kWifiPageCount;
  sealIntent(a);
  EXPECT_FALSE(intentValid(a));
  holdIntent(a, WifiPage::Hotspot, Screen::Home, Held{}, "");
  a.screen = static_cast<uint8_t>(Screen::Podcasts);  // not a place a Wi-Fi page is opened from
  sealIntent(a);
  EXPECT_FALSE(intentValid(a));
}

TEST(NetHold, AnOriginThatIsNoOriginGoesHome) {
  Intent a;
  holdIntent(a, WifiPage::Calibre, Screen::Weather, Held{}, "");
  EXPECT_EQ(a.screen, static_cast<uint8_t>(Screen::Home));
  holdResumeIntent(a, Screen::Player, Held{}, false);
  EXPECT_EQ(a.screen, static_cast<uint8_t>(Screen::Home));
  for (const Screen s : {Screen::More, Screen::Library, Screen::Settings}) {
    holdResumeIntent(a, s, Held{}, false, 5);
    EXPECT_EQ(a.screen, static_cast<uint8_t>(s));
    EXPECT_EQ(a.arg, s == Screen::Settings ? 5 : 0);  // only Settings has a section to go back to
    sealIntent(a);
    EXPECT_TRUE(intentValid(a));
  }
  for (uint8_t p = 1; p < kWifiPageCount; p++) {
    holdIntent(a, static_cast<WifiPage>(p), Screen::Settings, Held{}, "");
    sealIntent(a);
    EXPECT_TRUE(intentValid(a));
  }
}

TEST(NetHold, LeavingThePageComesBackAndPlaysOn) {
  Held what;
  what.kind = ResumeKind::Podcast;
  what.key = 77;
  what.positionMs = 5000;
  Intent a;
  holdResumeIntent(a, Screen::More, what, true);
  sealIntent(a);
  EXPECT_TRUE(intentValid(a));
  EXPECT_EQ(a.phase, static_cast<uint8_t>(Phase::Resume));
  EXPECT_EQ(a.screen, static_cast<uint8_t>(Screen::More));
  EXPECT_EQ(a.resumeKind, static_cast<uint8_t>(ResumeKind::Podcast));
  EXPECT_EQ(a.hops, 2);  // into the page, and out of it
  EXPECT_FALSE(mayRestartAgain(a.hops));
  holdResumeIntent(a, Screen::More, what, false);
  EXPECT_EQ(a.hops, 1);  // the page needed no restart to open
}

TEST(NetMemory, WifiRefusedToStartRestartsFirstOnce) {
  EXPECT_TRUE(planRefused(false, 0) == Joined::RestartFirst);
  EXPECT_TRUE(planRefused(true, 1) == Joined::RunJobs);        // the start-up made for the jobs: no second restart
  EXPECT_TRUE(planRefused(false, kMaxHops) == Joined::RunJobs);
}

TEST(NetScreens, ThePagesHomeOpens) {
  for (const Screen s : {Screen::Weather, Screen::Calendar, Screen::Horoscope, Screen::Transit}) EXPECT_TRUE(pageScreen(s));
  for (const Screen s : {Screen::Home, Screen::Podcasts, Screen::AudioSettings, Screen::Player, Screen::More,
                         Screen::Library, Screen::Settings, Screen::Audiobooks}) {
    EXPECT_FALSE(pageScreen(s));
  }
  EXPECT_EQ(static_cast<uint8_t>(Screen::Audiobooks) + 1, kScreenCount);  // 7a-21: Audiobooks after Settings
}

TEST(NetMemory, TheStartMadeForTheJobsNeverRestartsForMemoryAgain) {
  Memory m;
  m.freeInternal = 30000;
  m.largestInternal = 8000;
  EXPECT_TRUE(planBefore(m, true) == Before::Join);
}

TEST(NetMemory, JoinedWithTheTlsFloorTheJobsRun) {
  Memory m;
  m.freeInternal = 64300;
  m.largestInternal = 31732;
  EXPECT_TRUE(planJoined(m, false, 0) == Joined::RunJobs);
  m.freeInternal = kTlsMinFree;
  m.largestInternal = kTlsMinLargest;
  EXPECT_TRUE(planJoined(m, false, 0) == Joined::RunJobs);
}

TEST(NetMemory, JoinedBelowTheTlsFloorTheSessionRestartsFirstOnce) {
  Memory m;
  m.freeInternal = 49280;  // the failed download of the 5i hardware run
  m.largestInternal = 14324;
  EXPECT_TRUE(planJoined(m, false, 0) == Joined::RestartFirst);
  m.freeInternal = 60000;
  m.largestInternal = kTlsMinLargest - 1;
  EXPECT_TRUE(planJoined(m, false, 0) == Joined::RestartFirst);
  m.freeInternal = kTlsMinFree - 1;
  m.largestInternal = 30000;
  EXPECT_TRUE(planJoined(m, false, 0) == Joined::RestartFirst);
  // The start-up made for the jobs runs them with what there is: no second restart for memory, no loop.
  m.largestInternal = 14324;
  EXPECT_TRUE(planJoined(m, true, 1) == Joined::RunJobs);
  EXPECT_TRUE(planJoined(m, false, kMaxHops) == Joined::RunJobs);
}

TEST(NetMemory, OnlyWifiThatRanCostsARestart) {
  EXPECT_TRUE(planAfter(true) == After::Restart);
  EXPECT_TRUE(planAfter(false) == After::Stay);
}

// --- The record kept across the restart ---------------------------------------------------------------------------

namespace {
Intent sample() {
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Resume);
  in.jobs = 0;
  in.screen = static_cast<uint8_t>(Screen::Podcasts);
  in.resumeKind = static_cast<uint8_t>(ResumeKind::Album);
  in.resumePositionMs = 83500;
  in.resumeKey = textKey("/music/Album/04 Song.flac");
  in.hops = 1;
  snprintf(in.show, sizeof(in.show), "the-show");
  sealIntent(in);
  return in;
}
}  // namespace

TEST(NetIntent, RoundTrip) {
  Intent slot = sample();
  Intent got;
  EXPECT_TRUE(takeIntent(slot, got));
  EXPECT_EQ(got.phase, static_cast<uint8_t>(Phase::Resume));
  EXPECT_EQ(got.screen, static_cast<uint8_t>(Screen::Podcasts));
  EXPECT_EQ(got.resumeKind, static_cast<uint8_t>(ResumeKind::Album));
  EXPECT_EQ(got.resumePositionMs, 83500u);
  EXPECT_EQ(got.resumeKey, textKey("/music/Album/04 Song.flac"));
  EXPECT_STREQ(got.show, "the-show");
}

TEST(NetIntent, TakenOnceTheSlotIsClearedBeforeAnythingActs) {
  Intent slot = sample();
  Intent got;
  EXPECT_TRUE(takeIntent(slot, got));
  EXPECT_EQ(slot.magic, 0u);
  Intent again;
  EXPECT_FALSE(takeIntent(slot, again));  // a second start-up (a crash while acting) is an ordinary one
  EXPECT_EQ(again.phase, static_cast<uint8_t>(Phase::None));
}

TEST(NetIntent, PowerOnNoiseIsRefusedAndCleared) {
  Intent slot;
  memset(&slot, 0xA5, sizeof(slot));
  Intent got;
  EXPECT_FALSE(takeIntent(slot, got));
  EXPECT_EQ(slot.magic, 0u);
  EXPECT_EQ(got.jobs, 0);
}

TEST(NetIntent, AChangedByteIsRefused) {
  Intent slot = sample();
  slot.resumePositionMs ^= 1;
  Intent got;
  EXPECT_FALSE(takeIntent(slot, got));
}

TEST(NetIntent, AnotherVersionIsRefused) {
  Intent slot = sample();
  slot.version = kIntentVersion + 1;
  slot.sum = intentSum(slot);
  Intent got;
  EXPECT_FALSE(takeIntent(slot, got));
}

TEST(NetIntent, FieldsOutOfRangeAreRefused) {
  Intent got;
  Intent a = sample();
  a.screen = kScreenCount;
  a.sum = intentSum(a);
  EXPECT_FALSE(takeIntent(a, got));
  Intent b = sample();
  b.phase = 0;
  b.sum = intentSum(b);
  EXPECT_FALSE(takeIntent(b, got));
  Intent c = sample();
  c.downloadCount = kMaxDownloads + 1;
  c.sum = intentSum(c);
  EXPECT_FALSE(takeIntent(c, got));
  Intent d = sample();
  d.hops = kMaxHops + 1;
  d.sum = intentSum(d);
  EXPECT_FALSE(takeIntent(d, got));
  Intent e = sample();
  memset(e.show, 'x', sizeof(e.show));  // no end
  e.sum = intentSum(e);
  EXPECT_FALSE(takeIntent(e, got));
}

TEST(NetIntent, TheJobsAndTheQueueRideAlongWhenTheRestartComesFirst) {
  DownloadQueue q;
  q.tap("show-a", 11, false);
  q.tap("show-b", 12, true);
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::RunJobs);
  in.jobs = kJobDownloads | kJobWidgets;
  in.screen = static_cast<uint8_t>(Screen::Podcasts);
  in.hops = 1;
  for (int i = 0; i < q.count(); i++) in.downloads[in.downloadCount++] = q.at(i);
  sealIntent(in);

  Intent got;
  EXPECT_TRUE(takeIntent(in, got));
  DownloadQueue after;
  after.restore(got.downloads, got.downloadCount);
  EXPECT_EQ(after.count(), 2);
  EXPECT_TRUE(after.contains("show-a", 11));
  EXPECT_FALSE(after.waiting("show-b", 12));  // the session is running: nothing waits
  EXPECT_EQ(got.jobs, kJobDownloads | kJobWidgets);
}

TEST(NetIntent, NoBootLoopAtMostTwoRestartsASession) {
  EXPECT_TRUE(mayRestartAgain(0));   // an ordinary start-up: the first restart
  EXPECT_TRUE(mayRestartAgain(1));   // the start made for the jobs: the restart after them
  EXPECT_FALSE(mayRestartAgain(2));  // never a third
}

TEST(NetIntent, TextKeyTellsPathsApart) {
  EXPECT_TRUE(textKey("/a/1.mp3") != textKey("/a/2.mp3"));
  EXPECT_EQ(textKey("/a/1.mp3"), textKey("/a/1.mp3"));
  EXPECT_EQ(textKey(nullptr), textKey(""));
}

// --- Wired, then earbuds (5l) ---

TEST(Earbuds, NothingInTheWayMeansNoRestart) {
  for (const EarbudsAsk ask : {EarbudsAsk::Select, EarbudsAsk::Connect, EarbudsAsk::Play}) {
    // Wired audio has not run in this start.
    EXPECT_FALSE(planEarbuds(ask, false, true, Screen::AudioSettings, true, true).restart);
    // A build without the earbuds route.
    EXPECT_FALSE(planEarbuds(ask, true, false, Screen::AudioSettings, true, true).restart);
  }
  EXPECT_FALSE(planEarbuds(EarbudsAsk::None, true, true, Screen::AudioSettings, true, true).restart);
}

TEST(Earbuds, SwitchingTheOutputInSettings) {
  // Something plays: back on Settings > Audio, and it plays on (the play brings the earbuds up from their bonds).
  EarbudsRestart p = planEarbuds(EarbudsAsk::Select, true, true, Screen::AudioSettings, true, true);
  EXPECT_TRUE(p.restart);
  EXPECT_EQ(p.screen, Screen::AudioSettings);
  EXPECT_TRUE(p.resume);
  EXPECT_FALSE(p.connect);
  // Paused or nothing loaded: nothing starts playing by itself; the earbuds are connected.
  for (const bool loaded : {false, true}) {
    p = planEarbuds(EarbudsAsk::Select, true, true, Screen::AudioSettings, false, loaded);
    EXPECT_TRUE(p.restart);
    EXPECT_EQ(p.screen, Screen::AudioSettings);
    EXPECT_FALSE(p.resume);
    EXPECT_TRUE(p.connect);
  }
  // Switched somewhere else (the apps' own settings): back on Home.
  EXPECT_EQ(planEarbuds(EarbudsAsk::Select, true, true, Screen::Home, false, false).screen, Screen::Home);
}

TEST(Earbuds, Connect) {
  EarbudsRestart p = planEarbuds(EarbudsAsk::Connect, true, true, Screen::AudioSettings, false, false);
  EXPECT_TRUE(p.restart);
  EXPECT_EQ(p.screen, Screen::AudioSettings);
  EXPECT_TRUE(p.connect);
  EXPECT_FALSE(p.resume);
  p = planEarbuds(EarbudsAsk::Connect, true, true, Screen::AudioSettings, true, true);
  EXPECT_TRUE(p.resume);
  EXPECT_FALSE(p.connect);
}

TEST(Earbuds, APlayOnTheEarbuds) {
  // What was asked for is loaded (it waits for the earbuds, so it is not "playing"): back on its player, playing.
  EarbudsRestart p = planEarbuds(EarbudsAsk::Play, true, true, Screen::Home, false, true);
  EXPECT_TRUE(p.restart);
  EXPECT_EQ(p.screen, Screen::Player);
  EXPECT_TRUE(p.resume);
  EXPECT_FALSE(p.connect);
  // Nothing could be loaded: back where it was asked, the earbuds connected.
  p = planEarbuds(EarbudsAsk::Play, true, true, Screen::Home, false, false);
  EXPECT_TRUE(p.restart);
  EXPECT_EQ(p.screen, Screen::Home);
  EXPECT_FALSE(p.resume);
  EXPECT_TRUE(p.connect);
}

// The record such a restart writes passes the start-up's checks and is taken once.
TEST(Earbuds, TheRecordIsValid) {
  for (const Screen screen : {Screen::AudioSettings, Screen::Player}) {
    Intent slot;
    clearIntent(slot);
    slot.phase = static_cast<uint8_t>(Phase::Resume);
    slot.screen = static_cast<uint8_t>(screen);
    slot.arg = kEarbudsArgConnect;
    slot.hops = 1;
    sealIntent(slot);
    EXPECT_TRUE(intentValid(slot));
    EXPECT_TRUE(earbudsScreen(static_cast<Screen>(slot.screen)));
    Intent out;
    EXPECT_TRUE(takeIntent(slot, out));
    EXPECT_EQ(out.screen, static_cast<uint8_t>(screen));
    EXPECT_FALSE(takeIntent(slot, out));
  }
  EXPECT_FALSE(earbudsScreen(Screen::Home));
  EXPECT_FALSE(earbudsScreen(Screen::Podcasts));
}

// --- Where the restart comes back to (6i) ---------------------------------------------------------------------------

namespace {
Intent podcastsRecord() {
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::Resume);
  in.screen = static_cast<uint8_t>(Screen::Podcasts);
  in.arg = 0;  // started on the New tab, page 1
  snprintf(in.show, sizeof(in.show), "%s", "");
  in.resumeKind = static_cast<uint8_t>(ResumeKind::Album);
  in.resumeKey = 1234;
  in.resumePositionMs = 5000;
  in.hops = 1;
  return in;
}
}  // namespace

// The user moved on while the session ran: the restart comes back to where they are now.
TEST(NetReturn, TheScreenAsItIsWhenTheSessionEnds) {
  Intent in = podcastsRecord();
  Return r;
  r.arg = 2 | (2 << 2);  // On device... page 3, as the app packs it
  snprintf(r.show, sizeof(r.show), "%s", "The Lamplight Hour");
  applyReturn(in, r);
  EXPECT_EQ(in.screen, static_cast<uint8_t>(Screen::Podcasts));
  EXPECT_EQ(in.arg, 2 | (2 << 2));
  EXPECT_STREQ(in.show, "The Lamplight Hour");
  EXPECT_EQ(in.resumeKind, static_cast<uint8_t>(ResumeKind::Album));  // what was paused plays again
  sealIntent(in);
  EXPECT_TRUE(intentValid(in));
}

// Left: Home, no show; what was paused still plays again.
TEST(NetReturn, LeftGoesHome) {
  Intent in = podcastsRecord();
  snprintf(in.show, sizeof(in.show), "%s", "Tin Kettle Science");
  Return r;
  r.leave = true;
  r.arg = 7;
  applyReturn(in, r);
  EXPECT_EQ(in.screen, static_cast<uint8_t>(Screen::Home));
  EXPECT_EQ(in.arg, 0);
  EXPECT_STREQ(in.show, "");
  EXPECT_EQ(in.resumeKey, 1234u);
  sealIntent(in);
  EXPECT_TRUE(intentValid(in));
}

// A play asked for during the session: nothing the session paused is resumed over it.
TEST(NetReturn, APlayAskedForResumesNothing) {
  Intent in = podcastsRecord();
  Return r;
  r.resume = false;
  applyReturn(in, r);
  EXPECT_EQ(in.resumeKind, static_cast<uint8_t>(ResumeKind::None));
  EXPECT_EQ(in.resumeKey, 0u);
  EXPECT_EQ(in.resumePositionMs, 0u);
  EXPECT_EQ(in.screen, static_cast<uint8_t>(Screen::Podcasts));
}

// A show name that fills its field is cut, never read past.
TEST(NetReturn, AFullShowFieldStaysInside) {
  Intent in = podcastsRecord();
  Return r;
  memset(r.show, 'x', sizeof(r.show));  // no terminator
  applyReturn(in, r);
  EXPECT_EQ(strlen(in.show), sizeof(in.show) - 1);
  sealIntent(in);
  EXPECT_TRUE(intentValid(in));
}

// --- 7a-20: the quiet restart after the radio's Wi-Fi --------------------------------------------------------------

// Wi-Fi used and off, Home on the screen with no input for 30 s, nothing playing or downloading, the earbuds' radio
// off: the reader restarts quietly. Anything else waits for the next idle moment (or for sleep).
TEST(NetIdleRestart, OnlyOnAnIdleHomeAfterWifiIsOff) {
  IdleRestart r;
  r.wifiUsed = true;
  r.homeShown = true;
  r.sinceInputMs = kIdleRestartQuietMs;
  EXPECT_TRUE(idleRestartDue(r));
  IdleRestart x = r;
  x.wifiUsed = false;  // never used since the start-up: the heap is as it was
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.wifiOn = true;  // a download, Find or a station's Wi-Fi not yet off (it turns itself off after 20 s)
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.homeShown = false;  // an app, the reader, a keyboard, a page being drawn
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.sinceInputMs = kIdleRestartQuietMs - 1;  // the user is about
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.audio = true;  // playing, a station wanted or paused on its stream
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.downloads = true;  // running, queued, or waiting for the audio (that wait ends with the start-up)
  EXPECT_FALSE(idleRestartDue(x));
  x = r;
  x.earbudRadio = true;  // connected earbuds would be dropped
  EXPECT_FALSE(idleRestartDue(x));
}

// --- 7a-21: the restart when the last download finishes, and for a play refused for memory ----------------------------

// The owner's test of 7a-20: a book came in inside Audiobooks, Bluetooth off, nothing playing; play 12 s later was
// refused. Now the queue's end makes the restart at the next still moment on a screen a record comes back to.
TEST(NetFinishRestart, AtTheNextStillMomentOnAKnownScreen) {
  FinishRestart f;
  f.pending = true;
  f.screenKnown = true;
  f.sinceInputMs = kStillMs;
  EXPECT_TRUE(finishRestartDue(f));
  FinishRestart x = f;
  x.sinceInputMs = kStillMs - 1;  // touched in the last 3 s: deferred, never cutting a gesture
  EXPECT_FALSE(finishRestartDue(x));
  x = f;
  x.audio = true;  // something plays: no restart then
  EXPECT_FALSE(finishRestartDue(x));
  x = f;
  x.downloads = true;  // another queued meanwhile
  EXPECT_FALSE(finishRestartDue(x));
  x = f;
  x.screenKnown = false;  // a keyboard, Find, the reader: waits until a screen a record comes back to
  EXPECT_FALSE(finishRestartDue(x));
  x = f;
  x.pending = false;
  EXPECT_FALSE(finishRestartDue(x));
  x = f;
  x.gapOk = false;
  EXPECT_FALSE(finishRestartDue(x));
}

// No two quiet restarts within kRestartGapMs: a start-up a quiet restart made waits that long before making another.
TEST(NetRestartGuards, TwoRestartsWithinTheGapAreImpossible) {
  EXPECT_TRUE(restartGapOk(false, 0));  // a cold start, a wake from sleep
  EXPECT_FALSE(restartGapOk(true, 0));
  EXPECT_FALSE(restartGapOk(true, kRestartGapMs - 1));
  EXPECT_TRUE(restartGapOk(true, kRestartGapMs));
  IdleRestart r;
  r.wifiUsed = true;
  r.homeShown = true;
  r.sinceInputMs = kIdleRestartQuietMs;
  r.gapOk = restartGapOk(true, 1000);
  EXPECT_FALSE(idleRestartDue(r));
}

// A play refused for memory after the one retry restarts and plays on; refused again in the start-up that restart
// made, the refusal shows (no loop); never inside the gap; never without an item to carry (a station).
TEST(NetRestartGuards, APlayRestartsOnceThenTheRefusalShows) {
  EXPECT_TRUE(playRestartDue(true, true, false, true, true));
  EXPECT_FALSE(playRestartDue(true, true, /*startUpForPlay=*/true, true, true));
  EXPECT_FALSE(playRestartDue(true, true, false, /*gapOk=*/restartGapOk(true, 5000), true));
  EXPECT_FALSE(playRestartDue(true, true, false, true, /*canCarry=*/false));
  EXPECT_FALSE(playRestartDue(/*memory=*/false, true, false, true, true));  // no earbuds, any other failure
  EXPECT_FALSE(playRestartDue(true, /*retried=*/false, false, true, true));  // the free-and-retry comes first
}

// 7a-23 (items 1 and 3): the widgets beside audio go on the radio's Wi-Fi (nothing paused, no restart) when the build
// has it and anything of the audio is up; else the hand-over as before. Never on the start-up a restart-first made.
TEST(NetWidgetsBesideAudio, OnTheRadiosWifiWhenAudioIsUp) {
  // 7a-22: earbuds streaming a station over the radio's Wi-Fi.
  EXPECT_TRUE(widgetsBesideAudio(true, false, /*earbudLink=*/true, /*playing=*/true, /*station=*/true));
  EXPECT_TRUE(widgetsBesideAudio(true, false, true, false, false));   // earbuds connected, nothing playing
  EXPECT_TRUE(widgetsBesideAudio(true, false, false, true, false));   // playing (wired)
  EXPECT_TRUE(widgetsBesideAudio(true, false, false, false, true));   // a station wanted (paused)
  EXPECT_FALSE(widgetsBesideAudio(true, false, false, false, false)); // nothing of the audio: the hand-over
  EXPECT_FALSE(widgetsBesideAudio(/*radioNet=*/false, false, true, true, true));  // a release build
  EXPECT_FALSE(widgetsBesideAudio(true, /*fresh=*/true, true, true, true));
}

// 7b2: a page's Update fetches its own part only (rc1 at 637.9-809.4 s: Transit's Update fetched the weather, the air
// and four calendars too, 49-63 s each); Home and anything automatic fetch all that is due.
TEST(NetWidgetParts, EachPageAsksForItsOwnPartOnly) {
  for (const uint8_t part : {kPartWeather, kPartStops, kPartReading, kPartCalendars}) {
    Pending p;
    p.add(kJobWidgets, Trigger::User, part);
    EXPECT_EQ(p.all(), kJobWidgets);
    EXPECT_EQ(p.parts(), part);
  }
}

TEST(NetWidgetParts, HomeAndAutomaticAskForAll) {
  Pending home;
  home.add(kJobWidgets, Trigger::User);  // Home's taps: the default
  EXPECT_EQ(home.parts(), kPartsAll);
  Pending automatic;
  automatic.add(kJobWidgets, Trigger::Auto, 0);  // nothing said: all
  EXPECT_EQ(automatic.parts(), kPartsAll);
}

TEST(NetWidgetParts, WhatWaitsTogetherIsFetchedTogether) {
  Pending p;
  p.add(kJobWidgets, Trigger::User, kPartStops);
  p.add(kJobWidgets, Trigger::User, kPartWeather);
  EXPECT_EQ(p.parts(), kPartStops | kPartWeather);
  p.add(kJobWidgets, Trigger::Auto);  // the automatic refresh waiting too: everything
  EXPECT_EQ(p.parts(), kPartsAll);
}

TEST(NetWidgetParts, OtherJobsDoNotAddParts) {
  Pending p;
  p.add(kJobFeeds | kJobDownloads, Trigger::User, kPartStops);
  EXPECT_EQ(p.parts(), 0);  // no widgets' job waits
  p.add(kJobWidgets, Trigger::User, kPartStops);
  p.add(kJobDownloads, Trigger::Auto);
  EXPECT_EQ(p.parts(), kPartStops);
}

TEST(NetWidgetParts, ClearedWithTheirJob) {
  Pending p;
  p.add(kJobWidgets, Trigger::User, kPartReading);
  p.clear(kJobFeeds);
  EXPECT_EQ(p.parts(), kPartReading);
  p.clear(kJobWidgets);
  EXPECT_EQ(p.parts(), 0);
  p.add(kJobWidgets, Trigger::User, kPartCalendars);  // the next session's own
  EXPECT_EQ(p.parts(), kPartCalendars);
  p.add(kJobWidgets, Trigger::User, 0xF0);  // no part known: all
  EXPECT_EQ(p.parts(), kPartsAll);
}

// The restart that comes first keeps the page's part: after it, the page's own update runs that part only.
TEST(NetWidgetParts, ThePartRidesAlongWhenTheRestartComesFirst) {
  Intent in;
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::RunJobs);
  in.jobs = kJobWidgets;
  in.widgetParts = kPartStops;
  in.screen = static_cast<uint8_t>(Screen::Transit);
  in.hops = 1;
  sealIntent(in);
  Intent got;
  ASSERT_TRUE(takeIntent(in, got));
  Pending p;
  p.add(got.jobs, Trigger::User, got.widgetParts);
  EXPECT_EQ(p.parts(), kPartStops);
  // A record from before 7b2 has 0 there: all, as it was.
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::RunJobs);
  in.jobs = kJobWidgets;
  in.hops = 1;
  sealIntent(in);
  ASSERT_TRUE(takeIntent(in, got));
  Pending q;
  q.add(got.jobs, Trigger::User, got.widgetParts);
  EXPECT_EQ(q.parts(), kPartsAll);
  // Bits that are no part are refused.
  clearIntent(in);
  in.phase = static_cast<uint8_t>(Phase::RunJobs);
  in.jobs = kJobWidgets;
  in.widgetParts = 0x30;
  in.hops = 1;
  sealIntent(in);
  EXPECT_FALSE(intentValid(in));
}

// 7b2: Back or Home while a page's update ran: the restart after it comes back where the person went.
TEST(NetLeave, BackFromAPageGoesWhereItsBackGoes) {
  uint8_t screen = static_cast<uint8_t>(Screen::Transit);
  uint8_t arg = 0;  // opened from Home
  leaveReturn(Leave::Back, screen, arg);
  EXPECT_EQ(screen, static_cast<uint8_t>(Screen::Home));
  screen = static_cast<uint8_t>(Screen::Weather);
  arg = kPageArgFromApps;  // opened from the Apps list
  leaveReturn(Leave::Back, screen, arg);
  EXPECT_EQ(screen, static_cast<uint8_t>(Screen::More));
  EXPECT_EQ(arg, 0);
}

TEST(NetLeave, HomeGoesHomeAndNothingElseMoves) {
  uint8_t screen = static_cast<uint8_t>(Screen::Calendar);
  uint8_t arg = kPageArgFromApps;
  leaveReturn(Leave::Home, screen, arg);
  EXPECT_EQ(screen, static_cast<uint8_t>(Screen::Home));
  EXPECT_EQ(arg, 0);
  screen = static_cast<uint8_t>(Screen::Podcasts);  // not a page: Back keeps where it was going
  arg = 3;
  leaveReturn(Leave::Back, screen, arg);
  EXPECT_EQ(screen, static_cast<uint8_t>(Screen::Podcasts));
  EXPECT_EQ(arg, 3);
  screen = static_cast<uint8_t>(Screen::Horoscope);
  arg = 0;
  leaveReturn(Leave::None, screen, arg);
  EXPECT_EQ(screen, static_cast<uint8_t>(Screen::Horoscope));
}
