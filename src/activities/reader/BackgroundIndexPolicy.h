#pragma once

// 5i: how the reader's background chapter build (EpubReaderActivity::backgroundBuildTick) behaves next to audio.
// Pure: the activity reads the clock, the heap and the audio state and asks decide(); test/reader_memory runs it.
//
// Nothing playing and no earbud link: full speed, as before. While sound plays the build takes one small step at a
// time and leaves gaps, so the audio decoder gets the SD card first; it waits while the audio ring is low. While the
// earbud link is up it stops when internal RAM gets close to what a stream start needs. The page the reader asks
// for is not built here and is never held back.

#include <cstdint>

namespace bgindex {

// true: keep building in small paced steps while sound plays. false: hold the build until the sound stops.
inline constexpr bool kBackgroundIndexWhileStreaming = true;

// Internal RAM below which the build stops while the earbud link is up. A stream start needs 20480 free and an
// 8192 block (manager.cpp kStreamNeedFree / kStreamNeedLargest); with the link up about 24 KB is free at rest, so
// the margin sits between the two.
inline constexpr uint32_t kPauseInternalFree = 22 * 1024;
inline constexpr uint32_t kPauseInternalLargest = 9 * 1024;

// The audio ring's fill, in percent of its capacity (8 s on the device). Below kRingWaitPercent the decoder is
// behind: no step. From kRingEasyPercent up the short gap applies, in between the long one.
inline constexpr uint32_t kRingWaitPercent = 25;
inline constexpr uint32_t kRingEasyPercent = 50;
inline constexpr uint32_t kGapMs = 40;
inline constexpr uint32_t kGapLowMs = 200;

enum class Step : uint8_t {
  Full,       // nothing to make room for: the usual pages per tick, no gap
  One,        // one parse step (1 KB of the chapter), then give the card away
  Wait,       // paced, and it is not time yet (gap not over, or the audio ring is low)
  Hold,       // kBackgroundIndexWhileStreaming is false and sound plays
  LowMemory,  // internal RAM is at the earbud margin
};

struct Inputs {
  bool playing = false;          // sound is going out (the player plays, or the output runs)
  bool earbuds = false;          // the earbud link holds the radio
  uint32_t internalFree = 0;     // internal RAM, bytes
  uint32_t internalLargest = 0;  // its largest free block
  uint32_t ringPercent = 100;    // audio ring fill, 0..100
  uint32_t sinceStepMs = 0;      // since the last build step
};

constexpr Step decide(const Inputs& in, const bool whileStreaming = kBackgroundIndexWhileStreaming) {
  if (in.earbuds && (in.internalFree < kPauseInternalFree || in.internalLargest < kPauseInternalLargest)) {
    return Step::LowMemory;
  }
  if (!in.playing) return Step::Full;
  if (!whileStreaming) return Step::Hold;
  if (in.ringPercent < kRingWaitPercent) return Step::Wait;
  const uint32_t gap = in.ringPercent >= kRingEasyPercent ? kGapMs : kGapLowMs;
  return in.sinceStepMs >= gap ? Step::One : Step::Wait;
}

// True when the build makes room for audio in any way (the main loop then sleeps between ticks as usual).
constexpr bool paced(const Step step) { return step != Step::Full; }

}  // namespace bgindex
