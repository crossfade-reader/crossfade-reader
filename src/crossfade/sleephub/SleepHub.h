#pragma once

// The tiles sleep screen: the day, the date and a large clock; the book being read (or, while sound plays, what
// plays) and up to four small tiles (Tiles), or up to three tiles across the width with more in them (Wide); the
// CrossFade logo at the foot. The tiles are Weather, Calendar, Horoscope, Transit and Podcasts, from what each app
// has saved (nothing is fetched here); a tile with nothing to show is left out and the others take its room.
//
// Main task only: drawing reads the card (a book's place and cover thumbnail, the podcast index the first time) and,
// while nothing plays, may make the book's cover thumbnail once. Between draws only about 110 bytes are kept (what
// the last draw showed, the book's chapter name against its place); everything else is PSRAM for the one draw.

#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

class GfxRenderer;

namespace crossfade::sleephub {

enum class Layout : uint8_t { Tiles, Wide };

// Draws the whole sleep screen into the renderer's frame buffer. Does NOT refresh the display.
// playing: sound is playing now (Tiles layout: the lead tile shows it instead of the book).
// clock: false leaves the clock's digits out altogether (a reader that is not redrawn every minute, or a low
// battery: a clock that stops would be wrong); the day and the date keep their place and nothing else moves.
void draw(GfxRenderer& renderer, Layout layout, bool playing, bool clock);

// True when anything other than the clock's digits would differ from the last draw() (so the caller can pick a full
// clean refresh): the tiles' data, the battery, the date, the book or what plays. It works the screen out again
// with the last draw()'s layout, playing and clock; true before the first draw().
bool contentChangedSinceLastDraw();

}  // namespace crossfade::sleephub

#endif  // CROSSFADE_AUDIO
