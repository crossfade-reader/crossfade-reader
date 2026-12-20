#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "AudioKeys.h"

#include <algorithm>
#include <cstdio>

#include "crossfade/ui/CfUi.h"

namespace apps::audioui {

bool keysOnly() { return cf::ui::focusShown(); }

void KeyPage::add(const int x, const int y, const int w, const int h, const int id, const int value, const Ring ring) {
  if (!keysOnly()) return;
  const int i = hits_.size();
  hits_.add(x, y, w, h, id, value);
  if (hits_.size() > i && i < static_cast<int>(sizeof(rings_) / sizeof(rings_[0]))) rings_[i] = ring;
}

int KeyPage::ring(AppCanvas& d) {
  if (!keysOnly()) return -1;
  const int at = focus_.settle(hits_);
  if (at < 0) return -1;
  const cf::ui::Hit& h = hits_.at(at);
  switch (at < static_cast<int>(sizeof(rings_) / sizeof(rings_[0])) ? rings_[at] : Ring::Box) {
    case Ring::Round:
      // The older button firmware's focus ring round a round button (AudioUi.cpp circle(): 4 px, 8 px out).
      audioui::ring(d, h.x + h.w / 2, h.y + h.h / 2, h.w / 2 + 8, 4);
      break;
    case Ring::Tight:
    case Ring::TightDark:
      // A frame kTightLine px thick with a px of paper on each side of it: in the 4 px between the players' Speed and
      // sleep buttons and the title column's last ink above them (WheelUi.h kColumnFoot), it touches neither. On a
      // solid button a line of paper inside its edge too, as cf::ui::keyRing() has.
      thickRect(d, h.x - 1 - kTightLine, h.y - 1 - kTightLine, h.w + 2 * (1 + kTightLine), h.h + 2 * (1 + kTightLine),
                kTightLine, true);
      if (rings_[at] == Ring::TightDark && h.w >= 12 && h.h >= 12) {
        thickRect(d, h.x + 2, h.y + 2, h.w - 4, h.h - 4, 2, false);
      }
      break;
    case Ring::Box: {
      // cf::ui::ringOn() through the canvas: a row (most of the page's width) along its band and kFocusRowOut px past
      // its ends; anything smaller kFocusOut px outside its box; kept on the page.
      const bool row = h.w >= d.width() * 3 / 5;
      const int out = row ? cf::ui::kFocusRowOut : cf::ui::kFocusOut;
      const int x = std::max(0, h.x - out);
      const int y = std::max(0, row ? h.y : h.y - cf::ui::kFocusOut);
      const int right = std::min(d.width(), h.x + h.w + out);
      const int bottom = std::min(d.height(), row ? h.y + h.h : h.y + h.h + cf::ui::kFocusOut);
      thickRect(d, x, y, right - x, bottom - y, cf::ui::kFocusLine, true);
      break;
    }
  }
  return at;
}

bool KeyPage::focusFrom(const int y) {
  if (!keysOnly()) return false;
  const int at = focus_.settle(hits_);
  return at >= 0 && hits_.at(at).y >= y;
}

int KeyPage::walk(const int delta, const bool wrap) {
  const int from = focus_.find(hits_);
  if (from < 0) return focus_.settle(hits_);  // nothing focused: the first target is the move
  const int to = cf::ui::walkStep(hits_, from, delta, wrap, cf::rtl());
  if (to < 0 || to == from) return -1;
  focus_.focusOn(hits_.at(to).id, hits_.at(to).value);
  focus_.settle(hits_);
  return to;
}

int KeyPage::move(const cf::ui::FocusDir dir, const bool wrap) { return focus_.move(hits_, dir, wrap); }

bool KeyPage::current(cf::ui::Hit& out) const {
  const int at = focus_.find(hits_);
  if (at < 0) return false;
  out = hits_.at(at);
  return true;
}

void addVolumeRow(KeyPage& keys, const int width, const int id) {
  // drawProgressAndVolume(): the speaker from x 18, the bar and the percentage to the right margin, centred on y 366.
  keys.add(18, 366 - 20, width - 20 - 18, 40, id);
}

void addWheelKeys(KeyPage& keys, AppCanvas& d, const int idMenu, const int idCentre) {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  menuWordBox(d, x, y, w, h);
  // The word's line is taller than its capitals: as much paper at its sides as above and below them.
  constexpr int kSide = 6;
  keys.add(x - kSide, y, w + 2 * kSide, h, idMenu);
  keys.add(wheelCx() - kWheelInner, wheelCy() - kWheelInner, 2 * kWheelInner, 2 * kWheelInner, idCentre, 0,
           KeyPage::Ring::Round);
}

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
