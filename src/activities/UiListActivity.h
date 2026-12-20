#pragma once

#include <BoardConfig.h>

#include <atomic>

#include "activities/Activity.h"
#include "components/CfListPager.h"
#include "components/UiAppHost.h"
#include "crossfade/ui/CfFocus.h"
#include "util/ButtonNavigator.h"

// Base for activities hosting a single FreeInkUI list screen. UiAppHost owns
// the app-hosting protocol (render target, FreeInkApp, uiReady handshake);
// this base layers the list protocol on top: the touch-routing / swipe-scroll
// / button-navigation loop (swipes scroll the viewport without moving the
// selection; buttons move the selection and pull the viewport along via
// fui::ListNav), and the render skeleton (chrome, app, footer). Subclasses
// supply the data: item count, screen content, and what activating a row does.
//
// Screens that are not a single list (sliders, tab layouts, state machines)
// should NOT derive from this — they use UiAppHost directly.
class UiListActivity : public Activity, protected UiAppHost {
 public:
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  const char* backTitle() const override { return headerTitle(); }

 protected:
  // Base-owned row action; subclass-registered actions start at ACTION_USER.
  static constexpr freeink::ui::ActionId ACTION_ROW = 1;
  static constexpr freeink::ui::ActionId ACTION_SWIPE_DELETE = 2;
  static constexpr freeink::ui::ActionId ACTION_USER = 3;
  // The CrossFade look's page footer ("1 of 3 · Next page ›"); out of the subclasses' range.
  static constexpr freeink::ui::ActionId ACTION_CF_PAGE = 0x7F01;

  UiListActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                 bool wantsTouchLongPress = false);

  // --- subclass contract -----------------------------------------------------
  // Current number of list rows (re-read every loop pass; may change).
  virtual int listCount() const = 0;
  // Build the screen: content margin, items, ListProps (call syncListViewport
  // right before screen.list). Runs on the render task via the base trampoline.
  virtual void buildScreen(UiScreen& screen) = 0;
  // Activate a row (touch tap or Confirm on the selection). Handlers that
  // leave this screen should call app.clearTapFlash() so a lingering flash
  // can't gray an unrelated element on the next render.
  virtual void activateIndex(int index) = 0;
  // Touch long-press on a row; only fires when the subclass opted in via the
  // wantsTouchLongPress constructor flag (rows must also carry InputLongPress).
  virtual void onRowLongPress(int index) {}
#if FREEINK_CAP_TOUCH
  virtual bool canSwipeDelete(int index) const { return false; }
  virtual void swipeDelete(int index) {}
  void configureSwipeDelete(UiScreen& screen, freeink::ui::ListProps& props);
  void closeSwipeDelete();
#endif
  // The selection/viewport state the loop, sync, and row dispatch operate on.
  // Default is the single `nav` member; UiTabListActivity redirects it to the
  // active tab's per-tab state.
  virtual freeink::ui::ListNav& activeNav() { return nav; }
  // Bounds-checked ACTION_ROW dispatch. Default: selection follows the tapped
  // row, then long-press/activate. UiTabListActivity remaps row -> ring.
  virtual void onRowAction(const freeink::ui::ActionEvent& event);
  // The button-navigation tail of loop(): press steps the selection, hold
  // jumps by page. UiTabListActivity replaces it with the ring walk.
  virtual void navigateButtons();
  // First hook in loop(); return true when the pass is consumed (popups, extra
  // buttons, gestures). Runs before the base button handling.
  virtual bool handleCustomInput() { return false; }
  // Back/Confirm handling; override wholesale for press/release or hold
  // variants. Return true when a button consumed the pass.
  virtual bool handleButtons();
  virtual void onBackButton() { finish(); }
  // Header band, drawn before the app renders. Default paints GUI.drawHeader
  // with headerTitle(); override either for custom chrome.
  virtual const char* headerTitle() const { return nullptr; }
  virtual void drawChrome();
  // Button hints, drawn after the app renders. Default: Back/Select/Up/Down.
  virtual void drawFooter();

  // --- helpers ---------------------------------------------------------------
  // Measure visibleRows for the screen band, apply follow-on-build, clamp the
  // viewport, and write selection/viewport into props. Call from buildScreen
  // right before screen.list(props).
  // SDK resolves fonts, content padding and touch minimum before measuring.
  // selectionOffset reserves leading ring entries such as the tab bar.
  void syncListViewport(UiScreen& screen, freeink::ui::ListProps& props, int selectionOffset = 0);
  // The list itself, after syncListViewport (and any window refresh): screen.list(props), or in the CrossFade
  // look the page of rows syncListViewport chose, drawn as the Settings pages draw theirs, with the page footer.
  void drawList(UiScreen& screen, freeink::ui::ListProps& props);
  // CrossFade look: the first row's top (under the page header unless the screen shows something above its rows)
  // and the lowest a row may end when the list fits one page (less when the screen keeps a band at its foot).
  virtual int cfListTop() const;
  virtual int cfListBottom() const;
  // CrossFade look: row `index` opens another screen (a chevron at its end).
  virtual bool cfRowOpens(int index) const { return false; }
  // CrossFade look: row `index` is a picker's chosen one (the tick). A row whose value is "Selected" is too.
  virtual bool cfRowChosen(int index) const { return false; }
  // CrossFade look: whether this screen draws in it (the CrossFade theme is on).
  static bool cfLook();
  // CrossFade look on a reader without a touchscreen (crossfade/ui/CfFocus.h): Up/Down move the ring one row and
  // the page follows it. Left/Right arrive here as a step through what lies side by side (+1 = on from the start
  // edge; sideStep()): a page of this list, the focus on its first row; a tabbed list switches the tab instead.
  virtual void cfSideKey(int step, bool repeat);
  // The selection value of the first row: 0, or 1 on a tabbed list (where 0 is the tab bar).
  virtual int cfFirstRow() const { return 0; }
  // Move the selection to index and pull the viewport to it.
  void moveSelectionTo(int index);

  // --- shared state ----------------------------------------------------------
  // Selection + viewport (selected/top/visibleRows/followOnBuild). Access via
  // activeNav() in shared code; `nav` is the single-list default storage.
  freeink::ui::ListNav nav;
  ButtonNavigator buttonNavigator;

 private:
  static void screenTrampoline(UiScreen& screen, void* user);
  static void rowActionTrampoline(const freeink::ui::ActionEvent& event, void* user);
  // Named apart from UiAppHost::routeTouch so the host overload stays visible
  // (not name-hidden) to subclasses with extra touch surfaces.
  bool routeListTouch();
#if FREEINK_CAP_TOUCH
  static void swipeDeleteTrampoline(const freeink::ui::ActionEvent& event, void* user);
  bool handleSwipeDeleteInput();
  std::atomic<int16_t> revealedIndex{-1};
  freeink::ui::ListRevealAction swipeReveal{};
#endif

  const bool wantsTouchLongPress;

  // CrossFade look: the list a page at a time (swipes, the footer and the page buttons turn it).
  static void cfPageTrampoline(const freeink::ui::ActionEvent& event, void* user);
  // syncListViewport's CrossFade branch: chooses the page; false in the stock look.
  bool cfSyncList(freeink::ui::ListProps& props, int selectionOffset);
  // The row ends the pager measures and draws with (cfRowOpens, cfRowChosen).
  CfListPager::RowInfo cfRowInfo() const;
  void cfRequestPage(int step);
  // The keys' pass in the CrossFade look on a reader without a touchscreen (after handleButtons(): Back, Confirm).
  void cfFocusKeys();
  CfListPager cfPager_;
  cf::ui::FocusKeys cfKeys_;
};
