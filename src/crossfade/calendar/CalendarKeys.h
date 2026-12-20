#pragma once

// The calendar page worked with the keys alone (8a, a reader without a touchscreen; CalendarActivity.h): which of its
// targets the ring stops on and in what order. Pure, host-tested (test/crossfade_ui).
//
// The page's targets are the Update button and the seven days of this week's strip (a tap on a day starts the agenda
// at it). Up/Down walk the ring one stop a press: Update, then the days from today to Sunday in their order; a press at
// the end goes round, a held key stops there. The strip's days before today do nothing (a tap there neither): the
// ring passes over them. Left/Right turn the agenda's pages; Confirm does what a tap on the ringed target does.

#include <cstdint>

#include "crossfade/ui/CfFocus.h"

namespace cf::calendar::keys {

constexpr int16_t kHitUpdate = 1;
constexpr int16_t kHitDay = 2;  // value: days after today (the strip's days before today are negative)

inline bool skip(const ui::Hit& hit, const void* /*ctx*/) { return hit.id == kHitDay && hit.value < 0; }

// The walk's order: Update first, then the days by date. The strip is drawn Monday first on every screen (it is not
// mirrored right to left), so the order is the days', not the screen's.
inline int rank(const ui::Hit& hit, const void* /*ctx*/) { return hit.id == kHitDay ? 1 + hit.value : 0; }

// The day the ring starts on: the day the page opens at (days after today) where the strip shows it, else today.
// weekday: today's, Monday 0.
constexpr int startDay(const int day, const int weekday) { return day > 0 && day <= 6 - weekday ? day : 0; }

// Up (down false) or Down from target `from`: the index of the target the ring goes to, -1 when it stays (a held key
// at the end). From outside the table: the first target.
inline int walk(const ui::HitTable& hits, const int from, const bool down, const bool repeat, const bool rtl) {
  return ui::walkStep(hits, from, down ? 1 : -1, !repeat, rtl, rank, nullptr, skip, nullptr);
}

}  // namespace cf::calendar::keys
