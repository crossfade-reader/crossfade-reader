#pragma once

// The CrossFade component set, drawn to the mock-ups' measurements (480 x 800, CSS px = panel px):
// top bar, back link + large title, section label, value / switch / chevron rows, list row with subtitle,
// segmented control, card, level bar, page footer and the now-playing bar. Each takes the y of its box and
// draws inside 28 px side padding (the top bar and the Home screen use 32).
//
// Screen size: the mock-ups are the Picco's 480 x 800; other readers report another size (552 x 768, 540 x 960).
// Pages take it from screenW() / screenH(): content keeps the mock-ups' offsets from the top and left edges,
// widths run to the right edge less the same padding, and what sits on the bottom edge (page footer, now-playing
// bar) is placed from screenH(). At 480 x 800 every position is the mock-ups' own.
//
// Touch: the screens keep a HitTable of what they drew (written on the render task under the render lock, read
// on the main task under RenderLock), so a tap goes to exactly what is on the panel.
//
// Right to left (cf::rtl(): Hebrew, Arabic, Persian) these components and the pages built on them are mirrored
// (CfGeometry.h): text keeps to the right edge, a row's label is on the right and its value, switch or chevron on
// the left (the chevron pointing left), and the back link sits at the top right, pointing right. Not mirrored: the
// top bar, the now-playing bar, the way a bar or slider fills, and what the pages keep as it is (players, games,
// the calculator's keys, the calendar's grid, the places of the Home tiles).

#include <cstdint>

#include "CfGeometry.h"
#include "CfGfx.h"
#include "CfScale.h"

class GfxRenderer;

namespace cf::ui {

// The screen as the renderer reports it, in the orientation it draws in (portrait for these pages).
int screenW();
int screenH();
// Home's scale on this screen (CfScale.h): 1 on the Picco's 480 x 800.
inline Scale homeScale() { return scaleFor(screenW(), screenH()); }

constexpr int kSide = 28;        // page content inset
constexpr int kStatusSide = 32;  // top bar and Home inset
constexpr int kStatusH = 30;     // top bar band
constexpr int kBackTop = 36;     // the back link's 44 px row under the top bar
constexpr int kBackH = 44;
constexpr int kNowPlayingH = 66;  // 2 px rule, then 64 px
constexpr int kFooterH = 54;      // "1 of 2" footer: 2 px rule, then 52 px

// The right edge of page content (452 on the Picco).
inline int contentRight() { return screenW() - kSide; }
// Page content width between the side paddings (424 on the Picco).
inline int contentW() { return screenW() - 2 * kSide; }
// The now-playing bar on the bottom edge (734 on the Picco): 2 px rule, then 64 px.
inline int nowPlayingTop() { return screenH() - kNowPlayingH; }
// The "1 of 2" footer on the bottom edge (746 on the Picco): 2 px rule, then 52 px.
inline int footerTop() { return screenH() - kFooterH; }

// Right to left, for a page drawn by hand: positions as for left to right, passed through these. They mirror about
// the screen, or while a MirrorSpan is alive, about its box (a Home tile stays in its place and mirrors inside).
class MirrorSpan {
 public:
  MirrorSpan(int x, int w);
  ~MirrorSpan();
  MirrorSpan(const MirrorSpan&) = delete;
  MirrorSpan& operator=(const MirrorSpan&) = delete;
  // The span now: x and width (the screen when no MirrorSpan is alive).
  static int x();
  static int w();

 private:
  int prevX_, prevW_;
};
// The page x of a box that the left-to-right layout puts at x, w wide.
inline int mx(const int x, const int w) { return mirrorIn(x, w, MirrorSpan::x(), MirrorSpan::w(), rtl()); }
// Text that starts at x in the left-to-right layout; right to left it ends at the mirrored x (screenW() - x).
// maxW as text(). Returns the advance.
int textFrom(const GfxRenderer& r, const Face& f, int x, int base, const char* s, uint8_t level = kInk, int maxW = 0);
// Text that ends at xRight in the left-to-right layout; right to left it starts at screenW() - xRight.
int textTo(const GfxRenderer& r, const Face& f, int xRight, int base, const char* s, uint8_t level = kInk,
           int maxW = 0);
// Text at the start of a box that stays where it is (a Home tile): at x, or right to left ending at x + w.
int textStart(const GfxRenderer& r, const Face& f, int x, int w, int base, const char* s, uint8_t level = kInk,
              int maxW = 0);
// The forward chevron (a row's "›") and the back chevron in their 10 x 16 box at x, mirrored with it: right to
// left the forward one points left and the back one right.
void chevronNext(const GfxRenderer& r, int x, int y, uint8_t level = kInk);
void chevronBack(const GfxRenderer& r, int x, int y, uint8_t level = kInk);
// The back link's tap area (HeaderBackTapTarget): the box at x..x+w of the left-to-right layout, mirrored.
void backTarget(int x, int y, int w, int h);

// The battery percentage and clock as the firmware's headers show them (the clock only with Settings > General >
// Show clock in top bar and a clock chip; the percentage unless Hide battery % says Always).
void statusBar(const GfxRenderer& r, int y0 = 0);

// "‹ backLabel" (15 px, grey) on a 44 px row at `top`, then the 34 px title. Registers the back link as the
// header back target (a tap on it is Back). Returns the y under the title's line box. titleMaxW > 0 keeps the title
// clear of buttons beside it (else it may take the content width).
int pageHeader(const GfxRenderer& r, int top, const char* backLabel, const char* title, int titleMaxW = 0);

// "‹ label" alone, in ink at x, on a row of height h at `top` (the Home pages: R2-Weather-Page, R2-Horoscope-Page).
// Registers it as the header back target, as pageHeader does.
void backLink(const GfxRenderer& r, int x, int top, int h, const char* label);

// Uppercase grey label; padTop / padBottom as the mock-ups' padding. Returns the y after it. maxLines > 1: a label
// wider than the content wraps to that many lines (a page that lays out from the y returned, with the height for it).
int sectionLabel(const GfxRenderer& r, int y, int padTop, int padBottom, const char* text, int maxLines = 1);
// The height sectionLabel() takes with these arguments.
int sectionLabelHeight(const GfxRenderer& r, int padTop, int padBottom, const char* text, int maxLines = 1);

// How a row reads. Quiet: a status line in a row's place ("Looking…", "None found"): its label and chevron at
// kGrey (small text comes out black without the panel's greys). Off: a control that is there but cannot be used
// now: drawn as usual, then veiled (veil() in CfGfx.h), the rule along its bottom left as it is; the caller adds
// no tap target for it. A control drawn by hand gets the same look the same way: drawn in ink, then veiled.
enum class RowLook : uint8_t { Normal, Quiet, Off };

// Rows grow with their text (6m): a label wraps to kLabelLines lines and a grey subtitle (or note) under it to
// kSubtitleLines, each line ending with "…" only when the text runs past the last one; a value, switch or chevron
// keeps its own column at the end. A row is its text's height plus kRowPadV above and below, never less than
// rowHeight(). The *Height() calls take the draw call's arguments and give the height it needs.
constexpr int kRowPadV = 12;
constexpr int kLabelLines = 2;
constexpr int kSubtitleLines = 3;
constexpr int kSubtitleGap = 2;
// A one-line row at the chosen text size (the row label's line box and the pads; 50 at the least).
int rowHeight();
// A label in face lf over a subtitle (note face) and a note (small face), wrapped to maxW: its height, and the same
// drawn at x (the left-to-right layout: mirrored, each line against the start edge) centred in a box of height h at
// y. maxLines > 0 holds every part to that many lines. textBlock returns the block's height.
int textBlockHeight(const GfxRenderer& r, const Face& lf, const char* label, const char* subtitle, int maxW,
                    const char* note = nullptr, int maxLines = 0);
int textBlock(const GfxRenderer& r, int x, int y, int h, const Face& lf, const char* label, const char* subtitle,
              int maxW, uint8_t ink = kInk, const char* note = nullptr, int maxLines = 0);
int valueRowHeight(const GfxRenderer& r, const char* label, const char* value);
int switchRowHeight(const GfxRenderer& r, const char* label, const char* subtitle);
int chevronRowHeight(const GfxRenderer& r, const char* label, const char* subtitle);
int listRowHeight(const GfxRenderer& r, const char* title, const char* subtitle, bool chevron,
                  const char* note = nullptr);

// Rows at x = kSide .. contentRight(), height h, a light 1 px rule along the bottom when separator.
void valueRow(const GfxRenderer& r, int y, int h, const char* label, const char* value, bool separator,
              RowLook look = RowLook::Normal);
void switchRow(const GfxRenderer& r, int y, int h, const char* label, const char* subtitle, bool on, bool separator,
               RowLook look = RowLook::Normal);
void chevronRow(const GfxRenderer& r, int y, int h, const char* label, const char* subtitle, bool separator,
                RowLook look = RowLook::Normal);
// The row title face over a grey subtitle (and a smaller note under it), chevron (More, Settings).
void listRow(const GfxRenderer& r, int y, int h, const char* title, const char* subtitle, bool chevron,
             bool separator, RowLook look = RowLook::Normal, const char* note = nullptr);
// Label + a level bar with its percentage (Settings > Display > Light). Returns the bar's x range in barX/barW.
// Right to left the label is at the right and the percentage at the left; the bar still fills from its left end.
void levelRow(const GfxRenderer& r, int y, int h, const char* label, int percent, bool separator, int& barX,
              int& barW);

// The 44 x 24 square switch. Right to left it is mirrored (switchKnobX in CfGeometry.h): on, the knob is at the left.
void switchBox(const GfxRenderer& r, int x, int y, bool on);
// A bordered row of n segments; the selected one is black with white text. A label too long for its segment is
// shortened with "…", the selected one too. Fills segX (n + 1 edges, left to right)
// when given. Right to left the first option is at the right end unless mirror is false (the games keep theirs);
// segmentSpan() gives where option i was drawn.
void segmented(const GfxRenderer& r, int x, int y, int w, int h, const char* const* labels, int n, int selected,
               const Face& f, int* segX = nullptr, bool dividers = false, bool mirror = true);
// Option i of a segmented() control (mirrored) as drawn: its x and width from the edges it filled.
inline void segmentSpan(const int* segX, const int n, const int i, int& x, int& w) {
  const int slot = segmentSlot(i, n, rtl());
  x = segX[slot];
  w = segX[slot + 1] - segX[slot];
}
// A 2 px bordered bar with the first percent filled.
void bar(const GfxRenderer& r, int x, int y, int w, int h, int percent);
// A bordered button with centred text; buttonHeight() is the card and dialog buttons' height at the chosen text
// size (48 at the least). A label too wide for one line is shortened with "…", unless the button is as tall as
// buttonHeight(r, w, label) gives for it: then it takes two lines (the dialog card's buttons).
int buttonHeight();
int buttonHeight(const GfxRenderer& r, int w, const char* label);
void button(const GfxRenderer& r, int x, int y, int w, int h, const char* label, bool inverted = false);

// Card: 2 px border at x = kSide, width contentW(). Title (20 px bold) with a right status, a grey note,
// and an optional full-width button. Returns the card's height; button rect in btnY (0 when none).
// statusBelow: the status on a line of its own under the title (the About card: the name is never shortened for
// the version, and a long development version steps down a size rather than lose its end).
// brandMark: the CrossFade mark (the S-curve in its grey steps) at the left of the title's row, the title after it
// (the About card only), "CrossFade" fading like the wordmark (CfUi.cpp CF_ABOUT_FADE). The status and note keep the
// card's left margin, under the mark. Right to left that title row and its status stay so (a logo is not mirrored).
// dim: the disabled look of the rows (their dim): border, title and status in grey.
// 6q: a title and status that do not fit one line each take lines of their own and wrap, never cut.
// reservedNoteH: with no note, room of that height under the title for the caller's own lines; noteTopOut: where
// they start (the earbud card's sides and reasons).
int card(const GfxRenderer& r, int y, const char* title, const char* status, const char* note, const char* buttonLabel,
         int& btnY, bool measureOnly = false, bool statusBelow = false, bool brandMark = false, bool dim = false,
         int reservedNoteH = 0, int* noteTopOut = nullptr);
// The card's button as drawn, from the btnY card() gave (the keys' ring goes around it).
inline int cardButtonX() { return kSide + 2 + 18; }
inline int cardButtonW() { return contentW() - 4 - 36; }

// "1 of 2" footer with a "next" link. pageIndex is 0-based.
void pageFooter(const GfxRenderer& r, int pageIndex, int pageCount, const char* nextLabel);

// The now-playing bar at nowPlayingTop(): an X (48 x 48 at x 20) that stops what plays and closes the bar,
// "title · artist", and a pause / play button (48 x 48, 20 px in from the right edge: x 412 on the Picco).
void nowPlayingBar(const GfxRenderer& r, const char* title, const char* artist, bool playing);
constexpr int kNowPlayingCloseX = 20;  // the X at the left (48 x 48, same row as the button): stops what plays
constexpr int kNowPlayingTextX = 76;
inline int nowPlayingButtonX() { return screenW() - 68; }   // 412 on the Picco
inline int nowPlayingButtonY() { return nowPlayingTop() + 10; }  // 744 on the Picco

}  // namespace cf::ui
