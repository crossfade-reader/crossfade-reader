#pragma once

#include <I18n.h>

#include "apps/CfApp.h"

namespace apps::pomodoro {

/**
 * Pomodoro timer, in the CrossFade look and by touch. The cycle and its saving are in PomodoroCore.h and
 * PomodoroModel.h: the timer lives apart from this screen, so it goes on when the app is closed.
 *
 * Adapted from SUMI's src/plugins/PomodoroApp.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes for CrossFade (on top of WriteInk's port): big Start / Pause, Reset and Skip buttons on the page; the
 * screen is redrawn once a minute while the timer runs (the digits then show whole minutes left), and at once on a
 * tap or a phase change; the timer survives closing the app (and a sleep, by the RTC).
 */
class PomodoroApp final : public CfApp {
 public:
  explicit PomodoroApp(AppCanvas& canvas) : CfApp(canvas) {}

  void init(int width, int height) override;
  void exit() override;
  bool keepAwake() const override;
  bool tick() override;
  bool handleInput(AppButton button) override;
  void draw() override;

 protected:
  bool onHit(int id, int value) override;

 private:
  enum Hit : int { HitMain = 1, HitReset, HitSkip };
  // What the screen shows, as one number: it is redrawn when this changes.
  uint32_t shownKey();

  uint32_t drawnKey_ = 0;
};

}  // namespace apps::pomodoro
