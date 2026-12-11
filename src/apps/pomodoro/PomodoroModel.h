#pragma once

#include <cstdint>

#include "PomodoroCore.h"

// The one Pomodoro timer of the firmware: it outlives the app screen, so the timer runs on while the app is
// closed. It loads its saved state (/.crosspoint/apps/pomodoro/state.bin) the first time it is used after a boot
// and saves after every change; after a sleep the RTC time catches it up. Main task only (the app, Home).
namespace apps::pomodoro {

class Model {
 public:
  static Model& get();

  // Each call first lets a finished phase move on.
  Phase phase();
  uint8_t completed();
  RunState state();
  uint32_t remainingMs();

  void toggle();  // Start / pause
  void reset();
  void skip();
  // True when the timer moved to the next phase by itself since the last call.
  bool update();
  // Saves (the app does it when it closes).
  void persist();
  // Changes with every state change.
  uint32_t version() const { return version_; }

 private:
  Model() = default;
  void load();
  void changed();

  Core core_;
  bool loaded_ = false;
  uint32_t version_ = 1;
};

}  // namespace apps::pomodoro
