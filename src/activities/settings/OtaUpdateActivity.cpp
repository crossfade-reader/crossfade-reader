#include "network/WifiStart.h"
#include "audio/AudioConfig.h"
#if CROSSFADE_AUDIO
#include "network/NetSession.h"
#endif
#include "OtaUpdateActivity.h"

#include <BatteryMonitor.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <WiFi.h>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/OtaUpdater.h"

namespace {

// The line under "Update failed" for a stop on the way to the card (CardUpdater.h).
const char* detailFor(const cardupdate::Error error) {
  switch (error) {
    case cardupdate::Error::NoSpace:
      return tr(STR_UPDATE_NO_SD_SPACE);
    case cardupdate::Error::Download:
      return tr(STR_DOWNLOAD_FAILED);
    case cardupdate::Error::NoSums:
    case cardupdate::Error::Sha256:
    case cardupdate::Error::Image:
      return tr(STR_INVALID_FIRMWARE);
    case cardupdate::Error::WrongDevice:
      return tr(STR_FIRMWARE_WRONG_DEVICE);
    case cardupdate::Error::TooLarge:
      return tr(STR_FIRMWARE_TOO_LARGE);
    case cardupdate::Error::NoCard:
    case cardupdate::Error::CardWrite:
    case cardupdate::Error::Installer:
    case cardupdate::Error::BootSelect:
      return tr(STR_FIRMWARE_WRITE_FAILED);
    default:
      return nullptr;
  }
}

// ... and for what the installer reported (CardUpdatePlan.h Reason).
const char* detailFor(const cardupdate::Reason reason) {
  using cardupdate::Reason;
  switch (reason) {
    case Reason::NoCard:
    case Reason::NoImage:
      return tr(STR_FIRMWARE_FILE_OPEN_FAILED);
    case Reason::BadJob:
    case Reason::Size:
    case Reason::Sha256:
    case Reason::Image:
      return tr(STR_INVALID_FIRMWARE);
    case Reason::Chip:
    case Reason::Board:
      return tr(STR_FIRMWARE_WRONG_DEVICE);
    case Reason::TooLarge:
      return tr(STR_FIRMWARE_TOO_LARGE);
    case Reason::CardWrite:
    case Reason::Erase:
    case Reason::Write:
    case Reason::Verify:
    case Reason::BootSelect:
    case Reason::GaveUp:
      return tr(STR_FIRMWARE_WRITE_FAILED);
    default:
      return nullptr;
  }
}

// 7b2: an update does not begin on a low battery without external power (CardUpdatePlan.h batteryAllowsUpdate).
bool batteryLetsUpdateBegin() {
  const BatteryMonitor battery;
  const BatteryMonitor::Status status = battery.readStatus();
  const bool known = status.supported && status.percentageKnown;
  const bool external = gpio.isUsbConnected();
  const bool ok = cardupdate::batteryAllowsUpdate(known, status.percentage, external);
  if (known) {
    LOG_INF("OTA", "battery %u%%, external power %s: %s", static_cast<unsigned>(status.percentage),
            external ? "yes" : "no", ok ? "update may begin" : "too low to begin");
  } else {
    LOG_INF("OTA", "battery level not known, external power %s: update may begin", external ? "yes" : "no");
  }
  return ok;
}

}  // namespace

OtaUpdateActivity::OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, cardupdate::Source source)
    : Activity("OtaUpdate", renderer, mappedInput), mode(Mode::Console), consoleSource(std::move(source)) {}

OtaUpdateActivity::OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                     const cardupdate::BootReport& report)
    : Activity("OtaUpdate", renderer, mappedInput), mode(Mode::Report), state(FAILED) {
  failedDetail = detailFor(report.reason);
}

void OtaUpdateActivity::fail(const char* detail) {
  {
    RenderLock lock(*this);
    failedDetail = detail;
    state = FAILED;
  }
  requestUpdate();
}

void OtaUpdateActivity::onWifiSelectionComplete(const bool success) {
  if (!success) {
    LOG_ERR("OTA", "WiFi connection failed, exiting");
    finish();
    return;
  }

  if (mode == Mode::Console) {
    runUpdateInstall();
    return;
  }

  LOG_DBG("OTA", "WiFi connected, checking for update");

  {
    RenderLock lock(*this);
    state = CHECKING_FOR_UPDATE;
  }
  requestUpdateAndWait();

  const auto res = updater.checkForUpdate();
  // NO_UPDATE here means the release carries no firmware asset for this board
  // (expected until per-board assets are published) — not a failure.
  if (res == OtaUpdater::NO_UPDATE) {
    LOG_DBG("OTA", "No firmware asset for this board in latest release");
    {
      RenderLock lock(*this);
      state = NO_UPDATE;
    }
    return;
  }
  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update check failed: %d", res);
    {
      RenderLock lock(*this);
      state = FAILED;
    }
    return;
  }

  if (!updater.isUpdateNewer()) {
    LOG_DBG("OTA", "No new update available");
    {
      RenderLock lock(*this);
      state = NO_UPDATE;
    }
    return;
  }

  {
    RenderLock lock(*this);
    state = WAITING_CONFIRMATION;
  }
  const char* options[] = {tr(STR_CANCEL), tr(STR_UPDATE)};
  // Default the selection to Update so the hardware Confirm button installs,
  // matching the pre-popup layout (Back = cancel, Confirm = update).
  confirmPopup.asDialog();
  confirmPopup.show(tr(STR_NEW_UPDATE), options, 2, 1, [this](const int idx) {
    if (idx == 1) {
      runUpdateInstall();
    } else {
      finish();
    }
  });
  requestUpdate();
}

void OtaUpdateActivity::onEnter() {
  Activity::onEnter();
  // Asked here on the main task: the answer reads the partition table, which the render task (its stack in PSRAM,
  // ActivityManager.cpp) must not do.
  viaCard = OtaUpdater::usesCard();

  if (mode == Mode::Report) {
    requestUpdate();
    return;
  }
  if (mode == Mode::Console && consoleSource.url.empty()) {
    startPending = true;
    return;
  }

  // Turn on WiFi immediately
  LOG_DBG("OTA", "Turning on WiFi...");
#if CROSSFADE_AUDIO
  net::wifiPage(net::WifiPage::FirmwareUpdate);  // CrossFade 6o: where a restart for Wi-Fi comes back to
#endif
  if (net::wifiMayStart()) WiFi.mode(WIFI_STA);  // refused: the Wi-Fi page below says so

  // Launch WiFi selection subactivity
  LOG_DBG("OTA", "Launching WifiSelectionActivity...");
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void OtaUpdateActivity::onExit() {
  Activity::onExit();

  // Success path reboots via the SHUTTING_DOWN state's plain ESP.restart()
  // (loop() above) so the new firmware boots normally. Back-out paths land
  // here with wifi still active; silent-restart to free the LWIP/mbedTLS
  // fragmentation, same as the other wifi activities.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

void OtaUpdateActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_UPDATE));
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (pageHeight - height) / 2;

  float updaterProgress = 0;
  if (state == UPDATE_IN_PROGRESS) {
    LOG_DBG("OTA", "Update progress: %d / %d", updater.getProcessedSize(), updater.getTotalSize());
    const size_t total = updater.getTotalSize();
    updaterProgress = total > 0 ? static_cast<float>(updater.getProcessedSize()) / static_cast<float>(total) : 0.0f;
    // Only update every 2% at the most, and when a step by way of the card begins
    const bool newPhase = updater.getCardPhase() != lastRenderedPhase;
    if (!newPhase && static_cast<int>(updaterProgress * 50) == lastUpdaterPercentage / 2) {
      return;
    }
    lastRenderedPhase = updater.getCardPhase();
    lastUpdaterPercentage = static_cast<int>(updaterProgress * 100);
  }

  if (state == CHECKING_FOR_UPDATE) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_CHECKING_UPDATE));
  } else if (state == WAITING_CONFIRMATION) {
    // Version info sits in the upper part of the screen so the centered
    // Cancel/Update popup doesn't cover it (same layout as ConfirmationActivity).
    const int infoTop = pageHeight / 6;
    renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, infoTop,
                      (std::string(tr(STR_CURRENT_VERSION)) + OtaUpdater::currentVersion()).c_str());
    renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, infoTop + height + metrics.verticalSpacing,
                      (std::string(tr(STR_NEW_VERSION)) + updater.getLatestVersion()).c_str());

    if (confirmPopup.processRender(renderer, mappedInput)) return;
  } else if (state == UPDATE_IN_PROGRESS) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, progressText());

    int y = top + height + metrics.verticalSpacing;
    GUI.drawProgressBar(
        renderer,
        Rect{metrics.contentSidePadding, y, pageWidth - metrics.contentSidePadding * 2, metrics.progressBarHeight},
        static_cast<int>(updaterProgress * 100), 100);

    y += metrics.progressBarHeight + metrics.verticalSpacing;
    // Percent label is drawn by BaseTheme::drawProgressBar; this slot is left intentionally empty
    // so the bytes line below stays at the same Y it was at when the activity drew its own percent.
    y += height + metrics.verticalSpacing;
    renderer.drawCenteredText(
        UI_10_FONT_ID, y,
        (std::to_string(updater.getProcessedSize()) + " / " + std::to_string(updater.getTotalSize())).c_str());
  } else if (state == NO_UPDATE) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_NO_UPDATE), true, EpdFontFamily::BOLD);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_FAILED), true, EpdFontFamily::BOLD);
    if (failedDetail != nullptr) {
      renderer.drawCenteredText(UI_10_FONT_ID, top + height + metrics.verticalSpacing, failedDetail);
    }
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == INSTALLING) {
    // The installer has no display: this picture stays on the panel through the copy, a wait for the card and a
    // retry, so every line holds for all of them.
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATING), true, EpdFontFamily::BOLD);
    const int noteY = top + height + metrics.verticalSpacing;
    renderer.drawCenteredText(UI_10_FONT_ID, noteY, tr(STR_FIRMWARE_UPDATE_DO_NOT_POWER_OFF));
    const int hintY = noteY + height + metrics.verticalSpacing * 2;
    const Rect hintBounds{metrics.contentSidePadding, hintY, pageWidth - metrics.contentSidePadding * 2,
                          pageHeight - hintY};
    UITheme::drawCenteredWrappedText(renderer, hintBounds, UI_10_FONT_ID, tr(STR_UPDATE_STILL_SHOWING), 5, true,
                                     EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
  } else if (state == FINISHED) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_COMPLETE), true, EpdFontFamily::BOLD);
    const int hintY = top + height + metrics.verticalSpacing;
    const Rect hintBounds{metrics.contentSidePadding, hintY, pageWidth - metrics.contentSidePadding * 2,
                          pageHeight - hintY};
    UITheme::drawCenteredWrappedText(renderer, hintBounds, UI_10_FONT_ID, tr(STR_POWER_ON_HINT), 3, true,
                                     EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
  }

  renderer.displayBuffer();
}

// The step under way. By way of the card the image comes in, is read back, and the installer is written; the
// two-slot path writes the image straight into the other slot.
const char* OtaUpdateActivity::progressText() const {
  if (mode == Mode::Release && !viaCard) return tr(STR_UPDATING);
  switch (updater.getCardPhase()) {
    case cardupdate::Phase::Download:
      return tr(STR_DOWNLOADING);
    case cardupdate::Phase::Verify:
      return tr(STR_VALIDATING_FIRMWARE);
    case cardupdate::Phase::Installer:
      return tr(STR_UPDATING);
  }
  return tr(STR_UPDATING);
}

void OtaUpdateActivity::runUpdateInstall() {
  if (!batteryLetsUpdateBegin()) {
    fail(tr(STR_UPDATE_BATTERY_LOW));
    return;
  }
  LOG_DBG("OTA", "New update available, starting download...");
  {
    RenderLock lock(*this);
    state = UPDATE_IN_PROGRESS;
  }
  requestUpdateAndWait();
  const auto onProgress = [](void* ctx) {
    // immediate=true notifies the render task directly. The default deferred path only
    // sets a flag consumed at the end of ActivityManager::loop(), which never runs while
    // installUpdate() blocks this task.
    static_cast<OtaUpdateActivity*>(ctx)->requestUpdate(true);
  };
  const auto res = mode == Mode::Console ? updater.installFrom(consoleSource, onProgress, this)
                                         : updater.installUpdate(onProgress, this);

  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update failed: %d", res);
    fail(res == OtaUpdater::WRONG_DEVICE_ERROR  ? tr(STR_FIRMWARE_WRONG_DEVICE)
         : res == OtaUpdater::CARD_UPDATE_ERROR ? detailFor(updater.lastCardError())
                                                : nullptr);
    return;
  }

  if (updater.cardInstallPending()) {
    // The last screen goes up before the boot selection is handed over: the panel keeps it through the restart and
    // the installer's copy.
    {
      RenderLock lock(*this);
      state = INSTALLING;
    }
    requestUpdateAndWait();
    if (cardupdate::handOver() != cardupdate::Error::None) {
      cardupdate::abandon();
      fail(tr(STR_FIRMWARE_WRITE_FAILED));
      return;
    }
    LOG_INF("OTA", "Restarting into the installer");
    delay(200);
    ESP.restart();
  }

  {
    RenderLock lock(*this);
    state = FINISHED;
  }
  requestUpdateAndWait();
  // Hold the completion screen briefly so the user sees it, then restart.
  delay(3000);
  {
    RenderLock lock(*this);
    state = SHUTTING_DOWN;
  }
}

void OtaUpdateActivity::loop() {
  // With the keys (8a) Back leaves when let go, pressed on this page (ReleaseKeys): taken on the press, its release
  // went back a second screen.
  cfRelease.pass(mappedInput, state);
  if (startPending) {
    startPending = false;
    runUpdateInstall();
    return;
  }

  if (state == WAITING_CONFIRMATION) {
    if (confirmPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;
    // Popup dismissed without a selection (Back button or tap outside): cancel.
    finish();
    return;
  }

  if (state == FAILED) {
    int x = 0;
    int y = 0;
    if (cfRelease.back(mappedInput) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
    return;
  }

  if (state == NO_UPDATE) {
    int x = 0;
    int y = 0;
    if (cfRelease.back(mappedInput) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
    return;
  }

  if (state == SHUTTING_DOWN) {
    ESP.restart();
  }
}
