#pragma once

#include <I18n.h>

#include <memory>

#include "TodoStore.h"
#include "apps/CfApp.h"

class Activity;
struct ActivityResult;

namespace apps::todo {

/**
 * To-do list, in the CrossFade look and by touch. The file and its format are in TodoStore.h.
 *
 * Adapted from SUMI's src/plugins/TodoList.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes for CrossFade (on top of WriteInk's port): a tap on a row ticks the task, "Add task" opens the
 * firmware's on-screen keyboard, pages are turned with the buttons at the foot or the side buttons, the done count
 * is drawn under the title, and the sample list SUMI wrote on first open is left out (an empty list explains
 * itself).
 */
class TodoApp final : public CfApp {
 public:
  explicit TodoApp(AppCanvas& canvas) : CfApp(canvas) {}

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;
  Activity* takeScreen() override;
  void screenDone(const ActivityResult& result) override;

 protected:
  bool onHit(int id, int value) override;

 private:
  static constexpr int kPageMax = 12;
  enum Hit : int { HitRow = 1, HitAdd, HitPrev, HitNext };

  void reload();
  int pageCount() const;
  bool turnPage(int step);

  int width_ = 0;
  int height_ = 0;
  int first_ = 0;  // Task at the top of the page.
  int rows_ = 1;   // Rows a page holds (set when drawing).
  int visible_ = 0;
  Counts counts_;
  Task tasks_[kPageMax] = {};
  Activity* pendingScreen_ = nullptr;
  bool loaded_ = false;
};

}  // namespace apps::todo
