#include "ClearCacheActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include "MappedInputManager.h"
#include "audio/AudioConfig.h"
#include "components/UITheme.h"
#include "crossfade/ui/CfTheme.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfList.h"
#endif
#include "fontIds.h"
#include "util/BookCacheUtils.h"

void ClearCacheActivity::onEnter() {
  Activity::onEnter();

  state = WARNING;
  const char* options[] = {tr(STR_CANCEL), tr(STR_CLEAR_BUTTON)};
  // The CrossFade card says what clearing means for the reader.
  const char* note = cf::active() ? tr(STR_CF_RS_CLEAR_CACHE_NOTE) : tr(STR_CLEAR_CACHE_WARNING_2);
  confirmPopup.showMessage(tr(STR_CLEAR_READING_CACHE), note, options, 2, 0, [this](int idx) {
    if (idx == 1) {
      beginClear();
    }
  });
  requestUpdate();
}

void ClearCacheActivity::onExit() { Activity::onExit(); }

void ClearCacheActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();

#if CROSSFADE_AUDIO
  // The CrossFade look asks on a white page (the card), then works under the page header.
  if (cf::active() && state == WARNING) {
    cf::ui::statusBar(renderer);
  } else
#endif
  {
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_CLEAR_READING_CACHE));
  }

  if (state == WARNING) {
    confirmPopup.processRender(renderer, mappedInput);
    return;
  }

#if CROSSFADE_AUDIO
  if (cf::active() && (state == CLEARING || state == SUCCESS)) {
    // Working, then done, under the page header.
    if (state == CLEARING) {
      cf::ui::progressBlock(renderer, cf::ui::kListTop + 8, tr(STR_CF_RS_CLEARING), -1, nullptr);
    } else {
      std::string resultText = std::to_string(clearedCount) + " " + std::string(tr(STR_ITEMS_REMOVED));
      if (failedCount > 0) resultText += ", " + std::to_string(failedCount) + " " + std::string(tr(STR_FAILED_LOWER));
      cf::ui::messageBlock(renderer, cf::ui::kListTop + 8, cf::ui::MessageIcon::Check, tr(STR_CACHE_CLEARED),
                           resultText.c_str());
    }
    renderer.displayBuffer();
    return;
  }
#endif

  if (state == CLEARING) {
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2, tr(STR_CLEARING_CACHE));
    renderer.displayBuffer();
    return;
  }

  if (state == SUCCESS) {
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 - 20, tr(STR_CACHE_CLEARED), true, EpdFontFamily::BOLD);
    std::string resultText = std::to_string(clearedCount) + " " + std::string(tr(STR_ITEMS_REMOVED));
    if (failedCount > 0) {
      resultText += ", " + std::to_string(failedCount) + " " + std::string(tr(STR_FAILED_LOWER));
    }
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 10, resultText.c_str());

    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer();
    return;
  }

  if (state == FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 - 20, tr(STR_CLEAR_CACHE_FAILED), true,
                              EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 10, tr(STR_CHECK_SERIAL_OUTPUT));

    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer();
    return;
  }
}

void ClearCacheActivity::beginClear() {
  LOG_DBG("CLEAR_CACHE", "User confirmed, starting cache clear");
  {
    RenderLock lock(*this);
    state = CLEARING;
  }
  requestUpdateAndWait();
  clearCache();
}

void ClearCacheActivity::clearCache() {
  LOG_DBG("CLEAR_CACHE", "Clearing cache...");

  // Open .crosspoint directory
  auto root = Storage.open("/.crosspoint");
  if (!root || !root.isDirectory()) {
    LOG_DBG("CLEAR_CACHE", "Failed to open cache directory");
    if (root) root.close();
    state = FAILED;
    requestUpdate();
    return;
  }

  clearedCount = 0;
  failedCount = 0;
  char name[128];

  // Iterate through all entries in the directory
  for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
    file.getName(name, sizeof(name));
    String itemName(name);

    // Only delete directories matching known book cache names.
    if (file.isDirectory() && isBookCacheDirectoryName(itemName.c_str())) {
      String fullPath = "/.crosspoint/" + itemName;
      LOG_DBG("CLEAR_CACHE", "Removing cache: %s", fullPath.c_str());

      file.close();  // Close before attempting to delete

      if (Storage.removeDir(fullPath.c_str())) {
        clearedCount++;
      } else {
        LOG_ERR("CLEAR_CACHE", "Failed to remove: %s", fullPath.c_str());
        failedCount++;
      }
    } else {
      file.close();
    }
  }
  root.close();

  LOG_DBG("CLEAR_CACHE", "Cache cleared: %d removed, %d failed", clearedCount, failedCount);

  state = SUCCESS;
  requestUpdate();
}

void ClearCacheActivity::loop() {
  // With the keys (8a) Back on the result leaves when let go, pressed on it (ReleaseKeys): taken on the press, its
  // release went back a second screen.
  cfRelease.pass(mappedInput, state);
  if (state == WARNING) {
    confirmPopup.handleInput(mappedInput, [this] { requestUpdate(); });
    // The selection callback can change state through beginClear().
    // cppcheck-suppress knownConditionTrueFalse
    if (!confirmPopup.isActive() && state == WARNING) {
      goBack();
    }
    return;
  }

  if (state == SUCCESS || state == FAILED) {
    int x = 0;
    int y = 0;
    if (cfRelease.back(mappedInput) || mappedInput.wasScreenTapped(x, y)) {
      goBack();
    }
    return;
  }
}
