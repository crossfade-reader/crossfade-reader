#include "CfQuickPanelActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "util/SlideSwitch.h"

namespace cf::home {

namespace {

constexpr int kStep = 5;  // percent per - / + tap: one e-ink refresh each
constexpr int kMinBrightness = 1;
// The Picco's measures. The panel comes down over Home, so on a larger screen it is scaled as Home is (CfScale.h):
// its bottom edge stays where it is on the Picco against Home's rule and rows (490 px at 540 x 960).
constexpr int kTilesY = 46;
constexpr int kTileH = 84;
constexpr int kTileGap = 10;
constexpr int kSliderBlock = 90;  // label line + 8 + 48 px controls + 18 to the next block
constexpr int kControl = 48;      // the - and + buttons
constexpr int kIcon = 26;
constexpr int kBookLine = 16 + 8;  // in a book: the "This book" line, then its buttons
constexpr int kBookButtons = 64;
constexpr int kGrabberGap = 18;  // in a book: from the buttons to the grabber
constexpr int kGrabberH = 5;
constexpr int kGrabberFoot = 8;  // from the grabber to the 3 px bottom rule

void minusGlyph(const GfxRenderer& r, const int cx, const int cy, const ui::Scale& s) {
  r.fillRect(cx - s.px(7), cy - 1, s.px(14), 3, true);
}
void plusGlyph(const GfxRenderer& r, const int cx, const int cy, const ui::Scale& s) {
  r.fillRect(cx - s.px(7), cy - 1, s.px(14), 3, true);
  r.fillRect(cx - 1, cy - s.px(7), 3, s.px(14), true);
}

// In a book: from the "This book" line's top to its buttons, the book's title on it (with its descenders) clear of
// them at every text size. Faces are not sized up here (main task too): a size up is about 3 px of line box.
int bookLine(const ui::Scale& s) {
  return std::max(s.px(kBookLine), lineBox(face::note()) + 3 * s.fontStep + s.px(4));
}

// In a book: the top of the "This book" line, under the light rows the board has (render() steps the same way).
int bookBlockY(const ui::Scale& s) {
  int y = s.px(kTilesY + kTileH + 22);
  if (Frontlight.present()) {
    y += s.px(kSliderBlock);
    if (Frontlight.hasColorTemperature()) y += s.px(kSliderBlock);
  } else {
    y -= s.px(4);
  }
  return y + s.px(4);
}

}  // namespace

void CfQuickPanelActivity::onEnter() {
  Activity::onEnter();
  // The panel is laid out for portrait; a book read in landscape gets its orientation back on the way out.
  {
    RenderLock lock(*this);
    savedOrientation_ = renderer.getOrientation();
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  }
  brightness_ = static_cast<uint8_t>(std::max<int>(kMinBrightness, Frontlight.brightness()));
  warmth_ = Frontlight.warmth();
  lightOn_ = Frontlight.isOn();
  lightOnChanged_ = false;
  requestUpdate();
}

void CfQuickPanelActivity::persist() {
  if (!Frontlight.present()) return;
  // As FrontlightPanelActivity: the on/off preference is saved only when it was touched here.
  const bool changed = SETTINGS.frontlightBrightness != brightness_ || SETTINGS.frontlightWarmth != warmth_ ||
                       (lightOnChanged_ && SETTINGS.frontlightOn != (lightOn_ ? 1 : 0));
  if (!changed) return;
  SETTINGS.frontlightBrightness = brightness_;
  SETTINGS.frontlightWarmth = warmth_;
  if (lightOnChanged_) SETTINGS.frontlightOn = lightOn_ ? 1 : 0;
  SETTINGS.saveToFile();
}

void CfQuickPanelActivity::onExit() {
  persist();
  renderer.setOrientation(savedOrientation_);  // onExit runs under the render lock
  Activity::onExit();
}

bool CfQuickPanelActivity::handleHomeGesture() {
  finish();
  return true;
}

int CfQuickPanelActivity::panelHeight() const {
  const ui::Scale s = ui::homeScale();
  // In a book: from its rows, the grabber a short margin under the last one (6k: the mock-up's 540 px left about
  // 100 px of empty panel there).
  if (inBook_ && bookActions_) {
    return bookBlockY(s) + bookLine(s) + s.px(kBookButtons) + s.px(kGrabberGap) + kGrabberH + s.px(kGrabberFoot) + 3;
  }
  // On Home: the mock-up's 408 px with both light rows, its edge against Home's rule and rows; a board without
  // warmth or without a front light loses those rows.
  int h = 408;
  if (!Frontlight.present()) {
    h -= 22 + 2 * kSliderBlock - 18;
  } else if (!Frontlight.hasColorTemperature()) {
    h -= kSliderBlock;
  }
  return s.px(h);
}

void CfQuickPanelActivity::setBrightness(const int value) {
  const int v = std::max(kMinBrightness, std::min(100, value));
  if (v == brightness_) return;
  brightness_ = static_cast<uint8_t>(v);
  Frontlight.setBrightness(brightness_);
  if (!lightOn_) {
    lightOn_ = true;
    lightOnChanged_ = true;
    Frontlight.setOn(true);
  }
  requestUpdate();
}

void CfQuickPanelActivity::setWarmth(const int value) {
  const int v = std::max(0, std::min(100, value));
  if (v == warmth_) return;
  warmth_ = static_cast<uint8_t>(v);
  Frontlight.setWarmth(warmth_);
  requestUpdate();
}

void CfQuickPanelActivity::runTile(const int tile) {
  switch (tile) {
    case 0:  // Refresh: close and repaint the screen below with the clean waveform
      renderer.promoteNextRefresh(HalDisplay::FULL_REFRESH);
      finish();
      break;
    case 1:  // Dark: night mode
      if (slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE)) break;
      SETTINGS.screenInverted = SETTINGS.screenInverted ? 0 : 1;
      SETTINGS.saveToFile();
      cleanRefresh_ = true;
      requestUpdate();
      break;
    case 2:  // Light: the front light on or off
      // Works whatever the slide switch is set to: the switch sets the light when it is moved, the button when it
      // is tapped, and the last one used wins. (5e: with the switch bound to the light the tap did nothing.)
      if (!Frontlight.present()) break;
      lightOn_ = !lightOn_;
      lightOnChanged_ = true;
      Frontlight.setOn(lightOn_);
      requestUpdate();
      break;
    case 3:  // Settings
      persist();
      activityManager.goToSettings();
      break;
    default:
      break;
  }
}

void CfQuickPanelActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Up) {
    finish();
    return;
  }
  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) {
    // Side buttons: brightness.
    if (Frontlight.present()) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Left) ||
          mappedInput.wasReleased(MappedInputManager::Button::Up))
        setBrightness(brightness_ - kStep);
      if (mappedInput.wasReleased(MappedInputManager::Button::Right) ||
          mappedInput.wasReleased(MappedInputManager::Button::Down))
        setBrightness(brightness_ + kStep);
    }
    return;
  }
  // The release that opened the panel (a status bar tap) is still in this frame's input before the first draw.
  if (!drawn_) return;
  if (ty >= panelHeight()) {
    finish();
    return;
  }
  ui::Hit hit{};
  bool found = false;
  {
    RenderLock lock(*this);
    if (const ui::Hit* h = hits_.find(tx, ty)) {
      hit = *h;
      found = true;
    }
  }
  if (!found) return;
  haptic_feedback::touchAction();
  const auto barValue = [&] { return std::max(0, std::min(100, (tx - barX_) * 100 / std::max(1, barW_))); };
  switch (hit.id) {
    case HitTile:
      runTile(hit.value);
      break;
    case HitBrightDown:
      setBrightness(brightness_ - kStep);
      break;
    case HitBrightUp:
      setBrightness(brightness_ + kStep);
      break;
    case HitBrightBar:
      setBrightness(barValue());
      break;
    case HitWarmDown:
      setWarmth(warmth_ - kStep);
      break;
    case HitWarmUp:
      setWarmth(warmth_ + kStep);
      break;
    case HitWarmBar:
      setWarmth(barValue());
      break;
    case HitBook: {
      MenuResult result;
      result.action = hit.value;
      setResult(std::move(result));
      finish();
      break;
    }
    default:
      break;
  }
}

void CfQuickPanelActivity::render(RenderLock&&) {
  hits_.clear();
  const ui::Scale s = ui::homeScale();
  const int h = panelHeight();
  // The screen below stays; the panel covers the top of it.
  renderer.fillRect(0, 0, ui::screenW(), h - 3, false);
  renderer.fillRect(0, h - 3, ui::screenW(), 3, true);
  ui::statusBar(renderer);

  // Its text one size up where it is scaled; the top bar keeps its own.
  const face::SizeUp bigger(s.fontStep);
  const int tilesY = s.px(kTilesY);
  const int tileH = s.px(kTileH);
  const int control = s.px(kControl);
  const int icon = s.px(kIcon);

  // Tiles: Refresh, Dark, Light, Settings (switch-like ones are black while on).
  // The Settings tile has its own string: a few languages need a shorter word in a tile this narrow.
  const char* labels[4] = {tr(STR_CF_REFRESH), tr(STR_CF_DARK), tr(STR_CF_LIGHT), tr(STR_CF_QUICK_SETTINGS)};
  const bool on[4] = {false, SETTINGS.screenInverted != 0, Frontlight.present() && lightOn_, false};
  const int span = ui::contentW() + s.px(kTileGap);
  const Face cap = face::caption();
  for (int i = 0; i < 4; ++i) {
    const int x0 = ui::kSide + span * i / 4;
    const int x1 = ui::kSide + span * (i + 1) / 4 - s.px(kTileGap);
    const int w = x1 - x0;
    if (on[i]) {
      renderer.fillRect(x0, tilesY, w, tileH, true);
    } else {
      frame(renderer, x0, tilesY, w, tileH, 2);
    }
    const int ix = x0 + (w - icon) / 2;
    const int iy = tilesY + s.px(17);
    const bool ink = !on[i];
    switch (i) {
      case 0:
        refreshIcon(renderer, ix, iy, ink, icon);
        break;
      case 1:
        moonIcon(renderer, ix, iy, ink, icon);
        break;
      case 2:
        sunIcon(renderer, ix, iy, ink, icon);
        break;
      default:
        slidersIcon(renderer, ix, iy, ink, icon);
        break;
    }
    const int base = tilesY + s.px(64);
    // 6d: a label too long for its tile ("Einstellungen", "Configurações") steps down a size or two before it is
    // cut; the word for Settings stays the one the rest of the interface uses.
    Face lf = cap;
    for (int step = 1; step <= 2 && textWidth(renderer, lf, labels[i]) > w - 12; ++step) lf = face::smaller(cap, step);
    if (on[i]) {
      textWhite(renderer, lf, x0 + (w - textWidth(renderer, lf, labels[i])) / 2, base, labels[i]);
    } else {
      textCenter(renderer, lf, x0 + w / 2, base, labels[i], kInk, w - 8);
    }
    // No front light: the Light tile does nothing, so it is off (veiled, the off look of CfUi.h RowLook).
    if (i == 2 && !Frontlight.present()) veil(renderer, x0, tilesY, w, tileH);
    hits_.add(x0, tilesY, w, tileH, HitTile, i);
  }

  int y = s.px(kTilesY + kTileH + 22);
  const Face lf = face::label();
  const Face pf = face::label();
  const auto slider = [&](const char* name, const int value, const int down, const int up, const int barHit) {
    char up8[96];
    upper(name, up8, sizeof(up8));
    // With the light off the two sliders are greyed: they still work (moving brightness turns the light on).
    const uint8_t ink = lightOn_ ? kInk : kLight;
    ui::textFrom(renderer, lf, ui::kSide, baseline(lf, y), up8, lightOn_ ? kInk : kGrey);
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", value);
    ui::textTo(renderer, pf, ui::contentRight(), baseline(pf, y), pct, lightOn_ ? kInk : kGrey);
    const int cy = y + s.px(16 + 8);
    frame(renderer, ui::kSide, cy, control, control, 2, ink);
    minusGlyph(renderer, ui::kSide + control / 2, cy + control / 2, s);
    hits_.add(ui::kSide, cy, control, control, down);
    const int bx = ui::kSide + control + s.px(12);
    const int bw = ui::contentRight() - control - s.px(12) - bx;
    const int barH = s.px(24);
    const int barY = cy + (control - barH) / 2;
    ui::bar(renderer, bx, barY, bw, barH, lightOn_ ? value : 0);
    if (!lightOn_) fill(renderer, bx + 2, barY + 2, (bw - 4) * value / 100, barH - 4, kLight);
    hits_.add(bx, cy, bw, control, barHit);
    barX_ = bx;
    barW_ = bw;
    const int px = ui::contentRight() - control;
    frame(renderer, px, cy, control, control, 2, ink);
    plusGlyph(renderer, px + control / 2, cy + control / 2, s);
    hits_.add(px, cy, control, control, up);
    y += s.px(kSliderBlock);
  };
  if (Frontlight.present()) {
    slider(tr(STR_BRIGHTNESS), brightness_, HitBrightDown, HitBrightUp, HitBrightBar);
    if (Frontlight.hasColorTemperature()) slider(tr(STR_WARMTH), warmth_, HitWarmDown, HitWarmUp, HitWarmBar);
  } else {
    y -= s.px(4);
  }

  if (inBook_ && bookActions_) {
    y = bookBlockY(s);
    char up8[96];
    upper(tr(STR_CF_THIS_BOOK), up8, sizeof(up8));
    const int base = baseline(lf, y);
    const int lw = ui::textFrom(renderer, lf, ui::kSide, base, up8);
    char line[96];
    snprintf(line, sizeof(line), "%s \xC2\xB7 %d%%", book_.title, book_.progressPercent);
    ui::textTo(renderer, face::note(), ui::contentRight(), base, line, kGrey, ui::contentW() - lw - s.px(16));
    const int by = y + bookLine(s);
    const int segH = s.px(kBookButtons);
    const char* actions[4] = {tr(STR_TOOL_CONTENTS), tr(STR_BOOKMARK_OPTION), tr(STR_CF_TEXT_SIZE),
                              tr(STR_CF_READER_SETTINGS)};
    int segX[5];
    ui::segmented(renderer, ui::kSide, by, ui::contentW(), segH, actions, 4, -1, face::bodyStrong(), segX,
                  true);
    for (int i = 0; i < 4; ++i) {
      int sx = 0;
      int sw = 0;
      ui::segmentSpan(segX, 4, i, sx, sw);
      hits_.add(sx, by, sw, segH, HitBook, i);
    }
  }

  // Grabber along the bottom edge.
  renderer.fillRect(ui::screenW() / 2 - s.px(28), h - 3 - s.px(kGrabberFoot) - kGrabberH, s.px(56), kGrabberH, true);

  renderer.displayBuffer(cleanRefresh_.exchange(false) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  drawn_ = true;
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
