#include "TodoApp.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <new>

#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "crossfade/ui/CfUi.h"

// The firmware's renderer and input, defined in main.cpp.
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::todo {

namespace {

constexpr int kRowH = 60;
constexpr int kBox = 30;       // tick box
constexpr int kBarH = 56;      // the Add / page buttons
// The bar on the bottom edge, 10 px up (734 on the Picco).
int barTop() { return cf::ui::screenH() - 10 - kBarH; }
constexpr int kPageBtnW = 72;
int right() { return cf::ui::contentRight(); }

// A 2 px tick inside a box.
void drawTick(const GfxRenderer& r, const int x, const int y, const int s) {
  cf::stroke(r, x + s / 5, y + s / 2, x + s * 2 / 5, y + s * 7 / 10, 3);
  cf::stroke(r, x + s * 2 / 5, y + s * 7 / 10, x + s * 4 / 5, y + s / 4, 3);
}

}  // namespace

void TodoApp::init(const int width, const int height) {
  width_ = width;
  height_ = height;
  reload();
}

void TodoApp::reload() {
  int got = 0;
  counts_ = load(first_, kPageMax, tasks_, got);
  if (first_ >= counts_.total && counts_.total > 0) {  // The file shrank.
    first_ = std::max(0, (counts_.total - 1) / std::max(1, rows_) * std::max(1, rows_));
    counts_ = load(first_, kPageMax, tasks_, got);
  }
  visible_ = std::min(got, rows_);
  loaded_ = true;
}

int TodoApp::pageCount() const { return std::max(1, (counts_.total + rows_ - 1) / std::max(1, rows_)); }

bool TodoApp::turnPage(const int step) {
  const int next = first_ + step * rows_;
  if (next < 0 || next >= counts_.total) return false;
  first_ = next;
  reload();
  requestFull();
  return true;
}

bool TodoApp::handleInput(const AppButton button) {
  switch (button) {
    case AppButton::Back:
      return false;
    case AppButton::Up:
    case AppButton::Left:
      turnPage(-1);
      return true;
    case AppButton::Down:
    case AppButton::Right:
      turnPage(1);
      return true;
    case AppButton::Confirm:
      return true;
  }
  return true;
}

bool TodoApp::onHit(const int id, const int value) {
  switch (id) {
    case HitRow:
      if (value >= 0 && value < visible_ && toggle(tasks_[value].index)) {
        reload();
      }
      return true;
    case HitAdd:
      pendingScreen_ = new (std::nothrow) KeyboardEntryActivity(renderer, mappedInputManager, tr(STR_PAPP_TODO_NEW_TASK),
                                                                "", kMaxNewTask, InputType::Text);
      return false;
    case HitPrev:
      return turnPage(-1);
    case HitNext:
      return turnPage(1);
  }
  return false;
}

Activity* TodoApp::takeScreen() {
  Activity* screen = pendingScreen_;
  pendingScreen_ = nullptr;
  return screen;
}

void TodoApp::screenDone(const ActivityResult& result) {
  requestFull();
  if (result.isCancelled) return;
  const auto* text = std::get_if<KeyboardResult>(&result.data);
  if (!text || !append(text->text.c_str())) return;
  // Show the new task: the last page.
  reload();
  first_ = std::max(0, (counts_.total - 1) / std::max(1, rows_) * std::max(1, rows_));
  reload();
}

void TodoApp::draw() {
  beginPage();
  const int top = pageHeader(tr(STR_PAPP_APPS), tr(STR_PAPP_TODO));
  const GfxRenderer& g = r();

  // The count line under the title, and "1 of 3" for the pages.
  const cf::Face nf = cf::face::note();
  char line[40];
  snprintf(line, sizeof(line), tr(STR_PAPP_TODO_DONE_FORMAT), counts_.done, counts_.total);
  const int noteBase = cf::baseline(nf, top + 2);
  cf::ui::textFrom(g, nf, cf::ui::kSide, noteBase, line);
  const int listTop = top + 2 + cf::lineBox(nf) + 12;

  const int newRows = std::max(1, std::min(kPageMax, (barTop() - 8 - listTop) / kRowH));
  if (newRows != rows_) {  // First draw, or the text size changed: the page is cut again.
    rows_ = newRows;
    first_ = first_ / rows_ * rows_;
    reload();
  }
  const int pages = pageCount();
  if (pages > 1) {
    snprintf(line, sizeof(line), tr(STR_CF_PAGE_OF), first_ / rows_ + 1, pages);
    cf::ui::textTo(g, nf, right(), noteBase, line);
  }

  const cf::Face lf = cf::face::rowLabel();
  const cf::Face pf = cf::face::bodyStrong();
  if (counts_.total == 0) {
    const int base = cf::baseline(lf, listTop + 20);
    cf::paragraph(g, lf, cf::ui::kSide, base, right() - cf::ui::kSide, cf::lineBox(lf) + 4, tr(STR_PAPP_TODO_EMPTY), 3);
    const int hy = listTop + 20 + 3 * (cf::lineBox(lf) + 4) + 24;
    cf::paragraph(g, nf, cf::ui::kSide, cf::baseline(nf, hy), right() - cf::ui::kSide, cf::lineBox(nf) + 3,
                  tr(STR_PAPP_TODO_HOWTO), 7);
  }
  for (int i = 0; i < visible_; ++i) {
    const Task& t = tasks_[i];
    const int y = listTop + i * kRowH;
    const int boxY = y + (kRowH - kBox) / 2;
    // Right to left the box is at the right and the marks at the left; the page buttons below stay.
    const int boxX = cf::ui::mx(cf::ui::kSide, kBox);
    cf::frame(g, boxX, boxY, kBox, kBox, 2);
    if (t.done) drawTick(g, boxX, boxY, kBox);
    const int textX = cf::ui::kSide + kBox + 16;
    int maxW = right() - textX;
    if (t.priority > 0) {
      const char* marks = t.priority >= 3 ? "!!!" : t.priority == 2 ? "!!" : "!";
      const int w = cf::ui::textTo(g, pf, right(), cf::baseline(pf, y + (kRowH - cf::lineBox(pf)) / 2), marks);
      maxW -= w + 12;
    }
    const int base = cf::baseline(lf, y + (kRowH - cf::lineBox(lf)) / 2);
    const int w = cf::ui::textFrom(g, lf, textX, base, t.text, cf::kInk, maxW);
    if (t.done) {
      const int struck = std::min(w, maxW);
      g.fillRect(cf::ui::mx(textX, struck), base - cf::lineBox(lf) / 4, struck, 2, true);
    }
    if (i < visible_ - 1) cf::hairline(g, cf::ui::kSide, y + kRowH - 1, right() - cf::ui::kSide);
    hits_.add(0, y, cf::ui::screenW(), kRowH, HitRow, i);
  }

  // The foot: previous page (when there is one), Add task, next page (when there is one).
  int addX = cf::ui::kSide;
  int addW = right() - cf::ui::kSide;
  const int midY = barTop() + kBarH / 2;
  if (first_ > 0) {
    cf::frame(g, cf::ui::kSide, barTop(), kPageBtnW, kBarH, 2);
    cf::chevronLeft(g, cf::ui::kSide + (kPageBtnW - 10) / 2, midY - 8);
    hits_.add(cf::ui::kSide, barTop(), kPageBtnW, kBarH, HitPrev);
    addX += kPageBtnW + 10;
    addW -= kPageBtnW + 10;
  }
  if (first_ + rows_ < counts_.total) {
    cf::frame(g, right() - kPageBtnW, barTop(), kPageBtnW, kBarH, 2);
    cf::chevronRight(g, right() - kPageBtnW + (kPageBtnW - 10) / 2, midY - 8);
    hits_.add(right() - kPageBtnW, barTop(), kPageBtnW, kBarH, HitNext);
    addW -= kPageBtnW + 10;
  }
  char add[48];
  snprintf(add, sizeof(add), "+  %s", tr(STR_PAPP_TODO_ADD_TASK));
  cf::ui::button(g, addX, barTop(), addW, kBarH, add);
  hits_.add(addX, barTop(), addW, kBarH, HitAdd);
}

}  // namespace apps::todo

#endif  // CROSSFADE_AUDIO
