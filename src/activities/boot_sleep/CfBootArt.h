#pragma once

// The CrossFade logo, centred a little above the middle of the screen: the mark (S-curve) over the wordmark, in
// the approved grey steps. The boot screen and the default sleep screen of the CrossFade builds. The pictures are
// images/CrossFadeBoot.h (scripts/gen_crossfade_boot_art.py; 2.2 KB of flash), stored as step numbers.

#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalDisplay.h>

class GfxRenderer;

namespace cf::boot {

// How the steps are shown.
//   Dither: black and white only, in the Home words' six steps (black, then 8, 7, 6, 5 and 4 ninths of ink in the
//     3 pixel pattern); F, a, d, e take the last four. One ordinary refresh.
//   GreyOnePass, GreyTwoPass: the panel's own two greys, with a checkerboard of two neighbouring tones for the
//     steps between (black, black/dark, dark, dark/light, light, light/white). One pass draws all four tones
//     together with the panel's picture waveform, and the next screen is then a full refresh; two passes draw
//     the logo black first and lighten it in a second pass. A panel without the mode asked for gets the other, or
//     the dither.
enum class Look : uint8_t { Dither, GreyOnePass, GreyTwoPass };

// The boot screen's look: the panel's greys in one pass, unless the build sets CF_BOOT_LOGO_LOOK to 0 (dither) or 2
// (two passes).
Look bootLook();
// The sleep screen's look: the boot screen's, unless the serial command CMD:GREY TWO was given since the start
// (for trying two passes on a device).
Look sleepLook();

// Clears the screen, draws the logo and one small line, and shows it. The line is at the foot of the screen
// (atFoot) or under the wordmark. dark: white on black, the fade running to dark.
void show(const GfxRenderer& renderer, Look look, bool dark, const char* line, bool atFoot,
          HalDisplay::RefreshMode refresh);

// A cold start keeps the boot screen up for at least this long from its paint (ActivityManager holds the first
// paint of the screen after it; the start-up itself is not held).
constexpr uint32_t kBootSplashMinMs = 2000;

}  // namespace cf::boot

#endif  // CROSSFADE_AUDIO
