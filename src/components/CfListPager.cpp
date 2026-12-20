#include "CfListPager.h"

namespace fui = freeink::ui;

#if CROSSFADE_AUDIO

extern GfxRenderer renderer;  // main.cpp's (the activities' own)

namespace cflist {

const fui::ListItem* itemAt(const fui::ListProps& props, const int index, fui::ListItem& scratch) {
  if (props.rowProvider) {
    scratch = fui::ListItem{};
    props.rowProvider(props.rowProviderCtx, static_cast<uint16_t>(index), scratch);
    return &scratch;
  }
  if (!props.items) return nullptr;
  const int i = index - props.itemsWindowFirst;
  const int cap = props.itemsWindowCount > 0 ? props.itemsWindowCount : (props.itemsWindowFirst > 0 ? 0 : props.count);
  if (i < 0 || (cap > 0 && i >= cap)) return nullptr;
  return &props.items[i];
}

void describe(const fui::ListItem& item, const bool opens, const bool chosen, cf::ui::ItemRow& row) {
  using cf::ui::RowEnd;
  row.label = item.label;
  row.subtitle = item.subtitle;
  row.look = item.enabled ? cf::ui::RowLook::Normal : cf::ui::RowLook::Off;
  if (item.toggle) {
    row.end = RowEnd::Switch;
    row.on = item.toggleChecked;
    return;
  }
  // A picker's "Selected" is the tick (the chosen row's other value stays beside it).
  const bool hasValue = item.value && *item.value;
  const bool selectedWord = hasValue && strcmp(item.value, tr(STR_SELECTED)) == 0;
  // A ">" value is the stock look's chevron.
  const bool chevronWord = hasValue && strcmp(item.value, ">") == 0;
  if (hasValue && !selectedWord && !chevronWord) row.value = item.value;
  if (selectedWord || chosen) {
    row.end = RowEnd::Tick;
  } else if (opens || chevronWord) {
    row.end = row.value ? RowEnd::ValueChevron : RowEnd::Chevron;
  } else if (row.value) {
    row.end = RowEnd::Value;
  }
}

bool layout(const fui::ListItem& item, const int index, const CfListPager::RowInfo& info, const bool oneLine,
            cf::ui::ItemRow& row) {
  if (item.isHeader) return false;
  row = cf::ui::ItemRow{};
  describe(item, info.opens && info.opens(info.ctx, index), info.chosen && info.chosen(info.ctx, index), row);
  if (item.icon) row.lead = kIcon + 12;
  row.oneLine = oneLine;
  return true;
}

}  // namespace cflist

namespace {
// Whether every row can be measured before the screen draws (else rows are taken to be one line each).
bool measurable(const fui::ListProps& props) {
  if (props.count > 400) return false;
  if (props.rowProvider) return true;
  return props.items && props.itemsWindowFirst == 0 && props.itemsWindowCount == 0;
}

// Whether row `index` can take the keys' focus: not a section label, not a row that is off. A row outside the items
// window is not known here and counts as one that can.
bool focusable(const fui::ListProps& props, const int index, fui::ListItem& scratch) {
  const fui::ListItem* item = cflist::itemAt(props, index, scratch);
  return !item || (!item->isHeader && item->enabled);
}

// The row the focus rests on: `row` held to the list, passed on in direction dir while it cannot take it, round past
// the end for a press (wrap), stopping at the end for a held key (cf::ui::focusRest()).
int focusRestRow(const fui::ListProps& props, const int count, const int row, const int dir, const bool wrap) {
  fui::ListItem scratch;
  return cf::ui::focusRest(row, count, dir, wrap, [&](const int r) { return focusable(props, r, scratch); });
}

// A row as draw() lays it out, its section label included.
int rowHeight(const fui::ListItem* item, const int index, const CfListPager::RowInfo& info) {
  if (!item) return cf::ui::itemRowHeight(false);
  if (item->isHeader) return cf::ui::itemHeadingHeight();
  cf::ui::ItemRow row;
  cflist::layout(*item, index, info, false, row);
  const int h = cf::ui::itemRowHeight(renderer, row);
  return item->sectionHeading && *item->sectionHeading ? h + cf::ui::itemHeadingHeight() : h;
}
}  // namespace

void CfListPager::sync(fui::ListProps& props, fui::ListNav& nav, const int top, const int bottomAlone,
                       const int selectionOffset, const RowInfo* infoIn) {
  const RowInfo info = infoIn ? *infoIn : RowInfo{};
  const int count = props.count;
  const int bottomPaged = std::min(bottomAlone, cf::ui::footerTop() - 4);

  // Page starts. Rows of one height page by arithmetic; others are walked (a few hundred at most). No heap.
  constexpr int kMaxPages = 64;
  int16_t starts[kMaxPages];
  int pages = 1;
  starts[0] = 0;
  const bool walk = measurable(props);
  fui::ListItem scratch;
  int per = std::max(1, count);
  if (!walk) {
    const int h = cf::ui::itemRowHeight(false);
    const int alone = std::max(1, (bottomAlone - top) / h);
    per = count <= alone ? alone : std::max(1, (bottomPaged - top) / h);
    pages = std::max(1, (count + per - 1) / per);
  } else {
    int total = 0;
    for (int i = 0; i < count && top + total <= bottomAlone; ++i) {
      total += rowHeight(cflist::itemAt(props, i, scratch), i, info);
    }
    if (top + total > bottomAlone) {
      int y = top;
      for (int i = 0; i < count; ++i) {
        const int h = rowHeight(cflist::itemAt(props, i, scratch), i, info);
        if (y + h > bottomPaged && i > starts[pages - 1]) {
          if (pages == kMaxPages) break;  // a list this long has rows of one height (not walked)
          starts[pages++] = static_cast<int16_t>(i);
          y = top;
        }
        y += h;
      }
    }
  }
  const auto startOf = [&](const int p) { return walk ? starts[p] : p * per; };
  const auto pageOf = [&](const int row) {
    if (!walk) return std::min(pages - 1, row / per);
    int p = 0;
    while (p + 1 < pages && starts[p + 1] <= row) ++p;
    return p;
  };

  // Keys (no touchscreen): the selection is the focus, always on a row that can take it.
  const bool focus = cf::ui::focusShown() && count > 0;
  int selected = nav.selected.load() - selectionOffset;
  bool follow = nav.followOnBuild.exchange(false);
  if (focus) {
    const int rest = focusRestRow(props, count, selected, focusDir_.load(), focusWrap_.load());
    if (rest != selected) {
      int expected = selected + selectionOffset;
      nav.selected.compare_exchange_strong(expected, rest + selectionOffset);
      selected = rest;
      follow = true;
    }
  }
  if (selected >= count) selected = count - 1;
  int page = std::min(page_, pages - 1);
  if (follow && selected >= 0) page = pageOf(selected);
  const int pageBefore = page;
  const int step = step_.exchange(0);
  const bool focusToPage = step != 0 && focusToPage_.exchange(false);
  if (step == kNextWrapping) {
    page = page + 1 < pages ? page + 1 : 0;
  } else if (step == kPreviousWrapping) {
    page = page > 0 ? page - 1 : pages - 1;
  } else if (step != 0) {
    page = std::max(0, std::min(pages - 1, page + step));
  }
  const int start = std::min(startOf(page), std::max(0, count));
  const int end = page + 1 < pages ? std::min(count, startOf(page + 1)) : count;
  if (focus && focusToPage && page != pageBefore) {
    // A key turned the page: the focus goes to its first row that can take it.
    const int first = focusRestRow(props, count, start, 1, true);
    int expected = selected + selectionOffset;
    if (nav.selected.compare_exchange_strong(expected, first + selectionOffset)) selected = first;
  }
  focusRow_ = focus && selected >= start && selected < end ? selected : -1;
  page_ = page;
  pages_ = pages;
  end_ = end;
  measured_ = walk;
  nav.top = start;
  nav.visibleRows = std::max(1, end - start);
  nav.drawnRows = nav.visibleRows;
  nav.drawnCount = count;
  nav.followPending = false;
  nav.rebuildNeeded = false;
  props.selectedIndex = -1;
  props.topIndex = static_cast<uint16_t>(start);
}

#else

void CfListPager::sync(fui::ListProps&, fui::ListNav&, int, int, int, const RowInfo*) {}

#endif
