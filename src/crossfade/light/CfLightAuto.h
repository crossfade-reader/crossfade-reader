#pragma once

// The front light schedule on the device (CfLightSchedule.h has the curve): Settings > Display > Front light
// schedule. While that switch is on, the light's brightness and warmth follow the time of day, with sunrise and
// sunset from the weather place when the Cosmos cache has them. Main task only.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

namespace cf::light {

// Every pass of the main loop (ActivityManager::loop()). The first call after a start (a cold start, a wake from
// sleep, a quiet restart) switches the light on at the level for the time; after that it looks every two seconds
// whether the light was changed by hand (kept until the next boundary of the schedule) and sets the level again
// every three minutes. Does nothing while the switch is off, on a board without a light, or without a clock.
void tick();

// The screen sleep (apps/AudioSleep.cpp) switches the light off and on again itself: not a change by hand.
void screenSleeping();
// The screen woke: the schedule applies again at once.
void screenWoke();

}  // namespace cf::light

#endif  // CROSSFADE_AUDIO
