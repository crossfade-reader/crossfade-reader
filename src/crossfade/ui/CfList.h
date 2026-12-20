#pragma once

// The CrossFade look of the firmware's own lists, sheets and dialogs (6l restyle): the generic list's rows, the tick
// of a picker's chosen row, the bottom sheet that option pop-ups and the value sliders become, and the centred
// confirmation card. Drawn with the components of CfUi.h at the chosen text size and mirrored right to left.
// Activities keep their data and actions; the glue that feeds FreeInkUI list items in is UiListActivity's.

#include <cstdint>

#include "CfUi.h"

class GfxRenderer;

namespace cf::ui {

// The first row's top under the page header (121) on every screen size.
constexpr int kListTop = 130;

// A row's height at the chosen text size with a one-line label (and a one-line subtitle): the estimate for a list
// whose rows cannot all be measured.
int itemRowHeight(bool subtitle);
// A section label above a row, with its padding.
int itemHeadingHeight();

// What ends a row: nothing, its value (grey), the picker's tick (after the value when there is one), a switch, a
// chevron (it opens something), or the value then a chevron.
enum class RowEnd : uint8_t { None, Value, Tick, Switch, Chevron, ValueChevron };

struct ItemRow {
  const char* label = nullptr;
  const char* subtitle = nullptr;
  const char* value = nullptr;
  RowEnd end = RowEnd::None;
  bool on = false;  // RowEnd::Switch
  int lead = 0;     // px kept at the row's start for an icon the caller draws there
  RowLook look = RowLook::Normal;
  bool oneLine = false;  // label and subtitle on one line each (a list whose rows cannot all be measured)
};

// The height row needs: its label (up to two lines) and subtitle (up to three) wrapped in the width its lead, value
// and end leave them (CfUi.h, rows grow with their text).
int itemRowHeight(const GfxRenderer& r, const ItemRow& row);

// A row at y, h high, across the content width; a light rule along its bottom when separator.
void itemRow(const GfxRenderer& r, int y, int h, const ItemRow& row, bool separator);

// The picker's tick (16 x 12) with its left edge at x in the left-to-right layout.
void tick(const GfxRenderer& r, int x, int y);

// The bottom sheet: white from top to the screen's foot, the 2 px rule along its top and the grabber (the in-book
// sheet's frame). The title's line box starts kSheetTitleTop under top.
constexpr int kSheetTitleTop = 36;
void sheetFrame(const GfxRenderer& r, int top);

// The confirmation card, centred on the page: a 2 px frame across the content width, the title, the item (quoted),
// a grey message, then the buttons: two side by side (in the given order; mirrored right to left), more one under
// the other. A filled button is the action, an outlined one the way out. A label too long for its button takes two
// lines in a taller button (a pair side by side stays as tall as each other). Fills each button's box; returns the
// card's.
struct DialogButton {
  const char* label = nullptr;
  bool filled = false;
  int x = 0, y = 0, w = 0, h = 0;  // out
};
struct Box {
  int x = 0, y = 0, w = 0, h = 0;
};
Box dialogCard(const GfxRenderer& r, const char* title, const char* item, const char* message, DialogButton* buttons,
               int count);

// A full-screen message under the page header (the Library's empty look): an outline icon, a bold line and a grey
// note (wrapped), from `top` at the content's start edge. Returns the y under it.
enum class MessageIcon : uint8_t { None, WifiOff, Wifi, Book, Warning, Card, Usb, Check };
int messageBlock(const GfxRenderer& r, int top, MessageIcon icon, const char* line, const char* note);
// Work in progress: a bold line, a level bar across the content with its percentage after it, a grey line under it.
// percent < 0: no bar (work of unknown length). Returns the y under it.
int progressBlock(const GfxRenderer& r, int top, const char* line, int percent, const char* note);
// A full-width button under a message (outlined, or filled for the page's one action). Returns its box.
Box messageButton(const GfxRenderer& r, int top, const char* label, bool filled = false);
// A brief state over the page: a small framed white box, centred, with the text. Returns its box.
Box workingBox(const GfxRenderer& r, const char* text);

}  // namespace cf::ui
