#pragma once

// Inside the output only (AudioOutput.cpp, AudioOutputLe.cpp): the status both routes report through
// Output::status(), under one lock and one version counter.
#include "AudioLock.h"
#include "AudioOutput.h"

namespace audio::outdetail {

extern SpinLock statusLock;
extern OutputStatus usbStatus;  // the USB route (and the simulator's pretend earphones)
extern OutputStatus leStatus;   // the earbuds route
// statusLock held: one more change, seen by whichever route is shown.
void bump();

}  // namespace audio::outdetail
