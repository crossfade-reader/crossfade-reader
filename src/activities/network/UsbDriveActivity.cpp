#include "UsbDriveActivity.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>

#include "MappedInputManager.h"
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "components/UITheme.h"
#include "radio/BackgroundTask.h"

namespace fui = freeink::ui;

void UsbDriveActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    sdFontSystem.releaseForStorage(renderer);
    resetUi();
    app.setScreen(&UsbDriveActivity::driveScreen, this);
  }

  // Show the safety instructions before giving the raw SD card to the USB host.
  requestUpdateAndWait();
  // 7a-18: a download in the background has its file open on the card: it stops and closes it first.
  radio::bg::stopForCard();
  if (!Storage.beginUsbDrive()) {
    LOG_ERR("USB", "Unable to start USB Drive");
    preparing = false;
    startFailed = true;
    state = State::IoError;
    startFailureStartedAt = millis();
    requestUpdate();
    return;
  }

  preparing = false;
  state = State::WaitingForHost;
  hostWaitStartedAt = millis();
  requestUpdate();
}

void UsbDriveActivity::onExit() {
  if (!restartRequested) Storage.endUsbDrive();
  Activity::onExit();
}

void UsbDriveActivity::loop() {
  if (!startFailed) {
    const State nextState = Storage.usbDriveState();
    if (nextState != state) {
      state = nextState;
      if (state == State::Connected && !everConnected) {
        everConnected = true;
        connectedAfterMs = millis() - hostWaitStartedAt;
      }
      requestUpdate();
    }
  }

  // A battery-powered USB device may stay mounted after cable removal. End
  // sustained suspend sessions too; host sleep intentionally has the same policy.
  if (state == State::Connected && Storage.usbDriveHostSuspended()) {
    if (!hostSuspendPending) {
      hostSuspendPending = true;
      hostSuspendStartedAt = millis();
    } else if (millis() - hostSuspendStartedAt >= HOST_SUSPEND_TIMEOUT_MS) {
      LOG_INF("USB", "USB Drive host suspend timed out; ending session");
      // endUsbDrive() soft-disconnects before teardown and reboot.
      restartToHome(Exit::Suspended);
      return;
    }
  } else {
    hostSuspendPending = false;
  }

  if (state == State::WaitingForHost && millis() - hostWaitStartedAt >= HOST_WAIT_TIMEOUT_MS) {
    LOG_INF("USB", "USB Drive host wait timed out");
    restartToHome(Exit::NoComputer);
    return;
  }

  if (startFailed && millis() - startFailureStartedAt >= START_FAILURE_TIMEOUT_MS) {
    LOG_INF("USB", "USB Drive startup failure timed out");
    restartToHome(Exit::StartFailed);
    return;
  }

  if (!startFailed && state == State::IoError) {
    if (!forcedDisconnectRequested) {
      forcedDisconnectRequested = true;
      forcedDisconnectRequestedAt = millis();
      LOG_ERR("USB", "USB Drive I/O error; disconnecting host");
      if (!Storage.disconnectUsbDriveHost()) {
        LOG_ERR("USB", "Unable to request USB Drive host disconnect");
      }
    } else if (millis() - forcedDisconnectRequestedAt >= FORCED_DISCONNECT_TIMEOUT_MS) {
      LOG_ERR("USB", "USB Drive host disconnect timed out; forcing restart");
      restartToHome(Exit::IoError);
    }
    return;
  }

  // Back or Power while no computer has taken the drive. Not the Home gesture: a touch on the screen while the cable
  // goes in ended the session before the computer saw it (5i).
  const bool canExitWithInput = state == State::WaitingForHost || startFailed;
  if (canExitWithInput && (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
                           mappedInput.wasPressed(MappedInputManager::Button::Power))) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Power)) mappedInput.consumePowerGesture();
    restartToHome(startFailed ? Exit::StartFailed : Exit::Back);
    return;
  }

  if (state == State::Ejected) {
    restartToHome(Exit::Ejected);
    return;
  }
  if (state == State::Unsupported) {
    restartToHome(Exit::Unsupported);
    return;
  }
  if (state == State::Disconnected) {
    if (!disconnectPending) {
      disconnectPending = true;
      disconnectedAt = millis();
    } else if (millis() - disconnectedAt >= DISCONNECT_HOLD_MS) {
      restartToHome(Exit::Disconnected);
    }
  } else {
    disconnectPending = false;
  }
}

void UsbDriveActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_USB_DRIVE));

  renderUi();

  if (state == State::WaitingForHost || startFailed) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}

void UsbDriveActivity::driveScreen(UiScreen& screen, void* user) {
  static_cast<UsbDriveActivity*>(user)->buildDriveScreen(screen);
}

void UsbDriveActivity::buildDriveScreen(UiScreen& screen) const {
  const char* message = nullptr;
  const char* detail = nullptr;
  const char* secondaryDetail = nullptr;
  if (preparing) {
    message = tr(STR_USB_DRIVE_PREPARING);
    detail = tr(STR_USB_DRIVE_EJECT_HINT);
  } else {
    switch (state) {
      case State::WaitingForHost:
        message = tr(STR_USB_DRIVE_WAITING);
        break;
      case State::Connected:
        message = tr(STR_USB_DRIVE_CONNECTED);
        detail = tr(STR_USB_DRIVE_CONNECT_DELAY);
        secondaryDetail = tr(STR_USB_DRIVE_EJECT_HINT);
        break;
      case State::IoError:
        message = startFailed ? tr(STR_USB_DRIVE_START_ERROR) : tr(STR_USB_DRIVE_ERROR);
        break;
      case State::Ejected:
      case State::Disconnected:
      case State::Unsupported:
        return;
    }
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), static_cast<int16_t>(metrics.contentSidePadding),
      static_cast<int16_t>(metrics.buttonHintsHeight), static_cast<int16_t>(metrics.contentSidePadding)});

  auto messageStyle = screen.theme().smallText;
  messageStyle.align = fui::TextAlign::Center;
  messageStyle.bold = true;
  messageStyle.maxLines = 2;
  auto detailStyle = screen.theme().smallText;
  detailStyle.align = fui::TextAlign::Center;
  detailStyle.maxLines = 3;

  const fui::Rect body = screen.body();
  const int16_t messageHeight = fui::measureWrappedText(screen.target(), message, messageStyle, body.width).height;
  const int16_t detailHeight =
      detail ? fui::measureWrappedText(screen.target(), detail, detailStyle, body.width).height : 0;
  const int16_t secondaryDetailHeight =
      secondaryDetail ? fui::measureWrappedText(screen.target(), secondaryDetail, detailStyle, body.width).height : 0;
  const int16_t gap = detail ? screen.theme().spaceMd : 0;
  const int16_t secondaryGap = secondaryDetail ? screen.theme().spaceMd : 0;
  const int16_t totalHeight =
      static_cast<int16_t>(messageHeight + gap + detailHeight + secondaryGap + secondaryDetailHeight);
  if (body.height > totalHeight) screen.spacer(static_cast<int16_t>((body.height - totalHeight) / 2));

  screen.target().text(screen.takeTop(messageHeight, gap), message, messageStyle);
  if (detail) {
    screen.target().text(screen.takeTop(detailHeight, secondaryGap), detail, detailStyle);
  }
  if (secondaryDetail) {
    screen.target().text(screen.takeTop(secondaryDetailHeight), secondaryDetail, detailStyle);
  }
}

namespace {
// Kept across the restart that ends every USB Drive session.
constexpr uint32_t kExitMark = 0x55534244;  // "USBD"
RTC_NOINIT_ATTR uint32_t g_exitMark;
RTC_NOINIT_ATTR uint8_t g_exitWhy;
RTC_NOINIT_ATTR uint8_t g_exitConnected;
RTC_NOINIT_ATTR uint32_t g_exitConnectedAfterMs;
RTC_NOINIT_ATTR uint32_t g_exitLastedMs;
}  // namespace

void UsbDriveActivity::restartToHome(const Exit why) {
  if (restartRequested) return;
  restartRequested = true;
  g_exitWhy = static_cast<uint8_t>(why);
  g_exitConnected = everConnected ? 1 : 0;
  g_exitConnectedAfterMs = static_cast<uint32_t>(connectedAfterMs);
  g_exitLastedMs = static_cast<uint32_t>(millis() - hostWaitStartedAt);
  g_exitMark = kExitMark;
  Storage.endUsbDrive();
  delay(20);
  restartToHomeAfterStorageHandoff();
}

void UsbDriveActivity::reportLastExit() {
  if (g_exitMark != kExitMark) return;
  g_exitMark = 0;
  static const char* const kWhy[] = {"?",       "it did not start", "no computer took it", "Back or Power",
                                     "ejected", "disconnected",     "the computer suspended the port",
                                     "a card read or write failed", "not supported"};
  const char* why = g_exitWhy < sizeof(kWhy) / sizeof(kWhy[0]) ? kWhy[g_exitWhy] : "?";
  if (g_exitConnected) {
    LOG_INF("USB", "Last USB Drive session ended: %s, after %u s; the computer took the drive %u ms in", why,
            static_cast<unsigned>(g_exitLastedMs / 1000), static_cast<unsigned>(g_exitConnectedAfterMs));
  } else {
    LOG_INF("USB", "Last USB Drive session ended: %s, after %u s; no computer took the drive", why,
            static_cast<unsigned>(g_exitLastedMs / 1000));
  }
}
