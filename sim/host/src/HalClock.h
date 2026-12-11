#pragma once
// Host (picco-sim) HalClock: same surface as lib/hal/HalClock.h. The "RTC" is the Mac clock, or the fixed
// instant in SIM_NOW (epoch seconds) so screenshots are reproducible.
#include <Arduino.h>

#include <ctime>

class HalClock;
extern HalClock halClock;

class HalClock {
  bool _available = true;

 public:
  void begin() {}
  bool isAvailable() const { return _available; }
  void setTimezone(const char* posixTz);
  bool localTime(struct tm& out) const;
  bool formatTime(char* buf, size_t bufSize, bool use12Hour = false) const;
  bool syncFromNTP() { return true; }
};
