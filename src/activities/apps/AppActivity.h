#pragma once

#include <memory>

#include "activities/Activity.h"
#include "apps/AppCanvas.h"
#include "apps/AppRegistry.h"
#include "apps/KeyRepeat.h"
#include "components/themes/BaseTheme.h"
#include "crossfade/ui/CfFocus.h"

// Hosts one audio app: the theme's header (app name + the app's subtitle) and
// a bar of on-screen buttons around an AppCanvas, with buttons and touch
// routed in. The app is created in onEnter() and destroyed in onExit(), so it
// holds no memory while another screen is open.
class AppActivity final : public Activity {
 public:
  AppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const apps::AppEntry& entry);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return app && app->keepAwake(); }
  bool handleHomeGesture() override;
  // A screen the app opens (a keyboard) names the app in its back link.
  const char* backTitle() const override;

 private:
  const apps::AppEntry& entry;
  apps::AppCanvas canvas;
  std::unique_ptr<apps::App> app;
  Rect header{};
  Rect content{};
  Rect bareContent{};  // content without the header (App::themeHeader() false)
  Rect fullArea{};     // the whole screen (App::fullScreen(): touches anywhere reach the app)
  Rect actionBar{};    // Back / Left / Confirm / Right along the bottom
  // Windowed refresh policy (windowRefreshMode()).
  bool fullRefreshDue = true;
  int fastRefreshes = 0;
  // A contact that began on the content area of an app that takes touch
  // (pollTouch()), and where it was last reported, in canvas coordinates.
  bool touchActive = false;
  int touchX = 0;
  int touchY = 0;
  // The side buttons as volume keys (App::sideButtonsRepeat()): [0] Up, [1] Down.
  KeyRepeat sideRepeats[2];
  // Keys alone (8a, App::takesFocusKeys() on a reader without a touchscreen).
  cf::ui::FocusKeys focusKeys;
  cf::ui::SideRelease sideRelease;
  bool appTakesKeys() const;
  bool pollFocusKeys();

  void layout();
  const Rect& pageArea() const {
    if (app && app->fullScreen()) return fullArea;
    return app && !app->themeHeader() ? bareContent : content;
  }
  void drawPage(apps::AppPass pass);
  void renderFullScreen();
  bool pollButton(apps::AppButton& button);
  bool pollActionBar(apps::AppButton& button) const;
  bool pollTouch();
  bool pollTargets();
  void pollVolumeKeys();
  void drawActionBar(const apps::AppHints& hints);
  void handleButton(apps::AppButton button);
  void afterInput(bool keepOpen);
  HalDisplay::RefreshMode windowRefreshMode(bool requested);
  bool powerTapped() const;
  bool openAppScreen();
};
