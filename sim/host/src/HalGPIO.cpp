#include "HalGPIO.h"

#include <GfxRenderer.h>
#include <SDL.h>

#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>

#include "HalDisplay.h"
#include "SimShot.h"

extern std::atomic<bool> quitRequested;
extern GfxRenderer renderer;

namespace {
constexpr int NUM_BUTTONS = 7;
// Constants mirror freeink-sdk InputManager (TOUCH_TAP_SLOP_PX etc.).
constexpr float TAP_SLOP_PX = 28.0f;
constexpr float SWIPE_MIN_PX = 60.0f;
constexpr unsigned long SWIPE_MAX_MS = 700;
constexpr unsigned long LONG_PRESS_MS = 500;

constexpr SDL_Scancode buttonScancode[NUM_BUTTONS] = {SDL_SCANCODE_ESCAPE, SDL_SCANCODE_RETURN, SDL_SCANCODE_LEFT,
                                                      SDL_SCANCODE_RIGHT,  SDL_SCANCODE_UP,     SDL_SCANCODE_DOWN,
                                                      SDL_SCANCODE_P};

struct Pending {
  enum Kind { TouchDown, TouchMove, TouchUp, ButtonDown, ButtonUp } kind;
  float nx = 0, ny = 0;
  uint8_t button = 0;
};
std::mutex pendingMutex;
std::deque<Pending> pending;

bool buttonDown[NUM_BUTTONS] = {};
bool pressEdge[NUM_BUTTONS] = {};
bool releaseEdge[NUM_BUTTONS] = {};
unsigned long pressedAt[NUM_BUTTONS] = {};

bool touchDown = false, downEdge = false, releaseEdgeT = false, longEdge = false, longFired = false;
bool suppressed = false, movedSlop = false, movedSwipe = false, activity = false;
float downX = 0, downY = 0, curX = 0, curY = 0;
unsigned long touchDownAt = 0, lastHeld = 0;

// The panel's native size as the display stub has it (SIM_SIZE may change it).
float panelW() { return static_cast<float>(display.getDisplayWidth()); }
float panelH() { return static_cast<float>(display.getDisplayHeight()); }

void logicalToNorm(int lx, int ly, float* nx, float* ny) {
  float px, py;
  const float PANEL_W = panelW(), PANEL_H = panelH();
  switch (renderer.getOrientation()) {
    case GfxRenderer::Portrait: px = ly; py = PANEL_H - 1 - lx; break;
    case GfxRenderer::PortraitInverted: px = PANEL_W - 1 - ly; py = lx; break;
    case GfxRenderer::LandscapeClockwise: px = PANEL_W - 1 - lx; py = PANEL_H - 1 - ly; break;
    default: px = lx; py = ly; break;
  }
  *nx = (px + 0.5f) / PANEL_W;
  *ny = (py + 0.5f) / PANEL_H;
}

void push(const Pending& p) {
  std::lock_guard<std::mutex> lock(pendingMutex);
  pending.push_back(p);
}

void applyTouchMove(float nx, float ny) {
  curX = nx;
  curY = ny;
  const float dx = std::fabs(nx - downX) * panelW(), dy = std::fabs(ny - downY) * panelH();
  const float d = std::fmax(dx, dy);
  if (d >= TAP_SLOP_PX) movedSlop = true;
  if (d >= SWIPE_MIN_PX - 1) movedSwipe = true;
  activity = true;
}

void applyPending(const Pending& p) {
  switch (p.kind) {
    case Pending::TouchDown:
      touchDown = true; downEdge = true; longFired = false; suppressed = false;
      movedSlop = movedSwipe = false;
      downX = curX = p.nx; downY = curY = p.ny;
      touchDownAt = millis(); activity = true;
      break;
    case Pending::TouchMove:
      if (touchDown) applyTouchMove(p.nx, p.ny);
      break;
    case Pending::TouchUp:
      if (touchDown) {
        touchDown = false; releaseEdgeT = true;
        lastHeld = millis() - touchDownAt; activity = true;
      }
      break;
    case Pending::ButtonDown:
      if (!buttonDown[p.button]) { buttonDown[p.button] = true; pressEdge[p.button] = true; pressedAt[p.button] = millis(); }
      break;
    case Pending::ButtonUp:
      if (buttonDown[p.button]) { buttonDown[p.button] = false; releaseEdge[p.button] = true; }
      break;
  }
}

int scancodeToButton(SDL_Scancode sc) {
  for (int i = 0; i < NUM_BUTTONS; i++)
    if (buttonScancode[i] == sc) return i;
  return -1;
}
}  // namespace

void HalGPIO::begin() {}

void HalGPIO::beginFrame() {
  for (int i = 0; i < NUM_BUTTONS; i++) pressEdge[i] = releaseEdge[i] = false;
  downEdge = releaseEdgeT = longEdge = activity = false;
}

void HalGPIO::simTouchDown(int lx, int ly) {
  if (!hasTouch()) return;
  Pending p{Pending::TouchDown}; logicalToNorm(lx, ly, &p.nx, &p.ny); push(p);
}
void HalGPIO::simTouchMove(int lx, int ly) {
  if (!hasTouch()) return;
  Pending p{Pending::TouchMove}; logicalToNorm(lx, ly, &p.nx, &p.ny); push(p);
}
void HalGPIO::simTouchUp() {
  if (!hasTouch()) return;
  push(Pending{Pending::TouchUp});
}
void HalGPIO::simButton(uint8_t b, bool down) {
  if (b >= NUM_BUTTONS) return;
  Pending p{down ? Pending::ButtonDown : Pending::ButtonUp}; p.button = b; push(p);
}

void HalGPIO::update() {
  SDL_Event e;
  while (!SimShot::headless() && SDL_PollEvent(&e) != 0) {
    if (e.type == SDL_QUIT) {
      quitRequested.store(true);
    } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
      const int b = scancodeToButton(e.key.keysym.scancode);
      if (b >= 0) simButton(b, true);
    } else if (e.type == SDL_KEYUP) {
      const int b = scancodeToButton(e.key.keysym.scancode);
      if (b >= 0) simButton(b, false);
    } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
      simTouchDown(e.button.x, e.button.y);
    } else if (e.type == SDL_MOUSEMOTION && (e.motion.state & SDL_BUTTON_LMASK)) {
      simTouchMove(e.motion.x, e.motion.y);
    } else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) {
      simTouchUp();
    }
  }
  {
    std::lock_guard<std::mutex> lock(pendingMutex);
    while (!pending.empty()) {
      applyPending(pending.front());
      pending.pop_front();
    }
  }
  if (touchDown && !longFired && !movedSlop && millis() - touchDownAt >= LONG_PRESS_MS) {
    longFired = true;
    longEdge = true;
  }
}

bool HalGPIO::isPressed(uint8_t b) const { return b < NUM_BUTTONS && buttonDown[b]; }
bool HalGPIO::wasPressed(uint8_t b) const { return b < NUM_BUTTONS && pressEdge[b]; }
bool HalGPIO::wasReleased(uint8_t b) const { return b < NUM_BUTTONS && releaseEdge[b]; }
bool HalGPIO::wasAnyPressed() const {
  for (int i = 0; i < NUM_BUTTONS; i++) if (pressEdge[i]) return true;
  return false;
}
bool HalGPIO::wasAnyReleased() const {
  for (int i = 0; i < NUM_BUTTONS; i++) if (releaseEdge[i]) return true;
  return false;
}
unsigned long HalGPIO::getHeldTime() const {
  unsigned long m = 0;
  for (int i = 0; i < NUM_BUTTONS; i++)
    if (buttonDown[i] && millis() - pressedAt[i] > m) m = millis() - pressedAt[i];
  return m;
}
unsigned long HalGPIO::getPowerButtonHeldTime() const {
  return buttonDown[BTN_POWER] ? millis() - pressedAt[BTN_POWER] : 0;
}

bool HalGPIO::wasTouchTap(float& nx, float& ny) const {
  if (!releaseEdgeT || suppressed || movedSwipe) return false;
  nx = downX; ny = downY;
  return true;
}
bool HalGPIO::wasTouchDown(float& nx, float& ny) const {
  if (!downEdge) return false;
  nx = downX; ny = downY;
  return true;
}
bool HalGPIO::wasTouchReleased() const { return releaseEdgeT; }
bool HalGPIO::isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
  if (!touchDown || suppressed || movedSlop) return false;
  nx = downX; ny = downY;
  heldMs = millis() - touchDownAt;
  return true;
}
bool HalGPIO::isTouchHeldAt(float& nx, float& ny) const {
  if (!touchDown || suppressed) return false;
  nx = curX; ny = curY;
  return true;
}
bool HalGPIO::wasTouchLongPress(float& nx, float& ny) const {
  if (!longEdge || suppressed) return false;
  nx = downX; ny = downY;
  return true;
}
void HalGPIO::suppressTouchContact() { suppressed = true; }
unsigned long HalGPIO::lastTouchHeldMs() const { return lastHeld; }
bool HalGPIO::wasSwipe(float& nxs, float& nys, float& nxe, float& nye) const {
  if (!releaseEdgeT || suppressed || lastHeld > SWIPE_MAX_MS || !movedSwipe) return false;
  nxs = downX; nys = downY; nxe = curX; nye = curY;
  return true;
}
bool HalGPIO::wasTouchActivity() const { return activity || downEdge || releaseEdgeT; }

HalGPIO gpio;
