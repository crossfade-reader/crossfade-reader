#pragma once
// Host (picco-sim) HalGPIO: same public surface as lib/hal/HalGPIO.h. Input comes from the SDL window
// (keyboard, mouse as a finger) or from SimShot's scripted injection; there is no InputManager.
#include <Arduino.h>
#include <BoardConfig.h>  // FREEINK_CAP_* macros the callers test (the real HalGPIO.h gets it via InputManager.h)

class HalGPIO {
  bool lastUsbConnected = false;
  bool usbStateChanged = false;

 public:
  enum class DeviceType : uint8_t { X4, X3 };

 private:
  DeviceType _deviceType = DeviceType::X4;

 public:
  HalGPIO() = default;

  inline bool deviceIsX3() const { return _deviceType == DeviceType::X3; }
  inline bool deviceIsX4() const { return _deviceType == DeviceType::X4; }
  bool isXteinkDevice() const { return false; }
  // As lib/hal/HalGPIO.cpp: the X4 Classic (x4c-sim) has its page keys on the edges; the Picco does not.
  bool hasEdgeSideButtons() const { return BoardConfig::isX4Classic(); }

  void begin();
  void prepareForDeepSleep() {}

  void update();
  bool isPressed(uint8_t buttonIndex) const;
  bool isPowerButtonPhysicallyPressed() const { return isPressed(BTN_POWER); }
  bool wasPressed(uint8_t buttonIndex) const;
  bool wasAnyPressed() const;
  bool wasReleased(uint8_t buttonIndex) const;
  bool wasAnyReleased() const;
  unsigned long getHeldTime() const;
  unsigned long getPowerButtonHeldTime() const;
  bool rawInputActive() { return false; }
  // From the board profile, as the firmware's: the Picco has touch and a slide switch, the X4 Classic neither.
  bool hasTouch() const { return BoardConfig::hasTouch(); }
  bool hasHomeKey() const { return false; }
  bool hasToggleSwitch() const { return BoardConfig::ACTIVE.input.toggleSwitch >= 0; }
  bool isToggleSwitchOn() const { return false; }
  bool wasHomeKeyPressed() const { return false; }
  bool wasHomeKeyTapped() const { return false; }
  bool wasHomeKeyLongPressed() const { return false; }
  bool wasTouchTap(float& nx, float& ny) const;
  bool wasTouchDown(float& nx, float& ny) const;
  bool wasCapacitivePagePressed() const { return false; }
  bool isCapacitivePagePressed(uint8_t) const { return false; }
  bool wasTouchReleased() const;
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const;
  bool isTouchHeldAt(float& nx, float& ny) const;
  bool wasTouchLongPress(float& nx, float& ny) const;
  void suppressTouchContact();
  unsigned long lastTouchHeldMs() const;
  bool wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const;
  bool wasTouchActivity() const;
  void setSharedConfirmPowerShortPressEmitsPower(bool) {}

  bool verifyPowerButtonWakeup() { return true; }
  bool isUsbConnected() const { return false; }
  bool coldBootImpliesPowerButton() const { return false; }
  bool wasUsbStateChanged() const { return false; }

  enum class WakeupReason { PowerButton, AfterFlash, AfterUSBPower, Other };
  WakeupReason getWakeupReason() const { return WakeupReason::Other; }

  static constexpr uint8_t BTN_BACK = 0;
  static constexpr uint8_t BTN_CONFIRM = 1;
  static constexpr uint8_t BTN_LEFT = 2;
  static constexpr uint8_t BTN_RIGHT = 3;
  static constexpr uint8_t BTN_UP = 4;
  static constexpr uint8_t BTN_DOWN = 5;
  static constexpr uint8_t BTN_POWER = 6;

  // ---- simulator only ----
  void beginFrame();  // once per main-loop iteration: clears the press/release/tap edge latches
  // Injection (main thread; applied by the next update()). Coordinates are in the user-visible
  // portrait frame (480x800 for the default orientation), converted with the renderer's orientation.
  // A board without a touchscreen (x4c-sim) drops the touch ones.
  void simTouchDown(int lx, int ly);
  void simTouchMove(int lx, int ly);
  void simTouchUp();
  void simButton(uint8_t button, bool down);
};

extern HalGPIO gpio;
