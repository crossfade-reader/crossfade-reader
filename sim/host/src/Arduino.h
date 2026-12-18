#pragma once
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <string>
#include <thread>

#define PROGMEM
#define ICACHE_RODATA_ATTR
#define IRAM_ATTR
#define DRAM_ATTR
#define RTC_NOINIT_ATTR
#define PGM_P const char *
#define PSTR(s) (s)

inline unsigned long millis() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration_cast<milliseconds>(steady_clock::now() - start).count();
}

inline unsigned long micros() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration_cast<microseconds>(steady_clock::now() - start).count();
}

inline void delay(unsigned long ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
inline void yield() { std::this_thread::yield(); }

#include <sys/time.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
inline void configTzTime(const char* tz, const char*, const char* = nullptr, const char* = nullptr) {
  if (tz) setenv("TZ", tz, 1);
  tzset();
}
#define SET_LOOP_TASK_STACK_SIZE(x)
#include "HardwareSerial.h"
#include "Print.h"
#include "WString.h"
#include "esp_heap_caps.h"

struct ESPMock {
  uint32_t getFreeHeap() { return static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)); }
  void restart() {}
  uint32_t getHeapSize() { return 8u << 20; }
  uint32_t getMinFreeHeap() { return 5u << 20; }
  uint32_t getMaxAllocHeap() { return 4u << 20; }
  const char* getChipModel() { return "picco-sim"; }
  uint8_t getChipRevision() { return 0; }
  uint32_t getFlashChipSize() { return 16u << 20; }
  uint32_t getCpuFreqMHz() { return 240; }
  uint32_t getSketchSize() { return 6u << 20; }
  uint32_t getFreeSketchSpace() { return 4u << 20; }
  uint64_t getEfuseMac() { return 0x020000000001ull; }
  uint32_t getPsramSize() { return 8u << 20; }
  uint32_t getFreePsram() { return 6u << 20; }
};
extern ESPMock ESP;

// GPIO surface used by SDK inline helpers (host: no pins).
#ifndef HIGH
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#endif
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return 1; }
inline int analogRead(int) { return 0; }
inline int gpio_set_level(int, int) { return 0; }

inline long random(long max) { return std::rand() % max; }

template <typename A, typename B>
constexpr auto max(A a, B b) -> decltype(a > b ? a : b) {
  return a > b ? a : b;
}
template <typename A, typename B>
constexpr auto min(A a, B b) -> decltype(a < b ? a : b) {
  return a < b ? a : b;
}
#include "esp_heap_caps.h"
