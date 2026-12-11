#pragma once
// Host (picco-sim) HalPowerManager: same surface as lib/hal/HalPowerManager.h; no sleep, full battery.
#include <Arduino.h>
#include <BatteryMonitor.h>
#include <Logging.h>
#include <freertos/semphr.h>

#include <cassert>

#include "HalGPIO.h"

class HalPowerManager;
extern HalPowerManager powerManager;

class HalPowerManager {
 public:
  static constexpr int LOW_POWER_FREQ = 80;
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;
  static constexpr unsigned long BATTERY_POLL_MS = 1500;

  void begin() {}
  void setPowerSaving(bool) {}
  void startDeepSleep(HalGPIO&, bool = false) const {}
  static bool hasTimedSleep() { return false; }
  bool lightSleepFor(uint64_t, bool) const { return false; }
  bool holdWhileUsbPowered(HalGPIO&, void (*)(bool, uint16_t)) const { return false; }
  uint16_t getBatteryPercentage() const { return 78; }
  bool readBatteryPercentage(uint16_t& percent) const {
    percent = 78;
    return true;
  }

  class Lock {
   public:
    explicit Lock() {}
    ~Lock() {}
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    Lock(Lock&&) = delete;
    Lock& operator=(Lock&&) = delete;
  };
};
