// The music index (src/audio/MusicLibrary.cpp) is read by the screen's task
// (list rows) and by the main task (the player looking up the next song) at
// the same time, through one open file.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "EngineTestUtil.h"
#include "MusicLibrary.h"

using namespace enginetest;
using audio::IndexTrack;
using audio::MusicLibrary;

TEST(MusicLibrary, TwoTasksReadTheIndexAtOnce) {
  resetWorld();
  const std::vector<uint8_t> song = audiotest::readFile(audiotest::fixture("cbr_22k_mono_v1.mp3"));
  constexpr int kSongs = 40;
  char path[64];
  for (int i = 0; i < kSongs; i++) {
    snprintf(path, sizeof(path), "/music/Album %02d/song%02d.mp3", i / 10, i);
    Storage.put(path, song);
  }
  MusicLibrary& lib = MusicLibrary::get();
  ASSERT_TRUE(lib.checkForChanges());
  ASSERT_TRUE(lib.beginScan());
  while (lib.scanStep()) {
  }
  ASSERT_TRUE(lib.isOpen());
  ASSERT_EQ(lib.index().trackCount(), static_cast<uint32_t>(kSongs + 1));  // + the long song of resetWorld()

  // Ids are path-sorted positions: /music/long.mp3 (folder first), then the albums in order.
  std::atomic<int> wrong{0};
  const auto reader = [&](const int start) {
    IndexTrack t;
    char want[64];
    for (int n = 0; n < 4000; n++) {
      const int i = (start + n * 7) % kSongs;
      snprintf(want, sizeof(want), "/music/Album %02d/song%02d.mp3", i / 10, i);
      if (!lib.track(static_cast<uint32_t>(i + 1), t) || strcmp(t.path, want) != 0) wrong++;
    }
  };
  reader(5);
  ASSERT_EQ(wrong.load(), 0);  // one task alone reads every song right
  std::thread screen(reader, 0);
  std::thread player(reader, 13);
  screen.join();
  player.join();
  // Without a lock around each seek-and-read, one task's seek lands between
  // the other's seek and read: rows show another song's text and the player
  // is handed the wrong file (or none, and stops).
  EXPECT_EQ(wrong.load(), 0);
}
