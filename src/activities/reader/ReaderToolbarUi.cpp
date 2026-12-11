#include "ReaderToolbarUi.h"

#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/icons/readerToolbarIcons.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfTheme.h"
#include "crossfade/ui/CfUi.h"
#endif

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_DISMISS = 1;  // tap anywhere on the page above the sheet
constexpr fui::ActionId ACTION_TOOL = 2;     // value = 0 Contents, 1 Text, 2 More
constexpr fui::ActionId ACTION_PREV = 3;     // scrub row: previous chapter
constexpr fui::ActionId ACTION_NEXT = 4;     // scrub row: next chapter
constexpr fui::ActionId ACTION_SCRUB = 5;    // progress track: dragPermille along the book
constexpr fui::ActionId ACTION_ROW = 6;      // panel list row, value = row index
// CrossFade look: the panel's page counter, as a row action with this value (UiAppHost has room for six action
// handlers, all taken above).
constexpr int16_t ROW_PAGE_COUNTER = -1;
// CrossFade look: "‹ Library" in the handle row, the same way.
constexpr int16_t ROW_LIBRARY = -2;

// Scrub row: two small round-cornered chapter buttons flanking a thin progress
// track with a round knob -- the reading page's chrome is light, so the
// controls stay slim rather than control-center sized.
constexpr int16_t kScrubButton = 36;  // chapter step buttons (square)
constexpr int16_t kScrubKnob = 16;    // round knob on the 2px progress track
constexpr int16_t kScrubGap = 12;     // air between the buttons and the track
// Tool row: a 24px glyph centred in each slot, the active slot in an outline
// pill. The whole slot is the tap target; the row height sets its size.
constexpr int16_t kToolRowH = 80;
constexpr int16_t kToolPillInset = 10;
constexpr int kToolCount = 3;
// Bottom sheet height for the panels. ListNav fits whole rows in the remaining
// list area; any spare pixels stay between the list and the switcher.
constexpr int kPanelHeightPercent = 62;
// Cap the sheet may grow to when rounding the list area up to a whole row.
constexpr int kPanelHeightMaxPercent = 72;
// Landscape has less vertical room; leave a narrow page strip for tap-to-dismiss.
constexpr int kLandscapePanelHeightPercent = 88;
}  // namespace

ReaderToolbarUi::ReaderToolbarUi(GfxRenderer& renderer) : UiAppHost(renderer), renderer_(renderer) {}

void ReaderToolbarUi::begin() {
  resetUi();
  pending_ = Routed{};
  nav_.reset();
#if CROSSFADE_AUDIO
  crossFadeLook_ = cf::active();
#endif
  for (fui::ActionId id = ACTION_DISMISS; id <= ACTION_ROW; ++id) {
    app.on(id, &ReaderToolbarUi::onAction, this);
  }
  app.setScreen(&ReaderToolbarUi::screenFn, this);
}

void ReaderToolbarUi::render() {
  renderUi();
  // Wrapped rows can fit fewer than the fixed-height estimate; the nav then
  // advances the viewport after layout and asks for a rebuild. Converges (top
  // only moves forward toward the selection); the bound is a backstop.
  for (int pass = 0; pass < 3 && nav_.consumeRebuildNeeded(); ++pass) renderUi();
}

ReaderToolbarUi::Routed ReaderToolbarUi::route(const MappedInputManager& input) {
  pending_ = Routed{};
  // routeHeld: the scrub track is a drag target, so held frames must reach it.
  const auto touch = routeTouch(input, false, /*routeHeld=*/true);
  pending_.routed = touch.routed;
  pending_.x = touch.snap.touchX;
  pending_.y = touch.snap.touchY;
  // Only the release commits a scrub: every held frame dispatches too
  // (dragPermille set), and re-paginating a chapter per frame would be seconds
  // of work per swipe.
  if (pending_.event == Event::Scrub && !touch.snap.touchReleased) pending_.event = Event::None;
  return pending_;
}

bool ReaderToolbarUi::pageBy(const int direction, const int count) {
  const int rows = std::max(1, nav_.pageRows());
  if (!crossFadeLook_) return nav_.scrollBy(direction * rows, count);
  const int lastTop = count > 0 ? ((count - 1) / rows) * rows : 0;
  const int next = std::clamp((nav_.top / rows + direction) * rows, 0, lastTop);
  if (next == nav_.top) return false;
  nav_.top = next;
  return true;
}

void ReaderToolbarUi::onAction(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<ReaderToolbarUi*>(user);
  Routed& out = self->pending_;
  out.value = event.value;
  out.permille = event.dragPermille;
  if (event.action >= ACTION_DISMISS && event.action <= ACTION_ROW) out.event = static_cast<Event>(event.action);
  if (out.event == Event::Row && event.value == ROW_PAGE_COUNTER) out.event = Event::Page;
  if (out.event == Event::Row && event.value == ROW_LIBRARY) out.event = Event::Library;
  if (out.event == Event::Scrub && event.dragPermille < 0) out.event = Event::None;
  // A handled action repaints through the reader's own fast path, not through
  // app.invalidate(): the page underneath is the reader's to draw.
  self->app.clearTapFlash();
}

void ReaderToolbarUi::screenFn(UiScreen& screen, void* user) {
  auto* self = static_cast<ReaderToolbarUi*>(user);
#if CROSSFADE_AUDIO
  if (self->crossFadeLook_) {
    if (self->model_.panel) {
      self->buildCfPanel(screen);
    } else {
      self->buildCfToolbar(screen);
    }
    return;
  }
#endif
  if (self->model_.panel) {
    self->buildPanel(screen);
  } else {
    self->buildToolbar(screen);
  }
}

// The Contents / Text / More row: three equal slots, an icon centred in each,
// the active one inside an outline pill (the theme's control radius). Each
// slot is registered as one tap target, so the row stays light (no filled
// tiles, no labels -- the glyphs carry the meaning).
void ReaderToolbarUi::buildToolRow(UiScreen& screen, const fui::LayoutAnchor anchor, const int16_t sideInset) {
  const auto& tokens = screen.theme();
  const fui::BitmapRef icons[kToolCount] = {fui::bitmapFromIcon(icon_reader_contents_24),
                                            fui::bitmapFromIcon(icon_reader_text_24),
                                            fui::bitmapFromIcon(icon_reader_more_24)};
  // sideInset absorbs the difference between the two hosts' content bands
  // (the toolbar's is spaceLg-inset, the panel's is full width): the slots
  // must land on the same x either way, or the icons jump when a tap swaps
  // the toolbar for a panel.
  const fui::Rect row = screen.take(anchor, kToolRowH).inset(fui::Insets{0, sideInset, 0, sideInset});
  const int16_t slotW = static_cast<int16_t>(row.width / kToolCount);
  // Theme radius as-is (the frontlight panel pattern); the fill clamps to
  // the shape's own height so round themes cannot overshoot.
  const uint8_t pillRadius = tokens.controlRadius;
  for (int i = 0; i < kToolCount; ++i) {
    const fui::Rect slot{static_cast<int16_t>(row.x + slotW * i), row.y, slotW, row.height};
    if (i == model_.activeTool) {
      screen.target().stroke(slot.inset(fui::Insets{4, kToolPillInset, 4, kToolPillInset}),
                             fui::Paint::solid(fui::Color::Black), 2, pillRadius);
    }
    const fui::Rect iconRect{static_cast<int16_t>(slot.x + (slot.width - 24) / 2),
                             static_cast<int16_t>(slot.y + (slot.height - 24) / 2), 24, 24};
    screen.target().bitmap(iconRect, icons[i], fui::BitmapMode::Center);
    screen.frame().hit(slot, ACTION_TOOL, static_cast<int16_t>(i), fui::InputTouch);
  }
}

void ReaderToolbarUi::buildToolbar(UiScreen& screen) {
  const auto& tokens = screen.theme();

  // Sheet height from its content: scrub row, meta line, tool row, and the
  // air between them (a full spaceLg under the scrub row, so the progress
  // track and its chapter buttons don't crowd the meta line).
  const int16_t metaH = screen.target().lineHeight(tokens.smallText.font);
  const int16_t contentH = static_cast<int16_t>(tokens.spaceMd + kScrubButton + tokens.spaceLg + metaH +
                                                tokens.spaceSm + kToolRowH + tokens.spaceSm);
  fui::SheetProps sheetProps;
  sheetProps.anchor = fui::SheetEdge::Bottom;
  sheetProps.dismissAction = ACTION_DISMISS;
  // Grabber air matches the frontlight panel's card language (spaceLg around
  // the grabber, spaceMd more toward the free edge) so the two sheets read as
  // the same family.
  sheetProps.grabberMargin = tokens.spaceLg;
  sheetProps.grabberInset = static_cast<int16_t>(tokens.spaceLg + tokens.spaceMd);
  const int16_t grabberBand =
      static_cast<int16_t>(sheetProps.grabberMargin + sheetProps.grabberHeight + sheetProps.grabberInset);
  screen.sheet(sheetProps, static_cast<int16_t>(contentH + grabberBand));
  screen.insetContent(fui::Insets{0, tokens.spaceLg, 0, tokens.spaceLg});
  screen.spacer(tokens.spaceMd);

  // Scrub row: < [progress track + knob: tap/drag to jump] >
  {
    const fui::Rect band = screen.takeTop(kScrubButton, tokens.spaceLg);
    stepProps_.label = nullptr;
    stepProps_.icon = fui::bitmapFromIcon(icon_reader_back_24);
    stepProps_.action = ACTION_PREV;
    stepProps_.inputMask = fui::InputTouch;
    stepProps_.styles.explicitlySet = true;
    stepProps_.styles.normal.background = fui::Paint::solid(fui::Color::White);
    stepProps_.styles.normal.foreground = fui::Paint::solid(fui::Color::Black);
    stepProps_.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    stepProps_.styles.normal.borderWidth = 1;
    stepProps_.styles.normal.radius = tokens.controlRadius;
    stepProps_.styles.selected = stepProps_.styles.normal;
    stepProps_.styles.focused = stepProps_.styles.normal;
    stepProps_.styles.disabled = stepProps_.styles.normal;
    stepProps_.styles.active = stepProps_.styles.normal;
    stepProps_.styles.active.background = fui::Paint::solid(fui::Color::Black);
    stepProps_.styles.active.foreground = fui::Paint::solid(fui::Color::White);
    screen.button(stepProps_, fui::Rect{band.x, band.y, kScrubButton, kScrubButton});
    stepProps_.icon = fui::bitmapFromIcon(icon_reader_next_24);
    stepProps_.action = ACTION_NEXT;
    screen.button(stepProps_,
                  fui::Rect{static_cast<int16_t>(band.right() - kScrubButton), band.y, kScrubButton, kScrubButton});

    // Progress: a 2px track with a solid round knob at the book position (the
    // fill edge IS the handle, so nothing else is drawn), the scrub hit rect
    // spanning the whole band height so a finger a little off the line still
    // scrubs. Tap-to-jump / drag arrive as dragPermille along this rect.
    const int16_t trackX = static_cast<int16_t>(band.x + kScrubButton + kScrubGap);
    const int16_t trackW = static_cast<int16_t>(band.width - 2 * (kScrubButton + kScrubGap));
    const int16_t trackY = static_cast<int16_t>(band.y + band.height / 2);
    const fui::Paint ink = fui::Paint::solid(fui::Color::Black);
    screen.target().fill(fui::Rect{trackX, static_cast<int16_t>(trackY - 1), trackW, 2}, ink);
    const int permille = std::clamp(model_.progressPermille, 0, 1000);
    const int16_t knobX = static_cast<int16_t>(trackX + (static_cast<int32_t>(trackW - 1) * permille) / 1000);
    screen.target().fill(fui::Rect{static_cast<int16_t>(knobX - kScrubKnob / 2),
                                   static_cast<int16_t>(trackY - kScrubKnob / 2), kScrubKnob, kScrubKnob},
                         ink, static_cast<uint8_t>(kScrubKnob / 2));
    screen.frame().hit(fui::Rect{trackX, band.y, trackW, band.height}, ACTION_SCRUB, 0,
                       fui::InputTouch | fui::InputDrag);
  }

  // Meta line: chapter title (left), chapter page / book percent (right).
  {
    snprintf(pageInfo_, sizeof(pageInfo_), "%d/%d   %d%%", model_.chapterPage, model_.chapterPages, model_.bookPercent);
    const fui::Rect line = screen.takeTop(metaH, tokens.spaceSm);
    fui::TextStyle titleStyle = tokens.smallText;
    titleStyle.bold = true;
    fui::TextStyle infoStyle = tokens.smallText;
    infoStyle.align = fui::TextAlign::Right;
    const int16_t infoW = screen.target().measureText(infoStyle.font, pageInfo_, infoStyle).width;
    const fui::Rect titleRect{line.x, line.y, static_cast<int16_t>(line.width - infoW - tokens.spaceMd), line.height};
    if (model_.chapterTitle) screen.target().text(titleRect, model_.chapterTitle, titleStyle);
    screen.target().text(line, pageInfo_, infoStyle);
  }

  buildToolRow(screen, fui::LayoutAnchor::Top, 0);  // content band already spaceLg-inset
}

void ReaderToolbarUi::buildPanel(UiScreen& screen) {
  const auto& tokens = screen.theme();
  const fui::Rect safe = screen.frame().safeRect();

  fui::SheetProps sheetProps;
  sheetProps.anchor = fui::SheetEdge::Bottom;
  sheetProps.dismissAction = ACTION_DISMISS;  // tap the page above the sheet = back to the toolbar
  // Same grabber air as the toolbar sheet / frontlight panel.
  sheetProps.grabberMargin = tokens.spaceLg;
  sheetProps.grabberInset = static_cast<int16_t>(tokens.spaceLg + tokens.spaceMd);

  // Size the sheet to an exact number of list rows instead of a fixed screen
  // share: a percentage leaves up to a row's height of dead space above the
  // switcher, and a short list (Text, More) leaves empty row slots. Chrome =
  // everything in the sheet that is not the list; the row count starts from
  // the target share, grows one row when that still fits the cap, and shrinks
  // to the item count when the list is shorter than the space.
  const int16_t titleH = screen.target().lineHeight(tokens.titleText.font);
  const int16_t rowH =
      model_.denseRows ? static_cast<int16_t>(UITheme::getInstance().getMetrics().listRowHeight) : tokens.rowHeight;
  const int16_t rowGap = model_.denseRows ? tokens.listRowGap : std::max(tokens.listRowGap, tokens.listTouchRowGap);
  const int16_t rowStride = static_cast<int16_t>(rowH + rowGap);
  const int16_t grabberBand =
      static_cast<int16_t>(sheetProps.grabberMargin + sheetProps.grabberHeight + sheetProps.grabberInset);
  const int16_t chrome =
      static_cast<int16_t>(grabberBand + titleH + tokens.spaceMd + tokens.spaceSm + kToolRowH + tokens.spaceSm);
  const bool landscape = safe.width > safe.height;
  const int16_t target =
      static_cast<int16_t>((safe.height * (landscape ? kLandscapePanelHeightPercent : kPanelHeightPercent)) / 100);
  const int16_t cap =
      static_cast<int16_t>((safe.height * (landscape ? kLandscapePanelHeightPercent : kPanelHeightMaxPercent)) / 100);
  int sheetRows = (target - chrome + rowGap) / rowStride;
  if (static_cast<int16_t>(chrome + (sheetRows + 1) * rowStride - rowGap) <= cap) ++sheetRows;
  if (model_.itemCount > 0 && sheetRows > model_.itemCount) sheetRows = model_.itemCount;
  if (sheetRows < 1) sheetRows = 1;
  screen.sheet(sheetProps, static_cast<int16_t>(chrome + sheetRows * rowStride - rowGap));
  // No blanket side inset: Screen::list() draws in the content band, and the
  // scroll track must reach the sheet's edge like a full-screen list's does.
  // The title insets itself; the rows inset via rowInset below.

  // Title line: panel name left, page position right when the list spans pages.
  {
    fui::TextStyle titleStyle = tokens.titleText;
    titleStyle.bold = true;
    const fui::Rect line =
        screen.takeTop(titleH, tokens.spaceMd).inset(fui::Insets{0, tokens.spaceLg, 0, tokens.spaceLg});
    screen.target().text(line, model_.panelTitle, titleStyle);
    // Filled in below once the viewport is known; reserve the rect now.
    pageIndicatorRect_ = line;
  }

  // Switcher row along the sheet's bottom edge; the list takes what is left.
  screen.spacer(tokens.spaceSm, fui::LayoutAnchor::Bottom);
  buildToolRow(screen, fui::LayoutAnchor::Bottom, tokens.spaceLg);  // full-width band
  screen.spacer(tokens.spaceSm, fui::LayoutAnchor::Bottom);

  listProps_.count = static_cast<uint16_t>(std::max(0, model_.itemCount));
  listProps_.action = ACTION_ROW;
  listProps_.inputMask = fui::InputTouch;  // physical buttons stay with the reader
  listProps_.rowHeight = rowH;
  listProps_.rowGap = rowGap;
  listProps_.toggleCheckbox = true;
  listProps_.toggleWidth = 28;
  listProps_.toggleHeight = 28;
  // Keep labels and values inside the theme's selection shape.
  listProps_.labelText = tokens.bodyText;
  listProps_.sidePadding = tokens.listSidePadding;
  // The list band spans the sheet's full width -- the scroll track hugs the
  // panel edge (theme bezel inset included) exactly like a full-screen list.
  // rowInset pulls the rows back to the title's spaceLg alignment.
  listProps_.rowInset = tokens.spaceLg;
  const fui::Rect listRect = screen.body();
  const int count = std::max(0, model_.itemCount);
  // The nav owns selection + viewport (same fui::ListNav idiom as the list
  // menu screens). A shown cursor re-follows into view on every build; a
  // hidden one (-1, touch) leaves the viewport where scrolling put it.
  nav_.selected = std::clamp(model_.selectedIndex, -1, count - 1);
  nav_.followOnBuild = nav_.selected >= 0;
  nav_.followPending = false;
  nav_.syncToProps(listRect, listProps_.rowHeight, rowGap, count, listProps_);

  // Materialise only the visible window of rows.
  const int windowCount = std::min({nav_.visibleRows, count - nav_.top, kMaxWindow});
  for (int i = 0; i < windowCount; ++i) {
    const int index = nav_.top + i;
    windowLabels_[i] = model_.rowText ? model_.rowText(index) : std::string();
    windowValues_[i] = model_.rowValue ? model_.rowValue(index) : std::string();
    fui::ListItem item;
    item.label = windowLabels_[i].c_str();
    item.value = windowValues_[i].empty() ? nullptr : windowValues_[i].c_str();
    if (model_.rowCheckbox) model_.rowCheckbox(model_.rowCheckboxContext, index, item);
    item.actionValue = static_cast<int16_t>(index);
    windowItems_[i] = item;
  }
  listProps_.items = windowItems_;
  listProps_.itemsWindowFirst = static_cast<uint16_t>(nav_.top);
  listProps_.itemsWindowCount = static_cast<uint16_t>(std::max(0, windowCount));
  listProps_.valueText = tokens.bodyText;
  listProps_.valueText.bold = true;
  if (count > 0) {
    screen.list(listProps_);
  }

  const int pageRows = nav_.pageRows();
  const int totalPages = pageRows > 0 ? (count + pageRows - 1) / pageRows : 0;
  if (totalPages > 1) {
    char buf[16];
    // The viewport stops at count - pageRows so the last page stays full; a
    // partly-advanced top is already the next page (7 rows, 5 per page: top 2
    // is page 2/2, not 1/2).
    const int page = std::min(totalPages, (nav_.top + pageRows - 1) / pageRows + 1);
    snprintf(buf, sizeof(buf), "%d/%d", page, totalPages);
    fui::TextStyle pageStyle = tokens.smallText;
    pageStyle.align = fui::TextAlign::Right;
    screen.target().text(pageIndicatorRect_, buf, pageStyle);
  }
}

#if CROSSFADE_AUDIO
// --- The CrossFade look (the reader-sheet mock-ups: Contents, Text, More) ---------------------------------------
// Drawn with the CrossFade components (CfUi.h) at the chosen text size and mirrored right to left; the tap targets
// go to the same FreeInkUI frame as the other look's. Positions are the mock-ups' at 480 x 800, from the sheet's top.

namespace {
constexpr int kCfTitleTop = 36;  // the title line's box, under the grabber
constexpr int kCfStepBox = 44;   // the chapter buttons and the tabs' height
constexpr int kCfTrackGap = 18;  // between a chapter button and the track
constexpr int kCfKnob = 9;       // the track's knob, radius
constexpr int kCfTabsGap = 36;   // between the last row and the tabs (panels)
constexpr int kCfFoot = 22;      // under the tabs
constexpr int kCfMinRowH = 50;
constexpr int kCfIndent = 16;        // a Contents entry per level below the top
constexpr int kCfPanelPercent = 66;  // the panels' height, whole rows
constexpr int kCfLandscapePercent = 88;
constexpr int kCfGrabberW = 70;
constexpr int kCfGrabberMid = 21;  // the grabber's middle, from the sheet's top (cfSheet: 18 down, 6 high)

int cfRowHeight() { return std::max(kCfMinRowH, cf::lineBox(cf::face::rowLabel()) + 20); }

int cfBaseIn(const cf::Face& f, const int y, const int h) { return cf::baseline(f, y + (h - cf::lineBox(f)) / 2); }

// The sheet itself: white over the page, the 2 px rule along its top and the grabber; a tap above it dismisses.
// Returns the sheet's top.
template <typename Screen>
int cfSheet(Screen& screen, const int height) {
  fui::SheetProps props;
  props.anchor = fui::SheetEdge::Bottom;
  props.dismissAction = ACTION_DISMISS;
  props.radius = 0;
  props.ruleWidth = 2;
  props.grabberWidth = kCfGrabberW;
  props.grabberHeight = 6;
  props.grabberInset = 18;
  props.grabberMargin = 0;
  const fui::Rect content = screen.sheet(props, static_cast<int16_t>(height));
  return content.y - (props.grabberInset + props.grabberHeight + props.grabberMargin);
}
}  // namespace

void ReaderToolbarUi::cfTabs(UiScreen& screen, const int y) {
  const char* labels[3] = {tr(STR_TOOL_CONTENTS), tr(STR_TOOL_TEXT), tr(STR_TOOL_MORE)};
  int segX[4];
  cf::ui::segmented(renderer_, cf::ui::kSide, y, cf::ui::contentW(), kCfStepBox, labels, 3, model_.activeTool,
                    cf::face::bodyStrong(), segX, /*dividers=*/true);
  for (int i = 0; i < 3; ++i) {
    int x = 0;
    int w = 0;
    cf::ui::segmentSpan(segX, 3, i, x, w);
    screen.frame().hit(fui::Rect{static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(w),
                                 static_cast<int16_t>(kCfStepBox)},
                       ACTION_TOOL, static_cast<int16_t>(i), fui::InputTouch);
  }
}

// The back link's look (CfUi pageHeader) on the grabber's line, kept clear of the grabber; mirrored right to left.
void ReaderToolbarUi::cfLibraryLink(UiScreen& screen, const int top) {
  using namespace cf;
  const Face f = face::bodyMedium();
  const int mid = top + kCfGrabberMid;
  const int textX = ui::kSide + 16;
  const int maxW = std::max(0, (ui::screenW() - kCfGrabberW) / 2 - 12 - textX);
  ui::chevronBack(renderer_, ui::kSide, mid - 8, kGrey);
  const int w = ui::textFrom(renderer_, f, textX, baseline(f, mid - lineBox(f) / 2), tr(STR_LIBRARY), kGrey, maxW);
  // From the rule down to the title's line box, with some air at the ends.
  const int pad = 12;
  const int hitW = 16 + w + 2 * pad;
  screen.frame().hit(fui::Rect{static_cast<int16_t>(ui::mx(ui::kSide - pad, hitW)), static_cast<int16_t>(top + 2),
                               static_cast<int16_t>(hitW), static_cast<int16_t>(kCfTitleTop + 2)},
                     ACTION_ROW, ROW_LIBRARY, fui::InputTouch);
}

void ReaderToolbarUi::buildCfToolbar(UiScreen& screen) {
  using namespace cf;
  const GfxRenderer& r = renderer_;
  const Face titleFace = face::rowLabel();
  const Face infoFace = face::bodyStrong();
  const int titleBox = lineBox(titleFace);
  // Chapter title, and its page and the book's percentage ("1/8 · 2%"); a long title takes a second line (the
  // larger text sizes) rather than being cut, and the sheet grows by it.
  char info[32];
  snprintf(info, sizeof(info), "%d/%d \xC2\xB7 %d%%", model_.chapterPage, model_.chapterPages, model_.bookPercent);
  const int infoW = textWidth(r, infoFace, info);
  const int titleW = ui::contentW() - infoW - 14;
  const int titleLines = model_.chapterTitle ? std::max(1, wrapLines(r, titleFace, model_.chapterTitle, titleW, 2)) : 1;
  const int sliderOff = kCfTitleTop + titleLines * titleBox + 29;
  const int tabsOff = sliderOff + kCfStepBox + 40;
  const int top = cfSheet(screen, tabsOff + kCfStepBox + kCfFoot);
  cfLibraryLink(screen, top);

  const int base = baseline(titleFace, top + kCfTitleTop);
  if (model_.chapterTitle) {
    wrapText(r, titleFace, ui::mx(ui::kSide, titleW), base, titleW, titleBox, model_.chapterTitle, 2, kInk, true);
  }
  ui::textTo(r, infoFace, ui::contentRight(), base, info);

  // Previous / next chapter and the book's track with its knob (not mirrored: a slider fills from the left).
  const int y = top + sliderOff;
  const int right = ui::contentRight();
  frame(r, ui::kSide, y, kCfStepBox, kCfStepBox, 2);
  chevronLeft(r, ui::kSide + (kCfStepBox - 10) / 2, y + (kCfStepBox - 16) / 2);
  frame(r, right - kCfStepBox, y, kCfStepBox, kCfStepBox, 2);
  chevronRight(r, right - kCfStepBox + (kCfStepBox - 10) / 2, y + (kCfStepBox - 16) / 2);
  screen.frame().hit(fui::Rect{static_cast<int16_t>(ui::kSide), static_cast<int16_t>(y), kCfStepBox, kCfStepBox},
                     ACTION_PREV, 0, fui::InputTouch);
  screen.frame().hit(
      fui::Rect{static_cast<int16_t>(right - kCfStepBox), static_cast<int16_t>(y), kCfStepBox, kCfStepBox}, ACTION_NEXT,
      0, fui::InputTouch);
  const int trackX = ui::kSide + kCfStepBox + kCfTrackGap;
  const int trackW = right - kCfStepBox - kCfTrackGap - trackX;
  const int cy = y + kCfStepBox / 2;
  r.fillRect(trackX, cy - 1, trackW, 2, true);
  const int permille = std::clamp(model_.progressPermille, 0, 1000);
  disc(r, trackX + (trackW - 1) * permille / 1000, cy, kCfKnob, true);
  // The whole band's height: a finger a little off the line still moves the knob.
  screen.frame().hit(
      fui::Rect{static_cast<int16_t>(trackX), static_cast<int16_t>(y), static_cast<int16_t>(trackW), kCfStepBox},
      ACTION_SCRUB, 0, fui::InputTouch | fui::InputDrag);

  cfTabs(screen, top + tabsOff);
}

void ReaderToolbarUi::buildCfPanel(UiScreen& screen) {
  using namespace cf;
  const GfxRenderer& r = renderer_;
  const Face titleFace = face::rowTitle();
  const Face counterFace = face::bodyStrong();
  const int rowH = cfRowHeight();
  const int rowsOff = kCfTitleTop + lineBox(titleFace) + 11;
  const int chrome = rowsOff + kCfTabsGap + kCfStepBox + kCfFoot;
  // The same height on every tab (switching tabs does not move the sheet): whole rows in about two thirds of the
  // screen, nearly all of it in landscape.
  const int screenH = ui::screenH();
  const bool landscape = ui::screenW() > screenH;
  const int target = screenH * (landscape ? kCfLandscapePercent : kCfPanelPercent) / 100;
  const int rows = std::max(1, (target - chrome) / rowH);
  const int top = cfSheet(screen, chrome + rows * rowH);
  cfLibraryLink(screen, top);

  const int count = std::max(0, model_.itemCount);
  // Whole pages (pageBy()): the one holding the top the reader asked for, or the shown cursor.
  const int selected = std::clamp(model_.selectedIndex, -1, count - 1);
  nav_.selected = selected;
  nav_.visibleRows = rows;
  const int pages = (count + rows - 1) / rows;
  int first = ((selected >= 0 ? selected : nav_.top) / rows) * rows;
  first = std::clamp(first, 0, std::max(0, (pages - 1) * rows));
  nav_.followPending = false;
  nav_.onListRendered(static_cast<uint16_t>(first), rows, true);

  // Title, and "2/3" when the list runs over several pages (a tap on it shows the next page).
  const int titleBase = baseline(titleFace, top + kCfTitleTop);
  int counterW = 0;
  if (pages > 1) {
    char counter[16];
    const int page = first / rows + 1;
    snprintf(counter, sizeof(counter), "%d/%d", page, pages);
    counterW = textWidth(r, counterFace, counter);
    ui::textTo(r, counterFace, ui::contentRight(), titleBase, counter);
    const int pad = 12;
    screen.frame().hit(
        fui::Rect{static_cast<int16_t>(ui::mx(ui::contentRight() - counterW - pad, counterW + 2 * pad)),
                  static_cast<int16_t>(top + kCfTitleTop - pad), static_cast<int16_t>(counterW + 2 * pad),
                  static_cast<int16_t>(lineBox(titleFace) + 2 * pad)},
        ACTION_ROW, ROW_PAGE_COUNTER, fui::InputTouch);
  }
  if (model_.panelTitle) {
    ui::textFrom(r, titleFace, ui::kSide, titleBase, model_.panelTitle, kInk, ui::contentW() - counterW - 14);
  }

  for (int i = 0; i < rows && first + i < count; ++i) {
    const int index = first + i;
    const int y = top + rowsOff + i * rowH;
    const std::string label = model_.rowText ? model_.rowText(index) : std::string();
    const std::string value = model_.rowValue ? model_.rowValue(index) : std::string();
    fui::ListItem item;
    if (model_.rowCheckbox) model_.rowCheckbox(model_.rowCheckboxContext, index, item);
    if (model_.rowDepth) {
      // Contents: the entry at its level, this chapter's in the stronger face with a dot at the end.
      const bool current = index == model_.currentIndex;
      const int indent = std::min(3, std::max(0, model_.rowDepth(index))) * kCfIndent;
      const Face f = current ? face::rowLabel() : face::rowValue();
      const int dotRoom = current ? 24 : 0;
      ui::textFrom(r, f, ui::kSide + indent, cfBaseIn(f, y, rowH), label.c_str(), kInk,
                   ui::contentW() - indent - dotRoom);
      if (current) disc(r, ui::mx(ui::contentRight() - 12, 12) + 6, y + rowH / 2, 5, true);
      hairline(r, ui::kSide, y + rowH - 1, ui::contentW());
    } else if (item.toggle) {
      ui::switchRow(r, y, rowH, label.c_str(), nullptr, item.toggleChecked, true);
    } else if (model_.rowOpensList && model_.rowOpensList(index)) {
      ui::chevronRow(r, y, rowH, label.c_str(), nullptr, true);
    } else {
      ui::valueRow(r, y, rowH, label.c_str(), value.empty() ? nullptr : value.c_str(), true);
    }
    // The buttons' cursor (button boards, or once a button moved it).
    if (index == selected) frame(r, ui::kSide - 10, y + 3, ui::contentW() + 20, rowH - 6, 2);
    screen.frame().hit(
        fui::Rect{0, static_cast<int16_t>(y), static_cast<int16_t>(ui::screenW()), static_cast<int16_t>(rowH)},
        ACTION_ROW, static_cast<int16_t>(index), fui::InputTouch);
  }

  cfTabs(screen, top + rowsOff + rows * rowH + kCfTabsGap);
}
#endif  // CROSSFADE_AUDIO
