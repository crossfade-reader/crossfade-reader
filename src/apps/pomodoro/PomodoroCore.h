#pragma once

/**
 * The Pomodoro cycle for CrossFade, without screen or storage, so it can be host-tested and shared by the app and
 * the Home widget.
 *
 * Adapted from SUMI's src/plugins/PomodoroApp.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Cycle: Focus, Short break, Focus, Short break, Focus, Short break, Focus, Long break, repeat. 25 / 5 / 15
 * minutes. The next phase starts on its own while the timer runs.
 *
 * Changes from SUMI (through WriteInk's port, then for CrossFade): the state is saved with the RTC time and
 * reopening (or waking) catches up, phases that ended meanwhile are counted; without a set clock a running timer
 * is saved as paused. Skip moves to the next phase. Time comes in as arguments (milliseconds since boot, UTC
 * seconds), nothing reads a clock here.
 */

#include <algorithm>
#include <cstdint>

namespace apps::pomodoro {

constexpr uint32_t kFocusMs = 25UL * 60 * 1000;
constexpr uint32_t kShortBreakMs = 5UL * 60 * 1000;
constexpr uint32_t kLongBreakMs = 15UL * 60 * 1000;
constexpr uint8_t kPomodorosPerCycle = 4;
constexpr int kMaxCatchUpPhases = 64;  // Bounds the catch-up loop after a long absence.

enum class Phase : uint8_t { Focus, ShortBreak, LongBreak };
enum class RunState : uint8_t { Ready, Running, Paused };

struct Save {
  uint32_t magic = 0x504F4D31;  // "POM1"
  uint8_t phase = 0;
  uint8_t completed = 0;
  uint8_t runState = 0;
  uint8_t reserved0 = 0;
  uint32_t remainingMs = kFocusMs;
  int64_t savedAtUtc = 0;  // 0 = no trusted clock when saved.
  uint8_t reserved[8] = {};
  bool isValid() const { return magic == 0x504F4D31; }
};

inline uint32_t phaseDuration(const Phase phase) {
  switch (phase) {
    case Phase::Focus:
      return kFocusMs;
    case Phase::ShortBreak:
      return kShortBreakMs;
    case Phase::LongBreak:
      return kLongBreakMs;
  }
  return kFocusMs;
}

class Core {
 public:
  Phase phase() const { return phase_; }
  uint8_t completed() const { return completed_; }  // Focus phases done in this cycle.
  RunState state() const { return state_; }
  bool running() const { return state_ == RunState::Running; }

  uint32_t remainingMs(const uint32_t nowMs) const {
    if (state_ != RunState::Running) return pausedRemainingMs_;
    const int32_t left = static_cast<int32_t>(endMs_ - nowMs);
    return left > 0 ? static_cast<uint32_t>(left) : 0;
  }

  void start(const uint32_t nowMs) {
    if (state_ == RunState::Running) return;
    endMs_ = nowMs + pausedRemainingMs_;
    state_ = RunState::Running;
  }

  void pause(const uint32_t nowMs) {
    if (state_ != RunState::Running) return;
    pausedRemainingMs_ = remainingMs(nowMs);
    state_ = RunState::Paused;
  }

  void toggle(const uint32_t nowMs) {
    if (state_ == RunState::Running) {
      pause(nowMs);
    } else {
      start(nowMs);
    }
  }

  // Restarts the phase from its full length (a Ready timer goes back to the first Focus of the cycle).
  void reset(const uint32_t nowMs) {
    if (state_ == RunState::Ready) {
      phase_ = Phase::Focus;
      completed_ = 0;
    }
    pausedRemainingMs_ = phaseDuration(phase_);
    if (state_ == RunState::Running) endMs_ = nowMs + pausedRemainingMs_;
  }

  // Moves to the next phase at its full length; a running timer goes on running.
  void skip(const uint32_t nowMs) {
    const bool was = state_ == RunState::Running;
    advance();
    pausedRemainingMs_ = phaseDuration(phase_);
    state_ = was ? RunState::Paused : state_;
    if (was) start(nowMs);
  }

  // A running timer whose phase has run out moves on and goes on running (the next phase starts where this one
  // ended). True when the phase changed.
  bool update(const uint32_t nowMs) {
    if (state_ != RunState::Running) return false;
    bool changed = false;
    for (int i = 0; i < kMaxCatchUpPhases && remainingMs(nowMs) == 0; ++i) {
      advance();
      endMs_ += phaseDuration(phase_);
      changed = true;
    }
    if (remainingMs(nowMs) == 0) {  // Gone for hours: start over.
      phase_ = Phase::Focus;
      completed_ = 0;
      endMs_ = nowMs + kFocusMs;
    }
    return changed;
  }

  Save toSave(const uint32_t nowMs, const bool haveUtc, const int64_t utc) const {
    Save s;
    s.phase = static_cast<uint8_t>(phase_);
    s.completed = completed_;
    s.remainingMs = remainingMs(nowMs);
    // Without a clock nothing can measure the time away: keep it paused.
    s.runState = static_cast<uint8_t>(state_ == RunState::Running && !haveUtc ? RunState::Paused : state_);
    s.savedAtUtc = haveUtc ? utc : 0;
    return s;
  }

  // Loads a save; a timer that was running catches up with the time away (phases that ended count) and runs on.
  void restore(const Save& s, const uint32_t nowMs, const bool haveUtc, const int64_t utc) {
    if (!s.isValid()) return;
    phase_ = s.phase <= static_cast<uint8_t>(Phase::LongBreak) ? static_cast<Phase>(s.phase) : Phase::Focus;
    completed_ = std::min<uint8_t>(s.completed, kPomodorosPerCycle);
    pausedRemainingMs_ = std::min(s.remainingMs, phaseDuration(phase_));
    const RunState saved =
        s.runState <= static_cast<uint8_t>(RunState::Paused) ? static_cast<RunState>(s.runState) : RunState::Ready;
    state_ = saved == RunState::Running ? RunState::Paused : saved;
    if (saved != RunState::Running) return;
    if (s.savedAtUtc == 0 || !haveUtc || utc < s.savedAtUtc) return;  // Stays paused.
    uint64_t awayMs = static_cast<uint64_t>(utc - s.savedAtUtc) * 1000;
    for (int i = 0; i < kMaxCatchUpPhases && awayMs >= pausedRemainingMs_; ++i) {
      awayMs -= pausedRemainingMs_;
      advance();
      pausedRemainingMs_ = phaseDuration(phase_);
    }
    if (awayMs >= pausedRemainingMs_) {  // Gone for hours: start over.
      phase_ = Phase::Focus;
      completed_ = 0;
      pausedRemainingMs_ = kFocusMs;
      state_ = RunState::Ready;
      return;
    }
    pausedRemainingMs_ -= static_cast<uint32_t>(awayMs);
    state_ = RunState::Paused;
    start(nowMs);
  }

 private:
  Phase phase_ = Phase::Focus;
  uint8_t completed_ = 0;
  RunState state_ = RunState::Ready;
  uint32_t endMs_ = 0;                     // Milliseconds since boot at which the running phase ends.
  uint32_t pausedRemainingMs_ = kFocusMs;  // Remaining time while not running.

  // The phase that follows the current one (the caller sets the time).
  void advance() {
    if (phase_ == Phase::Focus) {
      completed_++;
      phase_ = completed_ >= kPomodorosPerCycle ? Phase::LongBreak : Phase::ShortBreak;
    } else {
      if (phase_ == Phase::LongBreak) completed_ = 0;
      phase_ = Phase::Focus;
    }
  }
};

}  // namespace apps::pomodoro
