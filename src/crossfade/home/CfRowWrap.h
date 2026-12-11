#pragma once

// A row of the Index theme's list (the upcoming event, the recent items): its name, wrapped onto a second line rather
// than cut, with an optional tail that never breaks and is never shortened (" · 11:30 am", the event's time). Only a
// name that does not fit two lines ends in "…", before the tail. Plain logic with the measuring passed in: the host
// tests build CfRowWrap.cpp with CF_HOST_TEST.

namespace cf::home::rowwrap {

constexpr int kLineBytes = 200;

struct Lines {
  char line[2][kLineBytes] = {};  // as drawn: the tail is at the end of the last
  int count = 0;                  // 1 or 2 (0 for an empty name and tail)
  bool shortened = false;         // the name did not fit two lines: the second ends in "…"
};

// The width of a text as it would be drawn.
using Measure = int (*)(const void* context, const char* text);

// name, then tail, in lines `room` wide: one line when both fit; else the name wraps between words (a word wider than
// the room is split between letters) and the tail ends the second line, which takes the name's last word with it
// rather than standing alone.
void layout(const char* name, const char* tail, int room, Measure measure, const void* context, Lines& out);

}  // namespace cf::home::rowwrap
