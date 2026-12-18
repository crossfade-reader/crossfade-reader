// Host tests for what the radio's reader task and the main task share (src/radio/RadioHandoff.h).
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include "radio/RadioHandoff.h"

using radio::Phase;
using radio::handoff::Cmd;
using radio::handoff::Stage;
using radio::handoff::State;

namespace {

// A station being read: started, taken by the reader, joined, opened.
uint32_t reading(State& s, const uint32_t nowMs = 0) {
  s.start(nowMs);
  const uint32_t g = s.gen;
  s.taken(g);
  s.joined();
  s.commit(g, Stage::Open);
  s.commit(g, Stage::Stream, Phase::Buffering);
  return g;
}

}  // namespace

// A start goes to the reader first (it may still be reading the station before); Wi-Fi is the main task's only once
// the reader has taken it, then the stages move on to the reading.
TEST(RadioHandoff, AStartIsTakenByTheReaderBeforeTheMainTaskJoins) {
  State s;
  s.start(100);
  EXPECT_EQ(s.cmd, Cmd::Start);
  EXPECT_EQ(s.cmdAtMs, 100u);
  EXPECT_EQ(s.stage, Stage::Join);
  EXPECT_EQ(s.phase, Phase::Connecting);
  EXPECT_TRUE(s.giveWay());
  EXPECT_FALSE(s.mainsTurn());
  EXPECT_FALSE(s.joinDue());
  const uint32_t g = s.gen;
  s.taken(g);
  EXPECT_FALSE(s.giveWay());
  EXPECT_TRUE(s.mainsTurn());
  ASSERT_TRUE(s.joinDue());
  s.joined();
  EXPECT_EQ(s.stage, Stage::Logo);
  EXPECT_FALSE(s.mainsTurn());  // the logo and the stream are the reader's
  EXPECT_TRUE(s.commit(g, Stage::Open));
  EXPECT_FALSE(s.reading());
  EXPECT_TRUE(s.commit(g, Stage::Stream, Phase::Buffering));
  EXPECT_TRUE(s.reading());
  s.showing(true);
  EXPECT_EQ(s.phase, Phase::Live);
  s.showing(false);
  EXPECT_EQ(s.phase, Phase::Buffering);
}

// A change of station while the reader is busy with the one before: nothing it finishes for that one lands.
TEST(RadioHandoff, WorkForAnEarlierStationChangesNothing) {
  State s;
  const uint32_t g1 = reading(s);
  s.start(10);
  EXPECT_FALSE(s.commit(g1, Stage::Wait));  // the old station's retry
  EXPECT_FALSE(s.commit(g1, Stage::Stream, Phase::Buffering));
  EXPECT_FALSE(s.fail(g1));
  EXPECT_EQ(s.stage, Stage::Join);
  EXPECT_EQ(s.phase, Phase::Connecting);
  EXPECT_FALSE(s.failed);
  s.logoReady(g1, true);
  bool fetched = false;
  EXPECT_FALSE(s.takeLogo(fetched));
  // The player's Live does not land either: the station asked for is not being read yet.
  EXPECT_FALSE(s.reading());
  s.showing(true);
  EXPECT_EQ(s.phase, Phase::Connecting);
  // Taken, the new station's own work goes on as usual.
  const uint32_t g2 = s.gen;
  EXPECT_NE(g1, g2);
  s.taken(g2);
  EXPECT_FALSE(s.current(g1));
  EXPECT_TRUE(s.current(g2));
}

// Commands posted one after another before the reader looked: the last one counts, and taking an earlier one (the
// reader copied it just before the others came) leaves the last one waiting.
TEST(RadioHandoff, TheLastCommandWinsAndAnEarlierTakeLeavesIt) {
  State s;
  reading(s);
  s.start(20);
  const uint32_t first = s.gen;
  EXPECT_TRUE(s.stop(21));
  s.start(22);
  const uint32_t last = s.gen;
  s.taken(first);
  EXPECT_EQ(s.cmd, Cmd::Start);
  EXPECT_EQ(s.cmdAtMs, 22u);
  EXPECT_FALSE(s.mainsTurn());
  s.taken(last);
  EXPECT_TRUE(s.joinDue());
}

TEST(RadioHandoff, AStopIsPostedOnceAndClearsAFailure) {
  State s;
  EXPECT_FALSE(s.stop(0));  // nothing plays
  EXPECT_EQ(s.cmd, Cmd::None);
  reading(s);
  EXPECT_TRUE(s.stop(5));
  EXPECT_EQ(s.stage, Stage::Off);
  EXPECT_EQ(s.phase, Phase::Idle);
  EXPECT_FALSE(s.reading());
  const uint32_t g = s.gen;
  EXPECT_FALSE(s.stop(6));  // on its way already
  EXPECT_EQ(s.gen, g);
  EXPECT_FALSE(s.mainsTurn());  // the reader may still be inside a read: not Wi-Fi off yet
  s.taken(g);
  EXPECT_TRUE(s.mainsTurn());
  EXPECT_FALSE(s.stop(7));
  // Given up on: Failed until a stop, which the reader takes as any other.
  const uint32_t g2 = reading(s, 10);
  EXPECT_TRUE(s.fail(g2));
  EXPECT_EQ(s.stage, Stage::Off);
  EXPECT_EQ(s.phase, Phase::Failed);
  EXPECT_TRUE(s.mainsTurn());
  EXPECT_TRUE(s.takeFailed());
  EXPECT_FALSE(s.takeFailed());
  EXPECT_TRUE(s.stop(11));
  EXPECT_EQ(s.phase, Phase::Idle);
}

TEST(RadioHandoff, AJoinThatFailsGivesUpOnlyOnTheMainTasksTurn) {
  State s;
  s.start(0);
  const uint32_t g = s.gen;
  s.joinFailed();  // the reader has not taken the start: not the main task's to give up
  EXPECT_EQ(s.stage, Stage::Join);
  EXPECT_FALSE(s.failed);
  s.taken(g);
  s.joinFailed();
  EXPECT_EQ(s.stage, Stage::Off);
  EXPECT_EQ(s.phase, Phase::Failed);
  EXPECT_TRUE(s.failed);
  s.start(1);  // a new station clears it
  EXPECT_FALSE(s.failed);
  EXPECT_EQ(s.phase, Phase::Connecting);
}

// Wi-Fi dropped while reading: the reader marks it and hands Join back; the main task turns Wi-Fi off on its turn.
TEST(RadioHandoff, AWifiDropIsTurnedOffOnTheMainTasksTurn) {
  State s;
  const uint32_t g = reading(s);
  s.dropped = true;
  EXPECT_FALSE(s.takeDropped());  // still the reader's: its connections may be open
  EXPECT_TRUE(s.dropped);
  EXPECT_TRUE(s.commit(g, Stage::Join, Phase::Connecting));
  EXPECT_TRUE(s.takeDropped());
  EXPECT_FALSE(s.takeDropped());
  EXPECT_TRUE(s.joinDue());
  // Given up on after the drop: off as well.
  const uint32_t g2 = reading(s);
  s.dropped = true;
  EXPECT_TRUE(s.fail(g2));
  EXPECT_TRUE(s.takeDropped());
}

TEST(RadioHandoff, ALeaseIsGivenThenHandedBack) {
  State s;
  reading(s);
  EXPECT_FALSE(s.giveWay());
  EXPECT_FALSE(s.leaseAsked());
  s.leaseWanted = true;
  EXPECT_TRUE(s.giveWay());
  EXPECT_TRUE(s.leaseAsked());
  s.leaseGiven = true;  // the reader closed its connections
  EXPECT_FALSE(s.leaseAsked());
  EXPECT_FALSE(s.leaseOver());  // the main task is still on the network
  s.leaseWanted = false;
  EXPECT_TRUE(s.leaseOver());
  EXPECT_FALSE(s.leaseGiven);
  EXPECT_FALSE(s.giveWay());
  // Asked again before the reader saw the end: it stays given, the reader never in between.
  s.leaseWanted = true;
  s.leaseGiven = true;
  s.leaseWanted = false;
  s.leaseWanted = true;
  EXPECT_FALSE(s.leaseOver());
  EXPECT_TRUE(s.leaseGiven);
  // The main task stopped waiting before the reader let go: the reader is not held.
  State t;
  t.leaseWanted = true;
  t.leaseWanted = false;
  EXPECT_FALSE(t.leaseAsked());
  EXPECT_TRUE(t.leaseOver());
}

TEST(RadioHandoff, ALogoPictureIsDueOnceForTheStationRead) {
  State s;
  const uint32_t g = reading(s);
  bool fetched = true;
  EXPECT_FALSE(s.takeLogo(fetched));
  EXPECT_FALSE(fetched);
  s.logoReady(g, false);  // on the card already
  EXPECT_TRUE(s.takeLogo(fetched));
  EXPECT_FALSE(fetched);
  s.logoReady(g, true);
  s.logoReady(g, false);  // fetched stays said until taken
  EXPECT_TRUE(s.takeLogo(fetched));
  EXPECT_TRUE(fetched);
  EXPECT_FALSE(s.takeLogo(fetched));
  EXPECT_FALSE(fetched);
  // Due when another station is asked for: dropped with it.
  s.logoReady(g, true);
  s.start(1);
  EXPECT_FALSE(s.takeLogo(fetched));
  s.changed = true;
  EXPECT_TRUE(s.takeChanged());
  EXPECT_FALSE(s.takeChanged());
}

// 7a-19: Find borrows the network from a station that plays only while its sound in hand covers the borrow.
TEST(RadioBorrow, OnlyWhileTheSoundInHandCoversIt) {
  using radio::handoff::Borrow;
  using radio::handoff::borrowPlan;
  using radio::handoff::kBorrowNeedMs;
  using radio::handoff::kBorrowWaitMs;
  // No station's sound being played (none, filling before it plays, paused): at once.
  EXPECT_EQ(borrowPlan(false, 0, 0), Borrow::Go);
  // Enough in hand: at once.
  EXPECT_EQ(borrowPlan(true, kBorrowNeedMs, 0), Borrow::Go);
  EXPECT_EQ(borrowPlan(true, 40000, 0), Borrow::Go);
  // Short: the request waits for the station to fill, then gives up for now (the screen asks again).
  EXPECT_EQ(borrowPlan(true, kBorrowNeedMs - 1, 0), Borrow::Wait);
  EXPECT_EQ(borrowPlan(true, 2000, kBorrowWaitMs - 1), Borrow::Wait);
  EXPECT_EQ(borrowPlan(true, 2000, kBorrowWaitMs), Borrow::NotNow);
  EXPECT_EQ(borrowPlan(true, kBorrowNeedMs, kBorrowWaitMs), Borrow::Go);
}

// --- 7a-20 -------------------------------------------------------------------------------------------------------------

using radio::handoff::Give;
using radio::handoff::JoinPlan;
using radio::handoff::joinPlan;
using radio::handoff::kQuietOffMs;
using radio::handoff::memoryGive;
using radio::handoff::quietOff;

// (b) of the 7a-19 test: a fast download finished (Bluetooth off, Wi-Fi idle), then Settings > Connect: the idle Wi-Fi is
// given. 481 s of the 7a-19 log: the same with a station paused (its buffer full, its connection closed): it gives its
// Wi-Fi too (it was refused then: only a station that was off counted). A download steps aside; a station that plays, a
// network session, the main task's request and a join keep it.
TEST(RadioMemoryGive, SettingsConnectGetsWifisMemoryBack) {
  EXPECT_EQ(memoryGive(true, true, Stage::Off, false, false, false, false, false), Give::Idle);
  EXPECT_EQ(memoryGive(true, true, Stage::Stream, false, false, false, false, /*stationPaused=*/true),
            Give::PausedStation);
  EXPECT_EQ(memoryGive(true, true, Stage::Stream, false, false, false, false, false), Give::Nothing);  // it plays
  EXPECT_EQ(memoryGive(true, true, Stage::Off, false, /*download=*/true, false, true, false), Give::Download);
  EXPECT_EQ(memoryGive(true, true, Stage::Off, false, true, /*mainHolds=*/true, false, false), Give::Nothing);
  EXPECT_EQ(memoryGive(true, true, Stage::Off, /*session=*/true, false, false, false, false), Give::Nothing);
  EXPECT_EQ(memoryGive(true, true, Stage::Off, false, false, false, /*join=*/true, false), Give::Nothing);
  EXPECT_EQ(memoryGive(false, true, Stage::Off, false, false, false, false, false), Give::Nothing);  // not ours
  EXPECT_EQ(memoryGive(true, false, Stage::Off, false, false, false, false, false), Give::Nothing);  // off already
  EXPECT_EQ(memoryGive(true, true, Stage::Stream, false, true, false, false, true), Give::Nothing);
}

// Wi-Fi off 20 s after the last download or Find use when nothing needs it; the 3-minute rule stays for stations.
TEST(RadioQuietOff, TwentySecondsAfterTheLastUseWhenNothingNeedsIt) {
  EXPECT_TRUE(quietOff(true, true, Stage::Off, false, false, kQuietOffMs, false));
  EXPECT_FALSE(quietOff(true, true, Stage::Off, false, false, kQuietOffMs - 1, false));
  EXPECT_FALSE(quietOff(true, true, Stage::Off, false, false, kQuietOffMs, /*stationRecent=*/true));
  EXPECT_FALSE(quietOff(true, true, Stage::Stream, false, false, kQuietOffMs, false));  // a station wanted
  EXPECT_FALSE(quietOff(true, true, Stage::Off, /*netBusy=*/true, false, kQuietOffMs, false));  // queue or join
  EXPECT_FALSE(quietOff(true, true, Stage::Off, false, /*mainHolds=*/true, kQuietOffMs, false));
  EXPECT_FALSE(quietOff(false, true, Stage::Off, false, false, kQuietOffMs, false));
  EXPECT_FALSE(quietOff(true, false, Stage::Off, false, false, kQuietOffMs, false));
}

// (d) of the 7a-19 test (RT 591-827): a queued download was joining beside the earbuds when a station was chosen; the
// station finished that join (11 s), threw it away and joined again (16 s), the screen frozen 25 s. Now: with the
// earbuds connected and silent, the stream comes first (the join under way is given up then, before Wi-Fi is up) and
// one join follows, which the download shares; with no earbuds to start, the join under way is waited for and used.
// Each step is a pass of the main loop: nothing blocks it.
TEST(RadioJoinPlan, OneJoinReusedNeverTornDown) {
  // Earbuds connected, not streaming: the stream first, whatever Wi-Fi does.
  EXPECT_EQ(joinPlan(false, /*joining=*/true, /*streamFirstBusy=*/true), JoinPlan::StreamFirst);
  // The stream is on; the join begun again for whoever waits is under way: waited for, not begun twice.
  EXPECT_EQ(joinPlan(false, true, false), JoinPlan::Wait);
  EXPECT_EQ(joinPlan(true, false, false), JoinPlan::Use);
  // No earbuds: the download's join under way is used as it is.
  EXPECT_EQ(joinPlan(false, true, false), JoinPlan::Wait);
  // Find over a Wi-Fi a download joined: used, never joined again.
  EXPECT_EQ(joinPlan(true, false, false), JoinPlan::Use);
  EXPECT_EQ(joinPlan(false, false, false), JoinPlan::Begin);
}

// 7a-21: covers beside the sound. A strain of the sound holds every cover back (audio wins); beside sound from the card
// they are spaced 4 s; beside a station the borrow rule paces them (no fixed gap); the tapped page's picture goes first.
TEST(RadioCoverPace, AsQuickAsTheSoundAllows) {
  using radio::handoff::coverMayGo;
  using radio::handoff::kCoverGapMs;
  using radio::handoff::kCoverStrainQuietMs;
  const uint32_t calm = kCoverStrainQuietMs;
  EXPECT_TRUE(coverMayGo(false, false, false, 0, 0));  // nothing plays: no pace
  EXPECT_FALSE(coverMayGo(true, true, false, calm - 1, 60000));  // a station, a strain 9.9 s ago
  EXPECT_FALSE(coverMayGo(true, true, true, calm - 1, 60000));   // the page's own too
  EXPECT_TRUE(coverMayGo(true, /*station=*/true, false, calm, 0));  // the next at once (borrowPlan() decides)
  EXPECT_FALSE(coverMayGo(true, false, false, calm, kCoverGapMs - 1));  // from the card: spaced
  EXPECT_TRUE(coverMayGo(true, false, false, calm, kCoverGapMs));
  EXPECT_TRUE(coverMayGo(true, false, /*pageCover=*/true, calm, 0));  // the tapped page's picture first
}

// 7a-23 (item 2): a borrow that has begun is cut at the station's floor, in any step (7a-22: a handshake that failed
// twice in 25 s took a station with 16 s in hand to nothing). Its connection's limit is what is left above the floor.
TEST(RadioBorrowFloor, CutBeforeTheStationRunsDry) {
  using radio::handoff::Borrow;
  using radio::handoff::borrowCut;
  using radio::handoff::borrowLeftMs;
  using radio::handoff::borrowPlan;
  using radio::handoff::kBorrowFloorMs;
  using radio::handoff::kBorrowNeedMs;
  EXPECT_EQ(kBorrowFloorMs, 5000u);
  EXPECT_LT(kBorrowFloorMs, kBorrowNeedMs);  // a borrow that may begin is never cut at once
  EXPECT_EQ(borrowPlan(true, kBorrowNeedMs, 0), Borrow::Go);
  EXPECT_FALSE(borrowCut(true, kBorrowNeedMs));
  // The 7a-22 case: 16129 ms in hand when it began; cut once under 5 s, not left to reach 0.
  EXPECT_FALSE(borrowCut(true, 16129));
  EXPECT_FALSE(borrowCut(true, kBorrowFloorMs));
  EXPECT_TRUE(borrowCut(true, kBorrowFloorMs - 1));
  EXPECT_TRUE(borrowCut(true, 0));
  // No station's sound being played: nothing to lose, never cut.
  EXPECT_FALSE(borrowCut(false, 0));
  // The limit of the connect, the handshake and the head: what is above the floor.
  EXPECT_EQ(borrowLeftMs(16129), 16129u - kBorrowFloorMs);
  EXPECT_EQ(borrowLeftMs(kBorrowFloorMs), 0u);
  EXPECT_EQ(borrowLeftMs(1000), 0u);
}

// 7a-24 (items 3 and 4c): an update's borrow. It begins only with 15 s in hand on a station that plays, is cut at 9 s,
// and is never made from (or kept going beside) a station that is wanted and silent.
TEST(RadioBorrowFloor, AnUpdateKeepsALargerCushion) {
  using radio::handoff::Borrow;
  using radio::handoff::StationSound;
  using radio::handoff::kBorrowFloorMs;
  using radio::handoff::kBorrowNeedMs;
  using radio::handoff::kUpdateBorrowFloorMs;
  using radio::handoff::kUpdateBorrowNeedMs;
  using radio::handoff::kUpdateBorrowWaitMs;
  using radio::handoff::updateBorrowCut;
  using radio::handoff::updateBorrowLeftMs;
  using radio::handoff::updateBorrowPlan;
  EXPECT_EQ(kUpdateBorrowNeedMs, 13000u);   // 7a-27 (was 15000)
  EXPECT_EQ(kUpdateBorrowFloorMs, 9000u);   // unchanged: 7a-23's 5 s ran the station dry
  EXPECT_GT(kUpdateBorrowNeedMs, kBorrowNeedMs);
  EXPECT_GT(kUpdateBorrowFloorMs, kBorrowFloorMs);
  EXPECT_LT(kUpdateBorrowFloorMs, kUpdateBorrowNeedMs);  // one that may begin is never cut at once
  constexpr uint32_t wait = kUpdateBorrowWaitMs;
  // No station: nothing to protect.
  EXPECT_EQ(updateBorrowPlan(StationSound::None, 0, 0, wait), Borrow::Go);
  EXPECT_FALSE(updateBorrowCut(StationSound::None, 0));
  // A station that plays: 13 s in hand to begin; 7a-23's 10 s borrows (10003, 10094, 10229 ms) still wait.
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, kUpdateBorrowNeedMs, 0, wait), Borrow::Go);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 19787, 0, wait), Borrow::Go);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 10003, 0, wait), Borrow::Wait);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 10003, wait - 1, wait), Borrow::Wait);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 10003, wait, wait), Borrow::NotNow);
  // No wait left (an earlier request of the same update waited in vain): now or at the next update.
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 10003, 0, 0), Borrow::NotNow);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 16000, 0, 0), Borrow::Go);
  EXPECT_EQ(updateBorrowLeftMs(13000), 4000u);  // 4 s per request above the floor
  EXPECT_EQ(updateBorrowLeftMs(kUpdateBorrowFloorMs), 0u);
}

// 7a-27 (a): Your Classical - Relax (direct MP3) settles at 14011-14545 ms in hand (7a-26, 16 readings): every request
// of two updates was refused at 15 s; at 13 s each goes.
TEST(RadioUpdateBorrow, YourClassicalAt14SecondsGoes) {
  using radio::handoff::Borrow;
  using radio::handoff::StationPeak;
  using radio::handoff::StationSound;
  using radio::handoff::kUpdateBorrowWaitMs;
  using radio::handoff::updateBorrowPlan;
  const uint32_t readings[16] = {14011, 14545, 14300, 14120, 14480, 14233, 14390, 14011,
                                 14545, 14160, 14410, 14270, 14050, 14500, 14330, 14190};
  StationPeak peak;
  uint32_t t = 105000;
  for (int round = 0; round < 3; ++round) {
    for (const uint32_t ms : readings) {
      peak.note(t, ms);
      t += 1000;
    }
  }
  ASSERT_TRUE(peak.known(t));
  EXPECT_EQ(peak.peak(), 14545u);
  for (const uint32_t ms : readings) {
    EXPECT_EQ(updateBorrowPlan(StationSound::Plays, ms, 0, kUpdateBorrowWaitMs, true, peak.peak()), Borrow::Go);
  }
}

// 7a-27 (b): BBC Radio 3 in pieces: a sawtooth between about 12.3 and 21 s in hand (a 6.4 s piece lands, then drains).
// Under the need, its peak says waiting helps: it waits, then goes when the next piece lands.
TEST(RadioUpdateBorrow, BbcSawtoothWaitsThenGoes) {
  using radio::handoff::Borrow;
  using radio::handoff::StationPeak;
  using radio::handoff::StationSound;
  using radio::handoff::kUpdateBorrowWaitMs;
  using radio::handoff::updateBorrowPlan;
  StationPeak peak;
  uint32_t t = 0;
  uint32_t inHand = 21000;
  for (int i = 0; i < 80; ++i) {  // 40 s of play, sampled twice a second
    peak.note(t, inHand);
    t += 500;
    inHand = inHand >= 12800 ? inHand - 500 : 21000;  // drains, then a piece lands
  }
  ASSERT_TRUE(peak.known(t));
  EXPECT_GE(peak.peak(), 20000u);
  // At the bottom of the tooth: wait (not NotNow at once)...
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 12300, 0, kUpdateBorrowWaitMs, true, peak.peak()), Borrow::Wait);
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 12300, 3000, kUpdateBorrowWaitMs, true, peak.peak()), Borrow::Wait);
  // ...and go once the next piece has landed, well within the 12 s wait.
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 21000, 3500, kUpdateBorrowWaitMs, true, peak.peak()), Borrow::Go);
}

// 7a-27 (c): a station that holds about 9.2 s at its best (Classic FM-like: 1 s in its ring and 8 s decoded) can never
// reach the need: NotNow at once, not after 12 s. One that has not played 30 s yet (still filling) keeps the wait.
TEST(RadioUpdateBorrow, AStationThatNeverHoldsTheNeedIsNotWaitedFor) {
  using radio::handoff::Borrow;
  using radio::handoff::StationPeak;
  using radio::handoff::StationSound;
  using radio::handoff::kPeakWindowMs;
  using radio::handoff::kUpdateBorrowWaitMs;
  using radio::handoff::peakTooLow;
  using radio::handoff::updateBorrowPlan;
  StationPeak peak;
  uint32_t t = 50000;
  for (int i = 0; i < 70; ++i) {
    peak.note(t, 8600 + (i % 7) * 100);  // 8.6-9.2 s
    t += 500;
  }
  ASSERT_TRUE(peak.known(t));
  EXPECT_EQ(peak.peak(), 9200u);
  EXPECT_TRUE(peakTooLow(StationSound::Plays, true, peak.peak()));
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 9000, 0, kUpdateBorrowWaitMs, true, peak.peak()), Borrow::NotNow);
  // Still filling (under 30 s of play): the usual wait.
  StationPeak young;
  young.note(0, 9000);
  young.note(kPeakWindowMs - 1, 9100);
  EXPECT_FALSE(young.known(kPeakWindowMs - 1));
  EXPECT_EQ(updateBorrowPlan(StationSound::Plays, 9000, 0, kUpdateBorrowWaitMs, young.known(kPeakWindowMs - 1),
                             young.peak()),
            Borrow::Wait);
  // A break in play (silent, paused, another station) begins the history again.
  peak.reset();
  EXPECT_FALSE(peak.known(t));
  // The peak keeps only the last 15-30 s: a high reading 40 s ago no longer counts.
  StationPeak old;
  old.note(0, 30000);
  for (uint32_t ms = 500; ms <= 40000; ms += 500) old.note(ms, 9000);
  EXPECT_EQ(old.peak(), 9000u);
}

// 7a-27 (d): the floor is unchanged: a borrow is still cut under 9 s, whatever began it.
TEST(RadioUpdateBorrow, TheFloorStillCutsUnderNineSeconds) {
  using radio::handoff::StationSound;
  using radio::handoff::kUpdateBorrowFloorMs;
  using radio::handoff::updateBorrowCut;
  EXPECT_FALSE(updateBorrowCut(StationSound::Plays, kUpdateBorrowFloorMs));
  EXPECT_TRUE(updateBorrowCut(StationSound::Plays, kUpdateBorrowFloorMs - 1));
  EXPECT_TRUE(updateBorrowCut(StationSound::Plays, 8405));  // 7a-25 at 96.7 s (Work's calendar)
  EXPECT_TRUE(updateBorrowCut(StationSound::Plays, 4947));  // 7a-23 at 447 s
}

// 7a-27 (e): an update waits for the station once; a new update (a new tap) begins with its wait fresh (7a-26 at
// 174.2 s: the Calendar page's update got no wait because Transit's had given up 53 s before).
TEST(RadioUpdateBorrow, AFreshUpdateWaitsAgain) {
  using radio::handoff::UpdateWaits;
  using radio::handoff::kUpdateBorrowWaitMs;
  UpdateWaits w;
  w.begin();
  EXPECT_EQ(w.maxWaitMs(kUpdateBorrowWaitMs), kUpdateBorrowWaitMs);
  w.waitedInVain();  // Transit's update: a request waited 12004 ms in vain
  EXPECT_EQ(w.maxWaitMs(kUpdateBorrowWaitMs), 0u);  // the rest of that update: now or not at all
  w.begin();  // 53 s later, the Calendar page's update
  EXPECT_EQ(w.maxWaitMs(kUpdateBorrowWaitMs), kUpdateBorrowWaitMs);
}

// 7a-24 (item 3): 7a-23 at 477-482 s. The station's decoder had ended at 464.6 s; 10094 ms of bytes were in hand and
// nothing played. A silent station is not borrowed from by an update, and a borrow that finds it silent is cut,
// whatever is in hand (the network is what it needs to play again). Find's rule is unchanged: a station that does not
// play loses nothing to it.
TEST(RadioBorrowFloor, ASilentStationIsNeitherBorrowedFromNorKeptWaiting) {
  using radio::handoff::Borrow;
  using radio::handoff::StationSound;
  using radio::handoff::borrowCut;
  using radio::handoff::borrowPlan;
  using radio::handoff::kUpdateBorrowWaitMs;
  using radio::handoff::updateBorrowCut;
  using radio::handoff::updateBorrowPlan;
  EXPECT_EQ(updateBorrowPlan(StationSound::Silent, 10094, 0, kUpdateBorrowWaitMs), Borrow::Wait);
  EXPECT_EQ(updateBorrowPlan(StationSound::Silent, 40000, kUpdateBorrowWaitMs, kUpdateBorrowWaitMs), Borrow::NotNow);
  EXPECT_TRUE(updateBorrowCut(StationSound::Silent, 10094));
  EXPECT_TRUE(updateBorrowCut(StationSound::Silent, 0));
  EXPECT_EQ(borrowPlan(false, 10094, 0), Borrow::Go);
  EXPECT_FALSE(borrowCut(false, 0));
}

// 7a-24 (item 5): a station tapped while the earbud manager still connects them waits for the connect (15 s at most)
// before the stream is asked for; Wi-Fi is joined after.
TEST(RadioStreamFirst, WaitsForTheEarbudsConnectFirst) {
  using radio::handoff::FirstPlan;
  using radio::handoff::kFirstConnectWaitMs;
  using radio::handoff::streamFirstPlan;
  // 7a-23 at 151.4 s: left connected, right connecting: wait (it was asked for at once, and failed).
  EXPECT_EQ(streamFirstPlan(1, 1, false, 0), FirstPlan::Wait);
  EXPECT_EQ(streamFirstPlan(1, 1, false, kFirstConnectWaitMs - 1), FirstPlan::Wait);
  // 156.3 s: both connected: the stream is asked for.
  EXPECT_EQ(streamFirstPlan(2, 0, false, 4900), FirstPlan::Start);
  // 145.7 s: one being looked for, none connected yet: wait too.
  EXPECT_EQ(streamFirstPlan(0, 1, false, 0), FirstPlan::Wait);
  // The wait is over: start with what is connected, or join Wi-Fi with none.
  EXPECT_EQ(streamFirstPlan(1, 1, false, kFirstConnectWaitMs), FirstPlan::Start);
  EXPECT_EQ(streamFirstPlan(0, 1, false, kFirstConnectWaitMs), FirstPlan::Skip);
  // Nothing to start: none at all, or streaming already.
  EXPECT_EQ(streamFirstPlan(0, 0, false, 0), FirstPlan::Skip);
  EXPECT_EQ(streamFirstPlan(2, 0, true, 0), FirstPlan::Skip);
  EXPECT_EQ(streamFirstPlan(1, 1, true, 0), FirstPlan::Skip);
}

// 7a-24 (item 6b): the first piece after a station opens that got no answer is asked again at once, once.
TEST(RadioPieces, TheFirstPieceIsAskedAgainAtOnceOnce) {
  using radio::handoff::pieceAgainAtOnce;
  EXPECT_TRUE(pieceAgainAtOnce(/*noPieceYet=*/true, /*alreadyAgain=*/false, /*noAnswer=*/true));
  EXPECT_FALSE(pieceAgainAtOnce(true, true, true));    // once only
  EXPECT_FALSE(pieceAgainAtOnce(false, false, true));  // a piece has come: the usual retries
  EXPECT_FALSE(pieceAgainAtOnce(true, false, false));  // a cut or a time limit: not a missing answer
}

// 7a-24 (item 6a): the access point joined before in this start-up is joined straight on its channel, once; the
// step-by-step join with its scan follows when that does not connect in time or is refused.
TEST(RadioQuickJoin, TheKnownAccessPointFirstThenTheScan) {
  using radio::handoff::kQuickJoinMs;
  using radio::handoff::quickJoinFirst;
  using radio::handoff::quickJoinOver;
  EXPECT_TRUE(quickJoinFirst(/*remembered=*/true, /*stillSaved=*/true, /*failedBefore=*/false));
  EXPECT_FALSE(quickJoinFirst(false, true, false));  // none joined yet in this start-up
  EXPECT_FALSE(quickJoinFirst(true, false, false));  // forgotten since: never joined without its saved password
  EXPECT_FALSE(quickJoinFirst(true, true, true));    // it failed: the scan from now on, until a join succeeds again
  EXPECT_FALSE(quickJoinOver(0, false));
  EXPECT_FALSE(quickJoinOver(kQuickJoinMs - 1, false));
  EXPECT_TRUE(quickJoinOver(kQuickJoinMs, false));
  EXPECT_TRUE(quickJoinOver(100, /*refused=*/true));
  EXPECT_LT(kQuickJoinMs, 11300u);  // shorter than the join with a scan it replaces (7a-23: 11.3 s)
}
