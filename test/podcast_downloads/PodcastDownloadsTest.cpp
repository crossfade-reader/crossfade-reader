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

// --- Leaving and opening the app (decision 7) ----------------------------------------------------------------------

TEST(DownloadOpen, OpeningPodcastsWithNothingPlayingStartsTheGroup) {
  List l;
  l.tap(kShow, 1, false);
  l.sessionEnded(false);
  EXPECT_TRUE(l.opened(false));
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Queued);
}

TEST(DownloadOpen, OpeningWithAnEmptyGroupStartsNothing) {
  List l;
  EXPECT_FALSE(l.opened(false));
}

TEST(DownloadOpen, OpeningWhileAudioPlaysStartsNothing) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.began(kShow, 1);
  l.sessionEnded(false);  // both paused (left the app)
  l.tap(kShow, 3, false);
  l.afterStartUp();  // 3 was queued when the device went down: paused too
  EXPECT_FALSE(l.opened(true));
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 3) == State::Paused);
}

TEST(DownloadOpen, ARestartLeavesNothingRunning) {
  List l;
  l.tap(kShow, 1, false);
  l.tap(kShow, 2, false);
  l.tap(kShow, 3, true);
  l.began(kShow, 1);
  l.afterStartUp();
  EXPECT_TRUE(stateOf(l, kShow, 1) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 2) == State::Paused);
  EXPECT_TRUE(stateOf(l, kShow, 3) == State::Waiting);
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
// On device tab (none of which touches the list), then leaves the app: both pause, come back paused after the
// restart, and start again when Podcasts is next opened with nothing playing.
TEST(DownloadStory, LeaveAndComeBack) {
  List l;
  EXPECT_TRUE(l.tap(kShow, 14, false) == List::Tap::Starts);
  l.startAll();
  l.began(kShow, 14);
  EXPECT_TRUE(l.tap(kShow, 16, false) == List::Tap::Starts);  // taken by the running session
  l.sessionEnded(false);                                      // Back on the main list: the app is left
  List::Saved s;
  l.save(s);
  List afterRestart;
  ASSERT_TRUE(afterRestart.restore(s));
  afterRestart.afterStartUp();
  EXPECT_TRUE(afterRestart.stateAt(0) == State::Paused);
  EXPECT_TRUE(afterRestart.stateAt(1) == State::Paused);
  EXPECT_TRUE(afterRestart.opened(false));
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
