#pragma once

/**
 * The to-do list file for CrossFade: /data/todo.txt on the SD card, SUMI's format (see TodoLine.h), so the list can
 * be edited on a computer.
 *
 * Adapted from SUMI's src/plugins/TodoList.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes (through WriteInk's port of it, then for CrossFade):
 * - Ticking a task streams the file through a .tmp copy and a rename, so lists of any length survive (SUMI
 *   rewrote at most 20 lines and dropped the rest) and a power cut keeps the old file.
 * - Lines without a "- " / "X " marker count as tasks; lines are read through a fixed buffer.
 * - The file logic is apart from the screen, so the Home widgets and the host tests use it too.
 */

#include <cstddef>
#include <cstdint>

namespace apps::todo {

constexpr const char* kDir = "/data";
constexpr const char* kPath = "/data/todo.txt";
constexpr const char* kTempPath = "/data/todo.txt.tmp";
constexpr size_t kMaxText = 96;      // Bytes kept per task (cut at a character boundary).
constexpr size_t kMaxNewTask = 200;  // Bytes typed for a new task (lines are read up to 255).

struct Task {
  char text[kMaxText];
  bool done;
  uint8_t priority;  // 0-3: the number of leading '!'
  int index;         // Position in the file's task list (0 based, done tasks included)
};

struct Counts {
  int total = 0;
  int done = 0;
};

// One pass over the file. Fills out[] with the tasks from position `first` on (all tasks, or only those not done
// when onlyOpen: then `first` counts open tasks) and sets got. Returns the counts of the whole file; a missing
// file is an empty list.
Counts load(int first, int max, Task* out, int& got, bool onlyOpen = false);

// Flips the done mark of task `index`. False when there is no such task or the file could not be rewritten.
bool toggle(int index);

// Appends "- text" (text trimmed). False when the text is empty or the file could not be written.
bool append(const char* text);

// Changes every time this process changes the file (toggle, append).
uint32_t version();

}  // namespace apps::todo
