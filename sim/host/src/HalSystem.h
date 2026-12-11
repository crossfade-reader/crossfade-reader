#pragma once
// Host (picco-sim) HalSystem: same surface as lib/hal/HalSystem.h.
#include <cstdint>
#include <string>

namespace HalSystem {
struct StackFrame {
  uint32_t sp;
  uint32_t spp[8];
};

void begin();
bool getEegoUid(uint32_t& uid);
void checkPanic();
void clearPanic();
std::string getPanicInfo(bool full = false);
bool isRebootFromPanic();
}  // namespace HalSystem
