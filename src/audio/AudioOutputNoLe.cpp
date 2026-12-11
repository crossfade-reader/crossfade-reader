// The output's earbuds route in a build without Bluetooth LE Audio (CROSSFADE_AUDIO_LE 0): the route exists in
// audio::Output, and this file answers for it. Nothing here can play; setRoute() refuses the route, so the other
// hooks are only reached if a caller forces it.
//
// With CROSSFADE_AUDIO_LE 1, AudioOutputLe.cpp (with LeAudioLink.h, LeAudioStream, LeLc3) defines the same functions
// instead. AudioOutput.cpp, the engine and the player are the same in both builds.
#include "AudioConfig.h"

#if CROSSFADE_AUDIO && !CROSSFADE_AUDIO_LE

#include "AudioLog.h"
#include "AudioOutput.h"
#include "AudioOutputShared.h"

namespace audio {

void Output::setRoute(const OutputRoute route) {
  if (route == route_.load()) return;
  if (!routeAvailable(route)) {
    log::line("output route: Bluetooth LE Audio is not in this build; staying on USB-C earphones");
    return;
  }
  if (started_.load()) {
    setRunning(false, 0);
    flushRing();
  }
  route_.store(route);
  {
    SpinLock::Guard guard(outdetail::statusLock);
    outdetail::bump();
  }
  log::line("output route: USB-C earphones");
}

// USB-C: 12000 bytes (62.5 ms at 48 kHz; the earphones keep their own buffer).
uint32_t Output::startBytes() const { return 48000 / 4; }

bool Output::leStart() { return false; }
bool Output::leOpenStream(uint32_t) { return false; }
bool Output::leSetRunning(bool, uint32_t) { return false; }
void Output::leFlush() {}
void Output::leSimPump() {}
uint32_t Output::leRate() const { return 48000; }
uint32_t Output::leQueuedMs() { return 0; }

}  // namespace audio

#endif  // CROSSFADE_AUDIO && !CROSSFADE_AUDIO_LE
