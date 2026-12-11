#pragma once

// Drawing shared by the calendar's two pages, to the approved mock-ups (Cal-Page, Cal-Settings): 32 px side
// insets, a black back link, the 33 px title with an optional bordered button at its right, 1 px black row rules.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfUi.h"

class GfxRenderer;

namespace cf::calendar::draw {

constexpr int kLeft = ui::kStatusSide;  // 32
// The right edge and the width between, from the screen (448 and 416 on the Picco).
inline int right() { return ui::screenW() - ui::kStatusSide; }
inline int width() { return right() - kLeft; }

// The mock-ups' 15 px semibold capitals, letter-spaced (strip weekdays, day headings, calendar tags).
Face smallCaps();
// Upper-cases s for smallCaps(), with each space doubled: at that size and letter-spacing a single space reads as
// no gap at all on the 1-bit panel.
void caps(const char* s, char* out, int cap);

// The back link (a Back target), the title, and at the title's right a bordered button when `button` is given
// (drawn black when pressed; its rect goes to `hits` under buttonId). Returns the y under the title row.
int header(const GfxRenderer& r, const char* backLabel, const char* title, const char* button, bool pressed,
           ui::HitTable* hits, int buttonId);

// A 1 px black rule across the content width.
void rule(const GfxRenderer& r, int y, int thickness = 1);

// The baseline that centres face f in a box of height h at y.
int centred(const Face& f, int y, int h);

}  // namespace cf::calendar::draw

#endif  // CROSSFADE_AUDIO
