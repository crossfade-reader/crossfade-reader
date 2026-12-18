#pragma once

/**
 * The screen shown while the device sleeps with sound on (designs A-Sleep, dark, and Sleep-Light, light): the cover
 * across the width, the title large and left-aligned, the artist and album (music), the chapter and author
 * (audiobooks), the show and date (podcasts) or the song, its artist and the station (radio), and a foot line with
 * the output, the volume and "Press power to wake". The top line says "Now playing", or carries a solid "Paused" tag;
 * music shows its shuffle and repeat signs at the top right only when they are on (repeat one with a small 1),
 * audiobooks, podcasts and radio say what they are.
 * Dark or light follows the night-mode setting. Drawn straight into the renderer's buffer (portrait).
 */

#include <GfxRenderer.h>

#include <cstdint>

#include "audio/AudioPlayer.h"
#include "audio/ListenRules.h"

namespace apps::audioui {

constexpr int kSleepCover = 408;  // drawn and made at this size

// What the screen shows of `np`, for audio::rules::sleepRedraw().
audio::rules::SleepFace sleepFace(const audio::NowPlaying& np, bool dark, bool earbuds);
// Clears and draws the whole screen (no refresh). coverPending: the cover is not on the card yet but is being made:
// an empty frame keeps its place. True when the cover was drawn.
bool drawSleepScreen(GfxRenderer& r, const audio::NowPlaying& np, bool dark, bool earbuds, bool coverPending);

}  // namespace apps::audioui
