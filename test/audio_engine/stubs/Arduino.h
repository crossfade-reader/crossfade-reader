#pragma once

// Arduino for the src/audio host tests: a clock the tests move by hand, so
// "150 ms of sound in the earphones' buffer" takes no real time and every run
// is the same.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hostclock {
inline unsigned long& ms() {
  static unsigned long t = 1000;
  return t;
}
}  // namespace hostclock

inline unsigned long millis() { return hostclock::ms(); }
inline unsigned long micros() { return hostclock::ms() * 1000UL; }
inline void delay(const unsigned long n) { hostclock::ms() += n; }
inline long random(const long n) { return n > 0 ? std::rand() % n : 0; }
