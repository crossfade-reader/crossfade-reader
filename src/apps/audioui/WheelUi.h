#pragma once

/**
 * The Music app's wheel layout, shared by the Audiobooks and Podcasts players (designs Audiobooks-Player,
 * Podcasts-Player, Music-Menu): a title bar, a player screen or a list above the line at y 400, and the touch
 * wheel below it (MENU at the top of the ring, left / right, play-pause at the bottom, the centre to select).
 * Also the full-screen look of the two apps' own lists (Audiobooks-Library, Podcasts-List): a status line, a
 * "Home" link and a large title. Portrait; drawn to the 480 x 800 designs, the wheel placed from the screen's size.
 */

#include <algorithm>
#include <cstdint>

#include "AudioUi.h"
#include "audio/AudioPlayer.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace apps::audioui {

constexpr int kWheelTop = 400;  // the line between the player screen and the wheel
constexpr int kWheelInner = 66;
// The wheel in the room under the line: centred on the screen's width and in that room, radius 184 where the room
// allows it (centre 240, 600 on the Picco's 480 x 800), smaller on a screen too short for it (552 x 768).
inline int wheelCx() { return cf::ui::screenW() / 2; }
inline int wheelCy() { return kWheelTop + (cf::ui::screenH() - kWheelTop) / 2; }
inline int wheelR() { return std::min(184, (cf::ui::screenH() - kWheelTop) / 2 - 16); }
constexpr int kTitleBarH = 50;
constexpr int kListTop = 56;
constexpr int kListRowH = 42;
constexpr int kPlayerCover = 150;  // drawn and made at this size (the Music app's)

// Which part of the wheel a point is on.
enum class WheelZone : uint8_t { None, Menu, Left, Right, Bottom, Centre };
WheelZone wheelZone(int x, int y);
// A point on the ring itself (where a drag starts), a little wider than the ring for a finger.
bool onRing(int x, int y);

// The title bar: the play state at the left, the title in the middle, the battery at the right, a rule below.
void drawTitleBar(AppCanvas& d, int width, const char* title, audio::PlayState state);
// The wheel: ring, centre, MENU, left / right (an icon, or a label such as "-15" when given), play-pause.
void drawWheel(AppCanvas& d, int width, Icon left, Icon right, const char* leftLabel = nullptr,
               const char* rightLabel = nullptr);
// The ring's "MENU" at its top, letter-spaced (a word set right to left: whole).
void drawMenuWord(AppCanvas& d);
// The box the word takes as drawMenuWord() sets it: its width as set, a line of its face high (the keys' ring round
// MENU, AudioKeys.h addWheelKeys()).
void menuWordBox(AppCanvas& d, int& x, int& y, int& w, int& h);
// A list above the wheel (the Music menu's): rows of kListRowH from kListTop, the cursor row solid.
// label(i, out, cap) gives row i's text; chevrons: draw the ">" at the right of each row (right to left, cf::rtl():
// the text at the right and the chevron at the left, pointing left).
using RowLabel = void (*)(void* ctx, int i, char* out, int cap);
// One row of such a list at y, rowH high: solid when selected, the text, and the chevron when asked.
void drawListRow(AppCanvas& d, int width, int y, int rowH, const char* label, bool sel, bool chevron);
void drawWheelList(AppCanvas& d, int width, int count, int cursor, int top, RowLabel label, void* ctx,
                   bool chevrons = true);
inline int wheelListRows() { return (kWheelTop - kListTop) / kListRowH; }
// Keeps `top` so that `cursor` is on screen.
int listTopFor(int cursor, int top, int rows, int count);

// The players' two buttons under the title column, 44 px high at kPlayerButtonsY: Speed (its value only, "1.0×";
// outlined at 1.0x, solid otherwise; a tap steps the speed) and beside it the sleep timer's (a moon; while a timer
// runs also the minutes left, and solid; a tap opens the sleep timer's list). Right to left the minutes are at the
// button's left and the moon at its right, as the row reads; the buttons keep their places.
constexpr int kPlayerButtonsY = 204;
struct PlayerButtons {
  int speedX = 0;
  int speedW = 0;
  int sleepX = 0;
  int sleepW = 0;
  char left[24] = {};  // the minutes left ("45 min"), empty while no timer runs
};
PlayerButtons playerButtons(AppCanvas& d, int width, uint16_t speedX100, const audio::NowPlaying& np);
void drawPlayerButtons(AppCanvas& d, int width, uint16_t speedX100, const audio::NowPlaying& np);
enum class PlayerButton : uint8_t { None, Speed, Sleep };
// The button a tap at x, y is on (with a few pixels' grace around each).
PlayerButton playerButtonAt(AppCanvas& d, int width, uint16_t speedX100, const audio::NowPlaying& np, int x, int y);
// The progress pill, the times under it (position, "-" time left) and the volume bar, as in Now Playing.
void drawProgressAndVolume(AppCanvas& d, int width, uint32_t positionMs, uint32_t durationMs, int volume);
// The Audiobooks and Podcasts players' title column: right of the cover from x 188, its lines ending above the Speed
// button (y 204).
constexpr int kPlayerColumnX = 188;
constexpr int kColumnFoot = 200;  // the column's ink ends here: 3 px over the Speed button, as the audiobook's lines do
// Whether a UI 12 line drawn at y in the column (its letters reach 28 px down) ends above the Speed button.
inline bool fitsColumn(const int y) { return y + 28 <= kColumnFoot; }
// 6p: the note when no earphones or earbuds are there ("LE Audio not connected", "<device name> not connected", "No
// earphones") is set at the top of the title column, above the title, on one line ending at the right margin; a form
// too long for one line is shown as "Not connected". The title moves down under it and the column's lines that no
// longer fit above the Speed button are left out. The cover, the Speed button, the bars and the volume keep their
// places. outputNoteTitleY(): the title's y under the note, 0 while there is no note (the title keeps its own place).
int outputNoteTitleY(AppCanvas& d, int width, const audio::NowPlaying& np);
void drawOutputNote(AppCanvas& d, int width, const audio::NowPlaying& np);

// Turning the ring: steps of 30 degrees from Move positions (with the Music app's guard against a fast turn read
// as a turn backwards).
class RingDrag {
 public:
  void begin(int x, int y);
  // Steps since the last call: positive clockwise.
  int move(int x, int y);
  bool active() const { return active_; }
  bool moved() const { return moved_; }
  void end() { active_ = false; }

 private:
  bool active_ = false;
  bool moved_ = false;
  float lastAngle_ = 0.0f;
  float acc_ = 0.0f;
  int turnDir_ = 0;
};

// --- The apps' own full-screen lists -----------------------------------------------

constexpr int kPageMargin = 28;
constexpr int kPageHeaderBottom = 127;  // the y below the large title
// Status line (clock when set, battery), "‹ Home" (or another back word) and the large title. Returns
// kPageHeaderBottom. Right to left the link ("Home ›") and the title are at the right; the status line stays.
int drawPageHeader(AppCanvas& d, int width, const char* title, const char* backWord = nullptr, int titleMaxW = 0);
// Where the "‹ Home" link is (for taps): the first 150 px of the row, from the right edge right to left.
inline bool homeLinkHit(const int x, const int y) {
  return cf::ui::mirrorX(0, 150, cf::ui::screenW(), cf::rtl()) <= x &&
         x < cf::ui::mirrorX(0, 150, cf::ui::screenW(), cf::rtl()) + 150 && y >= 30 && y < 84;
}
// The large title's face (the mock-ups' 34 px headline).
Face headline();
// The face to set the headline text s in: headline(), which has no Hebrew or Arabic letters, or for a text that holds
// them the CrossFade pages' title face (the same size, with those letters).
Face headlineFor(const char* s);
// An uppercase grey-styled section label ("CONTINUE", "LIBRARY") and an optional right-hand one (right to left:
// the label at the right, the other at the left).
void sectionLabel(AppCanvas& d, int width, int y, const char* left, const char* right = nullptr);

}  // namespace apps::audioui
