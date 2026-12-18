// The player (src/audio/AudioPlayer.cpp) on top of the real engine and the
// pretend earphones: what a listener would see and what lands on the card.
#include <gtest/gtest.h>

#include "BookLibrary.h"
#include "CoverArt.h"
#include "EngineTestUtil.h"

using namespace enginetest;
using audio::BookState;
using audio::NowPlaying;
using audio::PlayState;

namespace {

// Each test has its own book (two 32 s files): the player is one object for
// the whole run and saves the book it had open when the next one starts.
std::string g_book;
#define kBook g_book.c_str()
constexpr uint32_t kLeadMs = 150;  // the earphones' buffer, see EngineTest.cpp

void makeBook(const char* name) {
  g_book = std::string("/audiobooks/") + name;
  const std::vector<uint8_t> file = longMp3(32);
  Storage.put(std::string(kBook) + "/01 One.mp3", file);
  Storage.put(std::string(kBook) + "/02 Two.mp3", file);
}

NowPlaying now() {
  NowPlaying np;
  Player::get().snapshot(np);
  return np;
}

BookState saved() {
  BookState s;
  s.positionMs = 0xFFFFFFFF;
  audio::loadBookState(kBook, s);
  return s;
}

void startAt(const uint16_t file, const uint32_t ms) {
  BookState s;
  s.file = file;
  s.positionMs = ms;
  ASSERT_TRUE(audio::saveBookState(g_book.c_str(), s));
}

}  // namespace

TEST(PlayerBook, OpenedWithoutEarphonesKeepsItsPlace) {
  resetWorld();
  makeBook("No Earphones");
  startAt(0, 20000);
  Output::get().simUnplug();
  run(50, true);
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(3000, true);
  EXPECT_EQ(now().state, PlayState::Paused);
  // Until c.8.3 the position read 0 here, and play then restarted the file
  // (for a one-file book: the whole book) and saved that.
  EXPECT_NEAR(now().bookPositionMs, 20000, 40);
  EXPECT_NEAR(saved().positionMs, 20000, 40);

  Output::get().simPlug();
  run(100, true);
  Player::get().resume();
  run(1000, true);
  EXPECT_EQ(now().state, PlayState::Playing);
  EXPECT_GE(now().bookPositionMs, 20000u + 700);
  EXPECT_LE(now().bookPositionMs, 20000u + 1000 + kLeadMs + 50);
  Player::get().pause();
  run(300, true);
  EXPECT_GE(saved().positionMs, 20000u);
}

TEST(PlayerBook, EarphonesPulledOutWhileTheScreenIsBusy) {
  resetWorld();
  makeBook("Pulled Out");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(5000, true);
  const uint32_t pos = now().bookPositionMs;
  EXPECT_NEAR(pos, 5000, kLeadMs + 100);
  Output::get().simUnplug();
  run(15000, false);  // the main loop is stuck in a library scan; the decode task is not
  run(50, true);
  EXPECT_EQ(now().state, PlayState::Paused);
  // Until c.8.3 the book ran on in silence for those 15 s, and that is what was saved.
  EXPECT_NEAR(now().bookPositionMs, pos, 60);
  EXPECT_NEAR(saved().positionMs, pos, 60);
  EXPECT_EQ(saved().finished, 0);

  Output::get().simPlug();
  run(100, true);
  Player::get().resume();
  run(1000, true);
  EXPECT_EQ(now().state, PlayState::Playing);
  EXPECT_NEAR(now().bookPositionMs, pos + 1000, kLeadMs + 100);
}

TEST(PlayerBook, AudioChecksTestSoundDoesNotRunTheBookOn) {
  for (const bool pausedFirst : {true, false}) {
    resetWorld();
    makeBook(pausedFirst ? "Audio Check A" : "Audio Check B");
    ASSERT_TRUE(Player::get().playBook(kBook));
    run(4000, true);
    const uint32_t pos = now().bookPositionMs;
    // Audio Check pauses the player before it takes the earphones; the
    // second round is the earphones being taken with no warning.
    if (pausedFirst) Player::get().pause();
    Output::get().simBorrow(true);
    run(20000, true);
    Output::get().simBorrow(false);
    EXPECT_EQ(now().state, PlayState::Paused);
    EXPECT_NEAR(now().bookPositionMs, pos, 60);
    EXPECT_NEAR(saved().positionMs, pos, 60);
    EXPECT_EQ(saved().finished, 0);
    Player::get().resume();
    run(1000, true);
    EXPECT_EQ(now().state, PlayState::Playing);
    EXPECT_NEAR(now().bookPositionMs, pos + 1000, kLeadMs + 100);
  }
}

TEST(PlayerBook, TheFifteenSecondSaveIsWhatWasHeard) {
  resetWorld();
  makeBook("Audio Check");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(16000, true);
  // Saved at 15 s. It was the decoder's place, 2 s further on.
  EXPECT_GE(saved().positionMs, 14800u);
  EXPECT_LE(saved().positionMs, 15000u + kLeadMs + 60);
}

TEST(PlayerBook, FinishedOnlyWhenTheLastSoundHasPlayed) {
  resetWorld();
  makeBook("Fifteen");
  startAt(1, 29500);  // about 2.5 s from the end of the book
  ASSERT_TRUE(Player::get().playBook(kBook));
  const uint32_t left = now().bookDurationMs - now().bookPositionMs;
  EXPECT_GE(left, 1500u);
  const unsigned long t0 = millis();
  for (int i = 0; i < 2000 && now().state != PlayState::Stopped; i++) run(5, true);
  ASSERT_EQ(now().state, PlayState::Stopped);
  EXPECT_NEAR(millis() - t0, left, 400);  // was: as soon as it was decoded
  EXPECT_EQ(saved().finished, 1);
}

// 7a-17: a book still coming in (a download's chapter list names a chapter whose file is not on the card yet). The
// end of what is there stops it without marking it finished, its place at the end of its last file; once the next
// chapter has come, play goes on into it.
void listChapters(const int count) {
  std::string list = "CrossFade book 1\ntitle\tComing In\n";
  const char* files[] = {"01 One.mp3", "02 Two.mp3", "03 Three.mp3"};
  for (int i = 0; i < count; i++) list += std::string("chapter\t") + files[i] + "\t32000\tChapter\n";
  Storage.put(std::string(kBook) + "/" + audio::kBookChapterList, std::vector<uint8_t>(list.begin(), list.end()));
}

TEST(PlayerBook, ABookStillComingInStopsAtTheEndOfWhatIsThereNotFinished) {
  resetWorld();
  makeBook("Coming In");
  listChapters(3);
  startAt(1, 29500);
  ASSERT_TRUE(Player::get().playBook(kBook));
  ASSERT_NE(Player::get().book(), nullptr);
  EXPECT_EQ(Player::get().book()->chaptersOnCard(), 2);
  for (int i = 0; i < 2000 && now().state != PlayState::Stopped; i++) run(5, true);
  ASSERT_EQ(now().state, PlayState::Stopped);
  EXPECT_EQ(saved().finished, 0);
  EXPECT_EQ(saved().file, 1);
  EXPECT_GE(saved().positionMs, 31000u);
  // The third chapter has come: Play goes on into it from there.
  Storage.put(std::string(kBook) + "/03 Three.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(kBook));
  for (int i = 0; i < 600 && now().index != 2; i++) run(5, true);
  EXPECT_EQ(now().index, 2);
  EXPECT_EQ(now().state, PlayState::Playing);
  Player::get().stop();
}

TEST(PlayerBook, AChapterThatComesWhileTheBookIsPausedFollowsIt) {
  resetWorld();
  makeBook("Paused Coming In");
  listChapters(3);
  startAt(1, 29000);
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(200, true);
  Player::get().pause();
  // A download's next chapter, while the book waits paused.
  Storage.put(std::string(kBook) + "/03 Three.mp3", longMp3(32));
  Player::get().refreshBook(kBook);
  EXPECT_EQ(Player::get().book()->chaptersOnCard(), 3);
  Player::get().resume();
  for (int i = 0; i < 2000 && now().index != 2; i++) run(5, true);
  EXPECT_EQ(now().index, 2);
  EXPECT_EQ(now().state, PlayState::Playing);
  EXPECT_EQ(saved().finished, 0);
  Player::get().stop();
}

TEST(PlayerBook, AfterThreeHoursOfSoundASkipStillLandsWhereAsked) {
  resetWorld();
  makeBook("Finished");
  // One second short of 2^31 bytes played since the Picco started.
  Output::get().simSetBytesPlayed(0x80000000u - 48000 * 4);
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(3000, true);
  EXPECT_NEAR(now().bookPositionMs, 3000, kLeadMs + 100);
  Player::get().jump(15);
  run(1000, true);
  // Until c.8.3: position 0 from here on, saved as the place in the book.
  // 3 s heard, 15 s on, 1 s more (each start fills the earphones' buffer first).
  EXPECT_GE(now().bookPositionMs, 19000u - 100);
  EXPECT_LE(now().bookPositionMs, 19000u + 2 * kLeadMs + 100);
  Player::get().pause();
  run(300, true);
  EXPECT_GE(saved().positionMs, 19000u - 100);
  EXPECT_LE(saved().positionMs, 19000u + 2 * kLeadMs + 100);
}

TEST(PlayerBook, PauseSavesTheAudiblePlaceAndResumeGoesOnFromIt) {
  resetWorld();
  makeBook("Three Hours");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(6000, true);
  Player::get().pause();
  run(400, true);
  const uint32_t pos = now().bookPositionMs;
  EXPECT_NEAR(pos, 6000, kLeadMs + 100);
  run(5000, true);
  EXPECT_EQ(now().bookPositionMs, pos);
  Player::get().resume();
  run(2000, true);
  EXPECT_NEAR(now().bookPositionMs, pos + 2000, kLeadMs + 60);
}

TEST(PlayerBook, EndOfChapterTimerIsNotSetOffByASkipInsideTheChapter) {
  resetWorld();
  const char* book = "/audiobooks/chapters.m4b";  // 1.6 s, chapters at 0, 600 and 1100 ms
  putFixture(book, "book_chpl.m4b");
  ASSERT_TRUE(Player::get().playBook(book, true));
  run(50, true);
  ASSERT_EQ(now().count, 3);
  Player::get().playChapter(1);
  Player::get().setSleepTimer(audio::SleepTimer::EndOfChapter);
  Player::get().resume();
  run(100, true);
  EXPECT_EQ(now().index, 1);
  Player::get().seekInItem(650);  // still chapter 2
  for (int i = 0; i < 20; i++) {
    run(5, true);
    EXPECT_EQ(now().index, 1);  // never chapter 1 for a moment (the position used to read 0)
  }
  EXPECT_FALSE(Player::get().takeSleepRequest());
  EXPECT_EQ(now().state, PlayState::Playing);
  run(600, true);  // into chapter 3: now it fires
  EXPECT_TRUE(Player::get().takeSleepRequest());
  EXPECT_EQ(now().state, PlayState::Paused);
}

// c.9.6 (L4): leaving Audiobooks or Music does not stop the player. AudiobooksApp::exit() only saves the place (the
// app object goes, the player and the engine stay); the book plays on in the background and the save is what was
// heard by then.
TEST(PlayerBackground, LeavingTheAppSavesThePlaceAndTheBookPlaysOn) {
  resetWorld();
  makeBook("Background");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(3000, true);
  Player::get().saveNow();  // what AudiobooksApp::exit() does
  const uint32_t savedAt = saved().positionMs;
  EXPECT_NEAR(savedAt, 3000, kLeadMs + 100);
  run(3000, true);
  EXPECT_EQ(now().state, PlayState::Playing);
  EXPECT_NEAR(now().bookPositionMs, 6000, kLeadMs + 100);
}

// c.9.6 (L4): the swipe-down panel's volume (side buttons and the strip's - / +) steps the player's volume without
// touching playback.
TEST(PlayerBackground, VolumeStepsFromThePanelLeaveTheBookPlaying) {
  resetWorld();
  makeBook("Background Volume");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(2000, true);
  const int v0 = Player::get().volume();
  Player::get().volumeStep(5);
  Player::get().volumeStep(5);
  run(1000, true);
  EXPECT_EQ(Player::get().volume(), std::min(100, v0 + 10));
  Player::get().volumeStep(-5);
  EXPECT_EQ(Player::get().volume(), std::min(100, v0 + 10) - 5);
  EXPECT_EQ(now().state, PlayState::Playing);
  EXPECT_NEAR(now().bookPositionMs, 3000, kLeadMs + 100);
}

// c.9.6 (L4): USB Drive pauses (ActivityManager::goToUsbDrive: pause, then save): the place kept is what was heard, and
// nothing runs on while the card is the computer's.
TEST(PlayerBackground, PauseAndSaveForUsbDriveKeepsWhatWasHeard) {
  resetWorld();
  makeBook("Background USB Drive");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(4000, true);
  Player::get().pause();
  Player::get().saveNow();
  run(400, true);
  const uint32_t pos = now().bookPositionMs;
  EXPECT_NEAR(pos, 4000, kLeadMs + 100);
  EXPECT_NEAR(saved().positionMs, pos, kLeadMs + 100);
  run(3000, true);
  EXPECT_EQ(now().bookPositionMs, pos);
  EXPECT_NE(now().state, PlayState::Playing);
}

// What the firmware pauses and saves before a sleep or restart (Player::active()): a book playing, or paused; not a
// stopped one.
TEST(PlayerBackground, PlayingOrPausedHoldsTheDeviceStoppedReleasesIt) {
  resetWorld();
  makeBook("Background Hold");
  EXPECT_FALSE(Player::get().active());
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(1500, true);
  EXPECT_TRUE(Player::get().active());
  Player::get().pause();
  run(400, true);
  EXPECT_TRUE(Player::get().active());
  Player::get().resume();
  run(1000, true);
  EXPECT_TRUE(Player::get().active());
  Player::get().stop();
  run(400, true);
  EXPECT_FALSE(Player::get().active());
  EXPECT_NEAR(saved().positionMs, now().bookPositionMs, kLeadMs + 100);
}

// A sleep or restart while a book plays (apps/AudioApps.cpp, shutdown()) pauses and saves first; doing it twice (USB
// Drive already paused) changes nothing.
TEST(PlayerBackground, PauseAndSaveBeforeARestartIsIdempotent) {
  resetWorld();
  makeBook("Background Restart");
  ASSERT_TRUE(Player::get().playBook(kBook));
  run(2500, true);
  Player::get().pause();
  Player::get().saveNow();
  run(400, true);
  const uint32_t pos = now().bookPositionMs;
  Player::get().pause();
  Player::get().saveNow();
  run(400, true);
  EXPECT_EQ(now().bookPositionMs, pos);
  EXPECT_NEAR(saved().positionMs, pos, kLeadMs + 100);
  EXPECT_EQ(now().state, PlayState::Paused);
}

// c.9.9: the album folder's picture for a song with none in its tags (audio::cover::folderImage): any case, the usual
// names in order, macOS "._" files skipped, else any .jpg / .jpeg / .png there. c.9.8 looked for six exact names.
TEST(CoverFolder, FindsTheAlbumPictureByItsUsualNamesInAnyCase) {
  const char* song = "/music/Enya/Watermark/01 Watermark.mp3";
  const std::string dir = "/music/Enya/Watermark/";
  const auto found = [&](const char* name, const audio::CoverType type) {
    audio::CoverRef c;
    if (!audio::cover::folderImage(song, c)) return false;
    return std::string(c.path) == dir + name && c.type == type && c.offset == 0 && c.length == 0;
  };
  Storage.put(song, {1});
  Storage.put(dir + "02 Exile.mp3", {1});
  audio::CoverRef none;
  EXPECT_FALSE(audio::cover::folderImage(song, none));
  Storage.put(dir + "._Folder.jpg", {1});  // macOS's resource file beside a copied picture
  EXPECT_FALSE(audio::cover::folderImage(song, none));
  Storage.put(dir + "scan 3.JPEG", {1});
  EXPECT_TRUE(found("scan 3.JPEG", audio::CoverType::Jpeg));
  Storage.put(dir + "Watermark.png", {1});  // named after the album folder
  EXPECT_TRUE(found("Watermark.png", audio::CoverType::Png));
  Storage.put(dir + "AlbumArtSmall.jpg", {1});
  EXPECT_TRUE(found("AlbumArtSmall.jpg", audio::CoverType::Jpeg));
  Storage.put(dir + "AlbumArt_{7A1B}_Large.jpg", {1});
  EXPECT_TRUE(found("AlbumArt_{7A1B}_Large.jpg", audio::CoverType::Jpeg));
  Storage.put(dir + "FRONT.jpg", {1});
  EXPECT_TRUE(found("FRONT.jpg", audio::CoverType::Jpeg));
  Storage.put(dir + "Folder.JPG", {1});
  EXPECT_TRUE(found("Folder.JPG", audio::CoverType::Jpeg));
  Storage.put(dir + "cover.png", {1});
  EXPECT_TRUE(found("cover.png", audio::CoverType::Png));
  Storage.put(dir + "booklet.pdf", {1});  // not a picture the decoders read
  EXPECT_TRUE(found("cover.png", audio::CoverType::Png));
}
