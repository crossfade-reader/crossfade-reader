#pragma once

#include <cstddef>
#include <cstdint>

#include "crossfade/ui/CfFocus.h"

class Activity;
struct ActivityResult;

// The contract between the firmware and an audio app (Music; Audiobooks and
// Podcasts use the same base). AppActivity owns the app, draws the theme's
// header (app name + subtitle()) and a bar of on-screen buttons (hints()), and
// hands the app the content area between them through an AppCanvas.
//
// Lifetime: the factory heap-allocates the app when it is opened, init() runs
// once, and the app is destroyed (after exit()) when it closes or the device
// sleeps. Nothing an app allocates may outlive it.
namespace apps {

class AppCanvas;

// Logical buttons an app sees. Up/Down are the side buttons; Back, Confirm,
// Left and Right are the front row, or the on-screen button bar on boards
// without front buttons.
enum class AppButton : uint8_t { Up, Down, Left, Right, Confirm, Back };

// Button labels, nullptr for the default. Use tr(STR_*).
struct AppHints {
  const char* back = nullptr;
  const char* confirm = nullptr;
  const char* left = nullptr;
  const char* right = nullptr;
};

// What a finger did on the content area (App::handleTouch()).
// Down: contact began. Move: the held contact moved (sent while it moves).
// Up: contact ended (also after a swipe or drag). Tap: a short contact that
// stayed put, sent before its Up. LongPress: the contact stayed put past the
// long-press time; no Tap follows.
enum class AppTouch : uint8_t { Down, Move, Up, Tap, LongPress };

// What App::tapTarget() did with a tapped target (AppCanvas::addTarget()).
// None: not handled. Handled: like a handled press (redraw). Close: like
// handleInput() returning false.
enum class AppTap : uint8_t { None, Handled, Close };

class App {
 public:
  virtual ~App() = default;

  // width/height: the content area in pixels (runtime values; differ per device).
  virtual void init(int width, int height) = 0;
  // Return false to close the app (Back on its top screen). Every handled
  // press triggers a redraw.
  virtual bool handleInput(AppButton button) = 0;
  // Draw the whole content area. The canvas is already cleared to white.
  virtual void draw() = 0;
  // Polled from the activity loop; return true to redraw (clocks, timers).
  // Runs under the render lock (polls are skipped while a frame is drawn),
  // so it may change state draw() reads. A tick that blocks should first
  // return true once and do the work on a later tick, after draw() has shown
  // that it is busy.
  virtual bool tick() { return false; }
  // True while the app runs something the user is waiting on (a scan), so
  // auto-sleep does not cut it off. Keep it false otherwise.
  virtual bool keepAwake() const { return false; }
  // Flush saves before the app is destroyed (close or deep sleep).
  virtual void exit() {}
  // Optional second line for the theme header, e.g. the current sub-screen.
  virtual const char* subtitle() const { return nullptr; }
  // Optional header title in place of the app's name (a sub-screen's own title).
  virtual const char* title() const { return nullptr; }
  virtual AppHints hints() const;

  // Return true once to make the next refresh a full one that clears ghosting.
  virtual bool takeFullRefresh() { return false; }
  // true: no theme header or button bar; the canvas is the whole screen. A
  // full refresh (takeFullRefresh()) clears and draws the whole frame
  // (AppPass::Full). Other refreshes are AppPass::Update: the last frame stays
  // in the framebuffer and the app redraws only what changed.
  virtual bool fullScreen() const { return false; }
  // Windowed apps: false leaves out the theme's header (the app draws its
  // own) and gives its space to the canvas; the button bar stays. Asked
  // before every redraw, so it may change with the app's screen; the canvas
  // then grows taller than init()'s height (read d.height()).
  virtual bool themeHeader() const { return true; }
  // Kept for apps written against the full host: this host draws black and
  // white only, so the answer is not used.
  virtual bool fullRefreshGrays() const { return false; }
  // A short press of Power, when the user has not given it an action of its
  // own. Runs under the render lock like handleInput(); return true when
  // handled.
  virtual bool handlePowerPress() { return false; }

  // Up/Down as volume keys: the side buttons send Up/Down on the press and
  // repeat while held, to volumeKey() instead of handleInput().
  virtual bool sideButtonsRepeat() const { return false; }
  // Each press or auto-repeat step of the side buttons (direction +1 = Up,
  // -1 = Down). Called on the main task WITHOUT the render lock, so it never
  // waits for the screen: it may be called while a frame is being drawn.
  // Change the volume and note that the screen is out of date (atomics only;
  // nothing draw() reads); tick() does the redraw.
  virtual void volumeKey(int /*direction*/, bool /*repeat*/) {}

  // --- Touch ---
  // true: touches on the content area reach handleTouch() instead of the
  // target handling below. The theme's header and the button bar still arrive
  // as buttons.
  virtual bool wantsTouch() const { return false; }
  // x, y in canvas coordinates. Runs under the render lock like handleInput().
  // Return true to redraw.
  virtual bool handleTouch(AppTouch /*kind*/, int /*x*/, int /*y*/) { return false; }
  // Apps that do not take raw touch: true while Left/Right on the current
  // screen only turn pages of something being read (a list). A sideways swipe
  // is then sent as Right (swipe left) or Left. False (the default): swipes do
  // nothing. Never true where Left/Right change or remove something.
  virtual bool swipePages() const { return false; }
  // Boards without front buttons: a short press of Power stands in for
  // Confirm. True (the default) where that is safe: a cursor is drawn and
  // Confirm acts on it. False on screens with no visible cursor.
  virtual bool keyConfirm() const { return true; }
  // Raw-touch apps (wantsTouch()): return true once to close the app, as
  // handleInput() returning false does (the Music wheel's MENU at the top level).
  virtual bool takeCloseRequest() { return false; }
  // Apps that do not take raw touch (wantsTouch() false): a tap on a target
  // draw() registered with AppCanvas::addTarget() (a menu row, a button).
  // x, y: the tap in canvas coordinates. Runs under the render lock like
  // handleInput(). Long presses arrive here too with held true; return
  // AppTap::None to ignore them.
  virtual AppTap tapTarget(int /*id*/, int /*x*/, int /*y*/, bool /*held*/) { return AppTap::None; }

  // --- Keys alone (8a: a reader without a touchscreen, the X4 Classic; crossfade/ui/CfFocus.h) ---
  // true: on such a reader every key reaches focusKey() instead of handleInput() and volumeKey(): Up, Down, Left and
  // Right on the press and again while held (repeat), Confirm and Back on the release, Left and Right once more when
  // let go (release; SideRelease), and Confirm held for confirmHoldMs() as Confirm with repeat set. Never asked on a
  // touch reader.
  virtual bool takesFocusKeys() const { return false; }
  enum class KeyResult : uint8_t { None, Redraw, Close };
  // Under the render lock, like handleInput().
  virtual KeyResult focusKey(const cf::ui::FocusKey& /*key*/) { return KeyResult::None; }
  // How long Confirm is held to count as held (0: never; its release is then Confirm whatever its length).
  virtual unsigned long confirmHoldMs() const { return 0; }

  // --- The firmware's own screens ---
  // An app that needs one (the keyboard, Wi-Fi, a network job) returns it here, newly allocated, once; the host
  // asks after every tick, press and touch, takes ownership, opens it over the app and passes its result to
  // screenDone() (under the render lock) when it closes. The app stays alive meanwhile; its tick() does not run.
  virtual Activity* takeScreen() { return nullptr; }
  virtual void screenDone(const ActivityResult& /*result*/) {}
};

// tapTarget() helper: the tap acts like pressing `button` (after the app has
// moved its cursor to the tapped row).
inline AppTap tapAs(App& app, const AppButton button) {
  return app.handleInput(button) ? AppTap::Handled : AppTap::Close;
}

}  // namespace apps
