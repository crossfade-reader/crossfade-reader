#pragma once

#include <I18n.h>

#include "Calculator.h"
#include "apps/CfApp.h"

namespace apps::tools {

/**
 * Pocket calculator, in the CrossFade look and by touch. The arithmetic is Calculator.h.
 *
 * Adapted from SUMI's src/plugins/ToolSuite.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes for CrossFade: only the calculator is ported (WriteInk's Tools app also has a countdown timer and a
 * stopwatch, which a device with a Pomodoro timer and no front buttons does not need on e-ink). Every key is a
 * large tap target, and the page is redrawn after each key.
 */
class CalculatorApp final : public CfApp {
 public:
  explicit CalculatorApp(AppCanvas& canvas) : CfApp(canvas) {}

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;

 protected:
  bool onHit(int id, int value) override;

 private:
  enum Hit : int { HitKey = 1 };
  Calculator calc_;
};

}  // namespace apps::tools
