#pragma once
#include <FreeInkUIGfxRenderer.h>
#include <GfxRenderer.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <utility>

#include "KeyPressQueue.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

enum class InputType { Text, Password, Url };

namespace cfkeyboard {
struct State;  // components/CfKeyboard.h (the CrossFade look)
}

// Text entry on the FreeInkUI keyboard component: the SDK layout tables and
// keyboard() do the key rendering and hit-rect registration, InteractionBuffer
// routes taps/long-presses, and this activity owns the text field, cursor
// editing, and the URL snippet layouts.
class KeyboardEntryActivity : public Activity {
 public:
  explicit KeyboardEntryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                 std::string title = "Enter Text", std::string initialText = "",
                                 const size_t maxLength = 0, InputType inputType = InputType::Text)
      : Activity("KeyboardEntry", renderer, mappedInput),
        title(std::move(title)),
        text(std::move(initialText)),
        maxLength(maxLength),
        inputType(inputType) {}

  // A small label over the field in the CrossFade look ("PASSWORD" under a network's name).
  void setFieldLabel(std::string label) { fieldLabel = std::move(label); }

  // 7a-16: a row under the field in the CrossFade look (the Library search's "Find books"), drawn by the caller from
  // the text as it is typed. A tap on it ends the keyboard with the text, as Done does, and KeyboardResult::row set.
  // The area feedback shows a typed letter in the field alone (a small refresh): the row catches up in a full frame
  // once typing pauses (kFieldRowPauseMs). The keys and their feedback are as without it.
  struct FieldRow {
    void* ctx = nullptr;
    // The row's height for this text, w wide (0: no row now).
    int (*height)(void* ctx, const GfxRenderer& r, const std::string& text, int w) = nullptr;
    // Draws it at x, y, w wide (the field's left edge and width), its height as height() said.
    void (*draw)(void* ctx, const GfxRenderer& r, int x, int y, int w, const std::string& text) = nullptr;
  };
  void setFieldRow(const FieldRow& row) { fieldRow = row; }

  // How a key press shows on a touch screen in the CrossFade look.
  //   Area   the key inverted at finger-down by itself, in a small-area refresh, and the letter at lift in another;
  //          panels whose driver refreshes a small area quickly (GfxRenderer::displayRegion: the Picco). The default
  //          there.
  //   One    one full refresh per key at lift, the key inverted in that frame. Every other panel, button-only readers,
  //          the other themes, and night mode.
  //   Stock  upstream CrossPoint: a full refresh at finger-down showing the held key, another for the letter. For
  //          comparing by feel only.
  enum class KeyFeedback : uint8_t { Area, One, Stock };
  // CMD:KBD MODE (development builds): the feedback until restart, from the keyboard's next full frame (opening it, a
  // layer change). Area falls back to One where the panel has no small-area refresh. Logged.
  static void setFeedbackOverride(KeyFeedback mode);
  static const char* feedbackName(KeyFeedback mode);

  // The object is under 3 KB (two generations of key rects, the press queue, the area feedback's state and timing
  // log, the strings), under the 4 KB below which every new is served from internal RAM first, the memory the
  // earbuds and the radio's Wi-Fi need. So it is made in PSRAM, whichever way it is created (new, new
  // (std::nothrow), make_unique, makeUniqueNoThrow), with the normal heap as the fallback when PSRAM has no room
  // (psram::alloc). Nothing in it is a DMA buffer or read by an interrupt: both tasks that use it run with the flash
  // cache on, and its atomics are only loaded and stored.
  static void* operator new(std::size_t bytes);
  static void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept;
  static void operator delete(void* p) noexcept;
  static void operator delete(void* p, const std::nothrow_t&) noexcept;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Holds a repaint back while presses wait for the render lock (applyPresses() asks for it with them). A repaint
  // asked for this way is a full frame; the area feedback's own small refreshes come through requestGlassPass().
  void requestUpdate(bool immediate = false) override;
  bool preventAutoSleep() override { return true; }

 private:
  std::string title;
  std::string text;
  size_t maxLength;
  InputType inputType;
  bool passwordVisible = false;

  ButtonNavigator buttonNavigator;

  // Keyboard layers. The letter/symbol layers come from the SDK's builtin
  // layouts (with the always-visible number row); the URL layers are
  // app-defined tables in the .cpp.
  freeink::ui::KeyboardLayoutId layoutId = freeink::ui::KeyboardLayoutId::QwertyEn;
  // Asks the SDK for a layout variant with the language key. Only the Latin
  // layouts honour it; the Cyrillic, Hebrew and Arabic tables carry the key
  // either way.
  // Resolved once in onEnter(): the set cannot change while a keyboard is on
  // screen, and currentLayout() runs on every loop pass.
  bool showLangKey = false;
  bool shifted = false;
  bool symbols = false;
  bool urlPanel = false;  // URL snippet panel replaces the letter layer

  // Key hit rects registered by the keyboard component during render(); loop()
  // routes touch snapshots against them. The 5-row EN layout registers 41 keys,
  // Cyrillic's wider rows (12/11/11 against 10/9/9) exactly 48, so 56 restores
  // the headroom. Two generations of 16-byte entries: 256 bytes for the eight
  // extra slots, no heap.
  freeink::ui::InteractionBuffer<56> interactions;

  // GPIO selection over the current layout grid (row/col in layout terms;
  // the bottom action row is just the last row).
  int selRow = 0;
  int selCol = 0;

  bool confirmHeld = false;
  bool confirmLongHandled = false;

  // 8a, the CrossFade look on a reader without a touchscreen: Up from the top row of keys takes the ring to the row
  // under the field where there is one (the Library search's "Find books"), Down brings it back to the keys; Confirm
  // there is a tap on it. Above::None: the ring is on the key at selRow, selCol. (A password's eye is reached as on the
  // stock keyboard: Up held for the caret, Right held, Confirm.)
  enum class Above : uint8_t { None, FieldRow };
  Above aboveKeys = Above::None;
  Above cfAboveTarget() const;  // what Up from the top row reaches (None: it goes round, as the stock keyboard)
  bool cfAboveStep(int delta);  // true when the ring went to it or came back from it

  bool cursorMode = false;
  bool togglePos = false;
  size_t cursorPos = 0;  // byte offset into text (always on a code point boundary)
  bool upHeld = false;
  bool upLongHandled = false;
  bool downHeld = false;
  bool downLongHandled = false;
  bool rightHeld = false;
  bool rightLongHandled = false;
  size_t savedCursorPos = 0;
  size_t rightStartCursorPos = 0;

  // Tap/hold routing (threshold long-press, release swallow, slide re-arm)
  // lives in the SDK; loop() feeds it the level-triggered touch state.
  freeink::ui::TouchHoldRouter touchRouter;

  // loop() runs on the main task while render() rebuilds the interaction
  // table on the render task; render() opts `interactions` into the SDK's
  // double-buffered publish cycle (beginPublishCycle()/publish()) so
  // TouchHoldRouter's routePublished()-based reads in loop() always see a
  // complete, previously-published table, never one mid-rebuild — no taps
  // dropped for that reason anymore. interactionsReady itself gates only
  // before the very first publish (nothing registered yet). Do not clear it
  // for later renders: the point of retaining the published generation is
  // that loop() can keep routing a release while the next frame is built.
  // atomic (not volatile) so the flag also orders the first table publication
  // on dual-core targets.
  std::atomic<bool> interactionsReady{false};

  int delPressCount = 0;
  bool hintVisible = false;
  unsigned long hintShowTime = 0;

  // Presses that change the text or the keys go through `presses` (KeyPressQueue.h): loop() recognises them on the
  // main task and applies them only while it holds the render lock, so the render task never draws a text that is
  // being changed, and the presses made during a refresh come out together, in order, in the next frame.
  enum class PressKind : uint8_t {
    Key,         // a key tapped or chosen with Confirm (activateValue)
    Hold,        // a key held on the screen (its long-press symbol, Delete's clear-all)
    ButtonHold,  // Confirm held on the selected key (clearAllOrAlt: the symbol only when there is one)
    Cursor,      // a tap in the field: the caret to `position`
    Down,        // Area and Stock feedback: a finger came down on key `value` (shown pressed while it stays)
    Lift,        // ... and left without typing (slid off the key, or let go after a long-press)
  };
  struct Press {
    PressKind kind = PressKind::Key;
    bool touch = false;  // made on the screen (haptics, and the selection follows the key)
    int16_t value = 0;
    uint32_t position = 0;
    uint32_t atMs = 0;  // when the press was recognised (the timing log)
  };
  // A tap is two presses with the area feedback (Down, Key): room for twelve taps within one refresh.
  KeyPressQueue<Press, 24> presses;
  bool repaintAfterPresses = false;  // a repaint asked for while presses waited (requestUpdate())
  void queuePress(PressKind kind, int16_t value, uint32_t position = 0, bool touch = false);
  void applyPresses();

  // --- Press feedback modes (KeyFeedback) ---
  // The mode the keyboard runs, settled at each full frame (render task, under the render lock) and read by loop() to
  // know whether finger-downs matter.
  std::atomic<KeyFeedback> feedback{KeyFeedback::One};
  KeyFeedback resolveFeedback() const;
  bool feedbackLogged = false;  // the mode is logged once per keyboard, at its first frame
  // The key under the finger as loop() last queued it (Down), until its Key or Lift is queued. Main task only.
  int16_t fingerKey = INT16_MIN;
  // The published key under a screen point (the undelayed touch-down point: a tap types the key under its down
  // point, so this is the key the lift will type); NO_KEY when none.
  int16_t keyAt(int x, int y) const;

  // Area feedback: the glass the render task brings in line one small-area refresh per frame (KeyPressQueue.h,
  // KeyGlass). Only touched under the render lock.
  KeyGlass glass;
  uint32_t frameVisit = 0;     // the screen visit whose full frame is on the glass (another screen drew since: full)
  bool frameOnGlass = false;   // a full frame of this keyboard was shown
  uint32_t regionsSinceFull = 0;
  GlassRect regionsArea;       // what the small-area refreshes since the last full frame covered (ghost hygiene)
  bool panelHeld = false;      // the panel's power was brought up for region refreshes (released at exit)
  // Set by loop() (no lock), read by the render task: a full frame is wanted (anything but the area feedback's own
  // work: a layer change, the caret, the eye, a repaint from elsewhere) / the ghost-hygiene clean is due / the render
  // task asked loop() for the next small-area refresh / how many of the frames asked for are the area feedback's own.
  std::atomic<bool> fullWanted{false};
  std::atomic<bool> cleanWanted{false};
  std::atomic<bool> glassWorkLeft{false};
  std::atomic<uint32_t> glassAsks{0};
  std::atomic<uint32_t> regionsSinceFullSeen{0};  // regionsSinceFull for loop() (ghost hygiene)
  uint32_t lastTouchMs = 0;                       // main task: last touch or press (ghost hygiene's pause)
  // A frame for the area feedback's own work (no full frame implied).
  void requestGlassPass();
  // render(): one small-area refresh toward the wanted glass. False: a full frame is needed instead.
  bool glassPass();
  // The text field drawn again over its box (the CrossFade look).
  void redrawCfField();
  // After any full frame: the glass shows it (`pressed` inverted), the mode for the frames after it, the panel's power.
  void fullFrameShown(int16_t pressed);

  // The timing log (KBD, debug level), one line per key: finger-down -> key shown and lift -> letter shown, with what
  // showed each (a small-area refresh and its bytes, or a full frame). Render lock.
  struct KeyTiming {
    int16_t value = INT16_MIN;
    uint32_t downMs = 0;     // 0: no finger-down seen (One, buttons)
    uint32_t keyShownMs = 0;
    bool keyByRegion = false;
    uint32_t keyBytes = 0;
    uint32_t liftMs = 0;     // 0: not typed yet (the finger is still down)
    bool hold = false;       // typed by a long-press (the time is from the hold's threshold)
  };
  static constexpr size_t TIMING_SLOTS = 8;
  KeyTiming timings[TIMING_SLOTS];
  size_t timingCount = 0;
  KeyTiming* openTiming(int16_t value);  // the latest key not typed yet with this value (or any, for NO_KEY)
  KeyTiming& addTiming(int16_t value, uint32_t downMs);
  void dropTiming(size_t i);
  // A refresh showed the key under the finger / the letters typed so far.
  void timingKeyShown(int16_t value, uint32_t atMs, bool region, uint32_t bytes);
  void timingLettersShown(uint32_t atMs, bool region, uint32_t bytes, uint32_t drawMs, uint32_t displayMs);

  // One feedback: the key of the last applied press, drawn inverted in the next frame (the one that shows what it
  // typed), then plain again (KeyPressQueue.h, keyFlashRestoreDue). Written under the render lock; the flags loop()
  // reads without it are atomic.
  static constexpr int16_t NO_KEY = INT16_MIN;
  int16_t flashValue = NO_KEY;
  std::atomic<bool> flashOnScreen{false};
  std::atomic<uint32_t> flashShownAtMs{0};
  // render(): takes the flash for the frame being drawn, then shows the frame (a full fast refresh) with `pressed`
  // inverted in it, notes the flash on screen, settles the glass state and logs the timing.
  int16_t takeFrameFlash();
  void showFrame(int16_t flash, int16_t pressed, uint32_t drawStartMs);

  void onComplete(std::string text);
  void onCancel();
  bool cursorPositionFromPoint(int x, int y, size_t& position) const;
  std::string displayTextForCurrentState() const;
  // Advance of s[start, end) measured in place by temporarily null-terminating
  // at `end` — avoids a substr temporary per measurement.
  int measureRange(std::string& s, int start, int end) const;
  bool rangeIsRtl(std::string& s, int start, int end) const;
  // Largest line end in (start, s.length()] whose advance fits maxWidth.
  // Binary search over the monotonic prefix advance; always advances at least
  // one byte so an oversized glyph cannot stall the wrap loop.
  int lineBreakEnd(std::string& s, int start, int maxWidth) const;

  const freeink::ui::KeyboardLayout& currentLayout() const;
  const freeink::ui::KeyboardKey* selectedKey() const;
  int selectedLogicalIndex() const;
  void clampSelection();
  void moveSelectionRow(int delta);
  void moveSelectionCol(int delta);
  bool syncSelectionToValue(int16_t value);
  // The key with this value on the current layer (row and column in layout terms).
  bool findKey(int16_t value, int& row, int& col) const;
  // The key a press shows pressed: its own, or, when the press changed the layer, the key in its place (row, col
  // on the layer it was made on).
  int16_t flashKeyFor(int16_t value, int row, int col) const;
  // Handles one key activation (by stable key id). Returns true when the
  // screen needs a repaint; OK/cancel finish the activity instead.
  bool activateValue(int16_t value, bool longPress);
  // Confirm held on a key: Delete clears the text, a key with a long-press symbol types it. False when the key has
  // neither (its release then types the key). altOrClearFor() answers without changing anything.
  bool clearAllOrAlt(int16_t value);
  bool altOrClearFor(int16_t value) const;

  void insertUtf8(const char* out);
  bool backspaceUtf8();
  static size_t utf8Prev(const std::string& s, size_t pos);
  static size_t utf8Next(const std::string& s, size_t pos);

  freeink::ui::Rect keyboardRect() const;

  // The CrossFade look: the page header, an optional label, a framed one-line field with the caret (a password
  // masked, with a show / hide eye in it), the CrossFade keyboard (CfKeyboard.h); no tips.
  struct CfField {
    int x, y, w, h;    // the frame
    int textX, textW;  // the text's box inside it
    int offset;        // how far a long text is scrolled to keep the caret in view (left to right only)
    bool rtl;          // set right to left (it holds a right-to-left letter): kept to the right edge
    int eyeX;          // the eye's box (passwords), 0 when none
  };
  CfField cfField() const;
  std::string cfDisplay(size_t upTo) const;
  // Draws the frame (render() shows it); `pressed` is the key drawn pressed.
  void renderCf(int16_t pressed);
  // The field's frame, text, caret and eye, on white (renderCf, redrawCfField).
  void drawCfField(const CfField& f);
  // How the keyboard looks now (CfKeyboard.h), with `pressed` drawn inverted.
  cfkeyboard::State cfKeyState(int16_t pressed) const;
  bool cfCursorFromPoint(int x, int y, size_t& position) const;
  bool cfEyeTapped(int x, int y) const;
  std::string fieldLabel;
  // setFieldRow(): the row, the text it shows on the panel (a hash, set by the render task) and the text a full frame
  // was last asked for (main task), so a pause asks once.
  FieldRow fieldRow;
  std::atomic<uint32_t> fieldRowShown{0};
  uint32_t fieldRowAsked = 0;
  static constexpr uint32_t kFieldRowPauseMs = 450;
  static constexpr int kFieldRowGap = 6;
  bool fieldRowHit(int x, int y) const;
  static uint32_t fieldRowSig(const std::string& s);

  static constexpr uint16_t LONG_PRESS_MS = 500;
  static constexpr uint16_t DEL_LONG_PRESS_MS = 1500;
  static constexpr uint16_t TOUCH_LONG_PRESS_MS = 350;
  static constexpr uint16_t TOUCH_DEL_LONG_PRESS_MS = 900;
  // How long a pressed key stays inverted when no other press follows (keyFlashRestoreDue). Longer than the pause
  // between two keys while typing, so typing never waits behind a refresh that only puts a key back.
  static constexpr uint32_t KEY_FLASH_MS = 1500;
  // Area feedback's ghost hygiene (KeyPressQueue.h, glassCleanDue): after more than this many small-area refreshes
  // since the last full frame, one ordinary full refresh once typing has paused this long, re-driving what they
  // covered.
  static constexpr uint32_t KEY_REGIONS_BEFORE_CLEAN = 30;
  static constexpr uint32_t KEY_CLEAN_PAUSE_MS = 2000;

  // App-specific key id: toggles the URL snippet panel (URL fields only).
  static constexpr int16_t URL_PANEL_KEY = -3;
};
