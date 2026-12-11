#pragma once

#include <GfxRenderer.h>

#include <cstdint>

#include "App.h"
#include "AppCanvas.h"
#include "crossfade/ui/CfUi.h"

// Base of the apps drawn in the CrossFade look (To-do, Pomodoro, Calculator and the apps after them): a
// full-screen, touch-only page built from the cf:: helpers (src/crossfade/ui) instead of the theme's header and
// button bar. The app draws a page with beginPage() and registers what is tappable in hits_; a tap arrives in
// onHit(). Every page is drawn whole: the framebuffer is cleared and the page painted again, shown with a fast
// refresh, and a full (cleaning) refresh comes when the app asks for one (a new screen) and every 15 fast ones.
//
// Back: the left-edge swipe (App::handleInput(Back)) and the "< Apps" link at the top left (it reaches the
// app as the same Back press). Tap targets are at least 48 px high.
namespace apps {

class CfApp : public App {
 public:
  explicit CfApp(AppCanvas& canvas) : d_(canvas) {}

  bool fullScreen() const override { return true; }
  bool wantsTouch() const override { return true; }
  // No cursor is drawn, so Power does not stand in for Confirm.
  bool keyConfirm() const override { return false; }
  bool handleTouch(AppTouch kind, int x, int y) override;
  bool takeFullRefresh() override;

 protected:
  // The tapped hit's id and value. Return true to redraw.
  virtual bool onHit(int id, int value) = 0;

  // The next frame is a full refresh (a different screen, a keyboard just closed).
  void requestFull() { full_ = true; }
  const GfxRenderer& r() const { return d_.renderer(); }
  // Clears the page, empties the hit table and draws the top bar. Returns nothing: call pageHeader() next.
  void beginPage();
  // "< backLabel" and the page title; returns the y under the title.
  int pageHeader(const char* backLabel, const char* title);

  AppCanvas& d_;
  cf::ui::HitTable hits_;

 private:
  bool full_ = true;
  int fastRefreshes_ = 0;
};

}  // namespace apps
