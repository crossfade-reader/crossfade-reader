#pragma once

#include <HalStorage.h>

#include "activities/Activity.h"
#include "components/UiAppHost.h"

class UsbDriveActivity final : public Activity, private UiAppHost {
 public:
  UsbDriveActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("UsbDrive", renderer, mappedInput), UiAppHost(renderer) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == State::Connected || (!startFailed && state == State::IoError); }
  bool requiresExclusiveStorageLoop() const override { return true; }

 private:
  using State = UsbDriveState;

  static constexpr unsigned long HOST_WAIT_TIMEOUT_MS = 5UL * 60UL * 1000UL;
  static constexpr unsigned long START_FAILURE_TIMEOUT_MS = 30UL * 1000UL;
  static constexpr unsigned long FORCED_DISCONNECT_TIMEOUT_MS = 1000UL;
  static constexpr unsigned long HOST_SUSPEND_TIMEOUT_MS = 2000UL;
  // A computer may reset the bus once or twice while it takes the drive: only a disconnect that lasts ends it.
  static constexpr unsigned long DISCONNECT_HOLD_MS = 2000UL;

  static void driveScreen(UiScreen& screen, void* user);
  void buildDriveScreen(UiScreen& screen) const;
  // Why the session ended, kept across the restart (serial is gone while the drive is up) and logged at the next
  // start by reportLastExit().
  enum class Exit : uint8_t { None, StartFailed, NoComputer, Back, Ejected, Disconnected, Suspended, IoError, Unsupported };
  void restartToHome(Exit why);

  State state = State::Unsupported;
  bool preparing = true;
  bool startFailed = false;
  bool restartRequested = false;
  bool forcedDisconnectRequested = false;
  bool hostSuspendPending = false;
  unsigned long hostWaitStartedAt = 0;
  unsigned long startFailureStartedAt = 0;
  unsigned long forcedDisconnectRequestedAt = 0;
  unsigned long hostSuspendStartedAt = 0;
  unsigned long disconnectedAt = 0;
  bool disconnectPending = false;
  bool everConnected = false;
  unsigned long connectedAfterMs = 0;

 public:
  // Logs how the last USB Drive session ended, once (main.cpp calls it at start-up).
  static void reportLastExit();
};
