#pragma once

// The CrossFade look of a FreeInkUI list (6l restyle): the list is shown a page at a time, its rows drawn as the
// Settings pages draw theirs (CfList.h), with the Settings footer "1 of 3 · Next page ›" when it has more than one
// page. The screen keeps its ListProps and ListNav: sync() runs where syncListViewport would, choosing the page and
// writing it into nav.top (a windowed list refreshes its window from there), then draw() runs in place of
// screen.list(props) and registers each row's tap with the row's actionValue, as list() does. Nothing shows a
// selection; a page opens on the one with nav.selected the first time (as list() follows it).
//
// On a reader without a touchscreen (8a, crossfade/ui/CfFocus.h) the selection is the keys' focus: draw() rings the
// selected row, sync() keeps the selection on a row that can take it (not a section label, not a row that is off)
// and, after a page turned by a key, on the new page's first row.
//
// page_/pages_/end_ are the render task's; page moves asked for on the main task wait in step_.

#include <FreeInkApp.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO
#include <GfxRenderer.h>
#include <I18n.h>

#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfList.h"
#endif

class CfListPager {
 public:
  // A step for request(): the footer's "Next page", on from the last page back to the first.
  static constexpr int kNextWrapping = 0x4000;
  // The same backwards, from the first page to the last (a key's Previous page).
  static constexpr int kPreviousWrapping = -0x4000;

  // What the screen knows about a row that its ListItem does not say.
  struct RowInfo {
    const void* ctx = nullptr;
    bool (*opens)(const void* ctx, int index) = nullptr;   // it opens another screen: a chevron
    bool (*chosen)(const void* ctx, int index) = nullptr;  // a picker's chosen row: the tick
  };

  void reset() {
    page_ = 0;
    pages_ = 1;
    end_ = 0;
    step_.store(0);
    focusToPage_.store(false);
    focusDir_.store(1);
    focusWrap_.store(true);
    focusRow_ = -1;
  }
  // Main task: +1 / -1 page, or kNextWrapping. The caller asks for a repaint.
  void request(const int step) { step_.store(step); }
  // Main task, keys (focusShown()): the same, and the focus goes to the first row of the page it turns to.
  void requestFocusPage(const int step) {
    focusToPage_.store(true);
    step_.store(step);
  }
  // Main task, keys: the way the focus last moved (+1 down, -1 up), which way a row that cannot take it is passed;
  // repeat: a held key's step, which never goes round the list to pass it (cf::ui::focusRest()).
  void noteFocusMove(const int delta, const bool repeat = false) {
    focusWrap_.store(!repeat);
    focusDir_.store(delta < 0 ? -1 : 1);
  }

  // Render task. top: the first row's y; bottomAlone: the lowest a row may end when the list fits one page. Rows
  // grow with their text (CfUi.h): each is measured with the end info gives it, as draw() will draw it.
  void sync(freeink::ui::ListProps& props, freeink::ui::ListNav& nav, int top, int bottomAlone,
            int selectionOffset = 0, const RowInfo* info = nullptr);

#if CROSSFADE_AUDIO
  template <typename Screen>
  void draw(Screen& screen, const freeink::ui::ListProps& props, const freeink::ui::ListNav& nav, int top,
            const RowInfo& info, freeink::ui::ActionId pageAction) const;
#endif

  int page() const { return page_; }
  int pages() const { return pages_; }

 private:
  int page_ = 0;
  int pages_ = 1;
  int end_ = 0;           // one past the last row of the page in view
  bool measured_ = true;  // every row was measured (else rows are one line each, at one height)
  int focusRow_ = -1;     // the row draw() rings (keys only), -1 for none
  std::atomic<int> step_{0};
  std::atomic<bool> focusToPage_{false};
  std::atomic<int> focusDir_{1};
  std::atomic<bool> focusWrap_{true};  // the last focus move was a press (a held key's repeat: false)
};

#if CROSSFADE_AUDIO
namespace cflist {
// Row `index` as list() would see it: from the provider (into scratch) or the items array (its window).
const freeink::ui::ListItem* itemAt(const freeink::ui::ListProps& props, int index, freeink::ui::ListItem& scratch);
// The row end for an item.
void describe(const freeink::ui::ListItem& item, bool opens, bool chosen, cf::ui::ItemRow& row);
// Row `index` as draw() lays it out: its ItemRow (and the icon's lead); false for a section label.
bool layout(const freeink::ui::ListItem& item, int index, const CfListPager::RowInfo& info, bool oneLine,
            cf::ui::ItemRow& row);
constexpr int kIcon = 24;
}  // namespace cflist

template <typename Screen>
void CfListPager::draw(Screen& screen, const freeink::ui::ListProps& props, const freeink::ui::ListNav& nav,
                       const int top, const RowInfo& info, const freeink::ui::ActionId pageAction) const {
  namespace fui = freeink::ui;
  using namespace cf;
  extern GfxRenderer renderer;  // main.cpp's (the activities' own)
  const GfxRenderer& r = renderer;
  const int start = nav.top;
  const int end = std::min<int>(end_, props.count);
  const uint16_t mask = props.inputMask & (fui::InputTouch | fui::InputLongPress);
  int y = top;
  fui::ListItem scratch;
  for (int i = start; i < end; ++i) {
    // The next row first: a provider's strings last only until its next call.
    bool nextStartsSection = false;
    if (i + 1 < end && !props.rowProvider) {
      const fui::ListItem* next = cflist::itemAt(props, i + 1, scratch);
      nextStartsSection = next && (next->isHeader || (next->sectionHeading && *next->sectionHeading));
    }
    const fui::ListItem* item = cflist::itemAt(props, i, scratch);
    if (!item) continue;
    if (item->isHeader) {
      y = ui::sectionLabel(r, y, 16, 4, item->label ? item->label : "");
      continue;
    }
    if (item->sectionHeading && *item->sectionHeading) y = ui::sectionLabel(r, y, 16, 4, item->sectionHeading);
    ui::ItemRow row;
    cflist::layout(*item, i, info, !measured_, row);
    const int h = ui::itemRowHeight(r, row);
    if (y + h > (pages_ > 1 ? ui::footerTop() : ui::screenH())) break;  // never under the footer
    if (item->icon) {
      constexpr int kIcon = cflist::kIcon;
      const fui::BitmapMode mode =
          item->icon.width > kIcon || item->icon.height > kIcon ? fui::BitmapMode::Contain : fui::BitmapMode::Center;
      screen.target().bitmap(fui::Rect{static_cast<int16_t>(ui::mx(ui::kSide, kIcon)),
                                       static_cast<int16_t>(y + (h - kIcon) / 2), kIcon, kIcon},
                             item->icon, mode);
    }
    ui::itemRow(r, y, h, row, i + 1 < end && !nextStartsSection);
    if (i == focusRow_) ui::focusRow(r, y, h);
    if (props.action != fui::NO_ACTION && item->enabled) {
      screen.frame().hit(fui::Rect{static_cast<int16_t>(ui::kSide), static_cast<int16_t>(y),
                                   static_cast<int16_t>(ui::contentW()), static_cast<int16_t>(h)},
                         props.action, item->actionValue, mask ? mask : fui::InputTouch);
    }
    y += h;
  }
  if (pages_ > 1) {
    ui::pageFooter(r, page_, pages_, page_ + 1 < pages_ ? tr(STR_CF_NEXT_PAGE) : tr(STR_CF_FIRST_PAGE));
    const int half = ui::screenW() / 2;
    screen.frame().hit(fui::Rect{static_cast<int16_t>(ui::mx(half, half)), static_cast<int16_t>(ui::footerTop() + 2),
                                 static_cast<int16_t>(half), 52},
                       pageAction, 0, fui::InputTouch);
  }
}
#endif
