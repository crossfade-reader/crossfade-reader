#include "CfFocus.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>

#include <algorithm>

#include "CfGfx.h"
#include "CfUi.h"
#include "MappedInputManager.h"
#include "activities/RenderLock.h"

namespace cf::ui {

FocusKey FocusKeys::poll(const MappedInputManager& input, const uint32_t ms) { return pollHeld(input, ms, 0); }

FocusKey FocusKeys::pollHeld(const MappedInputManager& input, const uint32_t ms, const unsigned long holdMs) {
  using B = MappedInputManager::Button;
  static constexpr B kKeys[4] = {B::Up, B::Down, B::Left, B::Right};
  Sample s;
  for (int i = 0; i < 4; ++i) {
    s.pressed[i] = input.wasPressed(kKeys[i]);
    s.held[i] = input.isPressed(kKeys[i]);
  }
  // Asked first: wasLongPressed() takes the release that follows.
  s.confirmHeld = holdMs > 0 && input.wasLongPressed(B::Confirm, holdMs);
  s.confirmReleased = input.wasReleased(B::Confirm);
  s.backReleased = input.wasReleased(B::Back);
  s.ms = ms;
  return step(s);
}

bool focusShown() { return !BoardConfig::hasTouch(); }

void focusRing(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int out) {
  frame(r, x - out, y - out, w + 2 * out, h + 2 * out, kFocusLine);
}

void focusRow(const GfxRenderer& r, const int y, const int h) {
  focusRing(r, kSide - kFocusRowOut, y, contentW() + 2 * kFocusRowOut, h);
}

void ringOn(const GfxRenderer& r, const Hit& hit) {
  const bool row = hit.w >= screenW() * 3 / 5;
  int x = row ? hit.x - kFocusRowOut : hit.x - kFocusOut;
  int y = row ? hit.y : hit.y - kFocusOut;
  int right = row ? hit.x + hit.w + kFocusRowOut : hit.x + hit.w + kFocusOut;
  int bottom = row ? hit.y + hit.h : hit.y + hit.h + kFocusOut;
  x = std::max(0, x);
  y = std::max(0, y);
  right = std::min(screenW(), right);
  bottom = std::min(screenH(), bottom);
  focusRing(r, x, y, right - x, bottom - y);
}

void keyRing(const GfxRenderer& r, const int x, const int y, const int w, const int h, const bool dark) {
  const RingBox b = keyRingBox(x, y, w, h);
  frame(r, b.x, b.y, b.w, b.h, kFocusLine);
  if (!dark || w < 12 || h < 12) return;
  // Inside a black key: 2 px of paper, 2 px in from its edge.
  constexpr int kIn = 2;
  constexpr int kT = 2;
  r.fillRect(x + kIn, y + kIn, w - 2 * kIn, kT, false);
  r.fillRect(x + kIn, y + h - kIn - kT, w - 2 * kIn, kT, false);
  r.fillRect(x + kIn, y + kIn, kT, h - 2 * kIn, false);
  r.fillRect(x + w - kIn - kT, y + kIn, kT, h - 2 * kIn, false);
}

FocusPass PageFocus::pass(const MappedInputManager& input, const HitTable& hits, const bool sideMoves, int* page,
                          const int* pages) {
  if (!focusShown()) return {};
  const FocusKey key = keys_.poll(input, millis());
  if (key.kind == FocusKey::Kind::None) return {};
  RenderLock lock;
  return apply(key, hits, sideMoves, rtl(), page, pages ? *pages : 1);
}

int PageFocus::ring(const GfxRenderer& r, const HitTable& hits, const HitTable* boxes) {
  if (!focusShown()) return -1;
  const int at = settle(hits);
  if (at < 0) return at;
  const Hit& h = hits.at(at);
  for (int i = 0; boxes && i < boxes->size(); ++i) {
    const Hit& b = boxes->at(i);
    if (b.id == h.id && b.value == h.value) {
      focusRing(r, b.x, b.y, b.w, b.h);
      return at;
    }
  }
  ringOn(r, h);
  return at;
}

}  // namespace cf::ui

#endif  // CROSSFADE_AUDIO

// ReleaseKeys is used by firmware screens in every build; without CrossFade it is the press, as it always was.
#include "CfTheme.h"
#include "MappedInputManager.h"

namespace cf::ui {

void ReleaseKeys::pass(const MappedInputManager& input, const int state) {
#if CROSSFADE_AUDIO
  keys_ = cf::active() && focusShown();
#endif
  if (!keys_) return;
  using B = MappedInputManager::Button;
  gate_.arm(static_cast<uint8_t>((input.wasPressed(B::Confirm) ? ReleaseGate::kConfirm : 0) |
                                 (input.wasPressed(B::Back) ? ReleaseGate::kBack : 0)),
            state);
}

bool ReleaseKeys::back(const MappedInputManager& input) {
  using B = MappedInputManager::Button;
  return keys_ ? gate_.take(ReleaseGate::kBack, input.wasReleased(B::Back)) : input.wasPressed(B::Back);
}

bool ReleaseKeys::confirm(const MappedInputManager& input) {
  using B = MappedInputManager::Button;
  return keys_ ? gate_.take(ReleaseGate::kConfirm, input.wasReleased(B::Confirm)) : input.wasPressed(B::Confirm);
}

}  // namespace cf::ui
