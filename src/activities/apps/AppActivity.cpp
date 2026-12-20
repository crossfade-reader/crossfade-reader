#include "audio/AudioConfig.h"
#if CROSSFADE_AUDIO
#include "crossfade/home/CfHomeActivity.h"
#endif
#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <BoardConfig.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdlib>
#include <string>

#include "AppActivity.h"
#include "CrossPointSettings.h"
#include "apps/AudioApps.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "crossfade/ui/CfTheme.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfUi.h"
#endif

using apps::AppButton;

namespace {

struct ButtonRoute {
  MappedInputManager::Button input;
  AppButton app;
  bool onRelease;  // Back/Confirm act on release like the rest of the UI; directions on press.
};

constexpr ButtonRoute kRoutes[] = {
    {MappedInputManager::Button::Up, AppButton::Up, false},
    {MappedInputManager::Button::Down, AppButton::Down, false},
    {MappedInputManager::Button::Left, AppButton::Left, false},
    {MappedInputManager::Button::Right, AppButton::Right, false},
    {MappedInputManager::Button::Confirm, AppButton::Confirm, true},
    {MappedInputManager::Button::Back, AppButton::Back, true},
};

// The on-screen button bar, left to right.
constexpr AppButton kBarButtons[4] = {AppButton::Back, AppButton::Left, AppButton::Confirm, AppButton::Right};
constexpr int kActionBarHeight = 52;
// Fast refreshes of a windowed page between two full ones.
constexpr int kFastRefreshesPerFull = 15;

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

}  // namespace

AppActivity::AppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const apps::AppEntry& entry)
    : Activity("App", renderer, mappedInput), entry(entry), canvas(renderer) {}

void AppActivity::layout() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // The drawable area inside the board's bezel insets.
  const Rect area = UITheme::getContentArea(renderer);
  header = Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight};
  fullArea = Rect{0, 0, renderer.getScreenWidth(), renderer.getScreenHeight()};
  // The audio apps run on touch boards, which have no front buttons: the foot
  // of the page is a bar of on-screen Back / Left / Confirm / Right buttons.
  actionBar = Rect{area.x, area.y + area.height - kActionBarHeight, area.width, kActionBarHeight};
  const int bottom = actionBar.y - metrics.verticalSpacing / 2;
  const int top = header.y + header.height + metrics.verticalSpacing;
  content = Rect{area.x, top, area.width, std::max(0, bottom - top)};
  bareContent = Rect{area.x, area.y, area.width, std::max(0, bottom - area.y)};
  canvas.setArea(content.x, content.y, content.width, content.height);
}

void AppActivity::onEnter() {
  Activity::onEnter();
  layout();
  fullRefreshDue = true;
  LOG_INF("APPS", "Open %s (free=%u maxAlloc=%u)", entry.id, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  apps::audio_apps::noteOpenApp(entry.id);
  app = entry.factory(canvas);
  if (!app) {
    LOG_ERR("APPS", "Cannot allocate %s", entry.id);
  } else {
    app->init(canvas.width(), canvas.height());
  }
  requestUpdate();
}

// ActivityManager calls onExit() with the render lock held.
void AppActivity::onExit() {
  mappedInput.setNarrowBackEdge(false);
  if (app) app->exit();
  app.reset();
  apps::audio_apps::noteOpenApp(nullptr);
#if CROSSFADE_AUDIO
  cf::home::fullCleanOnNextHome();
#endif
  Activity::onExit();
}

// A tap on the button bar (windowed pages only): Back, Left, Confirm, Right.
bool AppActivity::pollActionBar(AppButton& button) const {
  if (app && app->fullScreen()) return false;
  int x = 0;
  int y = 0;
  if (!mappedInput.wasScreenTapped(x, y) || !contains(actionBar, x, y)) return false;
  const int cell = std::min(3, (x - actionBar.x) * 4 / std::max(1, actionBar.width));
  button = kBarButtons[cell];
  return true;
}

bool AppActivity::pollButton(AppButton& button) {
  const bool volumeKeys = app && app->sideButtonsRepeat();
  // Back is the left-to-right swipe that starts in the strip at the left edge, as in WriteInk. For a raw-touch app
  // the strip is the narrow one (setNarrowBackEdge(), 6 % of the width), clear of the Music wheel's ring.
  for (const auto& route : kRoutes) {
    // Volume keys go to App::volumeKey() (pollVolumeKeys()), never through the render lock.
    if (volumeKeys && (route.app == AppButton::Up || route.app == AppButton::Down)) continue;
    const bool fired = route.onRelease ? mappedInput.wasReleased(route.input) : mappedInput.wasPressed(route.input);
    // A touch board has no Confirm key: this is Power as Confirm, which acts
    // only where the app has drawn a cursor for it (App::keyConfirm()).
    if (fired && route.app == AppButton::Confirm && BoardConfig::hasTouch() && app && !app->keyConfirm()) continue;
    if (fired) {
      button = route.app;
      return true;
    }
  }
  return pollActionBar(button);
}

// A short press of Power the user has given no action of its own.
bool AppActivity::powerTapped() const {
  if (SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::IGNORE) return false;
  if (CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE) return false;
  return mappedInput.wasShortPowerReleased();
}

// The side buttons as volume keys: applied at once, whatever the screen is
// doing; the app redraws from tick().
void AppActivity::pollVolumeKeys() {
  using B = MappedInputManager::Button;
  const B buttons[2] = {B::Up, B::Down};
  const uint32_t now = millis();
  const bool both = mappedInput.isPressed(B::Up) && mappedInput.isPressed(B::Down);
  for (int i = 0; i < 2; i++) {
    if (both) {
      sideRepeats[i].cancel();
      continue;
    }
    const KeyRepeat::Step step =
        sideRepeats[i].update(mappedInput.wasPressed(buttons[i]), mappedInput.isPressed(buttons[i]), now);
    if (step != KeyRepeat::Step::None) app->volumeKey(i == 0 ? 1 : -1, step == KeyRepeat::Step::Repeat);
  }
}

// The bottom-edge swipe that goes Home everywhere else. On a full-screen page
// of a raw-touch app (the Music wheel, which reaches the foot of the screen) a
// stroke that starts there is the app's: it stays in the app, and since the
// main loop skips loop() for this pass, the stroke's end is delivered here.
bool AppActivity::handleHomeGesture() {
  if (!app || !app->wantsTouch() || !app->fullScreen()) return false;
  pollTouch();
  return true;
}

// A firmware screen the app asked for (App::takeScreen()): opened over the app, its result handed back.
bool AppActivity::openAppScreen() {
  Activity* screen = nullptr;
  {
    RenderLock lock(RenderLock::Mode::Try);  // a frame being drawn: ask on a later pass
    if (!lock.ownsLock()) return false;
    screen = app ? app->takeScreen() : nullptr;
  }
  if (!screen) return false;
  startActivityForResult(std::unique_ptr<Activity>(screen), [this](const ActivityResult& result) {
    bool close = false;
    {
      RenderLock lock;
      if (app) {
        app->screenDone(result);
        // The screen's result may close the app (Podcasts: the user left it while its Wi-Fi session ran).
        close = app->takeCloseRequest();
      }
    }
    if (close) finish();
  });
  return true;
}

// A reader without a touchscreen and an app that takes the keys whole (App::takesFocusKeys()).
bool AppActivity::appTakesKeys() const { return app && !BoardConfig::hasTouch() && app->takesFocusKeys(); }

// Keys alone (8a): one pass of the keys for an app that takes them whole. True when one was delivered.
bool AppActivity::pollFocusKeys() {
  using B = MappedInputManager::Button;
  const unsigned long holdMs = app->confirmHoldMs();
  cf::ui::FocusKey key = focusKeys.pollHeld(mappedInput, millis(), holdMs);
  sideRelease.update(mappedInput.wasPressed(B::Left), mappedInput.isPressed(B::Left), mappedInput.wasPressed(B::Right),
                     mappedInput.isPressed(B::Right));
  if (key.kind == cf::ui::FocusKey::Kind::None) {
    key.kind = sideRelease.take();
    key.release = key.kind != cf::ui::FocusKey::Kind::None;
  }
  if (key.kind == cf::ui::FocusKey::Kind::None) return false;
  apps::App::KeyResult result;
  {
    RenderLock lock;
    result = app->focusKey(key);
  }
  if (result == apps::App::KeyResult::Close) {
    finish();
  } else if (result == apps::App::KeyResult::Redraw) {
    requestUpdate();
  }
  return true;
}

void AppActivity::loop() {
  // Before pollButton(): a touch app keeps strokes that start near the left edge, but for the outer strip.
  mappedInput.setNarrowBackEdge(app && app->wantsTouch());
  if (app && openAppScreen()) return;  // nothing else this pass: the screen opens on the next one
  if (appTakesKeys()) {
    // Keys alone: the app takes every key (no volume keys, no button routes); Power and tick() as below.
    if (powerTapped()) {
      bool handled;
      {
        RenderLock lock;
        handled = app->handlePowerPress();
      }
      if (handled) requestUpdate();
      return;
    }
    if (pollFocusKeys()) return;
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    if (app->tick()) requestUpdate();
    return;
  }
  if (app && app->sideButtonsRepeat()) pollVolumeKeys();
  if (app && powerTapped()) {
    bool handled;
    {
      RenderLock lock;
      handled = app->handlePowerPress();
    }
    if (handled) requestUpdate();
    return;
  }
  AppButton button;
  if (!pollButton(button)) {
    if (!app) return;
    if (pollTouch()) return;
    // tick() may change what draw() reads. Skip this poll while a frame is
    // being drawn rather than block the loop on the render.
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    if (app->tick()) requestUpdate();
    return;
  }
  handleButton(button);
}

void AppActivity::handleButton(const AppButton button) {
  if (!app) {
    if (button == AppButton::Back) finish();
    return;
  }
  bool keepOpen;
  {
    // The render task reads app state while drawing; mutate it under the lock.
    RenderLock lock;
    keepOpen = app->handleInput(button);
  }
  afterInput(keepOpen);
}

// What follows a handled press or tap: close, or a redraw.
void AppActivity::afterInput(const bool keepOpen) {
  if (!keepOpen) {
    finish();
  } else {
    requestUpdate();
  }
}

// Hands content-area touches to an app that takes them (App::wantsTouch()),
// in canvas coordinates. True when one was delivered this loop.
bool AppActivity::pollTouch() {
  if (!app || !mappedInput.hasTouch()) return false;
  if (!app->wantsTouch()) return pollTargets();
  const Rect& area = pageArea();
  struct Event {
    apps::AppTouch kind;
    int x;
    int y;
  };
  Event events[4];  // at most Down, Move, Tap and Up in one pass
  int count = 0;
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTouchPressed(x, y) && contains(area, x, y)) {
    touchActive = true;
    touchX = x - area.x;
    touchY = y - area.y;
    events[count++] = {apps::AppTouch::Down, touchX, touchY};
  }
  if (touchActive && mappedInput.isScreenTouchHeld(x, y)) {
    x = std::max(0, std::min(x - area.x, area.width - 1));
    y = std::max(0, std::min(y - area.y, area.height - 1));
    if (std::abs(x - touchX) + std::abs(y - touchY) >= 2) {
      touchX = x;
      touchY = y;
      events[count++] = {apps::AppTouch::Move, x, y};
    }
  }
  // Long presses are not asked for here: taking one ends the contact for the
  // input layer, and a finger resting on the Music wheel before it turns must
  // stay a live drag. (No audio app acts on AppTouch::LongPress.)
  if (touchActive && mappedInput.wasScreenTapped(x, y)) {
    events[count++] = {apps::AppTouch::Tap, x - area.x, y - area.y};
  }
  if (touchActive && mappedInput.wasScreenTouchReleased()) {
    touchActive = false;
    events[count++] = {apps::AppTouch::Up, touchX, touchY};
  }
  if (count == 0) return false;
  bool redraw = false;
  bool close = false;
  {
    RenderLock lock;
    for (int i = 0; i < count; i++) redraw |= app->handleTouch(events[i].kind, events[i].x, events[i].y);
    close = app->takeCloseRequest();
  }
  if (close) {
    finish();
    return true;
  }
  if (redraw) requestUpdate();
  return true;
}

// Apps without raw touch: on a screen that only turns pages
// (App::swipePages()) a sideways swipe is Left/Right (swipe left = next);
// anywhere else a swipe does nothing. A tap or long press on a target the app
// drew (AppCanvas::addTarget()) reaches App::tapTarget(). Plain taps elsewhere
// do nothing. True when one was delivered this loop.
bool AppActivity::pollTargets() {
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right) {
    bool pages;
    {
      RenderLock lock;
      pages = app->swipePages();
    }
    if (!pages) return false;
    handleButton(swipe == MappedInputManager::SwipeDir::Left ? AppButton::Right : AppButton::Left);
    return true;
  }
  int x = 0;
  int y = 0;
  bool held = false;
  if (mappedInput.wasScreenLongPress(x, y)) {
    held = true;
  } else if (!mappedInput.wasScreenTapped(x, y)) {
    return false;
  }
  const Rect& area = pageArea();
  if (!contains(area, x, y)) return false;
  x -= area.x;
  y -= area.y;
  apps::AppTap result = apps::AppTap::None;
  {
    RenderLock lock;
    int id = 0;
    if (canvas.targetAt(x, y, id)) result = app->tapTarget(id, x, y, held);
  }
  if (result == apps::AppTap::None) return false;
  afterInput(result == apps::AppTap::Handled);
  return true;
}

void AppActivity::render(RenderLock&&) {
  if (app && app->fullScreen()) {
    renderFullScreen();
    return;
  }
  const Rect& area = pageArea();
  canvas.setArea(area.x, area.y, area.width, area.height);
  renderer.clearScreen();
  canvas.clearTargets();
  drawPage(apps::AppPass::Full);
  renderer.displayBuffer(windowRefreshMode(app && app->takeFullRefresh()));
}

// A windowed page: a full refresh when the app opens, when it asks for one
// (it changed screens) and after a number of fast refreshes, so ghosting
// never builds up; everything else (cursor moves) is fast.
HalDisplay::RefreshMode AppActivity::windowRefreshMode(const bool requested) {
  if (requested || fullRefreshDue || fastRefreshes >= kFastRefreshesPerFull) {
    LOG_DBG("APPS", "Full refresh (%s)", requested ? "app" : fullRefreshDue ? "open" : "periodic");
    fullRefreshDue = false;
    fastRefreshes = 0;
    return HalDisplay::HALF_REFRESH;
  }
  ++fastRefreshes;
  return HalDisplay::FAST_REFRESH;
}

const char* AppActivity::backTitle() const { return app && app->title() ? app->title() : I18N.get(entry.name); }

// Header, the app's content in `pass`, and the button bar, over what is in
// the framebuffer (the caller clears what needs clearing).
void AppActivity::drawPage(const apps::AppPass pass) {
  canvas.setPass(pass);
  if (!app || app->themeHeader()) {
    const char* title = app && app->title() ? app->title() : I18N.get(entry.name);
    GUI.drawHeader(renderer, header, title, app ? app->subtitle() : nullptr);
  } else {
    HeaderBackTapTarget::clear();  // no header button on this page
  }

  apps::AppHints hints;
  if (app) {
    app->draw();
    hints = app->hints();
  } else {
    UITheme::drawCenteredWrappedText(renderer, content, UI_10_FONT_ID, tr(STR_APP_NO_MEMORY), 3);
    hints.back = tr(STR_BACK);
  }
  drawActionBar(hints);
}

// Four on-screen buttons along the bottom, Back, Left, Confirm, Right,
// labelled from the app's hints (a drawn arrow, or OK, when the app gives
// none). pollActionBar() turns taps on them into buttons.
void AppActivity::drawActionBar(const apps::AppHints& hints) {
  struct Cell {
    const char* label;
    int arrow;  // -1 left, +1 right, 0 none
  };
  const Cell cells[4] = {
      {hints.back ? hints.back : tr(STR_BACK), 0},
      {hints.left && hints.left[0] ? hints.left : "", hints.left && hints.left[0] ? 0 : -1},
      {hints.confirm ? hints.confirm : tr(STR_OK_BUTTON), 0},
      {hints.right && hints.right[0] ? hints.right : "", hints.right && hints.right[0] ? 0 : 1},
  };
  renderer.fillRect(actionBar.x, actionBar.y, actionBar.width, actionBar.height, false);
  constexpr int kGap = 4;
  const int cellW = actionBar.width / 4;
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // The CrossFade look: square 2 px framed buttons, the labels in the row face, chevrons for the arrows.
    const cf::Face f = cf::face::bodyStrong();
    for (int i = 0; i < 4; i++) {
      const Cell& cell = cells[i];
      const Rect box{actionBar.x + i * cellW + kGap, actionBar.y + kGap, cellW - 2 * kGap, actionBar.height - 2 * kGap};
      const int midY = box.y + box.height / 2;
      if (cell.arrow != 0 && !(cell.label && cell.label[0])) {
        cf::frame(renderer, box.x, box.y, box.width, box.height, 2);
        if (cell.arrow < 0) {
          cf::chevronLeft(renderer, box.x + (box.width - 10) / 2, midY - 8);
        } else {
          cf::chevronRight(renderer, box.x + (box.width - 10) / 2, midY - 8);
        }
        continue;
      }
      cf::ui::button(renderer, box.x, box.y, box.width, box.height, cell.label);
    }
    return;
  }
#endif
  const int font = UI_10_FONT_ID;
  const int textH = renderer.getLineHeight(font);
  for (int i = 0; i < 4; i++) {
    const Cell& cell = cells[i];
    const Rect box{actionBar.x + i * cellW + kGap, actionBar.y + kGap, cellW - 2 * kGap, actionBar.height - 2 * kGap};
    renderer.drawRoundedRect(box.x, box.y, box.width, box.height, 1, 6, true);
    const int arrowW = cell.arrow != 0 ? 10 : 0;
    const int maxText = box.width - 12 - (arrowW ? arrowW + 6 : 0);
    const std::string text = renderer.truncatedText(font, cell.label, std::max(0, maxText));
    const int textW = text.empty() ? 0 : renderer.getTextWidth(font, text.c_str());
    const int contentW = textW + (arrowW && textW ? arrowW + 6 : arrowW);
    int cx = box.x + (box.width - contentW) / 2;
    const int midY = box.y + box.height / 2;
    if (cell.arrow < 0) {
      const int xs[3] = {cx, cx + arrowW, cx + arrowW};
      const int ys[3] = {midY, midY - 8, midY + 8};
      renderer.fillPolygon(xs, ys, 3, true);
      cx += arrowW + (textW ? 6 : 0);
    }
    if (textW) {
      renderer.drawText(font, cx, midY - textH / 2, text.c_str(), true);
      cx += textW + 6;
    }
    if (cell.arrow > 0) {
      const int xs[3] = {cx, cx + arrowW, cx};
      const int ys[3] = {midY - 8, midY, midY + 8};
      renderer.fillPolygon(xs, ys, 3, true);
    }
  }
}

// No theme header or button bar. A full refresh (App::takeFullRefresh())
// clears and paints the whole frame with a HALF refresh. Other frames leave
// the framebuffer as it is and the app redraws only what changed, shown with
// a fast refresh.
void AppActivity::renderFullScreen() {
  HeaderBackTapTarget::clear();
  canvas.setArea(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
  if (!app->takeFullRefresh()) {
    canvas.setPass(apps::AppPass::Update);
    app->draw();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  renderer.clearScreen();
  canvas.clearTargets();
  canvas.setPass(apps::AppPass::Full);
  app->draw();
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  // The frame just shown is also the next fast refresh's baseline.
  canvas.setPass(apps::AppPass::Update);
}

#endif  // CROSSFADE_AUDIO
