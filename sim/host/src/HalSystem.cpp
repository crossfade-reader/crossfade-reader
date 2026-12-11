#include "HalSystem.h"

void HalSystem::begin() {}
bool HalSystem::getEegoUid(uint32_t&) { return false; }
void HalSystem::checkPanic() {}
void HalSystem::clearPanic() {}
std::string HalSystem::getPanicInfo(bool) { return {}; }
bool HalSystem::isRebootFromPanic() { return false; }
