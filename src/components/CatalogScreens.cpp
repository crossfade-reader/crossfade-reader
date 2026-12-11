#include "CatalogScreens.h"

#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <numeric>

#include "HeaderBackTapTarget.h"
#include "UITheme.h"
#include "audio/AudioConfig.h"
#include "crossfade/ui/CfTheme.h"
#include "icons/headerIcons.h"
#if CROSSFADE_AUDIO
#include "activities/ActivityManager.h"
#include "crossfade/ui/CfList.h"
#include "crossfade/ui/CfUi.h"
#endif

namespace fui = freeink::ui;

int catalogScreenHeader(UiAppHost::UiScreen& screen, const GfxRenderer& renderer, const char* title,
                        const fui::BitmapRef& trailingIcon, const fui::ActionId trailingAction, const char* note) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // The CrossFade page header; the trailing button (search) is a framed 44 px square beside the title.
    namespace ui = cf::ui;
    constexpr int kButton = 44;
    const bool trailing = trailingIcon && trailingAction != fui::NO_ACTION;
    cf::ui::statusBar(renderer);
    int bottom = ui::pageHeader(renderer, ui::kBackTop, activityManager.backLabel(), title,
                                trailing ? ui::contentW() - kButton - 12 : 0);
    const int titleBottom = bottom;
    if (note && *note) {
      // A grey line under the title (the plug-ins' "Made for CrossPoint by its community"; two at the larger text
      // sizes rather than cut), a rule under it.
      const cf::Face nf = cf::face::note();
      const int lines = cf::wrapText(renderer, nf, ui::mx(ui::kSide, ui::contentW()), cf::baseline(nf, bottom),
                                     ui::contentW(), cf::lineBox(nf), note, 2, cf::kGrey, true);
      bottom += std::max(1, lines) * cf::lineBox(nf) + 6;
      cf::hairline(renderer, ui::kSide, bottom, ui::contentW());
      bottom += 1;
    }
    if (trailing) {
      const int bx = ui::mx(ui::contentRight() - kButton, kButton);
      const int by = ui::kBackTop + ui::kBackH + (titleBottom - ui::kBackTop - ui::kBackH - kButton) / 2;
      cf::frame(renderer, bx, by, kButton, kButton, 2);
      const fui::Rect box{static_cast<int16_t>(bx), static_cast<int16_t>(by), kButton, kButton};
      screen.target().bitmap(box, trailingIcon, fui::BitmapMode::Center);
      screen.frame().hit(box, trailingAction, 0, fui::InputTouch);
    }
    screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(bottom + 9), 0, 0, 0});
    return bottom;
  }
#endif
  fui::HeaderProps header;
  header.title = title;
  header.borderEdges = fui::EdgeBottom;
  // Same battery/clock band as every GUI.drawHeader screen; the header
  // heights are unified across themes, so the buttons derive from the band.
  GUI.applyHeaderStatus(renderer, header);
  const auto frameRect = screen.frame().screen();
  const fui::Rect band = BaseTheme::headerBand(renderer,
                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),
                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},
                                               header);
  // Back button on touch boards, as on every GUI.drawHeader screen: the rect
  // goes to HeaderBackTapTarget, which MappedInputManager folds into
  // Button::Back, so each page's own Back handling applies (leaving a list,
  // cancelling a download). The action id only makes the header paint the
  // button; no screen registers it.
  if (gpio.hasTouch()) {
    static constexpr fui::ActionId PAINT_ONLY_BACK = 0xFFFF;
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = PAINT_ONLY_BACK;
    // Every state identical, like the trailing icon: no filled active box,
    // and a tap flash (never cleared, since no handler owns this action)
    // renders the same as the resting state instead of sticking.
    header.leadingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
    HeaderBackTapTarget::set(band.x + 4, band.y + 4 + header.actionOffsetY, header.leadingSize, header.leadingSize);
  }
  if (trailingIcon && trailingAction != fui::NO_ACTION) {
    header.trailingIcon = trailingIcon;
    header.trailingAction = trailingAction;
  }
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  fui::header(screen.frame(), band, header);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing), 0,
                  static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  return 0;
}

void catalogCenteredBlock(UiAppHost::UiScreen& screen, const std::initializer_list<CatalogLine> lines) {
  const int count = static_cast<int>(lines.size());
  if (count == 0) return;
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // The CrossFade message under the header: the first line bold, the rest as its grey note.
    extern GfxRenderer renderer;
    int y = screen.body().y + 8;
    bool first = true;
    for (const CatalogLine& line : lines) {
      y = first ? cf::ui::messageBlock(renderer, y, cf::ui::MessageIcon::None, line.text, nullptr)
                : cf::ui::messageBlock(renderer, y, cf::ui::MessageIcon::None, nullptr, line.text);
      first = false;
    }
    return;
  }
#endif
  // Long lines (sign-in hints, server errors) wrap instead of clipping.
  fui::TextStyle centered = screen.theme().bodyText;
  centered.align = fui::TextAlign::Center;
  centered.maxLines = 4;
  const int16_t gap = screen.theme().spaceMd;
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);
  const int16_t width = static_cast<int16_t>(screen.body().width - 2 * pad);
  const auto styleOf = [&](const CatalogLine& line) {
    fui::TextStyle style = centered;
    style.bold = line.bold;
    return style;
  };
  const auto heightOf = [&](const CatalogLine& line) {
    const int16_t h = fui::measureWrappedText(screen.target(), line.text ? line.text : "", styleOf(line), width).height;
    return std::max(h, screen.target().lineHeight(centered.font));
  };
  const int blockH = std::accumulate(lines.begin(), lines.end(), gap * (count - 1),
                                     [&](const int sum, const CatalogLine& line) { return sum + heightOf(line); });
  const fui::Rect body = screen.body();
  if (body.height > blockH) screen.spacer(static_cast<int16_t>((body.height - blockH) / 2));
  int i = 0;
  for (const CatalogLine& line : lines) {
    const fui::Rect rect = screen.takeTop(heightOf(line), ++i < count ? gap : 0).inset(fui::Insets{0, pad, 0, pad});
    screen.target().text(rect, line.text ? line.text : "", styleOf(line));
  }
}

void catalogDownloadScreen(UiAppHost::UiScreen& screen, const char* status, const size_t progress, const size_t total,
                           const fui::ActionId cancelAction) {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // Downloading: the item, a bar with its percentage (or the size so far), and Cancel.
    extern GfxRenderer renderer;
    int y = screen.body().y + 8;
    char bytes[24] = {};
    if (total == 0) {
      snprintf(bytes, sizeof(bytes), "%u KB", static_cast<unsigned>(progress >> 10));
    }
    const int pct = total > 0 ? static_cast<int>(static_cast<uint64_t>(progress) * 100 / total) : -1;
    y = cf::ui::progressBlock(renderer, y, tr(STR_DOWNLOADING), pct, total > 0 ? status : bytes);
    if (total == 0 && status && *status)
      y = cf::ui::messageBlock(renderer, y, cf::ui::MessageIcon::None, nullptr, status);
    if (cancelAction != fui::NO_ACTION) {
      const cf::ui::Box b = cf::ui::messageButton(renderer, y + 16, tr(STR_CANCEL));
      screen.frame().hit(fui::Rect{static_cast<int16_t>(b.x), static_cast<int16_t>(b.y), static_cast<int16_t>(b.w),
                                   static_cast<int16_t>(b.h)},
                         cancelAction, 0, fui::InputTouch);
    }
    return;
  }
#endif
  // Centered block: status line, item title, progress, optional cancel.
  const auto& theme = screen.theme();
  fui::TextStyle centered = theme.bodyText;
  centered.align = fui::TextAlign::Center;
  const int16_t lh = screen.target().lineHeight(centered.font);
  const int16_t gap = theme.spaceMd;
  const bool showBytes = total == 0;
  const int16_t progressH = showBytes ? lh : 16;
  const bool withCancel = cancelAction != fui::NO_ACTION;
  const int16_t btnH = withCancel ? theme.rowHeight : 0;
  // The item title gets two padded lines: long book titles wrap once and then
  // truncate, instead of running edge-to-edge in a single clipped line.
  fui::TextStyle title = centered;
  title.maxLines = 2;
  const int16_t titleH = static_cast<int16_t>(lh * 2);
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);
  const int16_t blockH = static_cast<int16_t>(lh + titleH + progressH + btnH + gap * (withCancel ? 3 : 2));
  const fui::Rect body = screen.body();
  if (body.height > blockH) screen.spacer(static_cast<int16_t>((body.height - blockH) / 2));

  screen.target().text(screen.takeTop(lh, gap), tr(STR_DOWNLOADING), centered);
  screen.target().text(screen.takeTop(titleH, gap).inset(fui::Insets{0, pad, 0, pad}), status, title);

  const fui::Rect progressArea = screen.takeTop(progressH, gap).inset(fui::Insets{0, 50, 0, 50});
  if (!showBytes) {
    fui::ProgressBarProps progressProps;
    progressProps.value = static_cast<int32_t>(progress);
    progressProps.max = static_cast<int32_t>(total);
    progressProps.border = fui::Paint::solid(fui::Color::Black);
    progressProps.borderWidth = 1;
    fui::progressBar(screen.frame(), progressArea, progressProps);
  } else {
    char bytes[24];
    if (progress >= 1024 * 1024) {
      snprintf(bytes, sizeof(bytes), "%u.%u MB", static_cast<unsigned>(progress >> 20),
               static_cast<unsigned>((progress >> 10) % 1024 * 10 / 1024));
    } else {
      snprintf(bytes, sizeof(bytes), "%u KB", static_cast<unsigned>(progress >> 10));
    }
    screen.target().text(progressArea, bytes, centered);
  }

  if (withCancel) {
    const fui::Rect btnArea = screen.takeTop(btnH);
    const int16_t btnW = static_cast<int16_t>(btnArea.width / 3);
    fui::ButtonProps cancel;
    cancel.label = tr(STR_CANCEL);
    cancel.action = cancelAction;
    // Themed button with an outline and the theme's control rounding, same
    // as the publication page's acquire button.
    cancel.styles = screen.theme().button;
    cancel.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    cancel.styles.normal.borderWidth = 1;
    cancel.radius = screen.theme().controlRadius;
    screen.button(cancel,
                  fui::Rect{static_cast<int16_t>(btnArea.x + (btnArea.width - btnW) / 2), btnArea.y, btnW, btnH});
  }
}
