#pragma once
// Host (picco-sim) HalHaptics: no motor.
#include <cstdint>

class HalHaptics {
 public:
  static void longPress(bool, uint8_t) {}
  static void feedback(bool, bool, uint8_t) {}
};
