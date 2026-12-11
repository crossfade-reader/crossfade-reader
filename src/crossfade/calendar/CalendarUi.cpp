#include "CalendarUi.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include "components/HeaderBackTapTarget.h"

namespace cf::calendar::draw {

// The mock-ups' 15 px semibold at +0.1 em: the Index's kind tags' face.
Face smallCaps() { return face::tag(); }

void caps(const char* s, char* out, const int cap) {
  char plain[96];
  upper(s, plain, sizeof(plain));
  int n = 0;
  for (const char* p = plain; *p && n + 2 < cap; ++p) {
    out[n++] = *p;
    if (*p == ' ') out[n++] = ' ';
  }
  out[n] = '\0';
}

int centred(const Face& f, const int y, const int h) { return baseline(f, y + (h - lineBox(f)) / 2); }

void rule(const GfxRenderer& r, const int y, const int thickness) { r.fillRect(kLeft, y, width(), thickness, true); }

int header(const GfxRenderer& r, const char* backLabel, const char* title, const char* button, const bool pressed,
           ui::HitTable* hits, const int buttonId) {
  constexpr int kBackTop = 36;  // the 30 px top bar and 6 px of air
  constexpr int kBackH = 40;
  constexpr int kTitleH = 44;
  if (backLabel && *backLabel) {
    const Face bf = face::bodyStrong();
    ui::chevronBack(r, kLeft, kBackTop + (kBackH - 16) / 2);
    const int w = ui::textFrom(r, bf, kLeft + 16, centred(bf, kBackTop, kBackH), backLabel);
    ui::backTarget(kLeft, kBackTop, 16 + w, kBackH);
  } else {
    HeaderBackTapTarget::clear();
  }
  const int top = kBackTop + kBackH;
  int buttonW = 0;
  if (button && *button) {
    const Face f = face::caption();
    buttonW = textWidth(r, f, button) + 32;
    const int x = ui::mx(right() - buttonW, buttonW);
    if (pressed) {
      r.fillRect(x, top, buttonW, kTitleH, true);
      textWhite(r, f, x + 16, centred(f, top, kTitleH), button);
    } else {
      frame(r, x, top, buttonW, kTitleH, 2);
      text(r, f, x + 16, centred(f, top, kTitleH), button);
    }
    if (hits) hits->add(x, top, buttonW, kTitleH, buttonId);
  }
  const Face tf = face::pageTitle();
  ui::textFrom(r, tf, kLeft, centred(tf, top, kTitleH), title, kInk, width() - (buttonW ? buttonW + 12 : 0));
  return top + kTitleH;
}

}  // namespace cf::calendar::draw

#endif  // CROSSFADE_AUDIO
