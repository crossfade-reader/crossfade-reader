#pragma once
// picco-sim scripted input + screenshots (headless or windowed). Active only when SIM_SCRIPT names a
// script file. The script is navigation by touch / key events, never by calling activities directly.
//
//   wait <ms>                    sleep that long (real time)
//   settle [ms]                  wait until the panel has not repainted for <ms> (default 500)
//   tap <x> <y>                  touch down + up at (x,y) in the 480x800 portrait frame
//   long <x> <y> [ms]            touch and hold (default 700 ms)
//   down <x> <y>                 touch down and stay down (until "up"), e.g. to shoot a key held under the finger
//   up                           lift the finger "down" put down. Neither settles, so down / wait / up / wait types
//                                as fast as the waits say
//   swipe <x1> <y1> <x2> <y2> [ms]
//   key <back|confirm|left|right|up|down|power> [ms]   button press and release; held ms (default 90) for a repeat
//   shot <file.png> [ms]         settle (no repaint for ms, default 500), then save the frame (480x800, 8-bit grey)
//   open <calendar|calendar-settings|boot|sleep>   boot: the boot screen again; sleep: the sleep screen. The others are temporary (calendar branch): opens a calendar page directly, until Home
//                                and Settings lead to them. language / text-settings / library: those lists (CfFocusSim.cpp), for the
//                                X4 Classic (x4c-sim), without the keys' way there
//   sleephub <words>             the tiles sleep screen with made-up content: tiles|wide, playing, noclock, he, ...
//                                (src/crossfade/sleephub/SleepHubSim.cpp lists the words); works at every SIM_SIZE
//   kbd <stock|one|area>         the on-screen keyboard's press feedback, as the device's CMD:KBD MODE
//   quit                         exit (also exits when the script ends)
// Blank lines and lines starting with # are ignored. Every tap/long/swipe/key is followed by a short settle.
namespace SimShot {
bool headless();  // SIM_HEADLESS=1: no SDL window at all
void init();      // after setup()
void tick();      // every main-loop iteration, after presentIfNeeded()
}  // namespace SimShot
