#pragma once
// Host (picco-sim) HalFrontlight: same surface as lib/hal/HalFrontlight.h; reports a Picco-like warm/cool
// light as present so the frontlight UI is drawn, and drives nothing. SIM_NO_FRONTLIGHT=1: a reader without one.
#include <cstdint>
#include <cstdlib>

class HalFrontlight {
 public:
  static HalFrontlight& getInstance() { return instance; }
  void begin(uint8_t brightness, uint8_t warmth, bool on) {
    lastBrightness = brightness > 100 ? 100 : brightness;
    warm = warmth > 100 ? 100 : warmth;
    lit = on;
  }
  bool present() const {
    static const bool none = getenv("SIM_NO_FRONTLIGHT") && *getenv("SIM_NO_FRONTLIGHT") == '1';
    return !none;
  }
  bool hasColorTemperature() const { return true; }
  void setBrightness(uint8_t percent) { lastBrightness = percent > 100 ? 100 : percent; }
  void setWarmth(uint8_t warmPercent) { warm = warmPercent > 100 ? 100 : warmPercent; }
  void setOn(bool on) { lit = on; }
  uint8_t brightness() const { return lastBrightness; }
  uint8_t warmth() const { return warm; }
  bool isOn() const { return lit; }

 private:
  HalFrontlight() = default;
  uint8_t lastBrightness = 60;
  uint8_t warm = 50;
  bool lit = false;
  static HalFrontlight instance;
};

#define Frontlight HalFrontlight::getInstance()
