#pragma once

#include <cstddef>

// One line of /data/todo.txt (SUMI's format):
//   "- task"  to do        "X task"  done (x also works)
//   "!!! " / "!! " / "! " after the marker: urgent / high / normal priority.
// A line without a marker is a task to do. Lines shorter than two characters
// are not tasks. Kept firmware-free so it can be host-tested.
namespace apps::todo {

struct TodoLine {
  bool done = false;
  bool hasMarker = false;  // Starts with "X ", "x " or "- ".
  int priority = 0;        // Count of leading '!' (0-3).
  const char* text = "";   // After the marker and priority.
};

// line: one line without its newline. Returns false when it is not a task.
inline bool parseTodoLine(const char* line, TodoLine& out) {
  out = TodoLine{};
  size_t len = 0;
  while (line[len]) ++len;
  while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t')) --len;
  if (len < 2) return false;
  const char* p = line;
  if ((p[0] == 'X' || p[0] == 'x' || p[0] == '-') && p[1] == ' ') {
    out.hasMarker = true;
    out.done = p[0] != '-';
    p += 2;
  }
  while (*p == '!') {
    if (out.priority < 3) out.priority++;
    ++p;
  }
  while (*p == ' ') ++p;
  out.text = p;
  return true;
}

}  // namespace apps::todo
