#pragma once

#include <cstdint>

// Data for the Home widgets of the productivity apps (the to-do list and the Pomodoro timer), readable while the
// apps are closed. Main task only, from Home's draw or touch handling. Nothing here allocates, and nothing opens
// an app screen.
//
// To-do: the list is /data/todo.txt on the SD card (src/apps/todo). The answers come from a small cache, read
// from the card on the first call, after every change made through this API or the app, and again after 30
// seconds (a list edited on a computer shows up then). A missing file is an empty list.
// Pomodoro: the one timer of the firmware (src/apps/pomodoro/PomodoroModel.h): it runs on while the app is closed,
// and a phase that ends meanwhile moves on to the next phase by itself the next time it is read.
//
// Only built with CROSSFADE_AUDIO (like the apps); callers are inside the same guard.
namespace apps::widgets {

// ---- To-do ----

// How many tasks are not done.
int todoOpenCount();

// Copies the text of the first `max` tasks that are not done, in list order, into out[0..], each cut to 63 bytes
// (at a character boundary) and NUL-terminated. Returns how many it filled (at most max, at most 8).
int todoNext(char out[][64], int max);

// Ticks off the n-th task of todoNext()'s list (0 = the first not-done task), as the app's tick box does.
// False when there is no such task or the file could not be written.
bool todoToggle(int index);

// ---- Pomodoro ----

enum PomodoroPhase : uint8_t { kFocus = 0, kShortBreak = 1, kLongBreak = 2 };

struct Pomodoro {
  bool running;          // counting down
  bool paused;           // started and stopped; neither running nor paused: ready at the start of a phase
  uint8_t phase;         // PomodoroPhase: focus, short break, long break
  uint32_t secondsLeft;  // of the phase, rounded up
};

// The timer's state now. Always true on the Picco (false is for builds without the timer).
bool pomodoro(Pomodoro& out);

// Starts the timer, or pauses it when it runs; the same as the app's big button, without opening the app.
void pomodoroToggle();

// ---- Change counter ----

// A number that differs from the last call's when either the to-do list or the timer changed: a task added or
// ticked, the cache found the file edited, the timer started, paused, reset, skipped or moved to the next phase,
// and, while the timer runs, once every minute (the minute of secondsLeft). Compare with the old value; do not
// read an order into it. Home redraws its tiles when it changes.
uint32_t version();

}  // namespace apps::widgets
