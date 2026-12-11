#pragma once

#include <cstddef>

// Work that goes on whatever screen is open (a player, a transfer). A service
// registers itself once; the main loop then runs it every pass, asks it
// whether the device must stay awake, and tells it when the device is about to
// sleep or restart.
// All calls arrive on the main task. With no service registered every call
// below is a no-op.
namespace background {

struct Service {
  void (*tick)() = nullptr;        // every main-loop pass
  bool (*keepsAwake)() = nullptr;  // true: auto-sleep and the idle CPU slow-down wait
  void (*shutdown)() = nullptr;    // deep sleep or a restart is about to start: stop and save
};

inline constexpr size_t MAX_SERVICES = 4;
inline Service services[MAX_SERVICES] = {};
inline size_t serviceCount = 0;

// False when the table is full.
inline bool add(const Service& service) {
  if (serviceCount >= MAX_SERVICES) return false;
  services[serviceCount++] = service;
  return true;
}

inline void tick() {
  for (size_t i = 0; i < serviceCount; ++i) {
    if (services[i].tick) services[i].tick();
  }
}

inline bool keepsAwake() {
  for (size_t i = 0; i < serviceCount; ++i) {
    if (services[i].keepsAwake && services[i].keepsAwake()) return true;
  }
  return false;
}

inline void shutdown() {
  for (size_t i = 0; i < serviceCount; ++i) {
    if (services[i].shutdown) services[i].shutdown();
  }
}

}  // namespace background
