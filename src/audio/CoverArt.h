#pragma once

#include <cstddef>

#include "BookLibrary.h"

// Cover thumbnails for the audio screens: the book's or song's picture (in the
// file's tags, or cover.jpg beside it), dithered to black and white at the
// size a screen draws it, and cached in /.crosspoint/audio-covers so it is
// made only once (making one takes up to a second).
namespace audio::cover {

// The cached thumbnail's path for `ref` at `size` x `size` pixels. With
// create false it only answers whether the file is already there; with create
// true it makes it when missing. False: no picture (draw a placeholder).
// c.9.9: a picture in the tags that cannot be made falls back to the song's folder image (folderImage()); when
// nothing can be shown, one log line names each file tried and why it was refused. A lack of memory is not
// remembered as a failure (tried again the next time the screen opens).
// c.9.10.2: while sound plays from the card, making one waits for the audio ring before every step that writes to
// the card (audio::CoverGate); the thumbnail is built in memory and written at the end, not row by row. When the ring
// does not refill in time the cover is put off: false, no failure mark, wasPutOff() true until the next call. A
// radio station plays from memory: no wait then.
// minInternal: the internal RAM that must be free to try (0: the usual 20 KB). 7a-2, station logos: made beside
// Wi-Fi and the earbud link, where under 12 KB is free and the decoders work from PSRAM. 7a-15: they did not (the
// JPEG converter still asked for 12 KB); now a logo, Find's pictures and the podcasts' covers made with under 20 KB
// free have every allocation of their decoder in PSRAM and keep 8 KB (or minInternal) of internal RAM free. 7a-16:
// so do the covers of the Library's Find (/.crosspoint/book-find/), fitted whole as the logos are.
bool thumbnail(const CoverRef& ref, int size, char* outPath, size_t cap, bool create, size_t minInternal = 0);
bool wasPutOff();
// 7a-20: covers beside the sound. While it plays, one cover step at a time (a picture fetched, a thumbnail made),
// kPlayingGapMs from the end of one to the start of the next, and none within kStrainQuietMs of a strain of the sound
// (AudioEngine.h sinceStrainMs(): a slow decode chunk, late earbud frames). Covers simply come slower: audio wins.
// With nothing playing: no pace. pacedNow(): a step may start now (the first refusal after a strain is logged).
// stepDone(): one ended, what it was and how long it took (logged while sound plays: where a cover's time goes).
// 7a-21: the rule is radio/RadioHandoff.h coverMayGo(): the spacing only beside sound from the card (beside a station
// the borrow's own rule paces the list's covers); pageCover: the picture of the page tapped, never spaced.
bool pacedNow(bool pageCover = false);
void stepDone(const char* what, uint32_t ms);
// The audio ring allows card work now (always, when no sound plays from the card). ringMs / needMs: for a log line.
bool cardWorkAllowed(uint32_t* ringMs = nullptr, uint32_t* needMs = nullptr);

// c.9.9: the picture file in an audio file's folder, any case: cover.*, folder.*, front.*, AlbumArt* (its Large one
// first), one named after the folder, then the first other .jpg / .jpeg / .png. macOS "._" files are skipped.
// False: none.
bool folderImage(const char* audioPath, CoverRef& out);

// 5k: why no cover can be shown for `ref` now, in a few words: "no embedded picture and no folder image found",
// what the picture was refused for when it was tried (too large, unsupported format, decode failed), "out of
// memory…", or "not made yet" while it is still to be made.
void whyNone(const CoverRef& ref, char* out, size_t cap);
// One log line saying so, once per item: "cover: none shown on the sleep screen for a .mp3 item: <why>". screen:
// "sleep" or "player". trackPath: only its extension is logged.
void logNone(const char* screen, const CoverRef& ref, const char* trackPath);

}  // namespace audio::cover
