#pragma once

// The CrossFade pictures that are not text: the solid signs on Home's section tiles, the line-drawn weather
// symbols, the Moon's disc, the twelve star-sign symbols and the small marks of the settings rows (up, down,
// remove, tick). Each is drawn from shapes on its own square (the mock-ups' SVG view boxes), so one definition
// serves every size. Black on white only: none of them uses grey.

#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "CfGlyphsLine.h"
#include "crossfade/cosmos/CosmosData.h"

class GfxRenderer;

namespace cf::glyph {

// --- Section signs (solid; R2-Home-Weather.dc.html) --------------------------------------------------------------
// Books, Music, Audiobooks and Podcasts are the signs of audio/BlankArt.h; More is three rounded squares and a
// circle; Settings is a gear (ring, twelve teeth, hub, three spokes).
enum class Section : uint8_t { Books, Music, Audiobooks, Podcasts, More, Settings };
// In the size x size box at (x, y).
void section(const GfxRenderer& r, Section s, int x, int y, int size);

// --- Weather symbols (line-drawn, 24 to 64 px) ---------------------------------------------------------------------
enum class Wx : uint8_t { Sun, PartlyCloudy, Cloud, Rain, Storm, Snow, Fog, ClearNight };
// The symbol for a condition; at night a clear sky is the crescent.
Wx wxFor(cosmos::Condition condition, bool night);
void weather(const GfxRenderer& r, Wx symbol, int x, int y, int size);
// Shorthand for the two above.
inline void weather(const GfxRenderer& r, const cosmos::Condition c, const bool night, const int x, const int y,
                    const int size) {
  weather(r, wxFor(c, night), x, y, size);
}

// --- The Moon's disc (R2-Moon.dc.html) -----------------------------------------------------------------------------
// The dark part black, the lit part white inside a 2 px outline. litPercent 0..100; waxing: lit on the right.
void moonDisc(const GfxRenderer& r, int x, int y, int size, int litPercent, bool waxing);

// --- Star signs: 0 Aries ... 11 Pisces, line-drawn ---------------------------------------------------------------
void zodiac(const GfxRenderer& r, int sign, int x, int y, int size);

// --- A train line's mark (CfGlyphsLine.h says what; these draw it) ---------------------------------------------------
// White on black, h tall with its top left at (x, y): a disc with the subway's letter, or a bar with rounded ends
// holding a London line's name (full) or its three letters. The width it takes (0 for Shape::None).
int lineMarkWidth(const GfxRenderer& r, const LineMark& mark, int h, bool full);
void lineMark(const GfxRenderer& r, const LineMark& mark, int x, int y, int h, bool full);

// --- Small marks, centred on (cx, cy) ------------------------------------------------------------------------------
void arrowUp(const GfxRenderer& r, int cx, int cy);    // 16 x 16 chevron
void arrowDown(const GfxRenderer& r, int cx, int cy);  // 16 x 16 chevron
void cross(const GfxRenderer& r, int cx, int cy);      // 14 x 14
void tick(const GfxRenderer& r, int cx, int cy);       // 14 x 14

}  // namespace cf::glyph

#endif  // CROSSFADE_AUDIO
