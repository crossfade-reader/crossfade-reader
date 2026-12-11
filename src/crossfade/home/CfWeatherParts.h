#pragma once

// What the weather tile, the weather page and the Index masthead share: how a time of day, an hour and a weekday
// are written, whether it is night at the weather place, and the strip of the next six hours.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstddef>
#include <cstdint>

#include "crossfade/cosmos/CosmosData.h"

class GfxRenderer;

namespace cf::home::wx {

// "6:12" from local minutes after midnight; with the 12-hour clock and suffix, "6:12 am".
void clockText(int minutes, bool suffix, char* out, size_t cap);
// An hour of the day as a column head: "6 pm", or "18:00" with the 24-hour clock.
void hourText(int hour, char* out, size_t cap);
// The local time of day of a UTC time at a place utcOffset seconds from UTC ("17:16"); "" when the time is unknown.
void timeOfDay(uint32_t utc, int32_t utcOffset, char* out, size_t cap);
// Seconds the device's own clock is ahead of UTC now (its time zone); false without a clock.
bool deviceOffset(int32_t& seconds);
// "Thu".
const char* weekdayShort(int weekday);
// "4 Dec" from a UTC time.
void dayMonth(uint32_t utc, char* out, size_t cap);
// After sunset or before sunrise. False when either is unknown.
bool night(int minuteOfDay, const cosmos::Sun& sun);
// At the time the weather was fetched.
bool nightThen(const cosmos::Weather& w, const cosmos::Sun& sun);

// The next hours (up to six) in equal columns across w: the hour, its symbol, the temperature, the chance of rain.
// Returns the strip's height.
int hours(const GfxRenderer& r, int x, int y, int w, const cosmos::Weather& weather, const cosmos::Sun& sun);
int hoursHeight();

// Short texts spread across w with equal space between (the first at x, the last ending at x + w); `strong` is
// drawn in the semibold cut. One text alone sits at x. Texts never overlap: at least two spaces apart, a size
// smaller if that is what it takes, else the ones before `strong` leave from the end (wxpages::spreadKeep).
void spread(const GfxRenderer& r, int x, int base, int w, const char* const* items, int n, int strong = -1);

}  // namespace cf::home::wx

#endif  // CROSSFADE_AUDIO
