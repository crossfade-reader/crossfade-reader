#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// 7a-28: a direct station (not in pieces) opened again while its sound from before is still in the ring. Each borrow
// of the network closes the station's connection; an Icecast-style server greets the new one with a burst of its most
// recent sound, which overlaps what the ring already holds, so those seconds played twice and the sound in hand grew
// with repeated sound (7a-27 at 677-701 s: four reopens took the ring from about 97 KB to 165 KB). Two captures of
// Your Classical 3 s apart: the second repeats 89,861 bytes (5.6 s) of the first, byte for byte, then goes on.
//
// The splice: the last kProbeBytes written to the ring are looked for in the sound the new connection sends (after the
// station's words are taken out, as the ring holds it); what comes meanwhile waits in `hold` (nothing reaches the ring
// while the search runs). Found: only what follows the match goes on (the repeated part, the match included, is
// dropped); the decoder then sees the bytes the server would have sent had the connection stayed open, so no frame is
// broken and no resync is needed. Not found within `cap` bytes, or given up (the sound in hand ran low, or too long):
// all of it goes on, as before. Pure: the reader task's (RadioDevice.cpp directFeed()), and the host tests'.
namespace radio::splice {

// 128 bytes of compressed sound: an accidental match elsewhere in MP3 or AAC data is not to be expected (it would take
// a 1024-bit repeat). Digital silence encodes to repeated frames: a match there may come early, which leaves a little
// silence twice, never sound lost.
constexpr size_t kProbeBytes = 128;
// The search reads at most this much of the new connection (and 16 s of the station's rate at most): 7a-28's overlap
// was 89,861 bytes; Icecast's default burst is 64 KB.
constexpr size_t kMaxBytes = 320 * 1024;
constexpr uint32_t kMaxSeconds = 16;
// And it is given up after this long, or when the station's sound in hand (its bytes in the ring and the decoded sound)
// falls under kLowInHandMs, whatever has come going on then (the station must not run dry waiting for it). A match
// normally comes within the burst: 7a-28's 89,861 bytes take about 3 s beside the earbuds (28 KB/s), and an update's
// borrow ends at 9 s in hand at the least.
constexpr uint32_t kMaxSearchMs = 8000;
constexpr uint32_t kLowInHandMs = 4000;

inline size_t capFor(const uint32_t bytesPerSecond, const size_t ringRoom) {
  size_t cap = kMaxBytes;
  const size_t byRate = static_cast<size_t>(bytesPerSecond) * kMaxSeconds;
  if (byRate > 0 && byRate < cap) cap = byRate;
  if (ringRoom < cap) cap = ringRoom;  // what is held must fit the ring when it goes on whole
  return cap;
}

enum class State : uint8_t { Off, Searching, Matched, NotFound, GaveUp };

class Splice {
 public:
  // probe: the last bytes written to the ring (at least kProbeBytes; the last kProbeBytes are used); hold: where the
  // sound waits while it is looked through, cap bytes. A cap under twice the probe turns it off.
  void arm(const uint8_t* probe, const size_t probeLen, uint8_t* hold, const size_t cap) {
    off();
    if (!probe || probeLen < kProbeBytes || !hold || cap < 2 * kProbeBytes) return;
    memcpy(probe_, probe + probeLen - kProbeBytes, kProbeBytes);
    hold_ = hold;
    cap_ = cap;
    state_ = State::Searching;
  }
  void off() {
    state_ = State::Off;
    held_ = 0;
    dropped_ = 0;
    scanned_ = 0;
  }
  bool searching() const { return state_ == State::Searching; }
  State state() const { return state_; }
  size_t held() const { return held_; }
  size_t dropped() const { return dropped_; }  // the repeated bytes left out, the match included

  // Sound bytes as they come, in order. emit(p, n) gets what goes into the ring, in order: nothing while the search
  // runs; when it ends, what follows the match (or all of it); after it, every byte at once.
  template <class Emit>
  State feed(const uint8_t* p, size_t n, Emit&& emit) {
    if (state_ != State::Searching) {
      if (n) emit(p, n);
      return state_;
    }
    while (n > 0) {
      const size_t room = cap_ - held_;
      const size_t take = n < room ? n : room;
      memcpy(hold_ + held_, p, take);
      held_ += take;
      p += take;
      n -= take;
      size_t at = 0;
      if (find(at)) {
        dropped_ = at + kProbeBytes;
        state_ = State::Matched;
        if (held_ > dropped_) emit(hold_ + dropped_, held_ - dropped_);
        if (n) emit(p, n);
        return state_;
      }
      if (held_ == cap_) {
        state_ = State::NotFound;
        emit(hold_, held_);
        if (n) emit(p, n);
        return state_;
      }
    }
    return state_;
  }

  // The search ends without a match: all that came goes on.
  template <class Emit>
  State giveUp(Emit&& emit) {
    if (state_ != State::Searching) return state_;
    state_ = State::GaveUp;
    if (held_) emit(hold_, held_);
    return state_;
  }

 private:
  // The probe in hold_[0, held_), looked for only where new bytes may complete it.
  bool find(size_t& at) {
    if (held_ < kProbeBytes) return false;
    const size_t last = held_ - kProbeBytes;  // the last place a whole probe fits
    for (size_t i = scanned_; i <= last; ++i) {
      const void* hit = memchr(hold_ + i, probe_[0], last - i + 1);
      if (!hit) break;
      i = static_cast<size_t>(static_cast<const uint8_t*>(hit) - hold_);
      if (memcmp(hold_ + i, probe_, kProbeBytes) == 0) {
        at = i;
        return true;
      }
    }
    scanned_ = last + 1;
    return false;
  }

  uint8_t probe_[kProbeBytes] = {};
  uint8_t* hold_ = nullptr;
  size_t cap_ = 0;
  size_t held_ = 0;
  size_t scanned_ = 0;
  size_t dropped_ = 0;
  State state_ = State::Off;
};

}  // namespace radio::splice
