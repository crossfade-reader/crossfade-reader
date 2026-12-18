#pragma once

// Splits a settings page's rows into screens (pure; host-tested in test/crossfade_ui).
//
// Rows are grouped in sections; a section's label sits above its first row and is drawn again above the first row
// of a screen that continues the section. A label never ends a screen without its row. When everything fits above
// `bottomAlone` there is one screen; otherwise every screen ends by `bottomPaged` (the "1 of 2" footer takes the
// rest), filled as far as it goes, or with `even` (the Settings section pages, 7b2) even: no more screens than
// filling takes, each ending at a section break (or where filling would end it, inside a section too long for a
// screen), the deepest one as shallow as that allows. A full screen and a stub of one section become two half ones.

namespace cf::settings {

struct PageRow {
  int height;        // the row itself
  int labelHeight;   // its section's label (with the label's padding)
  bool startsSection;  // the label is drawn above this row
};

// starts[k] = the first row of screen k. Returns the number of screens (at least 1, even with no rows).
// firstTop: where rows begin on screen 0; laterTop: on the others (screen 0 may carry a preview above).
// keep: the fewest rows of a section a screen break leaves on either side of it (1: any break). With 2, a section's
// first row is not left alone at a screen's foot, nor its last alone at the next screen's head: the break moves up
// (a section too short to split moves to the next screen whole), as long as the screen keeps a row.
int paginate(const PageRow* rows, int count, int firstTop, int laterTop, int bottomAlone, int bottomPaged, int* starts,
             int maxScreens, int keep = 1, bool even = false);

}  // namespace cf::settings
