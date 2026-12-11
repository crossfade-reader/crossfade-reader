#pragma once

#include <cstdint>

#include "audio/AudioConfig.h"

// Sleep while sound plays: the screen sleeps and the sound goes on (wired earphones or earbuds). main.cpp asks
// wanted() at the top of enterDeepSleep() and calls enter() instead of the full sleep; while it lasts, loop() runs
// in place of the main loop's own input, sleep and navigation handling.
//
// While the screen sleeps: the now-playing sleep screen (apps/audioui/SleepScreen.h) is shown and redrawn only when
// what it shows changes; the light is off and touch is ignored; the CPU stays at full speed while sound plays (the
// decoder and the earbuds' encoder need it) and slows down while it does not; the panel is powered down after each
// refresh. Up / Down change the volume (pressed twice quickly: next / previous chapter, song, or 30 s / 15 s of an
// episode). A press of Power wakes to the screen that was open (a book, an audio app, Home).
// It ends in the full sleep (enterDeepSleep(), which then shuts everything down as before) when the sleep timer
// runs out, or when nothing has played for audio::rules::kScreenSleepQuietMs (a pause, the end of a book, earbuds
// gone and not back).
namespace apps::audio_sleep {

#if CROSSFADE_AUDIO

// Sound is playing now: a sleep request becomes a screen sleep.
bool wanted();
// The screen goes to sleep (fromTimeout: auto-sleep, not the power button).
void enter(bool fromTimeout);
bool active();
// Whether the screen sleep that just ended had begun from the auto-sleep timeout (for the full sleep after it).
bool fromTimeout();

enum class Pass : uint8_t {
  Off,       // not asleep: the main loop goes on as usual
  Asleep,    // handled: the main loop returns for this pass
  Woke,      // Power woke the screen: the main loop restarts its auto-sleep counts and returns for this pass
  FullSleep  // the screen sleep is over: the caller starts the full sleep now
};
// The main loop, every pass, after the background services' tick.
Pass loop();

#endif

}  // namespace apps::audio_sleep
