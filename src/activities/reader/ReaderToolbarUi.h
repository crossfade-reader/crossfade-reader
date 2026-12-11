#pragma once

#include <functional>
#include <string>

#include "audio/AudioConfig.h"
#include "components/UiAppHost.h"
#include "components/lists/list.h"

class GfxRenderer;
class MappedInputManager;

// The reader menu, painted over the page that is already on screen:
//
//  - Toolbar: a bottom sheet holding a chapter scrub row (< track >), the
//    chapter title and position, and the Contents / Text / More tabs; the page
//    above it stays untouched.
//  - Panel: a taller bottom sheet with a title, a paged row list (name left,
//    value right) and the same tabs as a switcher.
//
// Two looks: the CrossFade theme's (cf::active(): its rows, switches and a
// segmented control with the tab names in words, and "‹ Library" beside the
// grabber) and the FreeInkUI one (icon tabs) for the other themes and builds.
// Both register their tap targets with FreeInkUI, so input reaches the reader
// as the same small event set.
//
// EpubReaderActivity owns the state (which overlay, selection, row contents)
// and the physical-button handling; this class owns the layout, the tap
// targets, and the translation of dispatched actions back into events.
// Nothing here clears the screen: the page stays visible around the chrome.
class ReaderToolbarUi : public UiAppHost {
 public:
  // Page: the panel's page counter was tapped (next page, wrapping round). Library: the CrossFade look's
  // "‹ Library" in the handle row was tapped (leave the book for the Library).
  enum class Event {
    None = 0,
    Dismiss = 1,
    Tool = 2,
    PrevChapter = 3,
    NextChapter = 4,
    Scrub = 5,
    Row = 6,
    Page = 7,
    Library = 8
  };

  struct Model {
    bool panel = false;  // false = toolbar, true = a Contents/Text/More panel
    // Toolbar
    const char* chapterTitle = nullptr;
    int chapterPage = 0;       // 1-based page within the chapter
    int chapterPages = 0;      // the chapter's page count
    int bookPercent = 0;       // 0..100
    int progressPermille = 0;  // 0..1000 book progress (scrub handle)
    // Panel
    const char* panelTitle = nullptr;
    int itemCount = 0;
    int selectedIndex = -1;  // row the buttons' cursor sits on; -1 = none shown
    int currentIndex = -1;   // CrossFade look: the row drawn as the current one (Contents: this chapter)
    std::function<std::string(int)> rowText;
    std::function<std::string(int)> rowValue;
    // CrossFade look: a row's nesting level (indented), and whether it opens a list (a chevron).
    std::function<int(int)> rowDepth;
    std::function<bool(int)> rowOpensList;
    void (*rowCheckbox)(void* ctx, int index, freeink::ui::ListItem& item) = nullptr;
    void* rowCheckboxContext = nullptr;
    // Tile row: the tool in focus (toolbar) / the open panel (panel). 0..2.
    int activeTool = 0;
    // Button boards keep the theme's denser list row height (as every other
    // list does there); touch boards use FreeInkUI's finger-sized rows.
    bool denseRows = false;
  };

  struct Routed {
    Event event = Event::None;
    int value = 0;        // Tool: tool index; Row: row index
    int permille = -1;    // Scrub: 0..1000 along the track
    bool routed = false;  // the gate was open and a touch frame was routed
    int x = 0;            // touch position of the routed frame (logical px)
    int y = 0;
  };

  explicit ReaderToolbarUi(GfxRenderer& renderer);

  // The CrossFade look is drawn (fixed at begin()).
  bool crossFadeLook() const { return crossFadeLook_; }

  // Screen-entry reset + action wiring. Call once when the overlay opens.
  void begin();
  // What the next render() draws. The strings must stay alive until render()
  // returns; the row callbacks are invoked during render() for the visible rows.
  void setModel(const Model& model) { model_ = model; }
  // Paint into the framebuffer (no refresh, no clear). Run from the render task.
  void render();
  // Route one loop-task input frame; returns the action it mapped to, if any.
  Routed route(const MappedInputManager& input);

  // Panel list selection/viewport, shared with the reader's input handling.
  // The same fui::ListNav the list-menu screens use: scrollBy() pages the
  // viewport (measured page size, no-op detection), the top/selected fields
  // are the live state, and buildPanel() syncs it into the list each build.
  freeink::ui::ListNav& nav() { return nav_; }
  // Rows one page holds, measured after the first render.
  int visibleRows() const { return nav_.pageRows(); }
  // Moves the panel's viewport a page forward (1) or back (-1) over count rows; false when it did not move. The
  // CrossFade look pages whole pages, as its counter counts them (the last may be short); the other keeps the
  // last page full.
  bool pageBy(int direction, int count);

 private:
  static void screenFn(UiScreen& screen, void* user);
  static void onAction(const freeink::ui::ActionEvent& event, void* user);
  void buildToolbar(UiScreen& screen);
  void buildPanel(UiScreen& screen);
  void buildToolRow(UiScreen& screen, freeink::ui::LayoutAnchor anchor, int16_t sideInset);
#if CROSSFADE_AUDIO
  void buildCfToolbar(UiScreen& screen);
  void buildCfPanel(UiScreen& screen);
  // The Contents / Text / More segmented control at y, its segments registered as the tabs.
  void cfTabs(UiScreen& screen, int y);
  // "‹ Library" at the start of the handle row of the sheet whose top is at top.
  void cfLibraryLink(UiScreen& screen, int top);
#endif

  GfxRenderer& renderer_;
  bool crossFadeLook_ = false;
  Model model_;
  Routed pending_;
  freeink::ui::ListNav nav_;

  // Row window materialised for the visible page only (a contents list runs to
  // hundreds of entries; labels are copied here so ListItem can point at them).
  static constexpr int kMaxWindow = 16;
  std::string windowLabels_[kMaxWindow];
  std::string windowValues_[kMaxWindow];
  freeink::ui::ListItem windowItems_[kMaxWindow];
  // fui::ButtonProps / ListProps / HeaderProps embed a 324-byte StyleSet: keep
  // them off the stack (AGENTS.md: locals stay under 256 bytes).
  freeink::ui::ButtonProps stepProps_;
  freeink::ui::ListProps listProps_;
  freeink::ui::Rect pageIndicatorRect_{};
  char pageInfo_[24] = {};
};
