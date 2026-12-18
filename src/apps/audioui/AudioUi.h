#pragma once

/**
 * Drawing pieces shared by the audio apps: icons drawn from 24-unit shapes, round and rectangular
 * buttons, progress pills, the solid volume bar and card, dithered fills, cover
 * thumbnails and time formats. Black and white only; lines at least 2 px.
 */

#include <Controls.h>
#include <EpdFontFamily.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "apps/AppCanvas.h"
#include "audio/BlankArt.h"
#include "audio/BookLibrary.h"
#include "audio/ListenRules.h"

namespace audio {
struct NowPlaying;
}

namespace apps::audioui {

enum class Icon : uint8_t {
  Play,
  Pause,
  PlayPause,
  Prev,  // previous song: bar + two triangles
  Next,
  PrevChapter,  // bar + one triangle
  NextChapter,
  Back30,  // round arrow with "30"
  Fwd30,
  ChevronLeft,
  ChevronRight,
  Shuffle,
  Repeat,
  Speaker,
  Headphones,
  Note,
  Person,
  Album,
  Playlist,
  Gear,
  Moon,  // the sleep timer: a crescent
};

// Fonts (fixed faces: the audio screens follow the mock-ups, not UI Font Size).
struct Face {
  int id;
  EpdFontFamily::Style style;
};
Face serifTitle();  // Literata 20 semibold: screen titles, big numbers
Face serifLarge();  // Literata 14 bold: book titles on Now playing
Face serifRow();    // Literata 13 bold: list rows
Face serifRowRegular();
Face serifItalic();  // Literata 12 italic: authors
Face serifSmall();   // Literata 11
Face sansLarge();    // Atkinson 16 bold
Face sansBody();     // Atkinson 14
Face sansBodyBold();
Face sansSmall();  // Atkinson 12
Face sansTiny();   // Atkinson 10
Face label();      // Atkinson 10 bold, drawn in capitals with spacing
Face sansMini();   // Atkinson 8

// Text with its top at y. Returns the width drawn. maxW > 0 truncates with "...".
int text(AppCanvas& d, Face f, int x, int y, const char* s, int maxW = 0, bool black = true);
// Right-aligned at xRight / centred on cx.
int textRight(AppCanvas& d, Face f, int xRight, int y, const char* s, bool black = true);
int textCenter(AppCanvas& d, Face f, int cx, int y, const char* s, int maxW = 0, bool black = true);
// The uppercase spaced label style ("CONTINUE", "THIS CHAPTER"). A text set right to left (cf::rtlText: Hebrew,
// Arabic) is drawn whole, its letters not spaced (Arabic's are joined, and neither script has capitals).
int labelText(AppCanvas& d, int x, int y, const char* s, bool black = true, int maxW = 0);
// The width labelText() draws s in.
int labelWidth(AppCanvas& d, const char* s);

// Right to left (cf::rtl(); the CrossFade pages' rule, CfUi.h). The audio apps' own full-screen lists (Audiobooks,
// Podcasts) are laid out left to right and mirrored with these: text keeps to the right edge, a row's cover and
// text are at the right and its button or badge at the left, the back link at the top right. The players, their
// controls and bars and the wheel stay; there a text sits by its own direction (textOwn).
// The canvas x of a box the left-to-right layout puts at x, w wide.
int mirrorX(const AppCanvas& d, int x, int w);
// Text that starts at x in the left-to-right layout (maxW as text()); right to left it ends at the mirrored x.
int textFrom(AppCanvas& d, Face f, int x, int y, const char* s, int maxW = 0, bool black = true);
// Text that ends at xRight in the left-to-right layout; right to left it starts at the mirrored xRight.
int textTo(AppCanvas& d, Face f, int xRight, int y, const char* s, bool black = true);
// Text in a box x..x+w that keeps its place (a player's lines beside the cover): a text set right to left
// (cf::rtlText) ends at x + w, any other starts at x. Shortened with "..." to w (a left-to-right text to maxW when
// given: the players' lines keep the width they always had).
int textOwn(AppCanvas& d, Face f, int x, int w, int y, const char* s, bool black = true, int maxW = 0);
int lineHeight(AppCanvas& d, Face f);
// A compact line advance for stacked single lines: the face's ascender plus
// room for descenders (the faces' line heights are generous).
int lineStep(AppCanvas& d, Face f);
int textWidth(AppCanvas& d, Face f, const char* s);
// Text shortened with "..." to fit maxW, into out.
void fit(AppCanvas& d, Face f, const char* s, int maxW, char* out, size_t cap);
// Text wrapped to at most maxLines lines of width w; what does not fit ends the last line with "…". (Podcasts' open
// row first; 7a-14 here, for Find too.)
std::vector<std::string> wrapCut(AppCanvas& d, Face f, const char* s, int w, int maxLines);

void icon(AppCanvas& d, Icon which, int x, int y, int size, bool black = true);
// A ring button (3 px), optionally inverted (black disc) or focused (extra ring).
void circle(AppCanvas& d, int x, int y, int diam, bool inverted, bool focus = false, bool whiteRing = false);
// Rounded rectangle button, 2.5 px border.
void button(AppCanvas& d, int x, int y, int w, int h, bool inverted, bool focus = false, int radius = 10);
// A pill progress bar (percent 0..1000 for precision).
void pill(AppCanvas& d, int x, int y, int w, int h, int permille, bool black = true);
// The volume: one continuous bar, a thin (2 px) rounded outline with the
// first `percent` of it solid. 1-bit, no dither.
void volumeBar(AppCanvas& d, int x, int y, int w, int h, int percent, bool black = true);
// The card a side-button press shows for a moment (speaker, "Volume", the
// percentage and the bar), centred on cx with its top at y. Returns its height.
constexpr int kVolumeCardW = 360;
constexpr int kVolumeCardH = 104;
void volumeCard(AppCanvas& d, int cx, int y, int percent);
// How long the volume card stays up after the last press.
constexpr unsigned long kVolumeCardMs = 1500;
void thickRect(AppCanvas& d, int x, int y, int w, int h, int t, bool black = true);
void thickRoundRect(AppCanvas& d, int x, int y, int w, int h, int r, int t, bool black = true);
void thickLine(AppCanvas& d, int x0, int y0, int x1, int y1, int t, bool black = true);
void ring(AppCanvas& d, int cx, int cy, int r, int t, bool black = true);
// Ordered-dither fills: level 1 (25 %), 2 (50 %), 3 (75 %).
void dither(AppCanvas& d, int x, int y, int w, int h, int level);
// The Find pages' signs, each in a size x size box (2 px lines, as the interface's; shared by Podcasts' and Audiobooks'
// Find): the magnifier (Search), bars (Top shows, Popular), four squares (Categories, Genres), the globe (Country,
// Language), a spark (New releases) and the ✓ (3 px).
void magnifier(AppCanvas& d, int x, int y, int size);
void findChart(AppCanvas& d, int x, int y, int size);
void findGrid(AppCanvas& d, int x, int y, int size);
void findGlobe(AppCanvas& d, int x, int y, int size);
void findSpark(AppCanvas& d, int x, int y, int size);
void findCheck(AppCanvas& d, int x, int y, int size, bool black = true);
// A Find row (Podcasts' "Find podcasts", Audiobooks' "Find audiobooks"): the magnifier in the 64 px cover column, the
// label in `f`, a chevron, a 2 px rule along its foot; h high, its top at y. Mirrored right to left.
void findRow(AppCanvas& d, int width, int y, int h, Face f, const char* label);

// Cover art (cached thumbnail), or a grey tile with a white sign for the kind of item; 3 px frame.
// create: make a missing thumbnail now (slow); otherwise draw the placeholder
// and return false so the caller can make it on a later tick.
bool cover(AppCanvas& d, const audio::CoverRef& ref, int x, int y, int size, bool create,
           audio::blankart::Kind kind = audio::blankart::Kind::Music);

// For a player screen, after cover(): when the item's picture is not there to show, one log line says why (once
// per item; audio::cover::logNone).
void noteNoCover(AppCanvas& d, const audio::NowPlaying& np, int size);

// Cover thumbnails a draw() found missing, made afterwards from tick(): one
// per tick, so the main loop (volume keys, Power, the player's own tick with
// its unplug check and position save) runs between them, and one redraw when
// the page's batch is done. A cover is tried once: one that cannot be made
// never asks again. Shared by Audiobooks and Music. (Until c.8.3 Audiobooks
// made the thumbnails of every book of the library in one tick: minutes of a
// frozen screen for a new library.)
class CoverMaker {
 public:
  // From draw(), when cover(..., create false) returned false.
  void want(const audio::CoverRef& ref, int size);
  // From tick(). True once, when the batch is finished and made something: redraw.
  bool tick();
  // A new list of books or songs: forget what is queued (tried covers stay tried).
  void clear() { queue_.clear(); }
  // A cover is still waiting to be made (c.9.10: the sleep screen holds its redraw for it).
  bool busy() const { return !queue_.empty(); }

 private:
  struct Item {
    uint32_t key;
    audio::CoverRef ref;
    int size;
    bool retried = false;  // put off once for the audio ring already
  };
  std::vector<Item> queue_;
  std::vector<uint32_t> tried_;
  bool made_ = false;
  bool deferred_ = false;  // one log line per wait for the audio ring
};

// The side buttons as volume keys, shared by Audiobooks and Music. key() runs
// on the main task without the render lock (App::volumeKey()): the earphones
// get the new volume at once; the screen catches up from tick().
class VolumeKeys {
 public:
  void key(int direction, bool repeat);
  // From tick(): true once for all the presses since the last frame.
  bool takeRedraw() { return redraw_.take(); }
  // The volume card has been up for its time since the last press.
  bool cardTimeUp() const;

 private:
  audio::RedrawCoalescer redraw_;
  std::atomic<uint32_t> cardUntilMs_{0};
};

void battery(AppCanvas& d, int x, int y, int w, int h, int percent, bool black = true);
int batteryPercent();

// "12:08" / "1:02:08"
void clock(uint32_t ms, char* out, size_t cap);
// "-9:32"
void remaining(uint32_t ms, char* out, size_t cap);
// "4 h 42 m" / "12 m"
void hoursMinutes(uint32_t ms, char* out, size_t cap);
// 6p: the words a duration is written in, in the UI language ("%d мин", "%d ч %d мин", "осталось %s"), for
// audio::rules::timeLeftLabel() and lengthLabel().
audio::rules::DurationWords durationWords();

}  // namespace apps::audioui
