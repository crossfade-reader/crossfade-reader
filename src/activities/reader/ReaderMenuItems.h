#pragma once
#include <I18n.h>

#include <vector>

// The actions of the in-book menu's More tab (the bottom sheet, ReaderToolbarUi). Chapters and text settings
// have tabs of their own (Contents, Text).
struct ReaderMenuItems {
  enum class Action {
    FOOTNOTES,
    NIGHT_MODE,
    FRONTLIGHT,
    BLUETOOTH,
    GO_TO_PERCENT,
    AUTO_PAGE_TURN,
    ROTATE_SCREEN,
    BOOKMARKS,
    SAVE_CLIPPING,
    VIEW_CLIPPINGS,
    TOGGLE_BOOKMARK,
    SCREENSHOT,
    DISPLAY_QR,
    GO_HOME,
    SYNC,
    DELETE_CACHE,
    DICTIONARY
  };

  struct Item {
    Action action;
    StrId labelId;
  };

  static constexpr size_t MAX_ITEMS = 17;

  // The rows in their order; the optional ones only where they can act (footnotes on this page, saved
  // bookmarks or clippings, a front light, a paired page turner, a dictionary, a sync target).
  static void build(std::vector<Item>& items, bool hasFootnotes, bool hasBookmarks, bool hasClippings);
  // Rows that open a list screen of their own (drawn with a chevron).
  static bool opensList(Action action) {
    return action == Action::BOOKMARKS || action == Action::FOOTNOTES || action == Action::VIEW_CLIPPINGS;
  }
  static void toggleBluetooth();
};
