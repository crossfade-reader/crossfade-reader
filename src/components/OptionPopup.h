#pragma once
#include <I18n.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "audio/AudioConfig.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "crossfade/ui/CfTheme.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfList.h"
#endif

// Modal option picker drawn over the current screen (no clear) via
// fui::optionDialog. Touch hit-testing is the SDK's InteractionBuffer: each
// render registers the option buttons (plus a chrome guard rect) on the render
// task, and handleInput routes touch snapshots against that table on the loop
// task, gated by the uiReady handshake (same pattern as UiListActivity).
// render() builds into InteractionBuffer's non-published generation
// (beginPublishCycle()) and publishes it only once every hit() call for the
// frame is done (publish()), so handleInput()'s routePublished()/
// publishedData() reads on the loop task always see a complete table, never
// one render is mid-rebuilding. uiReady closes when show() replaces the
// popup's data, then stays open across ordinary repaints after the first
// publication so a release cannot be dropped during a highlight repaint.
//
// In the CrossFade look a picker (show() with a current value) is a bottom
// sheet with a tick on the current value, an action menu a bottom sheet led
// by its subject, a prompt a card with its buttons side by side; menus and
// prompts shown with plain show() say what they are with asActions() /
// asDialog() before it. On a reader without a touchscreen (8a,
// crossfade/ui/CfFocus.h) the keys' ring marks selectedIndex there.
class OptionPopup {
 public:
  // How the CrossFade look draws it. show() is a Picker, show() with a
  // headline an action menu led by its subject, showMessage() a dialog.
  enum class Look : uint8_t { Picker, Actions, Dialog };
  // For the next show() only.
  void asActions() { requestLook(Look::Actions); }
  void asDialog() { requestLook(Look::Dialog); }

  void show(StrId titleId, const StrId* optionIds, int optionCount, int currentIndex,
            std::function<void(int)> onSelect) {
    title = I18N.get(titleId);
    headline.clear();
    ownedStrings.resize(optionCount);
    for (int i = 0; i < optionCount; i++) {
      ownedStrings[i] = I18N.get(optionIds[i]);
    }
    activate(currentIndex, std::move(onSelect));
  }

  void show(const char* titleStr, const char* const* options, int optionCount, int currentIndex,
            std::function<void(int)> onSelect) {
    title = titleStr;
    headline.clear();
    ownedStrings.resize(optionCount);
    for (int i = 0; i < optionCount; i++) {
      ownedStrings[i] = options[i];
    }
    activate(currentIndex, std::move(onSelect));
  }

  // As above, plus a subject line inside the dialog (a book or event title).
  // It wraps to several lines under the caption; the dialog grows to fit.
  void show(const char* titleStr, const char* headlineStr, const char* const* options, int optionCount,
            int currentIndex, std::function<void(int)> onSelect) {
    show(titleStr, options, optionCount, currentIndex, std::move(onSelect));
    headline = headlineStr ? headlineStr : "";
    if (!lookRequested) look = Look::Actions;
  }

  // Message dialog: a wrapped body under the (optional) title, like the
  // Wi-Fi forget-network prompt. Pass an empty title for a message-only look.
  void showMessage(const char* titleStr, const char* messageStr, const char* const* options, int optionCount,
                   int currentIndex, std::function<void(int)> onSelect) {
    show(titleStr, options, optionCount, currentIndex, std::move(onSelect));
    message = messageStr ? messageStr : "";
    if (!lookRequested) look = Look::Dialog;
  }

  void show(StrId titleId, std::vector<std::string> options, int currentIndex, std::function<void(int)> onSelect) {
    title = I18N.get(titleId);
    headline.clear();
    ownedStrings = std::move(options);
    activate(currentIndex, std::move(onSelect));
  }

  bool handleInput(MappedInputManager& input, const std::function<void()>& requestUpdate) {
    if (!active) return false;
#if CROSSFADE_AUDIO
    if (cfSheet() && cf::ui::focusShown()) return handleFocusKeys(input, requestUpdate);
#endif

    const freeink::ui::InputSnapshot snap = touchSnapshotFrom(input);
    if (snap.touchPressed || snap.touchReleased || snap.touchHeld) {
      // Interactions are registered on the render task; only route once the
      // first render after show() has populated the table (uiReady handshake).
      if (uiReady) {
        const freeink::ui::ActionEvent event = interactions.routePublished(snap);
        if (event && event.action == ACTION_OPTION) {
          // Tap released on an option: select it, fire, dismiss.
          selectedIndex = event.value;
          confirmSelection();
          haptic_feedback::touchAction();
          requestUpdate();
          return true;
        }
        if (event && event.action == ACTION_CHROME) {
          // Taps on the dialog chrome (title, padding) keep the popup open.
          return true;
        }
        if (event && event.action == ACTION_NEXT_PAGE) {
          // The sheet's "Next page", on from the last page back to the first.
          pendingNextPage = true;
          requestUpdate();
          return true;
        }
        if (snap.touchReleased && snap.touchX >= 0) {
          // Tap released outside the dialog: dismiss without firing. Swipe-end
          // releases arrive with -1,-1 coords and fall through (no dismiss).
          active = false;
          haptic_feedback::touchAction();
          requestUpdate();
          return true;
        }
        if (snap.touchPressed && !cfSheet()) {
          // Touch-down on an option moves the highlight (route() latched the
          // hit as the active interaction; read it back, no re-hit-testing).
          const int16_t idx = interactions.activeIndex();
          if (idx >= 0) {
            const freeink::ui::Interaction& hit = interactions.publishedData()[idx];
            if (hit.action == ACTION_OPTION && selectedIndex != hit.value) {
              selectedIndex = hit.value;
              requestUpdate();
            }
          }
        }
      }
      if (!snap.touchReleased || snap.touchX >= 0) return true;
    }

    const auto swipe = input.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
      const int rows = visibleOptions.load();
      pendingScroll.fetch_add(swipe == MappedInputManager::SwipeDir::Up ? rows : -rows);
      requestUpdate();
      return true;
    }

    return handleButtons(input.wasPressed(MappedInputManager::Button::NavPrevious),
                         input.wasPressed(MappedInputManager::Button::NavNext),
                         input.wasReleased(MappedInputManager::Button::Confirm),
                         input.wasReleased(MappedInputManager::Button::Back), requestUpdate);
  }

  bool handleButtons(const bool previous, const bool next, const bool confirm, const bool back,
                     const std::function<void()>& requestUpdate) {
    if (!active) return false;
    const int count = static_cast<int>(ownedStrings.size());
    if (previous) {
      selectedIndex = (selectedIndex - 1 + count) % count;
      pendingScroll = 0;
      followSelection = true;
      requestUpdate();
      return true;
    } else if (next) {
      selectedIndex = (selectedIndex + 1) % count;
      pendingScroll = 0;
      followSelection = true;
      requestUpdate();
      return true;
    } else if (confirm) {
      confirmSelection();
      requestUpdate();
      return true;
    } else if (back) {
      active = false;
      requestUpdate();
      return true;
    }
    return true;
  }

  bool processRender(GfxRenderer& renderer, const MappedInputManager& input) const {
    if (!active) return false;
    const auto popupLabels = input.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, popupLabels.btn1, popupLabels.btn2, popupLabels.btn3, popupLabels.btn4);
    render(renderer);
    renderer.displayBuffer();
    return true;
  }

  void render(const GfxRenderer& renderer) const {
    if (!active) return;
    namespace fui = freeink::ui;

    // Per-render target: a GfxRendererTarget is a renderer reference plus
    // three font ids, so rebuilding it here is trivially cheap and always
    // tracks the live orientation and uiScale fonts; a target held across
    // show() would stale-bind both after a rotation or scale change.
    fui::GfxRendererTarget target = makeUiTarget(renderer);
    const fui::ThemeTokens& theme = refreshSharedUiThemeTokens(target);
    // Frame stores a const DeviceContext&; keep it in a local that outlives
    // the frame (a deviceContext() temporary would dangle).
    const fui::DeviceContext device = target.deviceContext();
    // Routing happens on the loop task against the member buffer; the frame
    // itself never dispatches, so it gets an empty snapshot.
    const fui::InputSnapshot noInput{};

    // Builds into the generation handleInput()'s routePublished()/
    // publishedData() aren't currently reading, so the loop task never sees
    // this table mid-rebuild — see publish() below and
    // InteractionBuffer::beginPublishCycle().
    interactions.beginPublishCycle();
    fui::Frame<INTERACTION_CAPACITY> frame(target, device, noInput, interactions);
#if CROSSFADE_AUDIO
    if (cfSheet()) {
      if (look == Look::Dialog) {
        renderCfDialog(renderer, frame);
      } else {
        renderCfSheet(renderer, frame);
      }
      interactions.publish();
      uiReady = true;
      return;
    }
#endif

    const auto& metrics = UITheme::getInstance().getMetrics();
    const int count = static_cast<int>(ownedStrings.size());
    fui::DialogOption options[MAX_VISIBLE_OPTIONS];

    fui::OptionDialogProps props;
    props.title = title.empty() ? nullptr : title.c_str();
    props.headline = headline.empty() ? nullptr : headline.c_str();
    if (!message.empty()) {
      props.message = message.c_str();
      props.messageText.font = fui::GfxRendererTarget::FONT_BODY;
      props.messageText.align = fui::TextAlign::Center;
      props.messageText.maxLines = 6;
    }
    props.options = options;
    props.optionCount = 1;
    props.verticalOptions = true;
    // Touch only: physical buttons stay on the legacy wrap/confirm path above,
    // so the buffer never competes with it for focus/confirm dispatch.
    props.inputMask = fui::InputTouch;
    props.titleText.font = fui::GfxRendererTarget::FONT_BODY;
    props.titleText.bold = true;
    props.titleText.align = fui::TextAlign::Center;
    // Captions like "Remove from Recent Books?" overflow the narrow portrait
    // dialog in one line; let them wrap and the panel grow.
    props.titleText.maxLines = 2;
    props.headlineText.font = fui::GfxRendererTarget::FONT_BODY;
    props.headlineText.align = fui::TextAlign::Center;
    props.headlineText.maxLines = 3;
    props.buttonText.font = fui::GfxRendererTarget::FONT_BODY;
    const int16_t innerPadding = static_cast<int16_t>(metrics.optionPopupInnerPadding);
    props.padding = fui::Insets{innerPadding, innerPadding, innerPadding, innerPadding};
    props.gap = static_cast<int16_t>(metrics.optionPopupItemSpacing);
    // Rounded invert-fill themes use a black pill, not the default gray focus cursor.
    if (theme.listSelectionStyle == fui::SelectionStyle::InvertFill && theme.listRowRadius > 0) {
      props.buttonStyles = fui::defaultButtonStyles();
      props.buttonStyles.focused = props.buttonStyles.selected;
      fui::setStyleRadius(props.buttonStyles, theme.listRowRadius);
    }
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
        fui::clampI16(target.lineHeight(fui::GfxRendererTarget::FONT_BODY) + metrics.optionPopupSelectionVPadding * 2);

    // Fixed fraction of the screen, clamped by the theme's side margins; the
    // old max-text-width sizing is gone, long labels wrap inside the buttons.
    const auto safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
    const fui::Rect screen{fui::clampI16(safe.x), fui::clampI16(safe.y), fui::clampI16(safe.width),
                           fui::clampI16(safe.height)};
    const int16_t width =
        fui::clampI16(std::min<int>(screen.width * 3 / 4, screen.width - metrics.optionPopupDialogSideMargin * 2));
    const int singleOptionHeight = fui::optionDialogHeight(target, props, width);
    const int maxHeight = screen.height - metrics.optionPopupDialogSideMargin * 2;
    const int visibleCount = std::clamp(1 + (maxHeight - singleOptionHeight) / (props.buttonHeight + props.gap), 1,
                                        std::min(count, MAX_VISIBLE_OPTIONS));
    const bool follow = followSelection.exchange(false);
    const int selected = selectedIndex.load();
    if (follow) {
      firstOption = fui::listTopIndexFor(selected, firstOption, visibleCount, count);
    }
    const int scroll = std::clamp(pendingScroll.exchange(0), -count, count);
    firstOption = std::clamp(firstOption + scroll, 0, count - visibleCount);
    visibleOptions = visibleCount;
    for (int row = 0; row < visibleCount; ++row) {
      const int index = firstOption + row;
      options[row].label = ownedStrings[index].c_str();
      options[row].action = ACTION_OPTION;
      options[row].value = index;
      options[row].state = index == selected ? fui::StateFocused : fui::StateNormal;
    }
    props.optionCount = static_cast<uint8_t>(visibleCount);
    const int16_t height = fui::optionDialogHeight(target, props, width);
    const fui::Rect dialogRect = fui::centeredRect(screen, fui::Size{width, height});

    // Chrome guard first, options after: route() scans newest-first, so the
    // option buttons win inside the dialog and the guard absorbs the rest.
    frame.hit(dialogRect, ACTION_CHROME, 0, fui::InputTouch);
    fui::optionDialog(frame, dialogRect, props);
    if (visibleCount < count) {
      constexpr int16_t barWidth = 4;
      const int trackHeight = visibleCount * (props.buttonHeight + props.gap) - props.gap;
      const int trackY = dialogRect.bottom() - props.padding.bottom - trackHeight;
      const int16_t barX = fui::clampI16(dialogRect.right() - props.padding.right / 2 - barWidth / 2);
      const int thumbHeight = std::max<int>(barWidth, trackHeight * visibleCount / count);
      const int thumbY = trackY + (trackHeight - thumbHeight) * firstOption / (count - visibleCount);
      target.fill({barX, fui::clampI16(trackY), barWidth, fui::clampI16(trackHeight)},
                  fui::Paint::dither(fui::Color::LightGray));
      target.fill({barX, fui::clampI16(thumbY), barWidth, fui::clampI16(thumbHeight)},
                  fui::Paint::solid(fui::Color::Black));
    }
    // Atomically make this generation the one handleInput() reads, now that
    // every hit() call for this frame is done.
    interactions.publish();
    uiReady = true;
  }

  bool isActive() const { return active; }
  const char* optionLabel(int index) const { return ownedStrings[index].c_str(); }

  // Close without firing the callback (the surface under the popup is going
  // away, e.g. its host screen closes from outside the popup's own input).
  void dismiss() {
    active = false;
    onSelectCallback = nullptr;
  }

 private:
  // The render window and touch table only hold rows visible on screen.
  static constexpr int MAX_VISIBLE_OPTIONS = 16;
  static constexpr size_t INTERACTION_CAPACITY = MAX_VISIBLE_OPTIONS + 1;
  static constexpr freeink::ui::ActionId ACTION_OPTION = 1;
  static constexpr freeink::ui::ActionId ACTION_CHROME = 2;

  static constexpr freeink::ui::ActionId ACTION_NEXT_PAGE = 3;

  // The CrossFade look draws this popup itself (a sheet or a card).
  bool cfSheet() const { return cf::active(); }

#if CROSSFADE_AUDIO
  // The picker sheet: title, the options with a tick on the current one, and when they do not fit, pages with
  // "1 of 2 · Next page". An action menu is the same sheet led by its subject (the headline) instead of the
  // title, with no tick. The page above it stays; a tap there closes the sheet (handleInput()).
  template <typename Frame>
  void renderCfSheet(const GfxRenderer& r, Frame& frame) const {
    namespace fui = freeink::ui;
    using namespace cf;
    const bool picker = look == Look::Picker;
    // An action menu leaves out its Cancel (Back or a tap above the sheet closes it).
    const int count = picker ? static_cast<int>(ownedStrings.size()) : actionCount();
    const int rowH = ui::itemRowHeight(false);
    const Face titleFace = face::rowTitle();
    const bool lead = !picker && !headline.empty();
    const bool hasTitle = !lead && !title.empty();
    // Under the grabber: the title line, or the subject's row with a rule under it, or the first option.
    const int rowsOff = lead       ? ui::kSheetTitleTop + ui::itemRowHeight(false) + 4
                        : hasTitle ? ui::kSheetTitleTop + lineBox(titleFace) + 11
                                   : ui::kSheetTitleTop + 4;
    constexpr int kFoot = 22;
    const int kPageRowH = std::max(52, lineBox(face::bodyStrong()) + 24);
    const int maxH = ui::screenH() * 66 / 100;
    int perPage = std::min(MAX_VISIBLE_OPTIONS, std::max(1, (maxH - rowsOff - kFoot) / rowH));
    const bool paged = count > perPage;
    if (paged) perPage = std::max(1, (maxH - rowsOff - kFoot - kPageRowH) / rowH);
    const int pages = (count + perPage - 1) / perPage;
    // Open on the page with the current value; a swipe or "Next page" turns it. Keys: the page with the ring.
    if (followSelection.exchange(false)) firstOption = chosen / perPage * perPage;
    if (followFocus.exchange(false)) firstOption = shownPos(selectedIndex.load()) / perPage * perPage;
    const int scroll = pendingScroll.exchange(0);
    if (scroll != 0) firstOption += scroll > 0 ? perPage : -perPage;
    if (pendingNextPage.exchange(false)) firstOption = firstOption + perPage < count ? firstOption + perPage : 0;
    firstOption = std::max(0, std::min(firstOption, (pages - 1) * perPage));
    visibleOptions = perPage;
    const int shown = std::min(perPage, count - firstOption);
    const int sheetH = rowsOff + (paged ? perPage : shown) * rowH + (paged ? kPageRowH : 0) + kFoot;
    const int top = ui::screenH() - sheetH;
    ui::sheetFrame(r, top);
    frame.hit(
        fui::Rect{0, static_cast<int16_t>(top), static_cast<int16_t>(ui::screenW()), static_cast<int16_t>(sheetH)},
        ACTION_CHROME, 0, fui::InputTouch);
    if (lead) {
      // The subject (a book's or a file's name) leads the sheet, a rule under it.
      const int ly = top + ui::kSheetTitleTop - 6;
      const int lh = ui::itemRowHeight(false);
      ui::textFrom(r, titleFace, ui::kSide, baseline(titleFace, ly + (lh - lineBox(titleFace)) / 2), headline.c_str(),
                   kInk, ui::contentW());
      hairline(r, ui::kSide, ly + lh, ui::contentW());
    } else if (hasTitle) {
      ui::textFrom(r, titleFace, ui::kSide, baseline(titleFace, top + ui::kSheetTitleTop), title.c_str(), kInk,
                   ui::contentW());
    }
    int y = top + rowsOff;
    for (int k = 0; k < shown; ++k) {
      const int index = picker ? firstOption + k : actionIndex(firstOption + k);
      ui::ItemRow row;
      row.label = ownedStrings[index].c_str();
      row.oneLine = true;  // the sheet's rows are of one height
      if (picker && index == chosen) row.end = ui::RowEnd::Tick;
      ui::itemRow(r, y, rowH, row, k + 1 < shown);
      if (ui::focusShown() && firstOption + k == shownPos(selectedIndex.load())) ui::focusRow(r, y, rowH);
      frame.hit(fui::Rect{static_cast<int16_t>(ui::kSide), static_cast<int16_t>(y),
                          static_cast<int16_t>(ui::contentW()), static_cast<int16_t>(rowH)},
                ACTION_OPTION, static_cast<int16_t>(index), fui::InputTouch);
      y += rowH;
    }
    if (paged) {
      const int py = top + rowsOff + perPage * rowH;
      hairline(r, ui::kSide, py, ui::contentW());
      const Face f = face::bodyStrong();
      const int base = baseline(f, py + (kPageRowH - lineBox(f)) / 2);
      char pageText[24];
      snprintf(pageText, sizeof(pageText), tr(STR_CF_PAGE_OF), firstOption / perPage + 1, pages);
      ui::textFrom(r, f, ui::kSide, base, pageText, kGrey);
      const bool last = firstOption + perPage >= count;
      ui::chevronNext(r, ui::contentRight() - 10, py + (kPageRowH - 16) / 2);
      ui::textTo(r, f, ui::contentRight() - 18, base, last ? tr(STR_CF_FIRST_PAGE) : tr(STR_CF_NEXT_PAGE), kInk, 300);
      const int half = ui::screenW() / 2;
      frame.hit(fui::Rect{static_cast<int16_t>(ui::mx(half, half)), static_cast<int16_t>(py),
                          static_cast<int16_t>(half), static_cast<int16_t>(kPageRowH)},
                ACTION_NEXT_PAGE, 0, fui::InputTouch);
    }
  }
#endif

  // An action menu's options without its Cancel: how many, and the option shown k-th.
  bool isCancel(const int i) const { return ownedStrings[i] == tr(STR_CANCEL); }
  int actionCount() const {
    int n = 0;
    for (size_t i = 0; i < ownedStrings.size(); ++i) n += isCancel(static_cast<int>(i)) ? 0 : 1;
    return n;
  }
  int actionIndex(const int k) const {
    int n = 0;
    for (size_t i = 0; i < ownedStrings.size(); ++i) {
      if (isCancel(static_cast<int>(i))) continue;
      if (n++ == k) return static_cast<int>(i);
    }
    return 0;
  }

#if CROSSFADE_AUDIO
  // The prompt card on the page: title, the subject, the message, then the options as buttons. The way out (Cancel,
  // No) is outlined and comes first; the others are filled. A tap off the card closes it (handleInput()).
  template <typename Frame>
  void renderCfDialog(const GfxRenderer& r, Frame& frame) const {
    namespace fui = freeink::ui;
    namespace ui = cf::ui;
    ui::DialogButton buttons[kMaxButtons];
    int order[kMaxButtons];
    const int count = dialogOrder(order);
    for (int k = 0; k < count; ++k) {
      buttons[k].label = ownedStrings[order[k]].c_str();
      buttons[k].filled = !isWayOut(order[k]) || count == 1;
    }
    const ui::Box card =
        ui::dialogCard(r, title.empty() ? nullptr : title.c_str(), headline.empty() ? nullptr : headline.c_str(),
                       message.empty() ? nullptr : message.c_str(), buttons, count);
    frame.hit(fui::Rect{static_cast<int16_t>(card.x), static_cast<int16_t>(card.y), static_cast<int16_t>(card.w),
                        static_cast<int16_t>(card.h)},
              ACTION_CHROME, 0, fui::InputTouch);
    for (int k = 0; k < count; ++k) {
      const ui::DialogButton& b = buttons[k];
      if (ui::focusShown() && order[k] == selectedIndex.load()) ui::focusRing(r, b.x, b.y, b.w, b.h, ui::kFocusOut);
      frame.hit(fui::Rect{static_cast<int16_t>(b.x), static_cast<int16_t>(b.y), static_cast<int16_t>(b.w),
                          static_cast<int16_t>(b.h)},
                ACTION_OPTION, static_cast<int16_t>(order[k]), fui::InputTouch);
    }
  }
#endif

#if CROSSFADE_AUDIO
  static constexpr int kMaxButtons = 4;
  // A dialog's buttons in the order they are laid out from the start edge: the way out (Cancel, No) first. Returns
  // how many.
  bool isWayOut(const int i) const {
    return ownedStrings[i] == tr(STR_CANCEL) || ownedStrings[i] == tr(STR_NO) || ownedStrings[i] == tr(STR_BACK);
  }
  int dialogOrder(int* order) const {
    const int count = std::min(static_cast<int>(ownedStrings.size()), kMaxButtons);
    int n = 0;
    for (int i = 0; i < count; ++i) {
      if (isWayOut(i)) order[n++] = i;
    }
    for (int i = 0; i < count; ++i) {
      if (!isWayOut(i)) order[n++] = i;
    }
    return n;
  }
  // A sheet's options as shown (an action menu leaves out its Cancel): the place of option `index` (0 for one not
  // shown), and the option at place `pos`.
  int shownPos(const int index) const {
    if (look == Look::Picker) return index;
    int n = 0;
    for (int i = 0; i < static_cast<int>(ownedStrings.size()); ++i) {
      if (isCancel(i)) continue;
      if (i == index) return n;
      ++n;
    }
    return 0;
  }
  int shownCount() const { return look == Look::Picker ? static_cast<int>(ownedStrings.size()) : actionCount(); }
  int shownIndex(const int pos) const { return look == Look::Picker ? pos : actionIndex(pos); }

  // 8a, keys: Up/Down step the ring through the options as shown (wrapping on a press, stopping on a held key), and
  // so do Left/Right through a dialog's buttons as they sit; on a sheet Left/Right turn its page, the ring on the
  // page's first option. Confirm chooses, Back closes.
  bool handleFocusKeys(MappedInputManager& input, const std::function<void()>& requestUpdate) {
    using Key = cf::ui::FocusKey::Kind;
    const cf::ui::FocusKey key = focusKeys.poll(input, millis());
    if (key.kind == Key::None) return true;
    if (key.kind == Key::Back) {
      active = false;
      requestUpdate();
      return true;
    }
    if (look == Look::Dialog) {
      int order[kMaxButtons];
      const int count = dialogOrder(order);
      int k = 0;
      while (k < count && order[k] != selectedIndex.load()) ++k;
      if (k == count) k = 0;
      if (key.kind == Key::Confirm) {
        selectedIndex = order[k];
        confirmSelection();
        requestUpdate();
        return true;
      }
      const bool side = key.kind == Key::Left || key.kind == Key::Right;
      const int delta = side ? cf::ui::sideStep(key.kind == Key::Right, cf::rtl()) : key.kind == Key::Down ? 1 : -1;
      const int next = cf::ui::focusStep(k, count, delta, !key.repeat && !side);
      if (next >= 0 && order[next] != selectedIndex.load()) {
        selectedIndex = order[next];
        requestUpdate();
      }
      return true;
    }
    const int count = shownCount();
    if (count <= 0) return true;
    const int pos = shownPos(selectedIndex.load());
    if (key.kind == Key::Confirm) {
      selectedIndex = shownIndex(pos);
      confirmSelection();
      requestUpdate();
      return true;
    }
    int next = pos;
    if (key.kind == Key::Up || key.kind == Key::Down) {
      next = cf::ui::focusStep(pos, count, key.kind == Key::Down ? 1 : -1, !key.repeat);
    } else {
      const int per = std::max(1, visibleOptions.load());
      const int pages = (count + per - 1) / per;
      const int page = cf::ui::focusStep(pos / per, pages, cf::ui::sideStep(key.kind == Key::Right, cf::rtl()),
                                         !key.repeat);
      next = page * per;
    }
    if (next < 0 || next == pos) return true;
    selectedIndex = shownIndex(next);
    followFocus = true;
    requestUpdate();
    return true;
  }
#endif

  void confirmSelection() {
    active = false;
    // A selection can open another popup, for example to display an error.
    auto callback = std::move(onSelectCallback);
    if (callback) callback(selectedIndex.load());
  }

  void activate(int currentIndex, std::function<void(int)> onSelect) {
    const int count = static_cast<int>(ownedStrings.size());
    selectedIndex = currentIndex >= 0 && currentIndex < count ? currentIndex : 0;
    chosen = selectedIndex.load();
    look = nextLook;
    lookRequested = nextLookSet;
    nextLook = Look::Picker;
    nextLookSet = false;
    pendingNextPage = false;
    firstOption = 0;
    visibleOptions = 1;
    pendingScroll = 0;
    followSelection = true;
    followFocus = false;
    onSelectCallback = std::move(onSelect);
    message.clear();
    uiReady = false;
    active = count > 0;
  }

  void requestLook(const Look l) {
    nextLook = l;
    nextLookSet = true;
  }

  bool active = false;
  Look look = Look::Picker;
  Look nextLook = Look::Picker;
  bool nextLookSet = false;
  bool lookRequested = false;  // the look in force was asked for (not the show() variant's own)
  int chosen = 0;              // the current value when shown (the sheet's tick)
  mutable std::atomic<bool> pendingNextPage{false};
  std::string title;
  std::string headline;
  std::string message;
  std::vector<std::string> ownedStrings;
  std::atomic<int> selectedIndex{0};
  // Only rendering moves the viewport; input queues scroll/follow requests.
  mutable int firstOption = 0;
  mutable std::atomic<int> visibleOptions{1};
  mutable std::atomic<int> pendingScroll{0};
  mutable std::atomic<bool> followSelection{true};
  mutable std::atomic<bool> followFocus{false};  // keys: the sheet turns to the page with selectedIndex
#if CROSSFADE_AUDIO
  cf::ui::FocusKeys focusKeys;
#endif
  std::function<void(int)> onSelectCallback;
  // Written by the render task (frame registration), routed by the loop task;
  // uiReady closes the rebuild window exactly like UiListActivity::uiReady.
  mutable freeink::ui::InteractionBuffer<INTERACTION_CAPACITY> interactions;
  mutable std::atomic<bool> uiReady{false};
};
