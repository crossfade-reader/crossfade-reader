#pragma once

// The CrossFade look for the touch games (Checkers, Chess, Solitaire, Crossword, Word Search): a full-screen
// page drawn with the Inter faces and the CfUi measurements. Black on white, 2 px frames, no grey text, boards
// dithered at 25 / 50 / 75 % only. Written for CrossFade; the games' rules and drawing of pieces come from SUMI
// and Licorice ports (see NOTICE).
//
// Every game is a full-screen App with raw touch: its draw() clears the whole screen and draws the page
// again (the panel's fast refresh shows only what changed). Taps go to the app's handleTouch(); a tap on the back
// link arrives as AppButton::Back through HeaderBackTapTarget, as does a swipe from the left edge.
//
// On a reader without a touchscreen (8a) the games take the keys instead (App::takesFocusKeys(), focusKey()): the
// key mapping is GameKeys.h's; the ring and the cursors are drawn only there (keysOnly()), so a touch reader's pages
// are as they were.

#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "App.h"
#include "AppCanvas.h"
#include "GameKeys.h"
#include "components/HeaderBackTapTarget.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfUi.h"

namespace apps::games {

namespace ui = cf::ui;

// The screen (480 x 800 on the Picco): pages run its width, and what sits at the bottom is placed from its height.
inline int pageW() { return ui::screenW(); }
inline int pageH() { return ui::screenH(); }
constexpr int kSide = ui::kSide;  // 28
constexpr int kRowH = 56;         // menu rows: at least 48
constexpr int kRowGap = 12;
constexpr int kTop = 88;  // first y under the back row
constexpr int kButtonH = 52;

// Ids for HitTable entries shared by every page.
constexpr int kHitHelpPrev = 9001;
constexpr int kHitHelpNext = 9002;
constexpr int kHitDialogA = 9003;
constexpr int kHitDialogB = 9004;
constexpr int kHitRow = 100;  // + row index

// For takeFullRefresh(): true when the kind of page changes (menu <-> board), which swaps most of the screen;
// moves within one page stay fast refreshes.
class ScreenChange {
 public:
  bool take(const uint8_t kind) {
    const bool changed = kind != shown_;
    shown_ = kind;
    return changed;
  }

 private:
  uint8_t shown_ = 0xFF;
};

inline const GfxRenderer& gfx(AppCanvas& d) { return d.gfx(); }

// --- Keys alone (8a) -------------------------------------------------------------------------------------------

// True on a reader without a touchscreen: the keys move a ring and the boards' cursors, and the games draw them.
inline bool keysOnly() { return ui::focusShown(); }

// The keys' ring round a row, a button or a control as the games draw them: kFocusLine px of black from kFocusOut px
// outside its box, so that paper keeps it off the box's own frame (or off a solid button). Kept on the screen.
inline void ringAround(AppCanvas& d, const int x, const int y, const int w, const int h) {
  const int out = ui::kFocusOut;
  const int x0 = std::max(0, x - out);
  const int y0 = std::max(0, y - out);
  const int x1 = std::min(pageW(), x + w + out);
  const int y1 = std::min(pageH(), y + h + out);
  ui::focusRing(d.gfx(), x0, y0, x1 - x0, y1 - y0);
}

// At the end of a page's draw(): the ring round the target the keys are on (keys-only readers; nothing otherwise).
inline void ring(AppCanvas& d, keys::GameFocus& focus, const ui::HitTable& hits) {
  if (!keysOnly()) return;
  ui::Hit box{};
  if (focus.ringBox(hits, box)) ringAround(d, box.x, box.y, box.w, box.h);
}

// The keys on a page with a ring (GameFocus::key()), with the reader's reading direction.
inline keys::GameFocus::Act pageKey(keys::GameFocus& focus, const ui::FocusKey& key, const ui::HitTable& hits,
                                    int* page = nullptr, const int pages = 1) {
  return focus.key(key, hits, cf::rtl(), page, pages);
}

// Confirm on a ringed target: what a tap at its centre does (the app's own handleTouch()). True when it was drawn.
inline bool tapRinged(App& app, const ui::HitTable& hits, const int id) {
  for (int i = 0; i < hits.size(); ++i) {
    const ui::Hit& h = hits.at(i);
    if (h.id != id) continue;
    app.handleTouch(AppTouch::Tap, h.x + h.w / 2, h.y + h.h / 2);
    return true;
  }
  return false;
}

// What a page with a ring (a menu, a dialog) makes of a key: Moved and a Tap redraw; Back is the app's own.
inline App::KeyResult pageResult(App& app, const keys::GameFocus::Act& act, const ui::HitTable& hits) {
  using A = keys::GameFocus::Act::Kind;
  switch (act.kind) {
    case A::Moved:
      return App::KeyResult::Redraw;
    case A::Tap:
      return tapRinged(app, hits, act.id) ? App::KeyResult::Redraw : App::KeyResult::None;
    case A::Back:
      return app.handleInput(AppButton::Back) ? App::KeyResult::Redraw : App::KeyResult::Close;
    case A::None:
      break;
  }
  return App::KeyResult::None;
}

// The board cursor of Checkers and Chess (the older firmware's AppUi::drawBoardCursor()): a heavy frame inside the
// square; on a black square (the picked-up piece's) a white line inside its edge instead.
inline void boardCursor(AppCanvas& d, const int x, const int y, const int cell, const bool onBlack) {
  const int thick = std::max(3, cell / 12);
  if (onBlack) {
    for (int i = thick - 2; i < thick; i++) d.drawRect(x + i, y + i, cell - 2 * i, cell - 2 * i, GxEPD_WHITE);
    return;
  }
  for (int i = 0; i < thick; i++) d.drawRect(x + i, y + i, cell - 2 * i, cell - 2 * i, GxEPD_BLACK);
}

inline void clearPage(AppCanvas& d) { d.gfx().fillRect(0, 0, pageW(), pageH(), false); }

// Baseline that centres one line of face `f` in a box.
inline int centredBase(const cf::Face& f, const int y, const int h) { return cf::baseline(f, y + (h - cf::lineBox(f)) / 2); }

// Status bar, then the back link on its 44 px row (a tap on it is Back), and an optional caption on the right
// of that row (move count, turn, progress). Returns kTop.
inline int header(AppCanvas& d, const char* backLabel, const char* caption = nullptr) {
  const GfxRenderer& r = d.gfx();
  ui::statusBar(r);
  cf::chevronLeft(r, kSide, ui::kBackTop + 14, cf::kInk);
  const int w = cf::text(r, cf::face::bodyStrong(), kSide + 16, ui::kBackTop + 27, backLabel, cf::kInk, 150);
  HeaderBackTapTarget::set(0, ui::kBackTop - 4, kSide + 16 + w + 24, ui::kBackH + 8);
  if (caption && *caption) {
    const int maxW = pageW() - kSide - (kSide + 16 + w + 24);
    cf::textRight(r, cf::face::rowLabel(), pageW() - kSide, ui::kBackTop + 27, caption, cf::kInk, maxW);
  }
  return kTop;
}

// Page title (34 px); returns the y under it.
inline int pageTitle(AppCanvas& d, const int y, const char* text) {
  const cf::Face f = cf::face::pageTitle();
  cf::text(d.gfx(), f, kSide, cf::baseline(f, y), text, cf::kInk, pageW() - 2 * kSide);
  return y + cf::lineBox(f);
}

// A small upper-case caption over a group of rows ("PLAY AS"), black, 13 px bold. Returns the y under it.
inline int label(AppCanvas& d, const int y, const char* text) {
  const cf::Face f = cf::face::label();
  char up[64];
  cf::upper(text, up, sizeof(up));
  cf::text(d.gfx(), f, kSide, cf::baseline(f, y), up, cf::kInk, pageW() - 2 * kSide);
  return y + cf::lineBox(f) + 8;
}

// A menu row: 2 px frame, 19 px label, optional note line. The hit goes to `hits` under `id`.
inline int menuRow(AppCanvas& d, ui::HitTable& hits, const int id, const int y, const char* label,
                   const char* note = nullptr, const bool inverted = false) {
  const GfxRenderer& r = d.gfx();
  const int h = note && *note ? kRowH + 20 : kRowH;
  const int x = kSide;
  const int w = pageW() - 2 * kSide;
  const cf::Face lf = cf::face::rowTitle();
  const cf::Face nf = cf::face::note();
  if (inverted) r.fillRect(x, y, w, h, true);
  else cf::frame(r, x, y, w, h, 2);
  const int pad = 16;
  if (note && *note) {
    const int base1 = cf::baseline(lf, y + 8);
    const int base2 = cf::baseline(nf, y + 8 + cf::lineBox(lf) + 2);
    if (inverted) {
      cf::textWhite(r, lf, x + pad, base1, label);
      cf::textWhite(r, nf, x + pad, base2, note);
    } else {
      cf::text(r, lf, x + pad, base1, label, cf::kInk, w - 2 * pad);
      cf::text(r, nf, x + pad, base2, note, cf::kInk, w - 2 * pad);
    }
  } else if (inverted) {
    cf::textWhite(r, lf, x + pad, centredBase(lf, y, h), label);
  } else {
    cf::text(r, lf, x + pad, centredBase(lf, y, h), label, cf::kInk, w - 2 * pad);
  }
  hits.add(x, y, w, h, id);
  return y + h + kRowGap;
}

// A button (2 px frame, or black with white text) that registers its hit.
inline void button(AppCanvas& d, ui::HitTable& hits, const int id, const int x, const int y, const int w, const int h,
                   const char* label, const bool inverted = false) {
  ui::button(d.gfx(), x, y, w, h, label, inverted);
  hits.add(x, y, w, h, id);
}

// One line of text centred in a band across the page (status under a board).
inline void statusLine(AppCanvas& d, const int y, const int h, const char* text) {
  const cf::Face f = cf::face::rowLabel();
  cf::textCenter(d.gfx(), f, pageW() / 2, centredBase(f, y, h), text, cf::kInk, pageW() - 2 * kSide);
}

// A dialog box over the board: white, 2 px frame, a title, up to two text lines and up to two buttons side by
// side (the second may be null). Hits kHitDialogA / kHitDialogB.
inline void dialog(AppCanvas& d, ui::HitTable& hits, const int cy, const char* head, const char* line1,
                   const char* line2, const char* buttonA, const char* buttonB) {
  const GfxRenderer& r = d.gfx();
  const int w = pageW() - 2 * kSide - 16;
  const int h = 36 + 40 + (line1 ? 30 : 0) + (line2 ? 30 : 0) + 24 + kButtonH + 24;
  const int x = (pageW() - w) / 2;
  const int y = cy - h / 2;
  r.fillRect(x - 4, y - 4, w + 8, h + 8, false);
  cf::frame(r, x, y, w, h, 2);
  const cf::Face tf = cf::face::cardTitle();
  int yy = y + 22;
  cf::textCenter(r, tf, pageW() / 2, cf::baseline(tf, yy), head, cf::kInk, w - 24);
  yy += cf::lineBox(tf) + 14;
  const cf::Face lf = cf::face::rowLabel();
  if (line1) {
    cf::textCenter(r, lf, pageW() / 2, cf::baseline(lf, yy), line1, cf::kInk, w - 24);
    yy += 30;
  }
  if (line2) {
    cf::textCenter(r, lf, pageW() / 2, cf::baseline(lf, yy), line2, cf::kInk, w - 24);
    yy += 30;
  }
  const int by = y + h - 20 - kButtonH;
  if (buttonB) {
    const int bw = (w - 36 - 12) / 2;
    button(d, hits, kHitDialogA, x + 18, by, bw, kButtonH, buttonA, true);
    button(d, hits, kHitDialogB, x + 18 + bw + 12, by, bw, kButtonH, buttonB, false);
  } else {
    button(d, hits, kHitDialogA, x + 18, by, w - 36, kButtonH, buttonA, true);
  }
}

// --- Word wrapping on Inter's metrics, with no allocation -----------------------------------------------------

// Calls emit(line) for each wrapped line of `text`; paragraphs are separated by '\n' (an empty one gives an
// empty line).
template <typename Emit>
inline void wrapLines(const GfxRenderer& r, const cf::Face& f, const char* text, const int maxW, Emit&& emit) {
  char line[200];
  char trial[200];
  const char* p = text;
  while (true) {
    const char* nl = strchr(p, '\n');
    const size_t plen = nl ? static_cast<size_t>(nl - p) : strlen(p);
    if (plen == 0) {
      emit("");
    } else {
      size_t i = 0;
      line[0] = '\0';
      while (i < plen) {
        size_t j = i;
        while (j < plen && p[j] != ' ') j++;
        const int wl = static_cast<int>(std::min<size_t>(j - i, 120));
        if (line[0]) snprintf(trial, sizeof(trial), "%s %.*s", line, wl, p + i);
        else snprintf(trial, sizeof(trial), "%.*s", wl, p + i);
        if (line[0] && cf::textWidth(r, f, trial) > maxW) {
          emit(line);
          snprintf(line, sizeof(line), "%.*s", wl, p + i);
        } else {
          memcpy(line, trial, sizeof(line));
        }
        i = j;
        while (i < plen && p[i] == ' ') i++;
      }
      emit(line);
    }
    if (!nl) break;
    p = nl + 1;
  }
}

inline int countLines(const GfxRenderer& r, const cf::Face& f, const char* text, const int maxW) {
  int n = 0;
  wrapLines(r, f, text, maxW, [&](const char*) { n++; });
  return n;
}

// Draws wrapped text from `y` (top of the first line box), at most maxLines lines; returns the lines drawn.
inline int drawWrapped(AppCanvas& d, const cf::Face& f, const int x, const int y, const int maxW, const int maxLines,
                       const char* text, const int step = 0) {
  const int s = step ? step : cf::lineBox(f) + 4;
  int n = 0;
  wrapLines(d.gfx(), f, text, maxW, [&](const char* line) {
    if (n < maxLines) cf::text(d.gfx(), f, x, cf::baseline(f, y + n * s), line, cf::kInk);
    n++;
  });
  return std::min(n, maxLines);
}

// --- The "How to play" pages -----------------------------------------------------------------------------------

// Paged rules text; open() keeps only the two string pointers. While isOpen() the app gives it its drawing,
// taps and Back.
class Help {
 public:
  void open(const char* text) {
    text_ = text;
    page_ = 0;
  }
  // A text the help keeps itself (8a: the keys' how-to, put together by keys::keysHowTo()).
  void open(std::string text) {
    own_ = std::move(text);
    open(own_.c_str());
  }
  void close() { text_ = nullptr; }
  bool isOpen() const { return text_ != nullptr; }

  // Back: the previous page, then closed.
  void back() {
    if (page_ > 0) page_--;
    else close();
  }

  // A tap: the hit id from the pager's buttons.
  void tap(const int id) {
    if (id == kHitHelpPrev) {
      if (page_ > 0) page_--;
    } else if (id == kHitHelpNext) {
      if (page_ + 1 < pages_) page_++;
      else close();
    }
  }

  // Keys alone (GameKeys.h, the older firmware's HelpPager): a direction turns the page (Up and Left back, Down and
  // Right on, Left/Right as the reading goes; no going round), Confirm is the ringed Next / Done, Back as back().
  // True when the page changed (or closed).
  bool key(const ui::FocusKey& key) {
    using K = ui::FocusKey::Kind;
    switch (key.kind) {
      case K::Confirm:
        tap(kHitHelpNext);
        return true;
      case K::Back:
        back();
        return true;
      case K::None:
        return false;
      default: {
        const int next = keys::helpPage(page_, pages_, key.kind, cf::rtl());
        if (next == page_) return false;
        page_ = next;
        return true;
      }
    }
  }

  void draw(AppCanvas& d, ui::HitTable& hits) {
    if (!text_) return;
    const GfxRenderer& r = d.gfx();
    char caption[32] = {};
    // The page count is known after the first layout pass below; the caption shows the previous one's.
    header(d, tr(STR_GAME_BACK), pages_ > 1 ? captionFor(caption, sizeof(caption)) : nullptr);
    int y = pageTitle(d, kTop, tr(STR_GAME_HOW_TO_PLAY)) + 14;
    const cf::Face f = cf::face::rowLabel();
    const int step = cf::lineBox(f) + 4;
    const int bottom = pageH() - kButtonH - 40;
    const int perPage = std::max(1, (bottom - y) / step);
    // Pagination: a page that would end inside a paragraph ends at the last paragraph break in its lower half.
    bool blank[160] = {};
    int total = 0;
    wrapLines(r, f, text_, pageW() - 2 * kSide, [&](const char* s) {
      if (total < 160) blank[total] = s[0] == '\0';
      total++;
    });
    total = std::min(total, 160);
    const auto isBlank = [&](const int i) { return i >= 0 && i < total && blank[i]; };
    int starts[16] = {};
    int ends[16] = {};
    int pages = 0;
    int first = 0;
    while (first < total && pages < 16) {
      while (first < total && isBlank(first)) first++;
      if (first >= total) break;
      int count = std::min(perPage, total - first);
      if (first + count < total && !isBlank(first + count)) {
        for (int e = first + count - 1; e > first + count / 2; e--) {
          if (isBlank(e)) {
            count = e - first;
            break;
          }
        }
      }
      starts[pages] = first;
      ends[pages] = first + count;
      pages++;
      first += count;
    }
    pages_ = std::max(1, pages);
    if (page_ >= pages_) page_ = pages_ - 1;
    int line = 0;
    wrapLines(r, f, text_, pageW() - 2 * kSide, [&](const char* s) {
      if (line >= starts[page_] && line < ends[page_]) {
        cf::text(r, f, kSide, cf::baseline(f, y + (line - starts[page_]) * step), s, cf::kInk);
      }
      line++;
    });
    const int by = pageH() - kButtonH - 20;
    const int bw = (pageW() - 2 * kSide - 12) / 2;
    if (pages_ > 1) button(d, hits, kHitHelpPrev, kSide, by, bw, kButtonH, tr(STR_GAME_PREVIOUS), false);
    const int nx = pages_ > 1 ? kSide + bw + 12 : kSide;
    const int nw = pages_ > 1 ? bw : pageW() - 2 * kSide;
    button(d, hits, kHitHelpNext, nx, by, nw, kButtonH, page_ + 1 < pages_ ? tr(STR_GAME_NEXT) : tr(STR_GAME_DONE),
           true);
    // Keys alone: Confirm is this button.
    if (keysOnly()) ringAround(d, nx, by, nw, kButtonH);
  }

 private:
  const char* text_ = nullptr;
  std::string own_;  // open(std::string)'s text
  int page_ = 0;
  int pages_ = 1;

  const char* captionFor(char* out, const size_t n) const {
    snprintf(out, n, tr(STR_GAME_PAGE_FORMAT), page_ + 1, pages_);
    return out;
  }
};

}  // namespace apps::games
