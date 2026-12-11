#pragma once

#include <BoardConfig.h>
#include <HalMemory.h>

#include "AudioConfig.h"

// Where the audio apps are offered. The build decides whether audio is in the
// image at all (CROSSFADE_AUDIO); this is the run-time half of the rule:
// an ESP32-S3 with PSRAM and a touchscreen. Home and Settings ask it before
// they show anything audio.
namespace audio {

inline bool deviceSupported() {
#if CROSSFADE_AUDIO
  return BoardConfig::hasTouch() && HalMemory::getPsramHeap().totalBytes > 0;
#else
  return false;
#endif
}

}  // namespace audio
