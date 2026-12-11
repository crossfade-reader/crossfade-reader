#pragma once

#include <cstdint>

// Auto-repeat for a held key: one step on the press, then after kDelayMs one
// step every kIntervalMs while it stays down. Pure (the caller passes the
// clock). Used for the side buttons while an app takes them as volume keys
// (App::sideButtonsRepeat()).
//
// A repeat needs fresh evidence: after a stalled loop a key that was let go
// can still read "held" for a pass, so no step fires on the first held sample
// after a gap in the samples (kStaleMs); the key must be seen held again.
class KeyRepeat {
 public:
  static constexpr uint32_t kDelayMs = 400;
  static constexpr uint32_t kIntervalMs = 150;
  static constexpr uint32_t kStaleMs = 120;  // samples further apart than this are a stall

  enum class Step : uint8_t { None, Press, Repeat };

  // pressEdge: the key went down in this sample; held: it is down in this
  // sample; sampleMs: when the sample was taken.
  Step update(const bool pressEdge, const bool held, const uint32_t sampleMs) {
    const bool stale = seen_ && static_cast<uint32_t>(sampleMs - last_) > kStaleMs;
    seen_ = true;
    last_ = sampleMs;
    if (pressEdge) {
      down_ = true;
      next_ = sampleMs + kDelayMs;
      return Step::Press;
    }
    if (!held) {
      down_ = false;
      return Step::None;
    }
    if (!down_) return Step::None;
    if (stale) {
      // Held across a stall: start the wait again from this sample.
      if (static_cast<int32_t>(sampleMs + kIntervalMs - next_) > 0) next_ = sampleMs + kIntervalMs;
      return Step::None;
    }
    if (static_cast<int32_t>(sampleMs - next_) < 0) return Step::None;
    next_ = sampleMs + kIntervalMs;
    return Step::Repeat;
  }

  // Stop repeating until the next press (the other key joined: a chord).
  void cancel() { down_ = false; }

 private:
  bool down_ = false;
  bool seen_ = false;
  uint32_t next_ = 0;
  uint32_t last_ = 0;
};
