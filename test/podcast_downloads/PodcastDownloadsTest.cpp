// Host tests for the Podcasts app's Downloading group (src/apps/podcasts/DownloadList.h): what a tap, the X, the
// Wi-Fi session, the player and leaving the app do to each row, the full group, and the copy kept on the card.
// test/podcast_downloads/run_host_tests.sh
//
// Invented shows only.

#include <gtest/gtest.h>

#include "apps/podcasts/DownloadList.h"

using apps::podcasts::dl::kMax;
using apps::podcasts::dl::List;
using apps::podcasts::dl::Outcome;
using apps::podcasts::dl::State;

namespace {

constexpr const char* kShow = "The Lamplight Hour";
constexpr const char* kOther = "Tin Kettle Science";

State stateOf(const List& l, const char* folder, const uint32_t id) {
  State s = State::Queued;
  EXPECT_TRUE(l.stateOf(folder, id, s));
  return s;
}

}  // namespace

// --- A tap on a row's download control (owner's decisions 2 and 3) -------------------------------------------------

TEST(DownloadTap, NothingPlayingOneTapStartsIt) {
  List l;
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Starts);
  EXPECT_TRUE(stateOf(l, kShow, 14) == State::Queued);
  EXPECT_EQ(l.count(), 1);
}

TEST(DownloadTap, AudioPlayingOneTapAddsItWaitingForTheAudio) {
  List l;
  EXPECT_TRUE(l.tap(kShow, 14, true) == List::Tap::Waits);
  EXPECT_TRUE(stateOf(l, kShow, 14) == State::Waiting);
}

TEST(DownloadTap, ASecondTapOnAWaitingRowTakesItOut) {
  List l;
  l.tap(kShow, 14, true);
  EXPECT_TRUE(l.tap(kShow, 14, true) == List::Tap::Removed);
  EXPECT_TRUE(l.empty());
}

TEST(DownloadTap, ASecondTapNeverDownloadsNowEvenWhenTheAudioHasStopped) {
  List l;
  l.tap(kShow, 14, true);
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Removed);  // "Download now" is only on the On device tab
  EXPECT_FALSE(l.contains(kShow, 14));
}

TEST(DownloadTap, ASecondTapOnAQueuedRowTakesItOut) {
  List l;
  l.tap(kShow, 14, false);
  l.tap(kShow, 15, false);
  EXPECT_TRUE(l.tap(kShow, 15, false) == List::Tap::Removed);
  EXPECT_EQ(l.count(), 1);
  EXPECT_TRUE(l.contains(kShow, 14));
}

TEST(DownloadTap, ATapOnAPausedRowTakesItOut) {
  List l;
  l.tap(kShow, 14, false);
  l.sessionEnded(false);
  EXPECT_TRUE(stateOf(l, kShow, 14) == State::Paused);
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Removed);
  EXPECT_TRUE(l.empty());
}

TEST(DownloadTap, TheRunningRowsOwnControlDoesNotStopIt) {
  List l;
  l.tap(kShow, 14, false);
  ASSERT_TRUE(l.began(kShow, 14));
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Ignored);
  EXPECT_TRUE(stateOf(l, kShow, 14) == State::Running);
}

TEST(DownloadTap, TheSameEpisodeInAnotherShowIsAnotherRow) {
  List l;
  l.tap(kShow, 14, false);
  EXPECT_TRUE(l.tap(kOther, 14, false) == List::Tap::Starts);
  EXPECT_EQ(l.count(), 2);
}

// Library folder names are at most 63 bytes; a longer one is cut, never overruns.
TEST(DownloadTap, ALongFolderNameIsCut) {
  List l;
  char longName[100];
  memset(longName, 'a', sizeof(longName) - 1);
  longName[sizeof(longName) - 1] = '\0';
  l.tap(longName, 3, false);
  EXPECT_EQ(strlen(l.at(0).ref.folder), sizeof(l.at(0).ref.folder) - 1);
}

// --- The full group ----------------------------------------------------------------------------------------------

TEST(DownloadFull, ATapThatDoesNotFitIsRefusedAndNothingChanges) {
  List l;
  for (int i = 0; i < kMax; i++)
    EXPECT_TRUE(l.tap(kShow, static_cast<uint32_t>(100 + i), i % 2 == 0) != List::Tap::Full);
  EXPECT_EQ(l.count(), kMax);
  EXPECT_TRUE(l.tap(kShow, 999, false) == List::Tap::Full);
  EXPECT_EQ(l.count(), kMax);
  EXPECT_FALSE(l.contains(kShow, 999));
  // A row in the group still comes out with its second tap, and then there is room.
  EXPECT_TRUE(l.tap(kShow, 100, false) == List::Tap::Removed);
  EXPECT_TRUE(l.tap(kShow, 999, false) == List::Tap::Starts);
}

// --- The X in the Downloading group (decision 5) -----------------------------------------------------------------

TEST(DownloadCancel, AQueuedRowLeavesAtOnce) {
  List l;
  l.tap(kShow, 14, false);
  EXPECT_TRUE(l.cancel(kShow, 14) == List::Cancel::Removed);
  EXPECT_TRUE(l.empty());
}

TEST(DownloadCancel, TheRunningRowAsksForItsTransferToStop) {
  List l;
  l.tap(kShow, 14, false);
  l.tap(kShow, 15, false);
  l.began(kShow, 14);
  EXPECT_TRUE(l.cancel(kShow, 14) == List::Cancel::StopRunning);
  EXPECT_FALSE(l.contains(kShow, 14));
  // The transfer ends afterwards: nothing comes back.
  l.finished(kShow, 14, Outcome::Interrupted, true);
  EXPECT_FALSE(l.contains(kShow, 14));
  EXPECT_EQ(l.count(), 1);
}

TEST(DownloadCancel, ARowNotInTheGroupIsNothing) {
  List l;
  EXPECT_TRUE(l.cancel(kShow, 14) == List::Cancel::None);
}

// --- The session ---------------------------------------------------------------------------------------------------

TEST(DownloadSession, StartingTakesEveryRowOldestFirst) {
  List l;
  l.tap(kShow, 1, true);   // waiting
  l.tap(kShow, 2, false);  // queued
  l.tap(kOther, 3, false);
  l.sessionEnded(false);  // 2 and 3 paused
  l.startAll();
  for (int i = 0; i < l.count(); i++) EXPECT_TRUE(l.stateAt(i) == State::Queued);
  EXPECT_EQ(l.at(0).ref.id, 1u);
  EXPECT_EQ(l.at(2).ref.id, 3u);
}

TEST(DownloadSession, OneRunsAtATime) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  l.began(kShow, 2);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Queued);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Running);
}

TEST(DownloadSession, ACancelledRowIsSkipped) {
  List l;
  l.tap(kShow, 1, false);
  l.cancel(kShow, 1);
  EXPECT_FALSE(l.began(kShow, 1));
}

TEST(DownloadSession, AFinishedDownloadLeavesTheGroup) {
  List l;
  l.tap(kShow, 1, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Done, false);
  EXPECT_TRUE(l.empty());
}

TEST(DownloadSession, AFailureThatKeptItsPartPauses) {
  List l;
  l.tap(kShow, 1, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Failed, true);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
}

TEST(DownloadSession, AFailureWithNoPartLeavesTheGroup) {
  List l;
  l.tap(kShow, 1, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Failed, false);  // a 4xx: the downloader deleted the part
  EXPECT_TRUE(l.empty());
}

TEST(DownloadSession, AnInterruptedTryWaitsForTheSessionsEnd) {
  List l;
  l.tap(kShow, 1, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Interrupted, true);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Running);
}

TEST(DownloadSession, ASessionThatEndsPausesWhatIsLeft) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.tap(kShow, 3, true);  // waiting since before
  l.began(kShow, 1);
  l.sessionEnded(false);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 3) == State::Waiting);
}

TEST(DownloadSession, EndingTwiceChangesNothing) {
  List l;
  l.tap(kShow, 1, false);
  l.began(kShow, 1);
  l.sessionEnded(true);
  l.sessionEnded(false);  // the app's screenDone() after the session's own ending hook
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Waiting);
}

// --- Audio (decision 8: audio wins) --------------------------------------------------------------------------------

TEST(DownloadAudio, APlayDuringADownloadMakesTheRowsWaitForTheAudio) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  l.sessionEnded(/*audioWon=*/true);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Waiting);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Waiting);
}

TEST(DownloadAudio, TheAudioPausingStartsWhatWaits) {
  List l;
  l.tap(kShow, 1, true);
  l.tap(kShow, 2, true);
  EXPECT_TRUE(l.audioPaused());
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Queued);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Queued);
}

TEST(DownloadAudio, PausedRowsAloneDoNotStartWhenTheAudioPauses) {
  List l;
  l.tap(kShow, 1, false);
  l.sessionEnded(false);
  EXPECT_FALSE(l.audioPaused());
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
}

TEST(DownloadAudio, WaitingRowsTakePausedOnesAlong) {
  List l;
  l.tap(kShow, 1, false);
  l.sessionEnded(false);  // paused
  l.tap(kShow, 2, true);  // waiting
  EXPECT_TRUE(l.audioPaused());
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Queued);
}

// --- 7a-20: opening the app starts nothing; a restart pauses everything ---------------------------------------------

TEST(DownloadOpen, ARestartLeavesEverythingPaused) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.tap(kShow, 3, true);
  l.began(kShow, 1);
  l.afterStartUp();
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 3) == State::Paused);  // a play's wait ends with the start-up it was made in
  EXPECT_FALSE(l.audioPaused());
  EXPECT_EQ(l.nextQueued(), -1);
  l.startAll();  // Download now
  EXPECT_EQ(l.nextQueued(), 0);
}

// The return of a session's restart is not an opening: a session that found no network leaves paused rows, and
// nothing starts another session by itself (no restart loop).
TEST(DownloadOpen, NoNetworkDoesNotLoop) {
  List l;
  l.tap(kShow, 1, false);
  l.startAll();
  l.sessionEnded(false);  // no Wi-Fi joined
  EXPECT_FALSE(l.audioPaused());
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
}

// --- On the card (decision 9) ----------------------------------------------------------------------------------------

TEST(DownloadSaved, TheGroupComesBackAsItWas) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kOther, 2, true);
  l.tap(kShow, 3, false);
  l.began(kShow, 1);
  l.sessionEnded(false);
  List::Saved s;
  l.save(s);
  List back;
  ASSERT_TRUE(back.restore(s));
  ASSERT_EQ(back.count(), 3);
  EXPECT_STREQ(back.at(1).ref.folder, kOther);
  EXPECT_EQ(back.at(1).ref.id, 2u);
  EXPECT_TRUE(back.stateAt(0) == State::Paused);
  EXPECT_TRUE(back.stateAt(1) == State::Waiting);
}

TEST(DownloadSaved, ADamagedCopyIsAnEmptyGroup) {
  List l;
  l.tap(kShow, 1, false);
  List::Saved s;
  l.save(s);
  s.entries[0].ref.id ^= 1;  // a bit flipped on the card
  List back;
  back.tap(kOther, 9, false);
  EXPECT_FALSE(back.restore(s));
  EXPECT_TRUE(back.empty());
}

// Each field is checked, not only the sum: copies resealed with a bad field are refused too.
TEST(DownloadSaved, AnUnknownStateCountOrFolderIsRefused) {
  List l;
  l.tap(kShow, 1, false);
  List::Saved s;
  l.save(s);
  List back;
  List::Saved bad = s;
  bad.entries[0].state = 9;
  bad.sum = List::checksum(bad);
  EXPECT_FALSE(back.restore(bad));
  List::Saved tooMany = s;
  tooMany.count = kMax + 1;
  tooMany.sum = List::checksum(tooMany);
  EXPECT_FALSE(back.restore(tooMany));
  List::Saved unterminated = s;
  memset(unterminated.entries[0].ref.folder, 'x', sizeof(unterminated.entries[0].ref.folder));
  unterminated.sum = List::checksum(unterminated);
  EXPECT_FALSE(back.restore(unterminated));
  List::Saved other = s;
  other.magic = 0;
  other.sum = List::checksum(other);
  EXPECT_FALSE(back.restore(other));
  // And the untouched copy is fine.
  EXPECT_TRUE(back.restore(s));
  EXPECT_EQ(back.count(), 1);
}

TEST(DownloadSaved, AnEntryTwiceComesBackOnce) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  List::Saved s;
  l.save(s);
  s.entries[1] = s.entries[0];
  s.sum = List::checksum(s);
  List back;
  EXPECT_TRUE(back.restore(s));
  EXPECT_EQ(back.count(), 1);
}

TEST(DownloadSaved, AnEmptyGroupSavesAndRestores) {
  List l;
  List::Saved s;
  l.save(s);
  List back;
  EXPECT_TRUE(back.restore(s));
  EXPECT_TRUE(back.empty());
}

// --- The stories of the report (the reported bug, decisions 1-8 end to end)
// --------------------------------------------

// Page 3 of a show, an old episode downloading, a second one queued, the user swipes to page 4 and back, opens the
// On device tab (none of which touches the list), then the reader restarts: both come back paused, and (7a-20) stay so
// until Download now.
TEST(DownloadStory, LeaveAndComeBack) {
  List l;
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Starts);
  l.startAll();
  l.began(kShow, 14);
  EXPECT_TRUE(l.tap(kShow, 16, false) == List::Tap::Starts);  // taken by the running session
  List::Saved s;
  l.save(s);
  List afterRestart;
  ASSERT_TRUE(afterRestart.restore(s));
  afterRestart.afterStartUp();
  EXPECT_TRUE(afterRestart.stateAt(0) == State::Paused);
  EXPECT_TRUE(afterRestart.stateAt(1) == State::Paused);
  EXPECT_EQ(afterRestart.nextQueued(), -1);
  afterRestart.startAll();  // Download now
  afterRestart.began(kShow, 14);
  afterRestart.finished(kShow, 14, Outcome::Done, false);
  afterRestart.began(kShow, 16);
  afterRestart.finished(kShow, 16, Outcome::Done, false);
  EXPECT_TRUE(afterRestart.empty());
}

// Audio plays: two rows are added and wait; the user taps "Download now · stops audio" on the On device tab (the
// app stops the audio first): both go.
TEST(DownloadStory, DownloadNowStopsAudio) {
  List l;
  EXPECT_TRUE(l.tap(kShow, 14, true) == List::Tap::Waits);
  EXPECT_TRUE(l.tap(kShow, 16, true) == List::Tap::Waits);
  l.startAll();
  EXPECT_TRUE(stateOf(l, kShow, 14) == State::Queued);
  EXPECT_TRUE(stateOf(l, kShow, 16) == State::Queued);
}

// --- 7a-18: the group on the download task ---------------------------------------------------------------------------

// The download task takes the oldest queued row; one queued meanwhile comes after it.
TEST(DownloadBackground, TheTaskTakesTheOldestQueued) {
  List l;
  EXPECT_EQ(l.nextQueued(), -1);
  l.tap(kShow, 1, false);
  l.tap(kOther, 2, true);  // waits for the audio
  l.tap(kShow, 3, false);
  EXPECT_EQ(l.nextQueued(), 0);
  l.began(kShow, 1);
  EXPECT_EQ(l.nextQueued(), 2);
  l.finished(kShow, 1, Outcome::Done, false);
  EXPECT_EQ(l.nextQueued(), 1);  // the third tap, now second in the group
}

// A play anywhere wins over the downloads (they wait); its pause starts them again, with no screen opened.
TEST(DownloadBackground, APlayWinsAndThePauseGoesOn) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Interrupted, true);
  l.sessionEnded(true);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Waiting);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Waiting);
  EXPECT_EQ(l.nextQueued(), -1);
  EXPECT_TRUE(l.audioPaused());
  EXPECT_EQ(l.nextQueued(), 0);
}

// The X on the one coming in leaves the group at once; the task stops it at its next piece.
TEST(DownloadBackground, TheXAnswersAtOnce) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  EXPECT_TRUE(l.cancel(kShow, 1) == List::Cancel::StopRunning);
  EXPECT_FALSE(l.contains(kShow, 1));
  l.finished(kShow, 1, Outcome::Interrupted, true);  // the task's own end for it changes nothing more
  EXPECT_EQ(l.count(), 1);
  EXPECT_EQ(l.nextQueued(), 0);
}

// Sleep while they run (sleepingJob): the one coming in, the queued ones and the waiting ones pause; the wake starts
// nothing (7a-20, no "slept" mark any more). A list saved with 7a-18's mark reads back paused too.
TEST(DownloadBackground, SleepPausesAndTheWakeStartsNothing) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.tap(kOther, 3, true);
  l.began(kShow, 1);
  l.afterStartUp();  // what sleepingJob() does
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Paused);
  EXPECT_TRUE(stateOf(l, kOther, 3) == State::Paused);
  List::Saved saved;
  l.save(saved);
  saved.entries[1].reserved0 = 1;  // 7a-18's "slept"
  saved.sum = List::checksum(saved);
  List back;
  ASSERT_TRUE(back.restore(saved));
  back.afterStartUp();
  EXPECT_EQ(back.nextQueued(), -1);
  EXPECT_EQ(back.at(1).reserved0, 0);
}

// (a) for Podcasts: an episode comes in, a play stops it (the transfer saw the play), the play fails at once. The run's
// end makes the rest wait for the audio (not paused, as 7a-19 did when the play was over by then); with nothing playing
// for a moment they go on.
TEST(DownloadJourney, APlayThatFailsAtOnceStillWaitsForTheAudio) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  l.finished(kShow, 1, Outcome::Interrupted, true);
  l.sessionEnded(/*audioWon: the transfer saw the play=*/true);
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Waiting);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Waiting);
  EXPECT_TRUE(l.audioPaused());
  EXPECT_EQ(l.nextQueued(), 0);
}

// --- rc3: the status line at the foot of the list (src/apps/podcasts/StatusLine.h) -----------------------------------

#include "apps/podcasts/StatusLine.h"

namespace st = apps::podcasts::status;

namespace {
constexpr uint8_t kFeeds = 2;      // net::kJobFeeds
constexpr uint8_t kDownloads = 1;  // net::kJobDownloads
}  // namespace

TEST(StatusLine, WhatTheWorkDoesAsACount) {
  EXPECT_EQ(st::of(kFeeds, 3, 11, kFeeds, kDownloads).kind, st::Kind::Checking);
  EXPECT_EQ(st::of(kFeeds, 3, 11, kFeeds, kDownloads).n, 3);
  EXPECT_EQ(st::of(kFeeds, 3, 11, kFeeds, kDownloads).of, 11);
  EXPECT_EQ(st::of(kDownloads, 1, 2, kFeeds, kDownloads).kind, st::Kind::Downloading);
  EXPECT_EQ(st::of(0, 0, 0, kFeeds, kDownloads).kind, st::Kind::None);        // joining the network: nothing
  EXPECT_EQ(st::of(kFeeds, 0, 11, kFeeds, kDownloads).kind, st::Kind::Connecting);  // not answered yet (rc3b)
  EXPECT_EQ(st::of(kFeeds, 12, 11, kFeeds, kDownloads).n, 11);               // never past its count
}

// One line, never wrapped or cut: the words in the note's face, else a size smaller, else the count alone.
TEST(StatusLine, TheFirstFormThatFits) {
  const int widths[3] = {300, 250, 60};
  EXPECT_EQ(st::choose(widths, 3, 424), 0);
  EXPECT_EQ(st::choose(widths, 3, 299), 1);
  EXPECT_EQ(st::choose(widths, 3, 200), 2);
  EXPECT_EQ(st::choose(widths, 3, 10), 2);  // the count alone, whatever
}

TEST(StatusLine, AtMostOnceASecond) {
  EXPECT_FALSE(st::repaintDue(false, 5000, 0));
  EXPECT_TRUE(st::repaintDue(true, 5000, 3999));
  EXPECT_FALSE(st::repaintDue(true, 5000, 4001));  // waits for its second
  EXPECT_TRUE(st::repaintDue(true, 5001, 4001));
}

// rc3b (the owner): a line while the update waits for the earbud link, joins and connects, until the first feed
// answers (step 0); then the count. 8a (the owner): it says "Connecting…" (it said "Updating…").
TEST(StatusLine, ConnectingUntilTheFirstFeedAnswers) {
  EXPECT_EQ(st::of(kFeeds, 0, 11, kFeeds, kDownloads, true).kind, st::Kind::Connecting);
  EXPECT_EQ(st::of(kFeeds, 0, 11, kFeeds, kDownloads, false).kind, st::Kind::Connecting);
  EXPECT_EQ(st::of(kFeeds, 1, 11, kFeeds, kDownloads, true).kind, st::Kind::Connecting);
  EXPECT_EQ(st::of(kFeeds, 1, 11, kFeeds, kDownloads, false).kind, st::Kind::Checking);
  EXPECT_EQ(st::of(kDownloads, 1, 2, kFeeds, kDownloads, true).kind, st::Kind::Downloading);  // the Update's only
  EXPECT_EQ(st::of(0, 0, 0, kFeeds, kDownloads, false).kind, st::Kind::None);
}

// --- rc3: the earbud search's 5 s after an Update tap (src/apps/podcasts/EarbudTurn.h), the owner's design ----------

#include "apps/podcasts/EarbudTurn.h"

namespace tn = apps::podcasts::turn;

namespace {
tn::Link searching() {
  tn::Link l;
  l.claimed = true;
  return l;
}
tn::Link budHere() {
  tn::Link l;
  l.claimed = true;
  l.budHere = true;
  return l;
}
}  // namespace

// crossfade-rc2-b.log: Update at 81.1 s, the search on since 79.8 s and finding nothing: stopped at 86.1 s.
TEST(EarbudTurn, NoEarbudInFiveSecondsStopsTheSearchOnce) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(81136, searching()), tn::EarbudTurn::Tap::Started);
  EXPECT_EQ(t.tick(81200, searching()), tn::Act::Waits);
  EXPECT_EQ(t.tick(86135, searching()), tn::Act::Waits);
  EXPECT_EQ(t.tick(86136, searching()), tn::Act::StopSearch);
  EXPECT_FALSE(t.running());
  EXPECT_EQ(t.tick(86200, searching()), tn::Act::None);  // once
}

TEST(EarbudTurn, AnEarbudFoundInTimeChangesNothing) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(0, searching()), tn::EarbudTurn::Tap::Started);
  EXPECT_EQ(t.tick(2000, budHere()), tn::Act::EarbudComing);
  EXPECT_EQ(t.tick(6000, searching()), tn::Act::None);  // never stopped afterwards
}

TEST(EarbudTurn, AnEarbudHereAtTheTapNoTimer) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(0, budHere()), tn::EarbudTurn::Tap::NoTimer);
  EXPECT_FALSE(t.active());
  EXPECT_EQ(t.tick(6000, searching()), tn::Act::None);
}

// Update tapped before the player screen's connect began (it begins 1.5 s after the screen opens): armed; the search
// that begins inside the window gets its 5 s from its own start.
TEST(EarbudTurn, TappedBeforeTheSearchBeganTheTimerStartsWithIt) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(1000, tn::Link{}), tn::EarbudTurn::Tap::Armed);
  EXPECT_TRUE(t.active());
  EXPECT_FALSE(t.running());
  EXPECT_EQ(t.tick(1500, tn::Link{}), tn::Act::Armed);
  EXPECT_EQ(t.tick(2600, searching()), tn::Act::Started);  // the radio claimed 1.6 s after the tap
  EXPECT_EQ(t.tick(6000, searching()), tn::Act::Waits);    // 5 s from the tap: not yet
  EXPECT_EQ(t.tick(7599, searching()), tn::Act::Waits);
  EXPECT_EQ(t.tick(7600, searching()), tn::Act::StopSearch);  // 5 s from the search's start
  EXPECT_FALSE(t.active());
}

TEST(EarbudTurn, ArmedAndNoSearchBeganNoTimer) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(0, tn::Link{}), tn::EarbudTurn::Tap::Armed);
  EXPECT_EQ(t.tick(2999, tn::Link{}), tn::Act::Armed);
  EXPECT_EQ(t.tick(3000, tn::Link{}), tn::Act::ArmEnded);
  EXPECT_EQ(t.tick(4000, searching()), tn::Act::None);  // a search after the window: left alone
  // An earbud already connecting when the link shows up: no timer.
  EXPECT_EQ(t.tapped(10000, tn::Link{}), tn::EarbudTurn::Tap::Armed);
  EXPECT_EQ(t.tick(11500, budHere()), tn::Act::ArmEnded);
  EXPECT_EQ(t.tick(17000, searching()), tn::Act::None);
}

TEST(EarbudTurn, ASearchThatEndsByItselfIsLeftAlone) {
  tn::EarbudTurn t;
  EXPECT_EQ(t.tapped(0, searching()), tn::EarbudTurn::Tap::Started);
  EXPECT_EQ(t.tick(3000, tn::Link{}), tn::Act::SearchEnded);
  EXPECT_EQ(t.tick(6000, searching()), tn::Act::None);
}

// --- rc3b: the player screen's connect held while the update runs (EarbudTurn.h SearchHold), with the link's own
// rule for its connect on open (src/leaudio/open_connect_pure.h, unchanged) ------------------------------------------
// crossfade-rc3.log 104.45-113.86 s: Podcasts opened while an earlier connect ran, so its connect request waited in
// the link's queue; the search was stopped for the update at 112.2 s, the queued request was taken at 112.36 s and
// a new search began 1.5 s later. The rc3 tests covered the timer and the download gate, not that queued request.

#include "leaudio/open_connect_pure.h"

namespace {
// What the link does with a player screen's request (manager.cpp: s_cmdOpen taken between procedures, then
// startDue() every pass with the screen's state as playerScreen() last said it).
struct Link {
  leaudio::OpenConnect open;
  bool playerOpen = false;
  bool queued = false;
  void playerScreen(const bool o) {
    playerOpen = o;
    if (o) queued = true;
  }
  // A pass of the link's loop with no procedure running. True: its connect on open starts.
  bool pass(const uint32_t now) {
    if (queued) {
      queued = false;
      open.playerOpened(now);
    }
    return open.startDue(now, playerOpen);
  }
};
}  // namespace

TEST(SearchHold, TheStoppedSearchDoesNotComeBackDuringTheUpdate) {
  Link link;
  tn::SearchHold hold;
  link.playerScreen(true);  // Podcasts opened at 104.45 s while an earlier connect ran: queued
  // 112.23 s: no earbuds after 5 s. The hold first, then off(): the link is told no player screen is open.
  hold.stopped();
  link.playerScreen(!hold.held());
  EXPECT_FALSE(link.pass(112360));  // the queued request taken after the stopped connect: not armed
  EXPECT_FALSE(link.pass(113860));  // where rc3 began a new search
  EXPECT_FALSE(link.pass(140000));
  // The update ends with no quiet restart coming (a play, a failure, a cancel): the screen is given back at once,
  // and a normal search starts 1.5 s later.
  EXPECT_TRUE(hold.jobsEnded(154984, false));
  link.playerScreen(!hold.held());
  EXPECT_FALSE(link.pass(155000));
  EXPECT_TRUE(link.pass(156500));
}

TEST(SearchHold, WithTheQuietRestartComingItWaitsForItAndThenGivesUp) {
  tn::SearchHold hold;
  hold.stopped();
  EXPECT_FALSE(hold.jobsEnded(1000, true));  // the restart opens the screen again itself
  EXPECT_TRUE(hold.held());
  EXPECT_FALSE(hold.tick(5999));
  EXPECT_TRUE(hold.tick(6000));  // no restart in 5 s (the reader in use): given back
  EXPECT_FALSE(hold.held());
  EXPECT_FALSE(hold.tick(9000));  // once
}

TEST(SearchHold, NoHoldNothingChanges) {
  tn::SearchHold hold;
  EXPECT_FALSE(hold.jobsEnded(0, false));
  EXPECT_FALSE(hold.jobsEnded(0, true));
  EXPECT_FALSE(hold.tick(100000));
  EXPECT_FALSE(hold.held());
}
