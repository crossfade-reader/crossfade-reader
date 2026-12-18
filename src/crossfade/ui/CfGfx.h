#pragma once

// Low-level drawing for the CrossFade screens: text placed by the mock-ups' CSS line boxes, text and fills in the
// four greys (and, for the Home menu, the steps between), lines, and the few icons the screens use.
//
// Grey is ink density in sixteenths, drawn as a 4x4 ordered dither on the black-and-white frame the firmware's
// screens use (night mode inverts the whole frame at the output, so #555 shows as #aaa there, as Settings-Dark
// expects). kInk = #000, kGrey = #555, kLight = #aaa, 0 = #fff.

#include <cstdint>

#include "CfFonts.h"

class GfxRenderer;

// 1 (the default): greys are the panel's own two greys where it has them (a second, slower pass after each frame);
// 0: always the ordered dither. Night mode and panels without the overlay use the dither either way.
#ifndef CF_TRUE_GREYS
#define CF_TRUE_GREYS 1
#endif

namespace cf {

// How greys reach the panel. OnePass: the panel's absolute grey mode draws black, both greys and white together
// (no black flash of the grey parts; the default where the panel has it). TwoPass: the frame in black and white,
// then a pass that lightens the grey parts (they show black for a moment). Dither: no grey pass at all.
// For trying on a device: the serial command "CMD:GREY ONE|TWO|DITHER" switches it until the next restart.
// Dither is the default (owner, 5b on the Picco: the one-pass mode redraws the whole screen several times on every
// tap, the two-pass mode flashes the grey parts black; neither is usable for an interface). With the dither, text
// below the title sizes is drawn black instead of grey: dithered small text is fuzzy.
enum class GreyMode : uint8_t { OnePass, TwoPass, Dither };
void setGreyMode(GreyMode mode);
GreyMode greyMode();

// Hooks the grey overlay into the renderer (main.cpp, once).
void installGreys(GfxRenderer& renderer);
// Whether greys drawn now come out as the panel's own greys (else dithered).
bool trueGreys(const GfxRenderer& r);
// One pixel at an ink level: a true grey, or its place in the dither. With true greys the levels fall into four
// bands: 14 and up black, 8 to 13 dark grey (#555), 1 to 7 light grey (#aaa), 0 white.
void pixel(const GfxRenderer& r, int x, int y, uint8_t level);

constexpr uint8_t kInk = 16;
constexpr uint8_t kGrey = 11;   // #555
constexpr uint8_t kLight = 5;   // #aaa
constexpr uint8_t kPaper = 0;
// A second scale, in ninths, drawn with a 3 pixel pattern: ninths(1) .. ninths(8). It has eight greys where the
// 2 pixel pattern above has three, at a grain half as coarse again. For large shapes only (the Home words).
constexpr uint8_t kNinthsBase = 32;
constexpr uint8_t ninths(const int n) { return static_cast<uint8_t>(kNinthsBase + (n < 1 ? 1 : n > 8 ? 8 : n)); }
// 7a-23: a third scale, in eighths: the plain 4x4 pattern at 2n sixteenths, eighths(1) .. eighths(8), every level drawn
// as it is (the scale above snaps to the 2 pixel steps). The owner's pattern "F" for the Home words (Fade theme).
constexpr uint8_t kEighthsBase = 48;
constexpr uint8_t eighths(const int n) { return static_cast<uint8_t>(kEighthsBase + (n < 1 ? 1 : n > 8 ? 8 : n)); }

// Whether the dither inks the pixel at a level (the ninths scale included): the pattern itself, for pictures that
// are drawn pixel by pixel.
bool ditherInk(int x, int y, uint8_t level);

// Ink level for a CSS grey (0..255), e.g. 0x55 -> kGrey.
constexpr uint8_t inkFor(const int css) { return static_cast<uint8_t>((16 * (255 - css) + 127) / 255); }

// The UI language is written right to left (I18n::isRtl(): Hebrew, Arabic, Persian). Then a text that holds a
// right-to-left letter is set right to left as a whole, a Latin name or a number in it keeping its own order ("LE
// Audio" in an Arabic line comes first, at the right); a text without one keeps its own direction (a Latin title
// reads left to right). paragraph() then keeps each line to the right edge of its box. CfUi.h mirrors the pages.
bool rtl();
// Whether s is set right to left by that rule: the UI is right to left and s holds a right-to-left letter. Text drawn
// outside this file (the apps' canvas, src/apps/AppCanvas.cpp) asks it, so every screen follows one rule.
bool rtlText(const char* s);

// The baseline of `f` in a CSS line box starting at lineTop (line-height: normal; Inter's ascent is 0.969 em).
int baseline(const Face& f, int lineTop);
// Inter's line-height: normal for the face (1.21 em).
int lineBox(const Face& f);

// Text with its baseline at `base`. Returns the advance drawn. maxW > 0 shortens with "..." to fit.
int text(const GfxRenderer& r, const Face& f, int x, int base, const char* s, uint8_t level = kInk, int maxW = 0);
// Right-aligned at xRight / centred on cx.
int textRight(const GfxRenderer& r, const Face& f, int xRight, int base, const char* s, uint8_t level = kInk,
              int maxW = 0);
int textCenter(const GfxRenderer& r, const Face& f, int cx, int base, const char* s, uint8_t level = kInk,
               int maxW = 0);
// Text at an ink level, its dither counted from (ax, ay) instead of the screen, so a brand element keeps its pattern
// wherever it lands; drawn at that level at every size (text() draws small text black without true greys, a brand
// fade is never black). As text(): drawn black, then the pixels it inked that the dither does not keep are taken
// back; pixels black before it stay black. With true greys, or at kInk, the same as text().
int textAnchored(const GfxRenderer& r, const Face& f, int x, int base, const char* s, uint8_t level, int ax, int ay);
// White text on a black ground (selected segments, the On tile).
int textWhite(const GfxRenderer& r, const Face& f, int x, int base, const char* s);
// The same centred in the box x..x+w (from x + (w - width) / 2), shortened with "..." to maxW when it is wider.
int textWhiteIn(const GfxRenderer& r, const Face& f, int x, int w, int base, const char* s, int maxW);
int textWidth(const GfxRenderer& r, const Face& f, const char* s);
// Upper-cases ASCII into out (section labels).
void upper(const char* s, char* out, int cap);
// Word-wraps into at most maxLines lines of maxW and draws them from the first baseline down by step, each line at
// x, or right to left (rtl()) ending at x + maxW. Returns the lines drawn.
int paragraph(const GfxRenderer& r, const Face& f, int x, int base, int maxW, int step, const char* s, int maxLines,
              uint8_t level = kInk);

// paragraph() without the heap, for what is drawn row by row: the lines s takes wrapped to maxW (at most maxLines),
// and the same lines drawn from the first baseline down by step. Each line holds the most whole words that fit (a
// word wider than the line is split between letters); when s runs past the last line, that line ends with "…".
// Right to left as paragraph(), or with startEdge every line against the box's right edge (a row's label, whatever
// script it is in, as textFrom() places one line). Returns the lines (drawn).
int wrapLines(const GfxRenderer& r, const Face& f, const char* s, int maxW, int maxLines);
int wrapText(const GfxRenderer& r, const Face& f, int x, int base, int maxW, int step, const char* s, int maxLines,
             uint8_t level = kInk, bool startEdge = false);

// The disabled look for what is already drawn in a box: every other pixel goes back to paper (a checkerboard), so
// black text and lines read as grey. Small text drawn at kGrey comes out black (dithered it is fuzzy), which is
// right for notes but does not say "off"; this does. With the panel's own greys on it does nothing: there kGrey
// already is grey.
void veil(const GfxRenderer& r, int x, int y, int w, int h);

// Fills and lines at an ink level (ordered dither below kInk).
void fill(const GfxRenderer& r, int x, int y, int w, int h, uint8_t level);
void frame(const GfxRenderer& r, int x, int y, int w, int h, int t, uint8_t level = kInk);
// A 1 px rule in light grey (every other pixel), as the mock-ups' 1px #aaa row separators.
void hairline(const GfxRenderer& r, int x, int y, int w);
// A line of thickness t between two points (for icon strokes).
void stroke(const GfxRenderer& r, int x0, int y0, int x1, int y1, int t, bool black = true);

// A thin meter for a 0-100 value: a 1 px line across w with a 5 px bar over its first percent. y is the top of the
// 5 px box.
void meter(const GfxRenderer& r, int x, int y, int w, int percent);

// Icons, drawn in the mock-ups' boxes.
void chevronRight(const GfxRenderer& r, int x, int y, uint8_t level = kInk);  // 10 x 16
void chevronLeft(const GfxRenderer& r, int x, int y, uint8_t level = kInk);   // 10 x 16
void pauseIcon(const GfxRenderer& r, int x, int y, bool black = true);        // 22 x 22
void playIcon(const GfxRenderer& r, int x, int y, bool black = true);         // 22 x 22
// The quick panel's four: size x size (26 in the mock-up; the strokes keep their weight at other sizes).
void refreshIcon(const GfxRenderer& r, int x, int y, bool black, int size = 26);
void moonIcon(const GfxRenderer& r, int x, int y, bool black, int size = 26);
void sunIcon(const GfxRenderer& r, int x, int y, bool black, int size = 26);
void slidersIcon(const GfxRenderer& r, int x, int y, bool black, int size = 26);
void noteIcon(const GfxRenderer& r, int x, int y, int size, bool black);      // music note, size x size
void disc(const GfxRenderer& r, int cx, int cy, int radius, bool black);

}  // namespace cf
