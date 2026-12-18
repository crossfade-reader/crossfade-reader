#pragma once

#include <cstdint>

// 7a-13: a station in HE-AAC (AAC+), decoded in full with SBR, also falls back to plain decode on the symptom, beside
// the codec's measured time (AdtsStreamDecoder.cpp, kPlainAbovePercent): the earphones keep running dry while the
// station's own buffer holds plenty, so the sound has come but is not decoded fast enough. (7a-12: a station measured
// 60 % codec time, never switched, and "the earphones ran dry 48 time(s)" was logged every second for minutes with
// 168-262 KB of the station buffered.) Pure: no clock, no audio. Host tests: test/radio_handoff.
namespace audio::aacdry {

// More than this many dry spells of the earphones ...
constexpr uint32_t kDryMax = 20;
// ... within this much decoded sound ...
constexpr uint32_t kWindowMs = 2000;
// ... counted from this long after the stream's first frame on (the earbuds' start may run dry a few times) ...
constexpr uint32_t kSettleMs = 1000;
// ... while the station's buffer holds more than this (a station that comes too slowly runs dry as well, and plain
// decode would not help it).
constexpr uint32_t kBufferedMinMs = 3000;

// Counts the earphones' dry spells over windows of decoded sound.
class Watch {
 public:
  // One access unit decoded: its sound (us), the codec's time for it (us), the time since the stream's first frame
  // (ms), the output's count of dry spells now (it only grows, and may wrap), the station's buffer now (ms).
  // Returns the dry spells of the window that has just closed when they call for plain decode, else 0; codecPercent
  // is then the codec's time against the sound over that window.
  uint32_t unit(const uint32_t soundUs, const uint32_t codecUs, const uint32_t sinceStartMs, const uint32_t dryCount,
                const uint32_t bufferedMs, uint32_t& codecPercent) {
    if (sinceStartMs < kSettleMs) return 0;
    if (!armed_) {
      armed_ = true;
      base_ = dryCount;
      soundUs_ = codecUs_ = 0;
      return 0;
    }
    soundUs_ += soundUs;
    codecUs_ += codecUs;
    if (soundUs_ < static_cast<uint64_t>(kWindowMs) * 1000) return 0;
    const uint32_t dry = dryCount - base_;
    codecPercent = static_cast<uint32_t>(codecUs_ * 100 / soundUs_);
    base_ = dryCount;
    soundUs_ = codecUs_ = 0;
    return dry > kDryMax && bufferedMs > kBufferedMinMs ? dry : 0;
  }

 private:
  bool armed_ = false;
  uint32_t base_ = 0;  // the dry count when the window opened
  uint64_t soundUs_ = 0, codecUs_ = 0;
};

}  // namespace audio::aacdry
