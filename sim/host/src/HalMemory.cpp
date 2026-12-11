#include "HalMemory.h"

#include <cstdlib>

// Host stand-in: the Mac has no internal/PSRAM split, so every pool reports a roomy fixed size.
static HalMemory::HeapStats fakeHeap() { return {6u << 20, 8u << 20, 5u << 20, 4u << 20}; }
HalMemory::HeapStats HalMemory::getDefaultHeap() { return fakeHeap(); }
HalMemory::HeapStats HalMemory::getInternalHeap() { return fakeHeap(); }
HalMemory::HeapStats HalMemory::getPsramHeap() { return fakeHeap(); }
void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { free(buffer); }
HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) { return PsramBuffer(static_cast<uint8_t*>(malloc(bytes))); }
