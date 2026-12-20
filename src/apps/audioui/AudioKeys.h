#pragma once

/**
 * Music, Audiobooks and Podcasts worked with the keys alone (8a: a reader without a touchscreen, the X4 Classic;
 * the focus model is crossfade/ui/CfFocus.h). The apps take every key themselves (App::takesFocusKeys()); a touch
 * reader draws and takes exactly what it did before.
 *
 * The keys: the side pair is Up/Down, the front-left key is Back and Confirm, the front-right key is Left/Right.
 * - The iPod-style lists (the Music menu and its lists, the players' Chapters, Speed and Sleep timer): Up/Down move
 *   the solid row one row (a press goes round at the ends, a held key stops there); Left/Right a page, the row
 *   keeping its place on it (the older button firmware's Music and Audiobooks lists); Confirm chooses the row; Back
 *   goes back a level.
 * - The pages drawn by hand (Audiobooks' list and book page, Podcasts' list): a ring on one target at a time
 *   (KeyPage), walked in reading order by Up/Down; Confirm does what a tap there does; Left/Right switch the tab of a
 *   tabbed page or turn the page of a plain one.
 * - Find (Audiobooks' LibriVox pages and Downloads, Podcasts' FindPane; the Library's is crossfade/library/
 *   CfFindBooks.cpp): the same, the page following the ring across a list's pages (ListKeys.h pagedStep()); a list
 *   that is coming has no targets, so the ring comes with its rows. While a request waits, a key the page takes ends
 *   it and is handed over (podcasts/FindNet.h InputHooks::keys).
 * - The players (Now Playing) and every other screen are drawn exactly as on a touch reader, the wheel included; the
 *   only addition is the ring. On a player Up/Down walk the ring through what a touch user can act on, top to bottom
 *   as drawn: the station's star (Music), Speed and the sleep timer (Audiobooks, Podcasts), the volume row, the
 *   wheel's MENU and the wheel's centre (addWheelKeys()); a press goes round at the ends, a held key stops there. The
 *   centre is the resting place, where the ring starts when the player opens: there Confirm is the centre's press
 *   (play / pause). Left/Right are the wheel's left and right wherever the ring is (previous / next, -15 / +30; held,
 *   they scrub: SideHold, one step a repeat, the seek when let go), except on the volume row, where they change the
 *   volume. On the star, Speed, the sleep timer and MENU, Confirm does what a tap there does. The lists over the wheel
 *   (MENU's, Chapters, Speed, Sleep timer) keep their solid row and take the keys as the other iPod-style lists.
 */

#include <cstdint>

#include "AudioUi.h"
#include "ListKeys.h"
#include "WheelUi.h"
#include "apps/AppCanvas.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfGeometry.h"

namespace apps::audioui {

// True on a reader without a touchscreen (cf::ui::focusShown()).
bool keysOnly();

// The targets of a page drawn by hand, as drawn this frame (mirrored right to left where the page is), and the keys'
// focus on one of them, kept between frames by what it is (cf::ui::HitFocus). Filled by draw() under the render lock;
// read by the keys under it too.
class KeyPage {
 public:
  // Before the page is drawn.
  void clear() { hits_.clear(); }
  // How a target's ring is drawn. Box: cf::ui::ringOn() (kFocusOut px out; a row across the screen, along its band).
  // Round: a round button's, as the older firmware drew it (centred on the box, half its width and 8 px out, 4 px
  // thick). Tight, TightDark: a small button with ink close above it (the players' Speed and sleep buttons, 4 px
  // under the title column's last ink): a kTightLine px frame with a px of paper inside and outside it, on a solid
  // button a line of paper inside its edge too.
  enum class Ring : uint8_t { Box, Round, Tight, TightDark };
  static constexpr int kTightLine = 2;
  // A target as drawn.
  void add(int x, int y, int w, int h, int id, int value = 0, Ring ring = Ring::Box);
  // After the page is drawn: the ring around the target the focus is on (the first target when it has none yet).
  // Returns its index, -1 for none. Drawn through the canvas, so it lands where the page drew the target on a page
  // inside the theme's header and bar too (Music with its wheel set off).
  int ring(AppCanvas& d);
  // Once the page's targets are in, before the ring is drawn: whether the focus is on a target whose box starts at y
  // or below (a player's wheel stops: kWheelTop). Settles the focus as ring() does. False on a touch reader.
  bool focusFrom(int y);
  // The target before (delta -1) or after in reading order (top to bottom, then from the start edge; right to left
  // from the right). wrap (a press): past the last one round to the first. Returns the index moved to, -1 when the
  // focus stays. Nothing focused yet: the first target is the move.
  int walk(int delta, bool wrap);
  // The nearest target that way (cf::ui::focusNeighbour); wrap: Up or Down past the last one round to the far end.
  int move(cf::ui::FocusDir dir, bool wrap);
  // The index of the target the focus is on, -1 when it is not drawn now.
  int find() const { return focus_.find(hits_); }
  bool current(cf::ui::Hit& out) const;
  void focusOn(const int id, const int value = 0) { focus_.focusOn(id, value); }
  void reset() { focus_.reset(); }
  const cf::ui::HitTable& hits() const { return hits_; }

 private:
  cf::ui::HitTable hits_;
  cf::ui::HitFocus focus_;
  Ring rings_[40] = {};  // per target (HitTable holds at most 40)
};

// The volume row as drawn by drawProgressAndVolume() (the bar's band at y 366), for its ring.
void addVolumeRow(KeyPage& keys, int width, int id);
// The wheel's two stops as drawWheel() draws it (nothing is drawn here): MENU, its word ringed as a button is
// (cf::ui::ringOn(), kFocusOut px outside its line, 6 px more at its sides), and the centre button, the resting
// place, ringed as the older button firmware ringed a round button (4 px, 8 px outside the centre's own ring, clear
// of MENU and the icons).
void addWheelKeys(KeyPage& keys, AppCanvas& d, int idMenu, int idCentre);

}  // namespace apps::audioui
