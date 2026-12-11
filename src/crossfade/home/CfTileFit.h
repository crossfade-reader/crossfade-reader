#pragma once

// How a Home tile's lines are made to fit its box at any text size (5l). Every tile keeps its inner margin: no
// line box comes closer to the border than the tile's padding, 10 px at the least. When the lines asked for do not
// fit, in this order: the spaces between lines are given up; a line is set in the next smaller face (the line the
// fewest steps down first, the tallest of those); a line that still does not fit its width is cut with an ellipsis;
// the least important line is left out. Pure: the tile gives the measures (CfTiles.cpp), the tests give their own.

#include <cstdint>

namespace cf::home::fit {

// A line is set at most this many faces smaller than its own.
constexpr int kMaxSteps = 2;
// The least distance of any line box from the tile's border.
constexpr int kMinMargin = 10;

struct LineFit {
  int step = 0;      // faces smaller than asked
  bool cut = false;  // and still too wide: shortened with an ellipsis
};

// widths[i]: the line's width set i faces smaller (count of them, 1 to kMaxSteps + 1). The first that fits `room`;
// else the smallest, cut.
inline LineFit fitLine(const int* widths, const int count, const int room) {
  LineFit fit;
  for (int i = 0; i < count; ++i) {
    fit.step = i;
    if (widths[i] <= room) return fit;
  }
  fit.cut = true;
  return fit;
}

struct StackLine {
  int16_t height[kMaxSteps + 1] = {};  // the line box at its own face and at each smaller one
  uint8_t maxStep = kMaxSteps;         // how many faces smaller it may go
  uint8_t gap = 0;                     // the space over it: given up before any face is
  uint8_t drop = 0;                    // 0: always shown; else left out when nothing else helps, the highest first
  // The answer.
  uint8_t step = 0;
  bool dropped = false;
  int16_t top = 0;  // from the top of the room
};

inline int stackHeight(const StackLine* lines, const int n, const bool gaps) {
  int total = 0;
  for (int i = 0; i < n; ++i) {
    if (lines[i].dropped) continue;
    total += lines[i].height[lines[i].step] + (gaps ? lines[i].gap : 0);
  }
  return total;
}

// Fits the lines, top down, into `room` px of height. True when they fit; false when even the smallest faces of
// the lines that must be shown do not (they are placed all the same, and run past the room).
inline bool layoutStack(StackLine* lines, const int n, const int room) {
  for (int i = 0; i < n; ++i) {
    lines[i].step = 0;
    lines[i].dropped = false;
  }
  bool gaps = stackHeight(lines, n, true) <= room;
  while (!gaps && stackHeight(lines, n, false) > room) {
    // The next smaller face for one line: the one the fewest steps down, the tallest of those.
    int pick = -1;
    for (int i = 0; i < n; ++i) {
      const StackLine& l = lines[i];
      if (l.dropped || l.step >= l.maxStep || l.step >= kMaxSteps) continue;
      if (pick < 0 || l.step < lines[pick].step ||
          (l.step == lines[pick].step && l.height[l.step] > lines[pick].height[lines[pick].step])) {
        pick = i;
      }
    }
    if (pick >= 0) {
      ++lines[pick].step;
      continue;
    }
    // Nothing left to make smaller: the least important line goes.
    int out = -1;
    for (int i = 0; i < n; ++i) {
      if (lines[i].dropped || lines[i].drop == 0) continue;
      if (out < 0 || lines[i].drop > lines[out].drop) out = i;
    }
    if (out < 0) break;
    lines[out].dropped = true;
  }
  int y = 0;
  for (int i = 0; i < n; ++i) {
    if (lines[i].dropped) continue;
    if (gaps) y += lines[i].gap;
    lines[i].top = static_cast<int16_t>(y);
    y += lines[i].height[lines[i].step];
  }
  return y <= room;
}

}  // namespace cf::home::fit
