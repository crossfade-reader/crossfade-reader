#include "KeyboardEntryActivity.h"

#include <BidiUtils.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <PsramAlloc.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "HapticFeedback.h"
#include "KeyboardLayoutSet.h"
#include "MappedInputManager.h"
#include "audio/AudioConfig.h"
#include "components/UITheme.h"
#include "crossfade/ui/CfTheme.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO
#include "components/CfKeyboard.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfList.h"
#endif

namespace fui = freeink::ui;

namespace {

constexpr fui::ActionId ACTION_KEY = 1;
constexpr int KEYBOARD_MIN_GAP = 6;
constexpr int KEYBOARD_PANEL_PADDING = 4;
constexpr int BUTTON_KEY_HEIGHT = 42;
constexpr int BUTTON_KEYBOARD_HINT_GAP = 4;

int keyboardGap(const ThemeMetrics& metrics) { return std::max(metrics.keyboardKeySpacing, KEYBOARD_MIN_GAP); }

// A key as the timing log names it: its character, or what it does.
void keyName(const int16_t value, char* out, const size_t size) {
  if (value > 32 && value < 127) {
    snprintf(out, size, "'%c'", static_cast<char>(value));
    return;
  }
  const char* word = value == fui::QWERTY_KEY_SPACE       ? "space"
                     : value == fui::QWERTY_KEY_BACKSPACE ? "delete"
                     : value == fui::QWERTY_KEY_SHIFT     ? "shift"
                     : value == fui::QWERTY_KEY_MODE      ? "mode"
                     : value == fui::QWERTY_KEY_LANG      ? "language"
                                                          : nullptr;
  if (word) {
    snprintf(out, size, "%s", word);
  } else {
    snprintf(out, size, "%d", static_cast<int>(value));
  }
}

int keyboardKeysHeight(const ThemeMetrics& metrics, const int rows, const bool hasTouch) {
  const int keyHeight = hasTouch ? metrics.keyboardKeyHeight : BUTTON_KEY_HEIGHT;
  return rows * keyHeight + (rows > 1 ? (rows - 1) * keyboardGap(metrics) : 0) + KEYBOARD_PANEL_PADDING * 2;
}

// ---------------------------------------------------------------------------
// URL layers. The SDK builtin layouts have no URL variant (":", "/", ".", the
// snippet panel), so these are app-defined tables over the same public
// KeyboardLayout structs. URLs are ASCII, so the letter rows are EN-arranged
// regardless of UI language.
// ---------------------------------------------------------------------------

constexpr uint8_t URL_KEY_WIDTH = 2;
constexpr uint8_t URL_WIDE_CONTROL_WIDTH = 3;

#define UK(label, output, value) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, URL_KEY_WIDTH, true, nullptr }
#define UKA(label, output, value, alt) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, URL_KEY_WIDTH, true, alt }
#define UKW(label, output, value, units) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, units *URL_KEY_WIDTH, true, nullptr }
#define UKS(label, kind, value, units) \
  fui::KeyboardKey { label, nullptr, kind, fui::StateNormal, value, units *URL_KEY_WIDTH, true, nullptr }
#define UK15(label, kind, value) \
  fui::KeyboardKey { label, nullptr, kind, fui::StateNormal, value, URL_WIDE_CONTROL_WIDTH, true, nullptr }

constexpr int16_t URL_PANEL_VALUE = -3;  // mirrors KeyboardEntryActivity::URL_PANEL_KEY

const fui::KeyboardKey URL_NUM_ROW[] = {UKA("1", "1", '1', "!"), UKA("2", "2", '2', "@"), UKA("3", "3", '3', "#"),
                                        UKA("4", "4", '4', "$"), UKA("5", "5", '5', "%"), UKA("6", "6", '6', "^"),
                                        UKA("7", "7", '7', "&"), UKA("8", "8", '8', "*"), UKA("9", "9", '9', "("),
                                        UKA("0", "0", '0', ")")};

const fui::KeyboardKey URL_ROW1[] = {UK("q", "q", 'q'), UK("w", "w", 'w'), UK("e", "e", 'e'), UK("r", "r", 'r'),
                                     UK("t", "t", 't'), UK("y", "y", 'y'), UK("u", "u", 'u'), UK("i", "i", 'i'),
                                     UK("o", "o", 'o'), UK("p", "p", 'p')};
const fui::KeyboardKey URL_ROW2[] = {UK("a", "a", 'a'), UK("s", "s", 's'), UK("d", "d", 'd'),
                                     UK("f", "f", 'f'), UK("g", "g", 'g'), UK("h", "h", 'h'),
                                     UK("j", "j", 'j'), UK("k", "k", 'k'), UK("l", "l", 'l')};
const fui::KeyboardKey URL_ROW3[] = {UK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                     UK("z", "z", 'z'),
                                     UK("x", "x", 'x'),
                                     UK("c", "c", 'c'),
                                     UK("v", "v", 'v'),
                                     UK("b", "b", 'b'),
                                     UK("n", "n", 'n'),
                                     UK("m", "m", 'm'),
                                     UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};
// URLs have no spaces, so the URL bottom row spends the space slot on ":",
// "/", "." and the snippet-panel toggle instead (the legacy keyboard did the
// same with its "URL" key).
const fui::KeyboardKey URL_BOTTOM[] = {UKS("?123", fui::KeyKind::Mode, fui::QWERTY_KEY_MODE, 2),
                                       UK(":", ":", ':'),
                                       UK("/", "/", '/'),
                                       UK(".", ".", '.'),
                                       UKW("URL", nullptr, URL_PANEL_VALUE, 3),
                                       UKS("OK", fui::KeyKind::Ok, fui::QWERTY_KEY_ENTER, 2)};

const fui::KeyboardKey URL_SHIFT_ROW1[] = {UK("Q", "Q", 'Q'), UK("W", "W", 'W'), UK("E", "E", 'E'), UK("R", "R", 'R'),
                                           UK("T", "T", 'T'), UK("Y", "Y", 'Y'), UK("U", "U", 'U'), UK("I", "I", 'I'),
                                           UK("O", "O", 'O'), UK("P", "P", 'P')};
const fui::KeyboardKey URL_SHIFT_ROW2[] = {UK("A", "A", 'A'), UK("S", "S", 'S'), UK("D", "D", 'D'),
                                           UK("F", "F", 'F'), UK("G", "G", 'G'), UK("H", "H", 'H'),
                                           UK("J", "J", 'J'), UK("K", "K", 'K'), UK("L", "L", 'L')};
const fui::KeyboardKey URL_SHIFT_ROW3[] = {UK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                           UK("Z", "Z", 'Z'),
                                           UK("X", "X", 'X'),
                                           UK("C", "C", 'C'),
                                           UK("V", "V", 'V'),
                                           UK("B", "B", 'B'),
                                           UK("N", "N", 'N'),
                                           UK("M", "M", 'M'),
                                           UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};

// Snippet keys: multi-character outputs, stable ids above the localized-key
// range so they never collide with layout key ids.
const fui::KeyboardKey URL_SNIP_ROW1[] = {UK("https://", "https://", 2001), UK("www.", "www.", 2002),
                                          UK(".com", ".com", 2003)};
const fui::KeyboardKey URL_SNIP_ROW2[] = {UK("http://", "http://", 2004), UK("192.168.", "192.168.", 2005),
                                          UK(".org", ".org", 2006)};
const fui::KeyboardKey URL_SNIP_ROW3[] = {UK("/opds", "/opds", 2007), UK(":8080", ":8080", 2008),
                                          UK(".net", ".net", 2009)};
const fui::KeyboardKey URL_SNIP_BOTTOM[] = {UKS("abc", fui::KeyKind::Mode, fui::QWERTY_KEY_MODE, 2),
                                            UKW("URL", nullptr, URL_PANEL_VALUE, 3),
                                            UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE),
                                            UKS("OK", fui::KeyKind::Ok, fui::QWERTY_KEY_ENTER, 2)};

#undef UK
#undef UKA
#undef UKW
#undef UKS
#undef UK15

const fui::KeyboardRow URL_ROWS[] = {
    {URL_NUM_ROW, 10, 0}, {URL_ROW1, 10, 0}, {URL_ROW2, 9, 1}, {URL_ROW3, 9, 0}, {URL_BOTTOM, 6, 0}};
const fui::KeyboardRow URL_SHIFT_ROWS[] = {
    {URL_NUM_ROW, 10, 0}, {URL_SHIFT_ROW1, 10, 0}, {URL_SHIFT_ROW2, 9, 1}, {URL_SHIFT_ROW3, 9, 0}, {URL_BOTTOM, 6, 0}};
const fui::KeyboardRow URL_SNIP_ROWS[] = {
    {URL_SNIP_ROW1, 3, 0}, {URL_SNIP_ROW2, 3, 0}, {URL_SNIP_ROW3, 3, 0}, {URL_SNIP_BOTTOM, 4, 0}};

const fui::KeyboardLayout URL_LAYOUT{URL_ROWS, 5};
const fui::KeyboardLayout URL_SHIFT_LAYOUT{URL_SHIFT_ROWS, 5};
const fui::KeyboardLayout URL_SNIPPET_LAYOUT{URL_SNIP_ROWS, 4};

}  // namespace

// PSRAM first (the header says why). free() takes a block from either heap, as the toolchain's operator delete does.
void* KeyboardEntryActivity::operator new(const std::size_t bytes) {
  void* p = psram::alloc(bytes);
  if (!p) std::abort();  // what the toolchain's operator new does in this build (no exceptions)
  return p;
}
void* KeyboardEntryActivity::operator new(const std::size_t bytes, const std::nothrow_t&) noexcept {
  return psram::alloc(bytes);
}
void KeyboardEntryActivity::operator delete(void* p) noexcept { std::free(p); }
void KeyboardEntryActivity::operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }

namespace {
// CMD:KBD MODE: the feedback chosen from the console until restart; -1 lets the panel decide.
std::atomic<int> feedbackOverride{-1};

// 8a: the CrossFade look on a reader without a touchscreen, where the buttons' chosen key wears the keys' ring.
bool cfKeysRing() {
#if CROSSFADE_AUDIO
  return cf::active() && cf::ui::focusShown();
#else
  return false;
#endif
}
}  // namespace

void KeyboardEntryActivity::setFeedbackOverride(const KeyFeedback mode) {
  feedbackOverride.store(static_cast<int>(mode));
  LOG_INF("KBD", "Feedback mode %s until restart, from the keyboard's next full frame", feedbackName(mode));
}

const char* KeyboardEntryActivity::feedbackName(const KeyFeedback mode) {
  switch (mode) {
    case KeyFeedback::Area:
      return "area";
    case KeyFeedback::One:
      return "one";
    case KeyFeedback::Stock:
      return "stock";
  }
  return "?";
}

KeyboardEntryActivity::KeyFeedback KeyboardEntryActivity::resolveFeedback() const {
  // The other themes draw their keys with fui::keyboard(), which has no single-key redraw; a button-only reader has
  // no finger to show.
  if (!cf::active() || !mappedInput.hasTouch()) return KeyFeedback::One;
  const int chosen = feedbackOverride.load();
  const KeyFeedback mode = chosen < 0 ? KeyFeedback::Area : static_cast<KeyFeedback>(chosen);
  // No small-area refresh on this panel or in this state (another reader, night mode, the fading fix): a full refresh
  // at finger-down would be the slow stock keyboard, so one full refresh per key at lift, as before.
  if (mode == KeyFeedback::Area && !renderer.canDisplayRegion()) return KeyFeedback::One;
  return mode;
}

int16_t KeyboardEntryActivity::keyAt(const int x, const int y) const {
  fui::Interaction hit;
  if (!interactions.hitPublished(static_cast<int16_t>(x), static_cast<int16_t>(y), ACTION_KEY, hit)) return NO_KEY;
  return hit.value;
}

void KeyboardEntryActivity::onEnter() {
  Activity::onEnter();
  cursorPos = text.length();
  // URL layers are EN-arranged app tables; everything else opens on the UI
  // language's layout, or on an enabled one if the user switched that off.
  layoutId = inputType == InputType::Url ? fui::KeyboardLayoutId::QwertyEn : keyboard_layouts::startingLayout();
  // The key only earns its slot in the bottom row with somewhere to go.
  const uint16_t enabledLayouts = keyboard_layouts::enabled();
  showLangKey = (enabledLayouts & (enabledLayouts - 1)) != 0;
  shifted = false;
  symbols = false;
  urlPanel = false;
  cursorMode = false;
  togglePos = false;
  passwordVisible = false;
  selRow = 0;
  selCol = 0;
  aboveKeys = Above::None;
  delPressCount = 0;
  hintVisible = false;
  hintShowTime = 0;
  rightHeld = false;
  rightLongHandled = false;
  savedCursorPos = 0;
  rightStartCursorPos = 0;
  touchRouter.reset();
  touchRouter.holdMs = TOUCH_LONG_PRESS_MS;
  touchRouter.overrideHoldMs = TOUCH_DEL_LONG_PRESS_MS;
  interactionsReady = false;
  presses.clear();
  flashValue = NO_KEY;
  flashOnScreen = false;
  feedback = KeyFeedback::One;  // settled by the first frame (fullFrameShown)
  feedbackLogged = false;
  fingerKey = NO_KEY;
  glass = KeyGlass{};
  frameOnGlass = false;
  frameVisit = 0;
  regionsSinceFull = 0;
  regionsSinceFullSeen = 0;
  regionsArea = GlassRect{};
  fullWanted = false;
  cleanWanted = false;
  glassWorkLeft = false;
  glassAsks = 0;
  timingCount = 0;
  lastTouchMs = millis();
  requestUpdate();
}

void KeyboardEntryActivity::onExit() {
  // The area feedback kept the panel's power up between its small refreshes: let it go with the keyboard (onExit runs
  // under the render lock).
  if (panelHeld) {
    renderer.releaseRegionPower();
    panelHeld = false;
  }
  Activity::onExit();
}

const fui::KeyboardLayout& KeyboardEntryActivity::currentLayout() const {
  if (symbols) return fui::builtinKeyboardLayout(layoutId, shifted, true);
  if (inputType == InputType::Url) {
    if (urlPanel) return URL_SNIPPET_LAYOUT;
    return shifted ? URL_SHIFT_LAYOUT : URL_LAYOUT;
  }
  return fui::builtinKeyboardLayout(layoutId, shifted, false, /*numberRow=*/true, showLangKey);
}

const fui::KeyboardKey* KeyboardEntryActivity::selectedKey() const {
  const fui::KeyboardLayout& layout = currentLayout();
  if (selRow < 0 || selRow >= layout.rowCount) return nullptr;
  const fui::KeyboardRow& row = layout.rows[selRow];
  if (selCol < 0 || selCol >= row.count) return nullptr;
  return &row.keys[selCol];
}

int KeyboardEntryActivity::selectedLogicalIndex() const {
  const fui::KeyboardLayout& layout = currentLayout();
  int index = 0;
  for (int r = 0; r < selRow && r < layout.rowCount; r++) {
    index += layout.rows[r].count;
  }
  return index + selCol;
}

void KeyboardEntryActivity::clampSelection() {
  const fui::KeyboardLayout& layout = currentLayout();
  if (layout.rowCount == 0) {
    selRow = 0;
    selCol = 0;
    return;
  }
  if (selRow < 0) selRow = 0;
  if (selRow >= layout.rowCount) selRow = layout.rowCount - 1;
  const int cols = layout.rows[selRow].count;
  if (selCol < 0) selCol = 0;
  if (selCol >= cols) selCol = cols > 0 ? cols - 1 : 0;
}

void KeyboardEntryActivity::moveSelectionRow(const int delta) {
  const fui::KeyboardLayout& layout = currentLayout();
  if (layout.rowCount == 0) return;
  const int oldCols = selRow < layout.rowCount ? layout.rows[selRow].count : 1;
  selRow = (selRow + delta + layout.rowCount) % layout.rowCount;
  const int newCols = layout.rows[selRow].count;
  // Proportional column mapping keeps vertical travel intuitive between rows
  // of different key counts (e.g. a 10-key letter row over a 6-key bottom row).
  if (oldCols > 0 && newCols > 0 && oldCols != newCols) {
    selCol = selCol * newCols / oldCols;
  }
  clampSelection();
}

void KeyboardEntryActivity::moveSelectionCol(const int delta) {
  const fui::KeyboardLayout& layout = currentLayout();
  if (selRow < 0 || selRow >= layout.rowCount) return;
  const int cols = layout.rows[selRow].count;
  if (cols <= 0) return;
  selCol = (selCol + delta + cols) % cols;
}

bool KeyboardEntryActivity::syncSelectionToValue(const int16_t value) {
  int r = 0;
  int c = 0;
  if (!findKey(value, r, c)) return false;
  selRow = r;
  selCol = c;
  return true;
}

bool KeyboardEntryActivity::findKey(const int16_t value, int& row, int& col) const {
  const fui::KeyboardLayout& layout = currentLayout();
  for (int r = 0; r < layout.rowCount; r++) {
    for (int c = 0; c < layout.rows[r].count; c++) {
      if (layout.rows[r].keys[c].value == value) {
        row = r;
        col = c;
        return true;
      }
    }
  }
  return false;
}

int16_t KeyboardEntryActivity::flashKeyFor(const int16_t value, const int row, const int col) const {
  int r = 0;
  int c = 0;
  if (findKey(value, r, c)) return value;
  // The press changed the layer (Shift lets go after a capital): the key in its place on the layer now shown.
  const fui::KeyboardLayout& layout = currentLayout();
  if (row < 0 || row >= layout.rowCount || col < 0 || col >= layout.rows[row].count) return NO_KEY;
  return layout.rows[row].keys[col].value;
}

size_t KeyboardEntryActivity::utf8Prev(const std::string& s, size_t pos) {
  if (pos == 0) return 0;
  pos--;
  while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos--;
  return pos;
}

size_t KeyboardEntryActivity::utf8Next(const std::string& s, size_t pos) {
  if (pos >= s.length()) return s.length();
  pos++;
  while (pos < s.length() && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos++;
  return pos;
}

void KeyboardEntryActivity::insertUtf8(const char* out) {
  if (!out || !*out) return;
  const size_t n = strlen(out);
  if (maxLength != 0 && text.length() + n > maxLength) return;
  if (cursorPos > text.length()) cursorPos = text.length();
  text.insert(cursorPos, out, n);
  cursorPos += n;
}

bool KeyboardEntryActivity::backspaceUtf8() {
  if (text.empty() || cursorPos == 0) return false;
  const size_t prev = utf8Prev(text, cursorPos);
  text.erase(prev, cursorPos - prev);
  cursorPos = prev;
  return true;
}

bool KeyboardEntryActivity::activateValue(const int16_t value, const bool longPress) {
  switch (value) {
    case fui::QWERTY_KEY_SHIFT:
      delPressCount = 0;
      hintVisible = false;
      // Letters: case toggle. Symbols: pages between "?123" and "#+=".
      shifted = !shifted;
      clampSelection();
      return true;
    case fui::QWERTY_KEY_MODE:
      delPressCount = 0;
      hintVisible = false;
      if (urlPanel) {
        urlPanel = false;
      } else {
        symbols = !symbols;
        shifted = false;
      }
      clampSelection();
      return true;
    case fui::QWERTY_KEY_LANG: {
      delPressCount = 0;
      hintVisible = false;
      const fui::KeyboardLayoutId nextId = keyboard_layouts::next(layoutId);
      // The non-Latin tables draw the key even with one layout enabled; a
      // full-screen e-ink repaint for an unchanged keyboard costs a second.
      if (nextId == layoutId) return false;
      layoutId = nextId;
      // Shift is per-layer: carrying it across would strand the new layout in
      // upper case. Row widths differ between scripts (Cyrillic runs 12/11/11
      // against Latin's 10/9/9), so the selection has to be re-clamped.
      shifted = false;
      clampSelection();
      return true;
    }
    case URL_PANEL_KEY:
      delPressCount = 0;
      hintVisible = false;
      urlPanel = !urlPanel;
      symbols = false;
      shifted = false;
      clampSelection();
      return true;
    case fui::QWERTY_KEY_ENTER:
      onComplete(text);
      return false;
    case fui::QWERTY_KEY_BACKSPACE:
      if (longPress) {
        text.clear();
        cursorPos = 0;
        return true;
      }
      delPressCount++;
      if (delPressCount >= 2) {
        hintVisible = true;
        hintShowTime = millis();
      }
      backspaceUtf8();
      return true;
    default: {
      delPressCount = 0;
      hintVisible = false;
      const fui::KeyboardLayout& layer = currentLayout();
      // keyboardAltOutputFor covers explicit alts and the letter case-flip.
      const char* out = longPress ? fui::keyboardAltOutputFor(layer, value) : nullptr;
      if (!out) out = fui::keyboardOutputFor(layer, value);
      if (!out) return false;
      insertUtf8(out);
      if (shifted && !symbols) {
        shifted = false;  // shift auto-releases after one character
        clampSelection();
      }
      return true;
    }
  }
}

bool KeyboardEntryActivity::clearAllOrAlt(const int16_t value) {
  if (value == fui::QWERTY_KEY_BACKSPACE) {
    text.clear();
    cursorPos = 0;
    return true;
  }
  // Explicit alts and the letter case-flip, same as touch long-press.
  const char* alt = fui::keyboardAltOutputFor(currentLayout(), value);
  if (alt) {
    insertUtf8(alt);
    return true;
  }
  return false;
}

bool KeyboardEntryActivity::altOrClearFor(const int16_t value) const {
  return value == fui::QWERTY_KEY_BACKSPACE || fui::keyboardAltOutputFor(currentLayout(), value) != nullptr;
}

void KeyboardEntryActivity::queuePress(const PressKind kind, const int16_t value, const uint32_t position,
                                       const bool touch) {
  Press press;
  press.kind = kind;
  press.value = value;
  press.position = position;
  press.touch = touch;
  press.atMs = millis();
  lastTouchMs = press.atMs;
  if (!presses.push(press)) {
    LOG_ERR("KBD", "Press dropped: %u waiting", static_cast<unsigned>(presses.size()));
  }
  applyPresses();
}

void KeyboardEntryActivity::applyPresses() {
  if (presses.empty()) return;
  // The render task holds the lock while it draws and through the panel's refresh: then the presses wait, and the
  // first loop pass after the refresh applies them all for one frame.
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  const KeyFeedback mode = feedback.load();
  const bool areaMode = mode == KeyFeedback::Area;
  const bool stockMode = mode == KeyFeedback::Stock;
  bool repaint = repaintAfterPresses;  // a full frame
  repaintAfterPresses = false;
  bool glassChanged = false;  // Area: work for the next small-area refresh
  Press press;
  while (presses.pop(press)) {
    bool changed = false;
    // Where the key sits on the layer the press was made on (flashKeyFor).
    int keyRow = -1;
    int keyCol = -1;
    findKey(press.value, keyRow, keyCol);
    switch (press.kind) {
      case PressKind::Down:
        // The key shows pressed while the finger stays: by itself in a small-area refresh (Area), or in a full frame
        // (Stock). One shows it only with its letter.
        if (mode == KeyFeedback::One) continue;
        glass.fingerDown(press.value);
        addTiming(press.value, press.atMs);
        if (stockMode) repaint = true;
        glassChanged = true;
        continue;
      case PressKind::Lift:
        if (glass.held() == NO_KEY) continue;
        // Gone without typing (slid off), or the lift after a long-press that typed already: the key goes back.
        for (size_t i = timingCount; i-- > 0;)
          if (timings[i].value == glass.held() && timings[i].liftMs == 0) {
            if (timings[i].downMs) {
              char name[12];
              keyName(timings[i].value, name, sizeof(name));
              LOG_DBG("KBD", "Key %s %s: let go without typing, %u ms after it went down", name, feedbackName(mode),
                      static_cast<unsigned>(press.atMs - timings[i].downMs));
            }
            dropTiming(i);
            break;
          }
        glass.fingerUp();
        if (stockMode) repaint = true;
        glassChanged = true;
        continue;
      case PressKind::Key:
      case PressKind::Hold: {
        const bool hold = press.kind == PressKind::Hold;
        if (press.touch) syncSelectionToValue(press.value);
        if (press.value == fui::QWERTY_KEY_ENTER) {
          // Done takes the text typed so far; a press after it has no screen left to land on.
          presses.clear();
          activateValue(press.value, hold);
          return;
        }
        // The layer before the press: a press that changes it (Shift, 123, the language, the URL panel, Shift letting
        // go after a capital) redraws every key, which is a full frame.
        const bool wasShifted = shifted;
        const bool wasSymbols = symbols;
        const bool wasUrlPanel = urlPanel;
        const fui::KeyboardLayoutId wasLayout = layoutId;
        changed = activateValue(press.value, hold);
        if (changed && press.touch) haptic_feedback::touchAction(hold);
        if (mode == KeyFeedback::One) break;
        // A tap ends the touch; a long-press leaves the finger down until it lifts (Lift).
        if (press.touch && !hold) glass.fingerUp();
        KeyTiming* timing = openTiming(press.value);
        // A tap types the key under its down point, so its Down's timing has its value; any open one otherwise.
        if (!timing && press.touch && !hold) timing = openTiming(NO_KEY);
        if (!changed) {
          if (timing && !hold) dropTiming(static_cast<size_t>(timing - timings));
          if (stockMode) repaint = true;
          glassChanged = true;
          continue;
        }
        if (!timing) timing = &addTiming(press.value, 0);
        timing->value = press.value;
        timing->liftMs = press.atMs;
        timing->hold = hold;
        const bool layerChanged = shifted != wasShifted || symbols != wasSymbols || urlPanel != wasUrlPanel ||
                                  layoutId != wasLayout;
        if (stockMode || layerChanged) {
          repaint = true;
        } else {
          glass.textChanged();
        }
        glassChanged = true;
        continue;
      }
      case PressKind::ButtonHold:
        changed = clearAllOrAlt(press.value);
        if (changed && mode != KeyFeedback::One) {
          addTiming(press.value, 0).liftMs = press.atMs;
          if (stockMode) repaint = true;
          glass.textChanged();
          glassChanged = true;
          continue;
        }
        break;
      case PressKind::Cursor:
        cursorPos = std::min(static_cast<size_t>(press.position), text.length());
        // The masked text field maps taps per byte; snap back to a boundary so
        // the cursor never lands inside a multi-byte character.
        while (cursorPos > 0 && cursorPos < text.length() && (static_cast<uint8_t>(text[cursorPos]) & 0xC0) == 0x80) {
          cursorPos--;
        }
        repaint = true;
        continue;  // not a key: nothing to show pressed
    }
    if (!changed) continue;
    // One: the key typed shows inverted in the frame that shows its letter. Not for the buttons of a reader without
    // a touchscreen in the CrossFade look (8a): the ring marks the key already, and putting it back would cost each
    // press a second refresh.
    if (!press.touch && cfKeysRing()) {
      repaint = true;
      continue;
    }
    flashValue = flashKeyFor(press.value, keyRow, keyCol);
    addTiming(press.value, 0).liftMs = press.atMs;
    repaint = true;
  }
  if (repaint) {
    requestUpdate();
  } else if (areaMode && glassChanged) {
    requestGlassPass();
  }
}

void KeyboardEntryActivity::requestUpdate(const bool immediate) {
  // Any repaint asked for this way is a full frame (opening, a layer change, the caret, the eye, a key put back in
  // One); the area feedback's own small refreshes come through requestGlassPass().
  fullWanted = true;
  // A frame started while presses wait would show the screen without them and hold up the frame that shows them:
  // the repaint comes when they are applied (applyPresses), in the same frame.
  if (!presses.empty()) {
    repaintAfterPresses = true;
    return;
  }
  Activity::requestUpdate(immediate);
}

void KeyboardEntryActivity::requestGlassPass() {
  glassAsks.fetch_add(1);
  Activity::requestUpdate();
}

int16_t KeyboardEntryActivity::takeFrameFlash() {
  const int16_t flash = flashValue;
  flashValue = NO_KEY;
  return flash;
}

void KeyboardEntryActivity::showFrame(const int16_t flash, const int16_t pressed, const uint32_t drawStartMs) {
  const uint32_t drawEndMs = millis();
  renderer.displayBuffer();
  const uint32_t shownMs = millis();
  flashShownAtMs = shownMs;
  flashOnScreen = flash != NO_KEY;
  if (pressed != NO_KEY && pressed != flash) timingKeyShown(pressed, shownMs, false, 0);
  timingLettersShown(shownMs, false, 0, drawEndMs - drawStartMs, shownMs - drawEndMs);
  fullFrameShown(pressed);
}

void KeyboardEntryActivity::fullFrameShown(const int16_t pressed) {
  glass.frameShown(pressed);
  frameOnGlass = true;
  frameVisit = activityManager.visit();
  regionsSinceFull = 0;
  regionsSinceFullSeen = 0;
  regionsArea = GlassRect{};
  // Settled after the frame: the panel's state is this keyboard's black-and-white frame now, whatever screen was
  // before it (a page with greys, a book).
  const KeyFeedback before = feedback.load();
  const KeyFeedback now = resolveFeedback();
  feedback = now;
  if (!feedbackLogged || now != before) {
    LOG_DBG("KBD", "Feedback: %s", feedbackName(now));
    feedbackLogged = true;
  }
  if (now != KeyFeedback::Area) return;
  // A redraw (the opening frame, the clean) powers the panel off after it, so the first key would wait about 90 ms for
  // the power to come up: bring it up now. It stays up while the keyboard is on screen (onExit lets it go).
  renderer.prepareRegion();
  panelHeld = true;
  // A key went down while this frame was drawn or shown: its own small refresh next.
  if (glass.pending()) glassWorkLeft = true;
}

KeyboardEntryActivity::KeyTiming* KeyboardEntryActivity::openTiming(const int16_t value) {
  for (size_t i = timingCount; i-- > 0;)
    if (timings[i].liftMs == 0 && (value == NO_KEY || timings[i].value == value)) return &timings[i];
  return nullptr;
}

KeyboardEntryActivity::KeyTiming& KeyboardEntryActivity::addTiming(const int16_t value, const uint32_t downMs) {
  if (timingCount == TIMING_SLOTS) dropTiming(0);  // the oldest goes unlogged (eight keys waiting for their letters)
  KeyTiming& t = timings[timingCount++];
  t = KeyTiming{};
  t.value = value;
  t.downMs = downMs;
  return t;
}

void KeyboardEntryActivity::dropTiming(const size_t i) {
  if (i >= timingCount) return;
  for (size_t j = i + 1; j < timingCount; ++j) timings[j - 1] = timings[j];
  --timingCount;
}

void KeyboardEntryActivity::timingKeyShown(const int16_t value, const uint32_t atMs, const bool region,
                                           const uint32_t bytes) {
  for (size_t i = timingCount; i-- > 0;) {
    KeyTiming& t = timings[i];
    if (t.value != value || t.downMs == 0 || t.keyShownMs != 0) continue;
    t.keyShownMs = atMs;
    t.keyByRegion = region;
    t.keyBytes = bytes;
    return;
  }
}

void KeyboardEntryActivity::timingLettersShown(const uint32_t atMs, const bool region, const uint32_t bytes,
                                               const uint32_t drawMs, const uint32_t displayMs) {
  for (size_t i = 0; i < timingCount;) {
    const KeyTiming& t = timings[i];
    if (t.liftMs == 0) {
      ++i;
      continue;
    }
    // One line per key: what showed the key under the finger and how soon, then what showed what it typed.
    char name[12];
    keyName(t.value, name, sizeof(name));
    char down[48];
    if (t.downMs == 0) {
      snprintf(down, sizeof(down), "no finger-down");
    } else if (t.keyShownMs == 0) {
      snprintf(down, sizeof(down), "down->key none (lifted first)");
    } else if (t.keyByRegion) {
      snprintf(down, sizeof(down), "down->key %u ms (region %u B)", static_cast<unsigned>(t.keyShownMs - t.downMs),
               static_cast<unsigned>(t.keyBytes));
    } else {
      snprintf(down, sizeof(down), "down->key %u ms (full)", static_cast<unsigned>(t.keyShownMs - t.downMs));
    }
    if (region) {
      LOG_DBG("KBD", "Key %s %s: %s, %s->letter %u ms (region %u B: draw %u ms, panel %u ms)", name,
              feedbackName(feedback.load()), down, t.hold ? "hold" : "lift", static_cast<unsigned>(atMs - t.liftMs),
              static_cast<unsigned>(bytes), static_cast<unsigned>(drawMs), static_cast<unsigned>(displayMs));
    } else {
      LOG_DBG("KBD", "Key %s %s: %s, %s->letter %u ms (full: draw %u ms, display %u ms)", name,
              feedbackName(feedback.load()), down, t.hold ? "hold" : "lift", static_cast<unsigned>(atMs - t.liftMs),
              static_cast<unsigned>(drawMs), static_cast<unsigned>(displayMs));
    }
    dropTiming(i);
  }
}

std::string KeyboardEntryActivity::displayTextForCurrentState() const {
  std::string displayText = text;
  if (inputType != InputType::Password || passwordVisible) {
    return displayText;
  }

  // Keep byte offsets aligned with text, but never reveal a lone UTF-8 byte.
  const size_t revealEnd = cursorMode ? 0 : std::min(cursorPos, text.length());
  const size_t revealStart = utf8Prev(text, revealEnd);
  for (size_t i = 0; i < displayText.length(); i++) {
    if (i < revealStart || i >= revealEnd) {
      displayText[i] = '*';
    }
  }
  return displayText;
}

int KeyboardEntryActivity::measureRange(std::string& s, const int start, const int end) const {
  if (end <= start) return 0;
  // s[end] is writable even at s.length() (the terminator slot); only '\0' may
  // be written there, which is exactly what the measurement needs.
  const char saved = s[end];
  s[end] = '\0';
  const int width = renderer.getTextAdvanceX(UI_12_FONT_ID, s.c_str() + start, EpdFontFamily::REGULAR);
  s[end] = saved;
  return width;
}

bool KeyboardEntryActivity::rangeIsRtl(std::string& s, const int start, const int end) const {
  if (end <= start) return false;
  const char saved = s[end];
  s[end] = '\0';
  const bool isRtl = BidiUtils::detectParagraphLevel(s.c_str() + start, 0, end - start) != 0;
  s[end] = saved;
  return isRtl;
}

int KeyboardEntryActivity::lineBreakEnd(std::string& s, const int start, const int maxWidth) const {
  const int len = static_cast<int>(s.length());
  if (measureRange(s, start, len) <= maxWidth) return len;
  int lo = start + 1;
  int hi = len - 1;
  int best = start + 1;
  while (lo <= hi) {
    const int mid = lo + (hi - lo) / 2;
    if (measureRange(s, start, mid) <= maxWidth) {
      best = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }

  // The byte-index search can stop inside a character; snap back to a boundary,
  // keeping one whole character so the wrap loop always advances.
  const int firstCharEnd = static_cast<int>(utf8Next(s, static_cast<size_t>(start)));
  while (best > start && (static_cast<uint8_t>(s[best]) & 0xC0) == 0x80) best--;
  // Widths measured mid-character are unreliable, so the search can overshoot.
  while (best > firstCharEnd && measureRange(s, start, best) > maxWidth) {
    best = static_cast<int>(utf8Prev(s, static_cast<size_t>(best)));
  }
  return best < firstCharEnd ? firstCharEnd : best;
}

bool KeyboardEntryActivity::cursorPositionFromPoint(const int x, const int y, size_t& position) const {
  // Key taps are the overwhelmingly common case; they land on the keyboard,
  // never the text field, so skip the wrap/measure work entirely.
  if (y >= keyboardRect().y) return false;
  if (cf::active()) return cfCursorFromPoint(x, y, position);

  const auto& metrics = UITheme::getInstance().getMetrics();
  // Text and cursor hit-testing live in the same bezel-safe content box the
  // field underline (drawTextField) and keyboard use; deriving the margin from
  // getScreenWidth() instead offset taps from the glyphs by content.x on
  // inset panels (EEGO A4).
  const Rect content = UITheme::getContentArea(renderer);

  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int inputStartY = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing +
                          metrics.verticalSpacing * 4 + metrics.keyboardVerticalOffset;

  int availableWidth = content.width;
  if (gpio.deviceIsX3()) {
    availableWidth -= 2 * metrics.sideButtonHintsWidth;
  }
  const int effectiveMargin = (content.width - availableWidth * metrics.keyboardTextFieldWidthPercent / 100) / 2;
  const int textLeft = content.x + effectiveMargin;
  const int toggleGap = inputType == InputType::Password ? 4 : 0;
  const int toggleReserve = inputType == InputType::Password ? std::max(renderer.getTextWidth(UI_12_FONT_ID, "[abc]"),
                                                                        renderer.getTextWidth(UI_12_FONT_ID, "[***]")) +
                                                                   toggleGap
                                                             : 0;
  const int textAreaWidth = content.width - 2 * effectiveMargin - toggleReserve;
  const int maxLineWidth = textAreaWidth;
  const bool centerText = metrics.keyboardCenteredText;
  std::string displayText = displayTextForCurrentState();

  int lineStartIdx = 0;
  int lineY = inputStartY;

  while (true) {
    const int lineEndIdx = lineBreakEnd(displayText, lineStartIdx, maxLineWidth);
    const int textWidth = measureRange(displayText, lineStartIdx, lineEndIdx);
    const int lineStartX = centerText ? textLeft + (maxLineWidth - textWidth) / 2 : textLeft;
    const bool isRtl = rangeIsRtl(displayText, lineStartIdx, lineEndIdx);

    if (y >= lineY - metrics.verticalSpacing && y < lineY + lineHeight + metrics.verticalSpacing) {
      if (x <= lineStartX) {
        position = static_cast<size_t>(isRtl ? lineEndIdx : lineStartIdx);
        return true;
      }
      if (x >= lineStartX + textWidth) {
        position = static_cast<size_t>(isRtl ? lineStartIdx : lineEndIdx);
        return true;
      }

      int previousWidth = 0;
      for (int i = lineStartIdx; i < lineEndIdx;) {
        const int next = static_cast<int>(utf8Next(displayText, static_cast<size_t>(i)));
        const int nextWidth = measureRange(displayText, lineStartIdx, next);
        const int halfAdvance = (nextWidth - previousWidth) / 2;
        const int midpoint =
            isRtl ? lineStartX + textWidth - previousWidth - halfAdvance : lineStartX + previousWidth + halfAdvance;
        if ((isRtl && x >= midpoint) || (!isRtl && x < midpoint)) {
          position = static_cast<size_t>(i);
          return true;
        }
        previousWidth = nextWidth;
        i = next;
      }
      position = static_cast<size_t>(lineEndIdx);
      return true;
    }

    if (lineEndIdx == static_cast<int>(displayText.length())) {
      const int underlineBottom = lineY + lineHeight + metrics.verticalSpacing + 8;
      if (y >= inputStartY - metrics.verticalSpacing && y < underlineBottom && x >= textLeft &&
          x < textLeft + maxLineWidth + toggleReserve) {
        const bool insideText = x < lineStartX + textWidth;
        position = static_cast<size_t>(insideText == isRtl ? lineEndIdx : lineStartIdx);
        return true;
      }
      return false;
    }

    lineY += lineHeight;
    lineStartIdx = lineEndIdx;
  }
}

fui::Rect KeyboardEntryActivity::keyboardRect() const {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    const int top = renderer.getScreenHeight() - cfkeyboard::height(currentLayout().rowCount);
    return fui::Rect{0, static_cast<int16_t>(top), static_cast<int16_t>(renderer.getScreenWidth()),
                     static_cast<int16_t>(renderer.getScreenHeight() - top)};
  }
#endif
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getContentArea(renderer);  // clear the bezel on rounded panels
  const int pageHeight = renderer.getScreenHeight();
  const int rows = currentLayout().rowCount;
  const bool hasTouch = mappedInput.hasTouch();
  const int height = keyboardKeysHeight(metrics, rows, hasTouch);
  const int hintGap = hasTouch ? metrics.verticalSpacing - metrics.keyboardVerticalOffset : BUTTON_KEYBOARD_HINT_GAP;
  const int y = pageHeight - metrics.buttonHintsHeight - height - hintGap;
  return fui::Rect{static_cast<int16_t>(content.x), static_cast<int16_t>(y), static_cast<int16_t>(content.width),
                   static_cast<int16_t>(hasTouch ? pageHeight - y : height)};
}

bool KeyboardEntryActivity::cfAboveStep(const int delta) {
  // Only the CrossFade look on a reader without a touchscreen; anything else moves as the stock keyboard does (and
  // does not measure the field: cfAboveTarget() lays out its row).
  if (!cfKeysRing()) {
    aboveKeys = Above::None;
    return false;
  }
  const Above above = cfAboveTarget();
  if (above == Above::None) {
    aboveKeys = Above::None;
    return false;
  }
  if (aboveKeys != Above::None) {
    // Off it: Down to the top row of keys, Up round to the bottom row.
    aboveKeys = Above::None;
    const fui::KeyboardLayout& layout = currentLayout();
    selRow = delta > 0 ? 0 : std::max(0, layout.rowCount - 1);
    clampSelection();
    return true;
  }
  if (delta < 0 && selRow == 0) {
    aboveKeys = above;
    return true;
  }
  return false;
}

void KeyboardEntryActivity::loop() {
  int tx = 0;
  int ty = 0;

  // Presses made while the last frame was drawn or refreshed: all of them, in order, for the next frame.
  applyPresses();
  {
    int hx = 0;
    int hy = 0;
    const bool inputDown = mappedInput.isScreenTouchHeld(hx, hy) || confirmHeld;
    // One: the key shown pressed goes back once typing pauses (keyFlashRestoreDue).
    if (keyFlashRestoreDue(flashOnScreen, flashShownAtMs, millis(), KEY_FLASH_MS, inputDown, !presses.empty())) {
      flashOnScreen = false;
      requestUpdate();
    }
    // Area: the refresh that just ended left work for the next one (a key down meanwhile, letters, a key to put
    // back). Asked for once the presses waiting are in, so it carries them too.
    if (presses.empty() && glassWorkLeft.exchange(false)) requestGlassPass();
    // Area: ghost hygiene once typing pauses (glassCleanDue).
    if (inputDown) lastTouchMs = millis();
    if (feedback.load() == KeyFeedback::Area && !cleanWanted.load() &&
        glassCleanDue(regionsSinceFullSeen.load(), KEY_REGIONS_BEFORE_CLEAN, millis(), lastTouchMs, KEY_CLEAN_PAUSE_MS,
                      inputDown || fingerKey != NO_KEY,
                      !presses.empty() || glassWorkLeft.load() || glassAsks.load() > 0)) {
      cleanWanted = true;
      requestGlassPass();
    }
  }

  if (fieldRow.draw) {
    // 7a-16: the row under the field ends the keyboard with what is typed (before the field's caret, whose tap area
    // reaches a few pixels under the field).
    if (mappedInput.wasScreenTapped(tx, ty) && fieldRowHit(tx, ty)) {
      haptic_feedback::touchAction();
      setResult(KeyboardResult{text, true});
      finish();
      return;
    }
    // A letter shown by a small refresh left the row as it was: a full frame once typing pauses.
    const uint32_t sig = fieldRowSig(text);
    int hx = 0;
    int hy = 0;
    if (sig != fieldRowShown.load() && sig != fieldRowAsked && presses.empty() && !glassWorkLeft.load() &&
        fingerKey == NO_KEY && !mappedInput.isScreenTouchHeld(hx, hy) && millis() - lastTouchMs >= kFieldRowPauseMs) {
      fieldRowAsked = sig;
      requestUpdate();
    }
  }

  size_t touchedCursorPos = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && cfEyeTapped(tx, ty)) {
    // The CrossFade field's eye: show or hide the password.
    haptic_feedback::touchAction();
    passwordVisible = !passwordVisible;
    touchRouter.reset();
    requestUpdate();
    return;
  }
  if (mappedInput.wasScreenTapped(tx, ty) && cursorPositionFromPoint(tx, ty, touchedCursorPos)) {
    haptic_feedback::touchAction();
    // Through the presses, so a letter still waiting for its frame goes where the caret was when it was typed.
    queuePress(PressKind::Cursor, 0, static_cast<uint32_t>(touchedCursorPos));
    cursorMode = false;
    togglePos = false;
    hintVisible = false;
    touchRouter.reset();
    requestUpdate();
    return;
  }

  if (!cursorMode && interactionsReady) {
    // Area and Stock: the key under a finger the moment it comes down, from the undelayed down point (a tap types
    // the key under its down point, so this is the key the lift will type). One shows nothing until the lift.
    int downX = 0;
    int downY = 0;
    if (feedback.load() != KeyFeedback::One && mappedInput.wasScreenTouchPressed(downX, downY)) {
      const int16_t key = keyAt(downX, downY);
      if (key != NO_KEY) {
        fingerKey = key;
        queuePress(PressKind::Down, key, 0, true);
      }
    }
    const bool pressedDown = mappedInput.wasScreenTouchDown(tx, ty);
    int tapX = 0;
    int tapY = 0;
    const bool tapped = mappedInput.wasScreenTapped(tapX, tapY);
    int hx = 0;
    int hy = 0;
    const bool inContact = mappedInput.isScreenTouchHeld(hx, hy);

    const fui::TouchHoldRouter::Result result =
        touchRouter.update(interactions, pressedDown, static_cast<int16_t>(tx), static_cast<int16_t>(ty), tapped,
                           static_cast<int16_t>(tapX), static_cast<int16_t>(tapY), inContact, millis());
    if (result.event) {
      // A tap ends the touch; a long-press types at its threshold with the finger still down (Lift below).
      if (!result.event.longPress) fingerKey = NO_KEY;
      queuePress(result.event.longPress ? PressKind::Hold : PressKind::Key, result.event.value, 0, true);
      return;
    }
    // The contact ended without typing: slid off the key (59 px and more), or let go after a long-press.
    if (fingerKey != NO_KEY && !inContact) {
      fingerKey = NO_KEY;
      queuePress(PressKind::Lift, 0, 0, true);
    }
    // One: a finger coming down repaints nothing; the key shows pressed in the frame that shows what it typed, so a
    // key costs one refresh, not two (the touch-down frame used to run its refresh while the letter's waited). A
    // contact that ends without a tap repaints, as a frame drawn while it was down shows the held key (the stock
    // keyboard).
    if (result.activeChanged && interactions.activeIndex() < 0 && !cf::active()) {
      requestUpdate();
    }
    if (pressedDown || tapped) {
      return;
    }
  } else if (fingerKey != NO_KEY) {
    // The caret mode came on under the finger: the key still goes back when it lifts.
    int hx = 0;
    int hy = 0;
    if (!mappedInput.isScreenTouchHeld(hx, hy)) {
      fingerKey = NO_KEY;
      queuePress(PressKind::Lift, 0, 0, true);
    }
  }

  if (!cursorMode && mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    upHeld = true;
    upLongHandled = false;
  }

  if (upHeld && !upLongHandled && mappedInput.isPressed(MappedInputManager::Button::Up) &&
      mappedInput.getHeldTime() > LONG_PRESS_MS) {
    cursorMode = true;
    upLongHandled = true;
    hintVisible = true;
    hintShowTime = millis();
    requestUpdate();
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    if (upHeld && !upLongHandled && !cursorMode) {
      if (!cfAboveStep(-1)) moveSelectionRow(-1);
      requestUpdate();
    }
    upHeld = false;
    upLongHandled = false;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    downHeld = true;
    if (cursorMode) {
      togglePos = false;
      passwordVisible = false;
      cursorMode = false;
      hintVisible = false;
      downLongHandled = true;
      requestUpdate();
    } else {
      downLongHandled = false;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    if (downHeld && !downLongHandled && !cursorMode) {
      if (!cfAboveStep(1)) moveSelectionRow(1);
      requestUpdate();
    }
    downHeld = false;
    downLongHandled = false;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this] {
    if (cursorMode || aboveKeys != Above::None) return;
    moveSelectionCol(-1);
    requestUpdate();
  });

  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    if (cursorMode) {
      if (togglePos) {
        cursorPos = savedCursorPos;
        togglePos = false;
        requestUpdate();
      } else if (cursorPos > 0) {
        cursorPos = utf8Prev(text, cursorPos);
        requestUpdate();
      }
    }
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    if (cursorMode && inputType == InputType::Password && !togglePos) {
      rightHeld = true;
      rightLongHandled = false;
      rightStartCursorPos = cursorPos;
    }
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this] {
    if (cursorMode || aboveKeys != Above::None) return;
    moveSelectionCol(1);
    requestUpdate();
  });

  if (rightHeld && !rightLongHandled && mappedInput.isPressed(MappedInputManager::Button::Right) &&
      mappedInput.getHeldTime() > LONG_PRESS_MS) {
    if (cursorMode && inputType == InputType::Password && !togglePos) {
      savedCursorPos = rightStartCursorPos;
      togglePos = true;
      rightLongHandled = true;
      requestUpdate();
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    if (cursorMode && inputType == InputType::Password) {
      rightHeld = false;
      rightLongHandled = false;
    }
    if (cursorMode && !togglePos && cursorPos < text.length()) {
      cursorPos = utf8Next(text, cursorPos);
      requestUpdate();
    }
    if (cursorMode) return;
    rightHeld = false;
    rightLongHandled = false;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    confirmHeld = true;
    confirmLongHandled = false;
  }

  // 8a: with the ring on the field's row no key is chosen.
  const fui::KeyboardKey* selKey = aboveKeys == Above::None ? selectedKey() : nullptr;
  const bool selectedDel = selKey && selKey->value == fui::QWERTY_KEY_BACKSPACE;

  if (confirmHeld && !confirmLongHandled && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() > DEL_LONG_PRESS_MS && selectedDel) {
    queuePress(PressKind::ButtonHold, selKey->value);
    confirmLongHandled = true;
    requestUpdate();
  }

  if (confirmHeld && !confirmLongHandled && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() > LONG_PRESS_MS) {
    if (!selectedDel && selKey && altOrClearFor(selKey->value)) {
      queuePress(PressKind::ButtonHold, selKey->value);
      confirmLongHandled = true;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (confirmHeld && !confirmLongHandled && !cursorMode && aboveKeys == Above::FieldRow) {
      // 8a: the row under the field, as a tap on it: the keyboard ends with the text.
      setResult(KeyboardResult{text, true});
      finish();
      return;
    }
    if (confirmHeld && !confirmLongHandled && !cursorMode) {
      if (selKey) queuePress(PressKind::Key, selKey->value);
    } else if (confirmHeld && !confirmLongHandled && cursorMode && inputType == InputType::Password && togglePos) {
      passwordVisible = !passwordVisible;
      requestUpdate();
    }
    confirmHeld = false;
    confirmLongHandled = false;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    onCancel();
  }

  // The hints show only in cursor mode (render()), so out of it the flag drops without a repaint: that frame changed
  // nothing on the panel and cost a refresh in the middle of typing, 4 s after two Deletes.
  if (hintVisible && !cursorMode && millis() - hintShowTime > 4000) {
    hintVisible = false;
  }
}

void KeyboardEntryActivity::render(RenderLock&&) {
  const uint32_t drawStartMs = millis();
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // Area: one small-area refresh toward the wanted glass when that is all that is due.
    if (glassPass()) return;
    // This frame shows the state as it is from here on: a full frame asked for before now is this one.
    fullWanted = false;
    const int16_t flash = takeFrameFlash();
    // The key drawn pressed: One's, the key whose letter this frame shows; Area and Stock, the key under the finger.
    const int16_t pressed = feedback.load() == KeyFeedback::One ? flash : glass.held();
    renderCf(pressed);
    if (cleanWanted.exchange(false) && !regionsArea.empty()) {
      // The ghost-hygiene frame: the same screen, with what the small-area refreshes covered driven again in full.
      LOG_DBG("KBD", "Clean: a full refresh after %u small-area refreshes", static_cast<unsigned>(regionsSinceFull));
      renderer.redriveRegionOnNextRefresh(regionsArea.x, regionsArea.y, regionsArea.w, regionsArea.h);
    }
    showFrame(flash, pressed, drawStartMs);
    return;
  }
#endif
  const int16_t flash = takeFrameFlash();
  renderer.clearScreen();

  const auto pageWidth = renderer.getScreenWidth();
  const Rect content = UITheme::getContentArea(renderer);  // bezel-safe content bounds
  const auto& metrics = UITheme::getInstance().getMetrics();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, title.c_str());

  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int inputStartY = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing +
                          metrics.verticalSpacing * 4 + metrics.keyboardVerticalOffset;
  int inputHeight = 0;

  std::string displayText = displayTextForCurrentState();

  const bool isPassword = (inputType == InputType::Password);
  // Field text/cursor share the bezel-safe content box the underline and
  // keyboard use (matches cursorPositionFromPoint); content.x offsets them past
  // the bezel on inset panels (EEGO A4).
  int availableWidth = content.width;
  if (gpio.deviceIsX3()) {
    availableWidth -= 2 * metrics.sideButtonHintsWidth;
  }
  const int effectiveMargin = (content.width - availableWidth * metrics.keyboardTextFieldWidthPercent / 100) / 2;
  const int textLeft = content.x + effectiveMargin;
  const int toggleGap = isPassword ? 4 : 0;
  const int toggleReserve = isPassword ? std::max(renderer.getTextWidth(UI_12_FONT_ID, "[abc]"),
                                                  renderer.getTextWidth(UI_12_FONT_ID, "[***]")) +
                                             toggleGap
                                       : 0;
  const int textAreaWidth = content.width - 2 * effectiveMargin - toggleReserve;
  const int maxLineWidth = textAreaWidth;
  const bool centerText = metrics.keyboardCenteredText;

  // The cursor spans a whole code point: a lone byte of it renders as a replacement glyph.
  // Masking is per byte, so displayText keeps text's length and the same span applies to both.
  const size_t cursorCharBytes = (cursorPos < text.length()) ? utf8Next(text, cursorPos) - cursorPos : 0;
  char cursorChar[8] = {};         // the character under the cursor
  char displayCursorChar[8] = {};  // same span of displayText, masked for passwords
  if (cursorCharBytes > 0) {
    const size_t n = std::min(cursorCharBytes, sizeof(cursorChar) - 1);
    memcpy(cursorChar, text.data() + cursorPos, n);
    memcpy(displayCursorChar, displayText.data() + cursorPos, n);
  }

  int cursorCharWidth = 6;
  if (cursorCharBytes > 0) {
    int w = renderer.getTextWidth(UI_12_FONT_ID, cursorChar);
    if (w > cursorCharWidth) cursorCharWidth = w;
  }

  int lineStartIdx = 0;
  int textWidth = 0;
  int cursorPixelX = textLeft;
  int cursorLineY = inputStartY;
  bool cursorDrawn = false;

  while (true) {
    const int lineEndIdx = lineBreakEnd(displayText, lineStartIdx, maxLineWidth);
    const std::string lineText = displayText.substr(lineStartIdx, lineEndIdx - lineStartIdx);
    textWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, lineText.c_str(), EpdFontFamily::REGULAR);
    {
      const bool isRtl = rangeIsRtl(displayText, lineStartIdx, lineEndIdx);
      const int lineStartX = centerText ? textLeft + (maxLineWidth - textWidth) / 2 : textLeft;
      const bool isLastLine = (lineEndIdx == static_cast<int>(displayText.length()));
      bool isCursorLine = false;
      if (!cursorDrawn && cursorPos >= lineStartIdx &&
          (isLastLine ? cursorPos <= lineEndIdx : cursorPos < lineEndIdx)) {
        std::string beforeCursor;
        if (isPassword && !passwordVisible && cursorMode) {
          beforeCursor = std::string(cursorPos - lineStartIdx, '*');
        } else {
          beforeCursor = displayText.substr(lineStartIdx, cursorPos - lineStartIdx);
        }
        int beforeWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, beforeCursor.c_str(), EpdFontFamily::REGULAR);
        int throughCursorWidth = beforeWidth;
        int kernOffset = 0;
        if (cursorCharBytes > 0) {
          std::string beforeAndCursor = beforeCursor + displayCursorChar;
          throughCursorWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, beforeAndCursor.c_str(), EpdFontFamily::REGULAR);
          int charAdvance = renderer.getTextAdvanceX(UI_12_FONT_ID, displayCursorChar, EpdFontFamily::REGULAR);
          kernOffset = throughCursorWidth - beforeWidth - charAdvance;
        }
        if (isRtl) {
          const int logicalWidth = cursorMode && cursorCharBytes > 0 ? throughCursorWidth : beforeWidth;
          cursorPixelX = lineStartX + textWidth - logicalWidth;
        } else {
          cursorPixelX = lineStartX + beforeWidth + kernOffset;
        }
        cursorLineY = inputStartY + inputHeight;
        cursorDrawn = true;
        isCursorLine = true;
      }

      if (isCursorLine && cursorMode && isPassword && !passwordVisible && !togglePos) {
        // Draw text in 3 parts to avoid block cursor overflowing onto next char.
        // displayText uses '*' for all chars; actual char may be wider than '*'.
        // Part 1: chars before cursor position
        const std::string part1 = displayText.substr(lineStartIdx, cursorPos - lineStartIdx);
        renderer.drawText(UI_12_FONT_ID, lineStartX, inputStartY + inputHeight, part1.c_str());
        // Part 2: skip cursor slot (block + actual char drawn later)
        // Part 3: chars after cursor position (skip char under cursor), starting at cursorPixelX + cursorCharWidth
        const int afterStart = static_cast<int>(cursorPos + cursorCharBytes);
        const int afterEnd = lineEndIdx;
        if (afterStart < afterEnd) {
          const std::string part3 = displayText.substr(afterStart, afterEnd - afterStart);
          renderer.drawText(UI_12_FONT_ID, cursorPixelX + cursorCharWidth, inputStartY + inputHeight, part3.c_str());
        }
      } else {
        renderer.drawText(UI_12_FONT_ID, lineStartX, inputStartY + inputHeight, lineText.c_str());
      }
      if (lineEndIdx == static_cast<int>(displayText.length())) {
        break;
      }

      inputHeight += lineHeight;
      lineStartIdx = lineEndIdx;
    }
  }

  const int fieldWidth = (inputHeight > 0) ? maxLineWidth : textWidth;
  const int lineMargin = effectiveMargin;
  GUI.drawTextField(renderer, Rect{content.x, inputStartY, content.width, inputHeight}, fieldWidth, cursorMode,
                    lineMargin, content.width - 2 * lineMargin);

  if (cursorMode && !togglePos && cursorPos <= displayText.length()) {
    static constexpr int blockPadding = 1;
    renderer.fillRect(cursorPixelX - blockPadding, cursorLineY, cursorCharWidth + blockPadding * 2, lineHeight, true);
    if (cursorCharBytes > 0) {
      renderer.drawText(UI_12_FONT_ID, cursorPixelX, cursorLineY, cursorChar, false);
    }
  } else if (cursorPos <= displayText.length()) {
    static constexpr int serifW = 3;
    const int cX = cursorPixelX;
    const int cY = cursorLineY;
    const int cBottom = cursorLineY + lineHeight - 1;
    renderer.fillRect(cX, cY, 2, lineHeight, true);
    renderer.drawLine(cX - serifW, cY, cX - 1, cY, 2, true);
    renderer.drawLine(cX + 1, cY, cX + serifW, cY, 2, true);
    renderer.drawLine(cX - serifW, cBottom, cX - 1, cBottom, 2, true);
    renderer.drawLine(cX + 1, cBottom, cX + serifW, cBottom, 2, true);
  }

  if (isPassword) {
    const char* toggleLabel = passwordVisible ? "[***]" : "[abc]";
    const int toggleWidth = renderer.getTextWidth(UI_12_FONT_ID, toggleLabel);
    const int toggleX = content.x + content.width - effectiveMargin - toggleWidth;
    const int toggleY = inputStartY + inputHeight;
    const bool toggleSelected = cursorMode && togglePos;

    if (toggleSelected) {
      renderer.fillRect(toggleX - 2, toggleY, toggleWidth + 5, lineHeight + 3, true);
      renderer.drawText(UI_12_FONT_ID, toggleX, toggleY, toggleLabel, false);
    } else {
      renderer.drawText(UI_12_FONT_ID, toggleX, toggleY, toggleLabel, true);
    }
  }

  if (hintVisible && cursorMode && !text.empty()) {
    const int hintLh = renderer.getLineHeight(SMALL_FONT_ID);
    const int underlineY = inputStartY + inputHeight + lineHeight + metrics.verticalSpacing;
    const int hintY = underlineY + 4;
    int hintLineY = hintY;
    if (inputType == InputType::Password && togglePos) {
      renderer.drawCenteredText(
          SMALL_FONT_ID, hintLineY,
          passwordVisible ? tr(STR_KB_HINT_TOGGLE_HIDE_PASSWORD) : tr(STR_KB_HINT_TOGGLE_SHOW_PASSWORD), true);
      hintLineY += hintLh;
      renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, tr(STR_KB_HINT_RETURN_CURSOR), true);
    } else {
      renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, tr(STR_KB_HINT_MOVE_CURSOR), true);
      hintLineY += hintLh;
      if (inputType == InputType::Password) {
        const char* passTip = passwordVisible ? tr(STR_KB_HINT_HIDE_PASSWORD) : tr(STR_KB_HINT_SHOW_PASSWORD);
        renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, passTip, true);
      }
    }
  }

  const fui::Rect kbRect = keyboardRect();
  const int keysHeight = keyboardKeysHeight(metrics, currentLayout().rowCount, mappedInput.hasTouch());
  const fui::Rect keysRect{kbRect.x, static_cast<int16_t>(kbRect.y + (kbRect.height - keysHeight) / 2), kbRect.width,
                           static_cast<int16_t>(keysHeight)};

  const int tipsLh = renderer.getLineHeight(SMALL_FONT_ID);
  const int underlineBottom = inputStartY + inputHeight + lineHeight + metrics.verticalSpacing + 4;
  auto drawTip = [&](const char* tip, int y) { renderer.drawCenteredText(SMALL_FONT_ID, y, tip, true); };

  // Reserve the Clear Text row even when the entry is empty.
  const int tipCount = cursorMode ? 1 : urlPanel ? 3 : symbols ? 2 : 3 + (inputType == InputType::Url ? 1 : 0);
  const int tipsHeight = (tipCount + 1) * tipsLh;
  // Reserve cursor instructions even for an empty field; passwords need a second row.
  const int tipsTop = underlineBottom + (cursorMode ? (isPassword ? 2 : 1) * tipsLh : 0);

  if (kbRect.y - tipsTop >= tipsHeight) {
    int y = tipsTop + (kbRect.y - tipsTop - tipsHeight) / 2;
    drawTip(tr(STR_KB_TIPS), y);
    y += tipsLh;
    if (!cursorMode) {
      drawTip(tr(STR_KB_HINT_EDIT_ENTRY), y);
      y += tipsLh;
    }
    if (cursorMode) {
      drawTip(tr(STR_KB_HINT_RETURN_KEYBOARD), y);
    } else if (urlPanel) {
      drawTip(tr(STR_KB_HINT_EXIT_URL_MODE), y);
      y += tipsLh;
      if (!text.empty()) {
        drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
      }
    } else if (symbols) {
      if (!text.empty()) {
        drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
      }
    } else {
      const char* altCharTip;
      if (inputType == InputType::Url) {
        altCharTip = tr(STR_KB_HINT_SECONDARY_CHAR);
      } else if (shifted) {
        altCharTip = tr(STR_KB_HINT_LOWER_SECONDARY);
      } else {
        altCharTip = tr(STR_KB_HINT_UPPER_SECONDARY);
      }
      drawTip(altCharTip, y);
      y += tipsLh;
      if (inputType == InputType::Url) {
        drawTip(tr(STR_KB_HINT_URL_SNIPPETS), y);
        y += tipsLh;
      }
      if (!text.empty()) {
        drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
      }
    }
  }

  // The FreeInkUI keyboard draws the keys and registers their hit rects into
  // `interactions`; loop() (the main task) routes touch snapshots against
  // that table via TouchHoldRouter, which reads the published generation
  // (routePublished()/publishedData()) — beginPublishCycle() here makes this
  // render build into the OTHER generation, so loop() never sees a
  // half-rebuilt table no matter when it runs relative to this.
  interactions.beginPublishCycle();
  fui::GfxRendererTarget target(renderer);
  target.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
  target.setFont(fui::GfxRendererTarget::FONT_BODY, UI_12_FONT_ID);
  const fui::DeviceContext device = target.deviceContext();
  const fui::InputSnapshot noInput{};
  fui::Frame<56> frame(target, device, noInput, interactions);

  fui::KeyboardProps props;
  const fui::KeyboardLayout& layout = currentLayout();
  props.layout = &layout;
  props.keyAction = ACTION_KEY;  // one action id; loop() dispatches on key value
  props.okLabel = tr(STR_OK_BUTTON);
  // Match the label to the layer the mode key leads back from: the symbols
  // layer and the URL snippet panel both label it "abc" in the static tables.
  props.modeLabel =
      (symbols || (inputType == InputType::Url && urlPanel)) ? tr(STR_KEY_MODE_ABC) : tr(STR_KEY_MODE_SYMBOLS);
  props.inputMask = static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress);
  props.selectedIndex = (cursorMode || mappedInput.hasTouch()) ? -1 : static_cast<int16_t>(selectedLogicalIndex());
  // The 12-column Arabic rows need the smaller font for wide isolated letters.
  props.labelText.font = layoutId == fui::KeyboardLayoutId::ArabicAr && !symbols ? fui::GfxRendererTarget::FONT_SMALL
                                                                                 : fui::GfxRendererTarget::FONT_BODY;
  props.altText.font = fui::GfxRendererTarget::FONT_SMALL;
  props.gap = props.rowGap = static_cast<int16_t>(keyboardGap(metrics));
  if (urlPanel) props.uniformKeyWidth = false;  // Shortcut rows stretch independently.
  if (!mappedInput.hasTouch()) props.background = fui::Paint::none();
  frame.target().fill(kbRect, props.background);
  const int bottomEdge =
      mappedInput.hasTouch() ? renderer.getScreenHeight() : renderer.getScreenHeight() - metrics.buttonHintsHeight;
  props.bottomHitOverflow = static_cast<int16_t>(std::max(0, bottomEdge - keysRect.bottom()));
  // The pressed key in the SDK's tap acknowledgment (its light grey), in the frame that shows what it typed.
  if (flash != NO_KEY) interactions.setFlash(ACTION_KEY, flash);
  fui::keyboard(frame, keysRect, props);
  interactions.clearFlash();
  interactions.publish();
  interactionsReady = true;

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  GUI.drawSideButtonHints(renderer, ">", "<");

  showFrame(flash, flash, drawStartMs);
}

// --- The CrossFade look ----------------------------------------------------------------------------------------

#if CROSSFADE_AUDIO
namespace {
constexpr int kCfFieldH = 52;
constexpr int kCfFieldPad = 14;
constexpr int kCfEyeW = 44;
}  // namespace

// text[0, upTo) as the field shows it: a password masked one bullet a character, the one before the cursor shown
// while typing (as the stock field does).
std::string KeyboardEntryActivity::cfDisplay(const size_t upTo) const {
  const size_t end = std::min(upTo, text.length());
  if (inputType != InputType::Password || passwordVisible) return text.substr(0, end);
  const size_t revealEnd = cursorMode ? 0 : std::min(cursorPos, text.length());
  const size_t revealStart = utf8Prev(text, revealEnd);
  std::string out;
  out.reserve(end * 2);
  for (size_t i = 0; i < end;) {
    const size_t next = std::min(utf8Next(text, i), end);
    if (i >= revealStart && i < revealEnd) {
      out.append(text, i, next - i);
    } else {
      out += "\xE2\x80\xA2";
    }
    i = next;
  }
  return out;
}

KeyboardEntryActivity::CfField KeyboardEntryActivity::cfField() const {
  using namespace cf;
  CfField f{};
  int y = ui::kListTop - 4;
  if (!fieldLabel.empty()) y += 6 + lineBox(face::label()) + 6;
  f.x = ui::kSide;
  f.y = y;
  f.w = ui::contentW();
  f.h = std::max(kCfFieldH, lineBox(face::rowTitle()) + 18);
  f.eyeX = inputType == InputType::Password ? ui::mx(f.x + f.w - kCfEyeW, kCfEyeW) : 0;
  f.textW = f.w - 2 * kCfFieldPad - (f.eyeX ? kCfEyeW - kCfFieldPad / 2 : 0);
  f.textX = ui::mx(f.x + kCfFieldPad, f.textW);
  const std::string all = cfDisplay(text.length());
  f.rtl = rtlText(all.c_str());
  f.offset = 0;
  if (!f.rtl) {
    const Face tf = face::rowTitle();
    const int total = textWidth(renderer, tf, all.c_str());
    if (total > f.textW) {
      const int caret = textWidth(renderer, tf, cfDisplay(cursorPos).c_str());
      f.offset = std::max(0, std::min(total - f.textW, caret - f.textW + 4));
    }
  }
  return f;
}

bool KeyboardEntryActivity::fieldRowHit(const int x, const int y) const {
  if (!fieldRow.draw || !fieldRow.height || !cf::active()) return false;
  const CfField f = cfField();
  const int top = f.y + f.h + kFieldRowGap;
  const int h = fieldRow.height(fieldRow.ctx, renderer, text, f.w);
  return h > 0 && x >= f.x && x < f.x + f.w && y >= top && y < top + h;
}

uint32_t KeyboardEntryActivity::fieldRowSig(const std::string& s) {
  uint32_t h = 2166136261u;  // FNV-1a; never 0 (0 is "nothing shown yet")
  for (const char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 16777619u;
  }
  return h ? h : 1;
}

KeyboardEntryActivity::Above KeyboardEntryActivity::cfAboveTarget() const {
  if (!cf::active()) return Above::None;
  if (fieldRow.draw && fieldRow.height && fieldRow.height(fieldRow.ctx, renderer, text, cfField().w) > 0) {
    return Above::FieldRow;
  }
  return Above::None;
}

bool KeyboardEntryActivity::cfEyeTapped(const int x, const int y) const {
  if (!cf::active() || inputType != InputType::Password) return false;
  const CfField f = cfField();
  return f.eyeX && x >= f.eyeX && x < f.eyeX + kCfEyeW && y >= f.y && y < f.y + f.h;
}

bool KeyboardEntryActivity::cfCursorFromPoint(const int x, const int y, size_t& position) const {
  using namespace cf;
  const CfField f = cfField();
  if (y < f.y - 8 || y >= f.y + f.h + 8 || x < f.x || x >= f.x + f.w) return false;
  const Face tf = face::rowTitle();
  const std::string all = cfDisplay(text.length());
  const int total = std::min(textWidth(renderer, tf, all.c_str()), f.textW);
  // Distance from where the text starts, in reading order.
  const int rel = f.rtl ? f.textX + f.textW - x : x - f.textX + f.offset;
  (void)total;
  int previous = 0;
  for (size_t i = 0; i < text.length();) {
    const size_t next = utf8Next(text, i);
    const int width = textWidth(renderer, tf, cfDisplay(next).c_str());
    if (rel < previous + (width - previous) / 2) {
      position = i;
      return true;
    }
    previous = width;
    i = next;
  }
  position = text.length();
  return true;
}

void KeyboardEntryActivity::drawCfField(const CfField& f) {
  using namespace cf;
  const GfxRenderer& r = renderer;
  frame(r, f.x, f.y, f.w, f.h, 2);
  const Face tf = face::rowTitle();
  const int base = baseline(tf, f.y + (f.h - lineBox(tf)) / 2);
  const std::string all = cfDisplay(text.length());
  const int caretW = textWidth(r, tf, cfDisplay(cursorPos).c_str());
  int caretX = 0;
  if (f.rtl) {
    textRight(r, tf, f.textX + f.textW, base, all.c_str(), kInk, f.textW);
    caretX = f.textX + f.textW - std::min(caretW, f.textW) - 3;
  } else {
    const auto [savedX, savedY, savedW, savedH] = renderer.getClipRect();
    renderer.setClipRect(f.textX, f.y + 2, f.textW + 2, f.h - 4);
    cf::text(r, tf, f.textX - f.offset, base, all.c_str());
    renderer.setClipRect(savedX, savedY, savedW, savedH);
    caretX = f.textX - f.offset + caretW + 1;
  }
  r.fillRect(caretX, f.y + 13, 2, f.h - 26, true);
  if (f.eyeX) {
    // The eye: its outline as two arcs of a disc, the pupil; struck through while the password shows.
    const int cx = f.eyeX + kCfEyeW / 2;
    const int cy = f.y + f.h / 2;
    stroke(r, cx - 11, cy, cx - 5, cy - 6, 2);
    stroke(r, cx - 5, cy - 6, cx + 5, cy - 6, 2);
    stroke(r, cx + 5, cy - 6, cx + 11, cy, 2);
    stroke(r, cx - 11, cy, cx - 5, cy + 6, 2);
    stroke(r, cx - 5, cy + 6, cx + 5, cy + 6, 2);
    stroke(r, cx + 5, cy + 6, cx + 11, cy, 2);
    disc(r, cx, cy, 3, true);
    if (passwordVisible) stroke(r, cx - 10, cy + 9, cx + 10, cy - 9, 2);
  }
}

void KeyboardEntryActivity::redrawCfField() {
  // Everything renderCf() puts in the field's box is drawCfField()'s, over the cleared screen: clear the box alone.
  const CfField f = cfField();
  renderer.fillRect(f.x, f.y, f.w, f.h, false);
  drawCfField(f);
}

cfkeyboard::State KeyboardEntryActivity::cfKeyState(const int16_t pressed) const {
  cfkeyboard::State st;
  st.shifted = shifted;
  st.uniformKeyWidth = !urlPanel;
  st.smallLetters = layoutId == fui::KeyboardLayoutId::ArabicAr && !symbols;
  st.okLabel = tr(STR_DONE);
  // The mode key: "123" to the symbols, the layer's own word back (the symbols page and the URL panel).
  st.modeLabel = (symbols || (inputType == InputType::Url && urlPanel)) ? tr(STR_KEY_MODE_ABC) : "123";
  st.pressedValue = pressed;
  return st;
}

void KeyboardEntryActivity::renderCf(const int16_t pressed) {
  using namespace cf;
  const GfxRenderer& r = renderer;
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight}, title.c_str());

  const CfField f = cfField();
  if (!fieldLabel.empty()) ui::sectionLabel(r, ui::kListTop - 4, 6, 6, fieldLabel.c_str());
  drawCfField(f);
  if (fieldRow.draw) {
    fieldRow.draw(fieldRow.ctx, r, f.x, f.y + f.h + kFieldRowGap, f.w, text);
    fieldRowShown = fieldRowSig(text);
  }
  // 8a, keys: the ring on the row under the field (cfAboveStep), as a list row's.
  if (cfKeysRing() && aboveKeys == Above::FieldRow && fieldRow.height) {
    const int h = fieldRow.height(fieldRow.ctx, r, text, f.w);
    if (h > 0) ui::focusRing(r, f.x - ui::kFocusRowOut, f.y + f.h + kFieldRowGap, f.w + 2 * ui::kFocusRowOut, h);
  }

  interactions.beginPublishCycle();
  fui::GfxRendererTarget target(renderer);
  const fui::DeviceContext device = target.deviceContext();
  const fui::InputSnapshot noInput{};
  fui::Frame<56> frame(target, device, noInput, interactions);
  const cfkeyboard::State st = cfKeyState(pressed);
  cfkeyboard::draw(frame, r, currentLayout(), keyboardRect().y, st, ACTION_KEY,
                   static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress));
  interactions.publish();
  interactionsReady = true;
  // 8a, a reader without a touchscreen: the ring on the key the buttons have chosen (not while they move the caret).
  int kx = 0;
  int ky = 0;
  int kw = 0;
  int kh = 0;
  if (ui::focusShown() && !cursorMode && aboveKeys == Above::None &&
      cfkeyboard::keyBoxAt(currentLayout(), keyboardRect().y, st, selRow, selCol, kx, ky, kw, kh)) {
    const fui::KeyboardKey* key = selectedKey();
    ui::keyRing(r, kx, ky, kw, kh, key && cfkeyboard::keyDark(*key, st));
  }
}

bool KeyboardEntryActivity::glassPass() {
  // Frames asked for by this keyboard's own small refreshes (requestGlassPass), as against a repaint from elsewhere.
  const bool asked = glassAsks.exchange(0) > 0;
  if (feedback.load() != KeyFeedback::Area) return false;
  // A full frame instead: none of this keyboard on the glass yet, another screen drew since (one pushed over it and
  // gone again), or one was asked for (a layer change, the caret, the eye, the clean, a repaint from elsewhere).
  if (!frameOnGlass || frameVisit != activityManager.visit() || fullWanted.load()) return false;
  if (cleanWanted.load()) {
    // The ghost-hygiene frame (render()), unless typing came back meanwhile (it waits for the next pause) or a full
    // frame came in between and did its work.
    if (regionsSinceFull > 0 && !glass.pending()) return false;
    cleanWanted = false;
  }
  if (!glass.pending()) {
    // Nothing for the glass: a frame this keyboard asked for whose work an earlier refresh already carried costs
    // nothing; a repaint asked for from elsewhere (the battery, a slide switch) gets its full frame as before.
    return asked;
  }
  if (!renderer.canDisplayRegion()) {
    // The panel cannot refresh a small area just now: the key under the finger gets no refresh of its own (a full
    // one at finger-down is the slow stock keyboard); letters and keys to put back take a full frame.
    return !glass.fieldStale() && !glass.restoreDue();
  }
  const fui::KeyboardLayout& layout = currentLayout();
  const int top = keyboardRect().y;
  const cfkeyboard::State st = cfKeyState(glass.held());
  const CfField f = cfField();
  const GlassRect field{f.x, f.y, f.w, f.h};
  // One refresh covers at most 1/8 of the screen, with room for the panel's 8-pixel alignment (the driver's limit).
  const long maxArea = static_cast<long>(renderer.getScreenWidth()) * renderer.getScreenHeight() / 8;
  KeyGlass::Plan plan;
  const bool due = glass.plan(
      [&](const int16_t key, GlassRect& r) { return cfkeyboard::keyBox(layout, top, st, key, r.x, r.y, r.w, r.h); },
      field, [&](const GlassRect& r) { return static_cast<long>(r.w + 16) * (r.h + 16) <= maxArea; }, plan);
  if (!due) return asked;
  const uint32_t drawStartMs = millis();
  for (size_t i = 0; i < plan.count; ++i) {
    if (plan.items[i].kind == KeyGlass::Kind::Field) {
      redrawCfField();
    } else {
      cfkeyboard::redrawKey(renderer, layout, top, st, plan.items[i].key);
    }
  }
  const uint32_t drawEndMs = millis();
  uint32_t bytes = 0;
  if (!renderer.displayRegion(plan.bounds.x, plan.bounds.y, plan.bounds.w, plan.bounds.h, &bytes)) {
    // Refused after all (the rectangle larger once aligned, the panel's state): the whole frame shows everything.
    return false;
  }
  const uint32_t shownMs = millis();
  glass.shown(plan);
  ++regionsSinceFull;
  regionsSinceFullSeen = regionsSinceFull;
  regionsArea = glassUnion(regionsArea, plan.bounds);
  if (plan.has(KeyGlass::Kind::Press)) timingKeyShown(glass.held(), shownMs, true, bytes);
  if (plan.has(KeyGlass::Kind::Field)) {
    timingLettersShown(shownMs, true, bytes, drawEndMs - drawStartMs, shownMs - drawEndMs);
  }
  // More to do (a key to put back, letters typed during this refresh): loop() asks for the next refresh once the
  // presses waiting are in.
  if (glass.pending()) glassWorkLeft = true;
  return true;
}
#else
KeyboardEntryActivity::Above KeyboardEntryActivity::cfAboveTarget() const { return Above::None; }
void KeyboardEntryActivity::renderCf(int16_t) {}
bool KeyboardEntryActivity::cfCursorFromPoint(int, int, size_t&) const { return false; }
bool KeyboardEntryActivity::cfEyeTapped(int, int) const { return false; }
bool KeyboardEntryActivity::fieldRowHit(int, int) const { return false; }
uint32_t KeyboardEntryActivity::fieldRowSig(const std::string&) { return 1; }
#endif

void KeyboardEntryActivity::onComplete(std::string text) {
  setResult(KeyboardResult{std::move(text)});
  finish();
}

void KeyboardEntryActivity::onCancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

#ifdef SIMULATOR
// The simulator's script command "kbd <stock|one|area>" (sim/host SimShot.h): it has no serial console for
// CMD:KBD MODE.
bool simKeyboardFeedback(const char* mode) {
  if (!strcmp(mode, "stock")) {
    KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::Stock);
  } else if (!strcmp(mode, "one")) {
    KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::One);
  } else if (!strcmp(mode, "area")) {
    KeyboardEntryActivity::setFeedbackOverride(KeyboardEntryActivity::KeyFeedback::Area);
  } else {
    return false;
  }
  return true;
}
#endif
