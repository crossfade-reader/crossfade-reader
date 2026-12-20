#pragma once

#include <BoardConfig.h>
#include <HalMemory.h>

#include "AudioConfig.h"

// Where the audio apps are offered. The build decides whether audio is in the
// image at all (CROSSFADE_AUDIO); this is the run-time half of the rule:
// an ESP32-S3 with PSRAM. Home and Settings ask it before they show anything
// audio. A board without a touchscreen (the X4 Classic, 8a) works the CrossFade
// screens with its keys (crossfade/ui/CfFocus.h); every audio env but x4c has touch.
namespace audio {

inline bool deviceSupported() {
#if CROSSFADE_AUDIO
  return HalMemory::getPsramHeap().totalBytes > 0;
#else
  return false;
#endif
}

}  // namespace audio
