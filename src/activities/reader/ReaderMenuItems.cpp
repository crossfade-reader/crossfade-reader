#include "ReaderMenuItems.h"

#include <BlePageTurner.h>
#include <HalFrontlight.h>

#include "CrossPointSettings.h"
#include "KOReaderCredentialStore.h"
#include "util/PluginEvents.h"
#include "util/SlideSwitch.h"

void ReaderMenuItems::build(std::vector<Item>& items, const bool hasFootnotes, const bool hasBookmarks,
                            const bool hasClippings) {
  items.clear();
  items.reserve(MAX_ITEMS);
  if (hasFootnotes) {
    items.push_back({Action::FOOTNOTES, StrId::STR_FOOTNOTES});
  }
  if (hasBookmarks) {
    items.push_back({Action::BOOKMARKS, StrId::STR_BOOKMARKS});
  }
  items.push_back({Action::TOGGLE_BOOKMARK, StrId::STR_TOGGLE_BOOKMARK});
  items.push_back({Action::SAVE_CLIPPING, StrId::STR_SAVE_CLIPPING});
  if (hasClippings) {
    items.push_back({Action::VIEW_CLIPPINGS, StrId::STR_VIEW_CLIPPINGS});
  }
  if (!slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE)) {
    items.push_back({Action::NIGHT_MODE, StrId::STR_NIGHT_MODE});
  }
  if (Frontlight.present() && !slideSwitchOwnsLight()) {
    items.push_back({Action::FRONTLIGHT, StrId::STR_FRONTLIGHT});
  }
  if (bleturner::status().compiledIn && SETTINGS.ble.peerAddr[0] != '\0') {
    items.push_back({Action::BLUETOOTH, StrId::STR_BT_PAGE_TURNER});
  }
  if (SETTINGS.dictionaryName[0] != '\0') {
    items.push_back({Action::DICTIONARY, StrId::STR_LOOKUP});
  }
  items.push_back({Action::ROTATE_SCREEN, StrId::STR_ORIENTATION});
  items.push_back({Action::AUTO_PAGE_TURN, StrId::STR_AUTO_TURN_PAGES_PER_MIN});
  items.push_back({Action::GO_TO_PERCENT, StrId::STR_GO_TO_PERCENT});
  items.push_back({Action::SCREENSHOT, StrId::STR_SCREENSHOT_BUTTON});
  items.push_back({Action::DISPLAY_QR, StrId::STR_DISPLAY_QR});
  items.push_back({Action::GO_HOME, StrId::STR_GO_HOME_BUTTON});
  bool canSync = KOREADER_STORE.hasCredentials();
  for (size_t event = 0; !canSync && event < static_cast<size_t>(pluginevents::Event::COUNT); ++event) {
    canSync = pluginevents::anySubscriber(static_cast<pluginevents::Event>(event));
  }
  if (canSync) {
    items.push_back({Action::SYNC, StrId::STR_SYNC_PROGRESS});
  }
  items.push_back({Action::DELETE_CACHE, StrId::STR_DELETE_CACHE});
}

void ReaderMenuItems::toggleBluetooth() {
  SETTINGS.ble.enabled = SETTINGS.ble.enabled ? 0 : 1;
  if (!SETTINGS.ble.enabled) bleturner::switchOff();
  SETTINGS.saveToFile();
  // Enabling waits for the main-loop lifecycle's reader heap gates, then says in the status bar
  // whether a remote linked.
  if (SETTINGS.ble.enabled) bleturner::requestConnect();
}
