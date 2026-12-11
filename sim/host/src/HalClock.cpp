#include "HalClock.h"

#include <cstdio>
#include <cstdlib>

#include <chrono>

HalClock halClock;

// With SIM_NOW, time() in the program's own code is that instant plus the seconds since the program started, so the
// firmware's other clock (trusted time, "Updated" stamps, the device offset worked out from the two clocks) agrees with
// the RTC and a shot repeats. Without SIM_NOW it is the Mac clock. Libraries outside the program keep the system's time().
extern "C" time_t time(time_t* out) {
  static const auto started = std::chrono::steady_clock::now();
  const char* fixed = getenv("SIM_NOW");
  time_t t;
  if (fixed && *fixed) {
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started);
    t = static_cast<time_t>(strtoll(fixed, nullptr, 10) + elapsed.count());
  } else {
    t = static_cast<time_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count());
  }
  if (out) *out = t;
  return t;
}

static time_t nowUtc() {
  const char* fixed = getenv("SIM_NOW");
  if (fixed && *fixed) return static_cast<time_t>(strtoll(fixed, nullptr, 10));
  return time(nullptr);
}

void HalClock::setTimezone(const char* posixTz) {
  if (posixTz && *posixTz) setenv("TZ", posixTz, 1);
  tzset();
}

bool HalClock::localTime(struct tm& out) const {
  const time_t t = nowUtc();
  return localtime_r(&t, &out) != nullptr;
}

bool HalClock::formatTime(char* buf, size_t bufSize, bool use12Hour) const {
  struct tm t;
  if (!localTime(t) || bufSize < 9) return false;
  if (use12Hour) {
    int h = t.tm_hour % 12;
    snprintf(buf, bufSize, "%d:%02d %s", h == 0 ? 12 : h, t.tm_min, t.tm_hour >= 12 ? "PM" : "AM");
  } else {
    snprintf(buf, bufSize, "%02d:%02d", t.tm_hour, t.tm_min);
  }
  return true;
}
