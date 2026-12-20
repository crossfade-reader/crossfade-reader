#pragma once

// Cover pictures for the Home carousel, from the small thumbnails the firmware already caches on the SD card:
// a book's thumbnail BMP (Epub / Xtc, made at kBookThumbH tall) and the audio apps' cover thumbnails
// (audio::cover::thumbnail, kAlbumThumb square, dithered, built in PSRAM). Nothing large is decoded here: a
// thumbnail BMP is read row by row into a 2-bit buffer in PSRAM (13 KB for a 232 px square) and drawn from there,
// flat in the centre slot or projected onto the angled side faces.

#include <cstdint>
#include <string>

#include "crossfade/recent/RecentItems.h"

class GfxRenderer;

namespace cf::home {

constexpr int kAlbumThumb = 232;  // the centre slot is 232 x 232 (on a larger screen's Home: scaled, CfScale.h)
constexpr int kBookThumbH = 212;  // a book stands 212 tall in it (the mock-up's 148 x 212)
constexpr int kBookThumbW = 148;
// A book's height in a centre slot of `slot` px (212 in the Picco's 232).
constexpr int bookThumbH(const int slot) { return kBookThumbH * slot / kAlbumThumb; }

struct Thumb {
  int w = 0;
  int h = 0;
  uint8_t* px = nullptr;  // 2 bpp, rows top-down, (w + 3) / 4 bytes each; 0 = black .. 3 = white
  void release();
  bool valid() const { return px != nullptr; }
  // 0..3 at (x, y), white outside.
  uint8_t at(int x, int y) const;
};

// Reads a thumbnail BMP into t (PSRAM). False when the file is missing or unreadable.
bool loadThumb(const char* path, Thumb& t);

// The thumbnail file for an item at the size of a centre slot `slot` px square, if it is already on the card (no
// work). False: none yet.
bool thumbPath(const recent::Item& item, char* out, int cap, int slot = kAlbumThumb);
// Makes the thumbnail for an item at that size (slow: up to a second for a book; an audio cover may be put off while
// sound plays). Main task only. False when there is no picture.
bool makeThumb(const recent::Item& item, int slot = kAlbumThumb);
// The audio cover maker put this one off (the audio ring was low): try again later.
bool thumbPutOff();

// A book's own cover as the firmware caches it (Epub / Xtc thumb_<h>.bmp under /.crosspoint), `h` px tall: the
// file's path (made or not; "" for a format without covers), and making it (slow: up to a second; main task only).
// The Library uses these for its rows and grid.
std::string bookThumbPath(const std::string& bookPath, int h);
bool makeBookThumb(const std::string& bookPath, int h);

// Centre slot (x, y, size x size): album art fills it; a book stands upright, centred, never cropped. A missing
// picture draws the placeholder (a black card with the title and subtitle, as the mock-up's book).
void drawCentre(const GfxRenderer& r, const Thumb& t, const recent::Item& item, int x, int y, int size);
// The box drawCentre() covers in the slot (the keys' ring goes around it).
void centreBox(const Thumb& t, const recent::Item& item, int x, int y, int size, int& bx, int& by, int& bw, int& bh);

// The item's picture fitted inside the box (x, y, w, h), centred, never cropped; without a picture, the grey tile
// with its sign. For the Tiles theme's Continue block.
void drawFit(const GfxRenderer& r, const Thumb& t, const recent::Item& item, int x, int y, int w, int h);
// The same for a book (the Library's rows and grid).
// A book's cover (or the book sign on grey) fitted in w x h. onPaper: the box is known to be untouched white paper
// (a list or grid drawn on a cleared page), so the picture's white pixels are not written at all.
void drawBookFit(const GfxRenderer& r, const Thumb& t, int x, int y, int w, int h, bool onPaper = false);
// 6i: a thumbnail made smaller to fit maxW x maxH (the Library's list shows the grid's cover file shrunk, so each
// book has one cover file). Averaged, so a 1-bit cover comes out in the four levels. False: no memory, t unchanged.
bool shrinkThumb(Thumb& t, int maxW, int maxH);
// 6i: marks a book as having no usable cover at that size (an empty file where the thumbnail would be), so it is not
// tried again on every visit. False when the file could not be written.
bool markNoBookThumb(const std::string& bookPath, int h);

// One angled side face. side -1 = left stack, +1 = right; depth 0 = next to the centre .. 2 = farthest.
// carouselH: the carousel's height, the centre slot's size (232 on the Picco; the faces scale with it).
// placeholderLevel: the grey of a face without a picture.
void drawSide(const GfxRenderer& r, const Thumb& t, bool book, int side, int depth, int carouselTop, int carouselH,
              uint8_t placeholderLevel);
// The screen x range a side stack covers (for taps), beside a centre slot carouselH wide.
void sideBounds(int side, int carouselH, int& x0, int& x1);

}  // namespace cf::home
