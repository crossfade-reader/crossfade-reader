#pragma once
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "audio/AudioConfig.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiAppHost.h"
#include "crossfade/ui/CfTheme.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfList.h"
#endif

// Shared slider-dialog popup, drawn over the current screen (no clear) via
// fui::optionDialog with the same chrome OptionPopup uses: title caption, a
// large value readout as the headline, a full-width capsule slider with the
// range endpoints above it, and a [-] [+] [Confirm] option-button row on
// touch boards or two step-hint lines on button boards. Cancel is Back or a
// tap outside the dialog. Used by the interval and percent selection
// dialogs, which differ only in how they format the readout, endpoints, and
// hints and what the actions do.
struct UiSliderDialogSpec {
  const char* title = nullptr;    // dialog caption
  const char* readout = nullptr;  // preformatted current-value text
  int value = 0;                  // slider position (0-based within max)
  int max = 1;                    // slider range
  // Range endpoints, drawn small over the slider band's ends ("0%" / "100%").
  const char* minLabel = nullptr;
  const char* maxLabel = nullptr;
  freeink::ui::ActionId sliderAction = 0;
  freeink::ui::ActionId stepAction = 0;  // dispatched with value -1 / +1
  freeink::ui::ActionId okAction = 0;
  // Absorbs taps on the dialog body (needs no handler); the activity treats
  // an unrouted release with real coordinates as tap-outside = cancel.
  freeink::ui::ActionId chromeAction = 0;
  // Step hints for button boards (small step, large step); skipped on touch.
  const char* hintLine1 = nullptr;
  const char* hintLine2 = nullptr;
  // The CrossFade value sheet's filled button ("Go", "Done"); Confirm when unset.
  const char* okLabel = nullptr;
};

#if CROSSFADE_AUDIO
// The CrossFade look: a value sheet over the page (the in-book sheet's frame): the title, the value large, a level
// bar with its ends' labels, then - and + and the filled button. A tap above the sheet cancels (the activity's
// unrouted release, as for the dialog).
inline void buildCfValueSheet(UiAppHost::UiScreen& screen, const UiSliderDialogSpec& spec) {
  namespace fui = freeink::ui;
  using namespace cf;
  extern GfxRenderer renderer;  // main.cpp's (the activities' own)
  const GfxRenderer& r = renderer;
  const Face titleFace = face::rowLabel();
  const Face valueFace = face::pageTitle();
  const Face endFace = face::note();
  constexpr int kBarH = 16;
  const int kButton = std::max(48, lineBox(face::bodyStrong()) + 18);
  constexpr int kFoot = 22;
  const int valueTop = ui::kSheetTitleTop + lineBox(titleFace) + 14;
  const int barTop = valueTop + lineBox(valueFace) + 14;
  const int endsTop = barTop + kBarH + 6;
  const int buttonsTop = endsTop + lineBox(endFace) + 16;
  const int sheetH = buttonsTop + kButton + kFoot;
  const int top = ui::screenH() - sheetH;
  ui::sheetFrame(r, top);
  screen.frame().hit(
      fui::Rect{0, static_cast<int16_t>(top), static_cast<int16_t>(ui::screenW()), static_cast<int16_t>(sheetH)},
      spec.chromeAction, 0, fui::InputTouch);
  if (spec.title) {
    ui::textFrom(r, titleFace, ui::kSide, baseline(titleFace, top + ui::kSheetTitleTop), spec.title, kInk,
                 ui::contentW());
  }
  if (spec.readout) {
    ui::textFrom(r, valueFace, ui::kSide, baseline(valueFace, top + valueTop), spec.readout, kInk, ui::contentW());
  }
  // The bar fills from its left end in either direction (as the Light row's).
  const int max = spec.max > 0 ? spec.max : 1;
  const int percent = std::max(0, std::min(100, spec.value * 100 / max));
  const int barY = top + barTop;
  ui::bar(r, ui::kSide, barY, ui::contentW(), kBarH, percent);
  // 8a, a reader without a touchscreen: the keys' ring on the bar they move (Left/Right a small step, Up/Down a large
  // one); Confirm takes the value, Back leaves it.
  if (ui::focusShown()) ui::focusRing(r, ui::kSide, barY, ui::contentW(), kBarH, ui::kFocusOut);
  // The whole band, a finger's height: a touch a little off the bar still sets it.
  screen.frame().hit(fui::Rect{static_cast<int16_t>(ui::kSide), static_cast<int16_t>(barY + kBarH / 2 - 22),
                               static_cast<int16_t>(ui::contentW()), 44},
                     spec.sliderAction, 0, fui::InputTouch | fui::InputDrag);
  const int endsBase = baseline(endFace, top + endsTop);
  if (spec.minLabel) text(r, endFace, ui::kSide, endsBase, spec.minLabel, kGrey);
  if (spec.maxLabel) textRight(r, endFace, ui::contentRight(), endsBase, spec.maxLabel, kGrey);
  // - and + at the start, the filled button at the end (mirrored right to left).
  const int by = top + buttonsTop;
  const char* signs[2] = {"-", "+"};
  for (int k = 0; k < 2; ++k) {
    const int bx = ui::mx(ui::kSide + k * (kButton + 12), kButton);
    ui::button(r, bx, by, kButton, kButton, signs[k]);
    screen.frame().hit(fui::Rect{static_cast<int16_t>(bx), static_cast<int16_t>(by), static_cast<int16_t>(kButton),
                                 static_cast<int16_t>(kButton)},
                       spec.stepAction, static_cast<int16_t>(k == 0 ? -1 : 1), fui::InputTouch);
  }
  const char* okLabel = spec.okLabel ? spec.okLabel : tr(STR_CONFIRM);
  const int kOkW = std::min(ui::contentW() - 2 * (kButton + 12),
                            std::max(140, textWidth(r, face::bodyStrong(), okLabel) + 32));
  const int okX = ui::mx(ui::contentRight() - kOkW, kOkW);
  ui::button(r, okX, by, kOkW, kButton, okLabel, /*inverted=*/true);
  screen.frame().hit(fui::Rect{static_cast<int16_t>(okX), static_cast<int16_t>(by), static_cast<int16_t>(kOkW),
                               static_cast<int16_t>(kButton)},
                     spec.okAction, 0, fui::InputTouch);
}
#endif

inline void buildSliderDialogScreen(UiAppHost::UiScreen& screen, freeink::ui::GfxRendererTarget& uiTarget,
                                    const MappedInputManager& mappedInput, const UiSliderDialogSpec& spec) {
  namespace fui = freeink::ui;
#if CROSSFADE_AUDIO
  if (cf::active()) {
    buildCfValueSheet(screen, spec);
    return;
  }
#endif
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();

  // The readout is the dialog's hero: remap the title slot to the large sans
  // so it reads at a glance.
  uiTarget.setFont(fui::GfxRendererTarget::FONT_TITLE, NOTOSANS_18_FONT_ID);

  const bool touch = mappedInput.hasTouch();
  // Touch boards get the finger-sized pill (same as the frontlight rows); on
  // button boards the capsule is a read-only gauge driven by the keys, so a
  // slim band is enough.
  const int16_t bandHeight = touch ? 56 : 24;
  const int16_t capLh = screen.target().lineHeight(theme.smallText.font);
  const int16_t sliderH = static_cast<int16_t>(capLh + theme.spaceMd + bandHeight);
  const int16_t hintsH = touch ? 0 : static_cast<int16_t>(capLh * 2 + theme.spaceSm + theme.spaceMd);

  // Dialog chrome and slots, styled exactly like OptionPopup: bordered popup
  // panel per theme frame metrics, body-font caption, [-] [+] [Confirm] as
  // one bottom row of dialog buttons ("-"/"+" fire stepAction with -/+1, so
  // the slider itself stays a bare capsule). Static because the props embed
  // StyleSets, well past the 256-byte local stack budget; every field is
  // reassigned each build.
  fui::DialogOption options[3];
  options[0].label = "-";
  options[0].action = spec.stepAction;
  options[0].value = -1;
  options[1].label = "+";
  options[1].action = spec.stepAction;
  options[1].value = +1;
  options[2].label = tr(STR_CONFIRM);
  options[2].action = spec.okAction;

  static fui::OptionDialogProps props;
  props.title = spec.title;
  props.headline = spec.readout;
  props.options = touch ? options : nullptr;
  props.optionCount = touch ? 3 : 0;
  props.inputMask = fui::InputTouch;
  props.titleText = theme.smallText;
  props.titleText.bold = true;
  props.titleText.align = fui::TextAlign::Center;
  props.headlineText = theme.titleText;
  props.headlineText.bold = true;
  props.headlineText.align = fui::TextAlign::Center;
  props.buttonText = theme.bodyText;
  const int16_t innerPadding = static_cast<int16_t>(metrics.optionPopupInnerPadding);
  props.padding = fui::Insets{innerPadding, innerPadding, innerPadding, innerPadding};
  props.gap = static_cast<int16_t>(metrics.optionPopupItemSpacing);
  // defaultPopupStyles() has no border, so opt in using the per-theme frame metrics.
  props.styles = fui::defaultPopupStyles();
  props.styles.normal.border = fui::Paint::solid(fui::Color::Black);
  props.styles.normal.borderWidth = static_cast<uint8_t>(metrics.popupFrameThickness);
  props.styles.normal.radius = static_cast<uint8_t>(metrics.popupCornerRadius);
  props.styles.selected = props.styles.normal;
  props.styles.focused = props.styles.normal;
  props.styles.active = props.styles.normal;
  props.styles.disabled = props.styles.normal;
  props.buttonHeight =
      fui::clampI16(screen.target().lineHeight(theme.bodyText.font) + metrics.optionPopupSelectionVPadding * 2);
  // Square -/+ buttons; Confirm flexes into the remaining row width so its
  // label never truncates on large-font themes.
  options[0].width = props.buttonHeight;
  options[1].width = props.buttonHeight;

  // Reserve the slider band (and hint lines) as the dialog's content band;
  // optionDialog returns its rect. Same width rule as OptionPopup.
  props.contentHeight = static_cast<int16_t>(sliderH + hintsH);
  const fui::Rect screenRect = screen.frame().screen();
  const int16_t width = fui::clampI16(
      std::min<int>(screenRect.width * 3 / 4, screenRect.width - metrics.optionPopupDialogSideMargin * 2));
  // Measured height minus one spaceMd: texts anchor to the top and the band/
  // buttons to the bottom, so the trim comes out of the air between the
  // readout and the slider band (which already carries its endpoints line).
  const int16_t height =
      fui::clampI16(fui::optionDialogHeight(screen.target(), props, width) - theme.spaceMd, 0, screenRect.height);
  const fui::Rect dialog = fui::centeredRect(screenRect, fui::Size{width, height});
  // Chrome guard first, controls after: routing scans newest-first, so the
  // buttons and slider win inside the dialog and the guard absorbs the rest —
  // same pattern as OptionPopup.
  screen.frame().hit(dialog, spec.chromeAction, 0, fui::InputTouch);
  const fui::Rect band = fui::optionDialog(screen.frame(), dialog, props);

  if (!touch) {
    // Two-line step hint (front buttons = fine step, side buttons = coarse
    // step) under the slider, preformatted by the caller so the layout
    // doesn't depend on a separator hidden in translated text.
    fui::TextStyle hint = theme.smallText;
    hint.align = fui::TextAlign::Center;
    const int16_t hintY = static_cast<int16_t>(band.y + sliderH + theme.spaceMd);
    if (spec.hintLine1) screen.target().text(fui::Rect{band.x, hintY, band.width, capLh}, spec.hintLine1, hint);
    if (spec.hintLine2) {
      screen.target().text(fui::Rect{band.x, static_cast<int16_t>(hintY + capLh + theme.spaceSm), band.width, capLh},
                           spec.hintLine2, hint);
    }
  }

  // The slider at the top of the content band: the range endpoints on a small
  // caption line, then a full-width capsule (no step buttons of its own — the
  // dialog's [-]/[+] cover exact values). Drag/tap sends dragPermille.
  const fui::Rect caption{band.x, band.y, band.width, capLh};
  fui::TextStyle endpoint = theme.smallText;
  if (spec.minLabel) screen.target().text(caption, spec.minLabel, endpoint);
  if (spec.maxLabel) {
    endpoint.align = fui::TextAlign::Right;
    screen.target().text(caption, spec.maxLabel, endpoint);
  }

  fui::CapsuleSliderProps capsule;
  capsule.value = spec.value;
  capsule.max = spec.max;
  capsule.action = spec.sliderAction;
  capsule.radius = theme.capsuleRadius;
  fui::capsuleSlider(screen.frame(),
                     fui::Rect{band.x, static_cast<int16_t>(band.y + capLh + theme.spaceMd), band.width, bandHeight},
                     capsule);
}
