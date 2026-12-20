#include "network/WifiHostname.h"
#include "network/WifiStart.h"
#include "WifiSelectionActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_mac.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "WifiCredentialStore.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "crossfade/ui/CfTheme.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfList.h"
#if CROSSFADE_AUDIO
#include "leaudio/LeAudioRadio.h"
#endif
#endif
#include "util/PluginEvents.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_ROW = 1;
constexpr fui::ActionId ACTION_SCAN = 2;
constexpr fui::ActionId ACTION_PROMPT = 3;
constexpr fui::ActionId ACTION_CF_PAGE = 4;  // the CrossFade look's "Next page"
}  // namespace

WifiSelectionActivity::WifiSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                             const bool autoConnect)
    : Activity("WifiSelection", renderer, mappedInput), UiAppHost(renderer), allowAutoConnect(autoConnect) {}

void WifiSelectionActivity::onRowEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state != WifiSelectionState::NETWORK_LIST) return;
  if (event.value < 0 || event.value >= static_cast<int16_t>(self->networks.size())) return;
  self->selectedNetworkIndex = static_cast<size_t>(event.value);
  // Long-press a saved network to forget it (mirrors the Left-button hold in loop()).
  if (event.longPress) {
    if (self->networks[self->selectedNetworkIndex].hasSavedPassword) {
      self->selectedSSID = self->networks[self->selectedNetworkIndex].ssid;
      self->state = WifiSelectionState::FORGET_PROMPT;
      self->forgetPromptSelection = 0;  // Default to "Cancel"
      self->app.clearTapFlash();
      self->requestUpdate();
    }
    return;
  }
  // Selection leaves this screen (password entry / connecting); a lingering
  // flash would gray an unrelated row.
  self->app.clearTapFlash();
  self->selectNetwork(static_cast<int>(self->selectedNetworkIndex));
}

void WifiSelectionActivity::onScanEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state != WifiSelectionState::NETWORK_LIST) return;
  self->app.clearTapFlash();  // the scan screen replaces this one
  self->startWifiScan();
}

void WifiSelectionActivity::onPromptEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state == WifiSelectionState::SAVE_PROMPT) {
    self->savePromptSelection = event.value;
    self->app.clearTapFlash();  // the action leaves this screen
    if (self->savePromptSelection == 0) {
      RenderLock lock(*self);
      WIFI_STORE.addCredential(self->selectedSSID, self->enteredPassword);
    }
    self->onComplete(true);
    return;
  }
  if (self->state == WifiSelectionState::FORGET_PROMPT) {
    self->forgetPromptSelection = event.value;
    self->app.clearTapFlash();  // the action leaves this screen
    if (self->forgetPromptSelection == 1) {
      RenderLock lock(*self);
      WIFI_STORE.removeCredential(self->selectedSSID);
      const auto network = find_if(self->networks.begin(), self->networks.end(),
                                   [self](const WifiNetworkInfo& net) { return net.ssid == self->selectedSSID; });
      if (network != self->networks.end()) {
        network->hasSavedPassword = false;
      }
    }
    self->startWifiScan();
  }
}

void WifiSelectionActivity::onEnter() {
  Activity::onEnter();

  // Load saved WiFi credentials - SD card operations need lock as we use SPI
  // for both
  {
    RenderLock lock(*this);
    WIFI_STORE.loadFromFile();
  }

  // Reset state
  selectedNetworkIndex = 0;
  networks.clear();
  networkStatuses.clear();
  networkRowItems.clear();
  realNetworkCount = 0;
  state = WifiSelectionState::SCANNING;
  selectedSSID.clear();
  connectedIP.clear();
  connectionError.clear();
  enteredPassword.clear();
  usedSavedPassword = false;
  savePromptSelection = 0;
  forgetPromptSelection = 0;
  autoConnecting = false;
  manualNetworkListRequested = false;
  autoAttemptedSsids.clear();
  const size_t savedCredentialCount = WIFI_STORE.getCredentialCount();
  autoAttemptedSsids.reserve(savedCredentialCount);

  // Read the hardware-derived station MAC directly. WiFi.macAddress() depends
  // on the STA netif already existing, but this screen is entered while WiFi
  // is often still off (notably after an X4 Pro WiFi session).
  uint8_t mac[6] = {};
  char macStr[64];
  const esp_err_t macResult = esp_read_mac(mac, ESP_MAC_WIFI_STA);
  if (macResult == ESP_OK) {
    snprintf(macStr, sizeof(macStr), "%s %02x-%02x-%02x-%02x-%02x-%02x", tr(STR_MAC_ADDRESS), mac[0], mac[1], mac[2],
             mac[3], mac[4], mac[5]);
  } else {
    LOG_ERR("WIFI", "Failed to read station MAC (err=%d)", static_cast<int>(macResult));
    snprintf(macStr, sizeof(macStr), "%s --", tr(STR_MAC_ADDRESS));
  }
  cachedMacAddress = std::string(macStr);

  listNav.reset();
  resetUi();
  app.on(ACTION_ROW, &WifiSelectionActivity::onRowEvent, this);
  app.on(ACTION_SCAN, &WifiSelectionActivity::onScanEvent, this);
  app.on(ACTION_PROMPT, &WifiSelectionActivity::onPromptEvent, this);
  app.on(ACTION_CF_PAGE, &WifiSelectionActivity::onCfPageEvent, this);
  cfPager.reset();
  app.setScreen(&WifiSelectionActivity::listScreen, this);

  // Trigger first update to show scanning message
  requestUpdate();

  // Attempt to auto-connect to known networks. Try the last successful
  // network first for speed, then scan and try any visible saved networks by
  // signal strength. The user can interrupt this and show the scan result.
  if (allowAutoConnect && savedCredentialCount != 0) {
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      const auto cred = WIFI_STORE.findCredential(lastSsid);
      if (cred && tryAutoConnectCredential(*cred)) {
        return;
      }
    }

    startWifiScan(true);
    return;
  }

  // Fallback to scanning
  startWifiScan();
}

void WifiSelectionActivity::onExit() {
  Activity::onExit();

  LOG_DBG("WIFI", "Free heap at onExit start: %d bytes", ESP.getFreeHeap());

  // Stop any ongoing WiFi scan
  LOG_DBG("WIFI", "Deleting WiFi scan...");
  WiFi.scanDelete();
  LOG_DBG("WIFI", "Free heap after scanDelete: %d bytes", ESP.getFreeHeap());

  // Note: We do NOT disconnect WiFi here - the parent activity
  // (CrossPointWebServerActivity) manages WiFi connection state. We just clean
  // up the scan and task.

  LOG_DBG("WIFI", "Free heap at onExit end: %d bytes", ESP.getFreeHeap());
}

void WifiSelectionActivity::startWifiScan(const bool autoScan) {
  autoConnecting = autoScan;
  manualNetworkListRequested = false;
  listNav.reset();
  state = WifiSelectionState::SCANNING;
  networks.clear();
  // The cached rows point into the cleared networks' strings; drop them too.
  networkStatuses.clear();
  networkRowItems.clear();
  requestUpdate();

  // Set WiFi mode to station
  if (!stationModeOn()) return;
  WiFi.disconnect();
  delay(100);

  // Start async scan
  WiFi.scanNetworks(true);  // true = async scan
}

bool WifiSelectionActivity::stationModeOn() {
  // 6n: the earbud link goes, and the memory is checked, before Wi-Fi is touched (network/WifiStart.h).
  const bool mayStart = net::wifiMayStart();
  if (mayStart) WiFi.mode(WIFI_STA);
#if CROSSFADE_AUDIO
  if (!mayStart || leaudio::wifiRefusedForMemory()) {
    LOG_ERR("WIFI", "Wi-Fi set-up refused: too little internal memory; a restart is offered");
    wifiNeedsRestart = true;
    autoConnecting = false;
    connectionError = tr(STR_CF_WIFI_NEEDS_RESTART);
    state = WifiSelectionState::CONNECTION_FAILED;
    requestUpdate();
    return false;
  }
#endif
  return true;  // any other failure shows as it always did (the scan or the join reports it)
}

void WifiSelectionActivity::processWifiScanResults() {
  const int16_t scanResult = WiFi.scanComplete();

  if (scanResult == WIFI_SCAN_RUNNING) {
    // Scan still in progress
    return;
  }

  if (scanResult == WIFI_SCAN_FAILED) {
    networks.clear();
    realNetworkCount = 0;
    appendHiddenNetworkEntry();
    rebuildNetworkRowItems();
    autoConnecting = false;
    state = WifiSelectionState::NETWORK_LIST;
    selectedNetworkIndex = 0;
    requestUpdate();
    return;
  }

  // Scan complete, process results — deduplicate in-place, keeping strongest signal
  networks.clear();
  networks.reserve(scanResult);

  for (int i = 0; i < scanResult; i++) {
    char ssid[33];
    strlcpy(ssid, WiFi.SSID(i).c_str(), sizeof(ssid));
    const int32_t rssi = WiFi.RSSI(i);

    // Skip hidden networks (empty SSID)
    if (ssid[0] == '\0') {
      continue;
    }

    auto it =
        std::find_if(networks.begin(), networks.end(), [&ssid](const WifiNetworkInfo& n) { return n.ssid == ssid; });
    if (it == networks.end()) {
      WifiNetworkInfo network;
      network.ssid = ssid;
      network.rssi = rssi;
      network.isEncrypted = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
      network.hasSavedPassword = WIFI_STORE.hasSavedCredential(network.ssid);
      networks.push_back(std::move(network));
    } else if (rssi > it->rssi) {
      it->rssi = rssi;
      it->isEncrypted = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    }
  }

  // Sort: saved-password networks first, then by signal strength (strongest first)
  std::sort(networks.begin(), networks.end(), [](const WifiNetworkInfo& a, const WifiNetworkInfo& b) {
    if (a.hasSavedPassword != b.hasSavedPassword) {
      return a.hasSavedPassword;
    }
    return a.rssi > b.rssi;
  });

  realNetworkCount = networks.size();
  appendHiddenNetworkEntry();
  rebuildNetworkRowItems();

  WiFi.scanDelete();

  if (autoConnecting && !manualNetworkListRequested && tryNextSavedNetworkFromScan()) {
    return;
  }

  autoConnecting = false;
  state = WifiSelectionState::NETWORK_LIST;
  selectedNetworkIndex = 0;
  requestUpdate();
}

void WifiSelectionActivity::appendHiddenNetworkEntry() {
  // Synthetic list entry that lets the user type an SSID that is not broadcast.
  // ESP32 can join hidden APs as long as the SSID is supplied to WiFi.begin().
  WifiNetworkInfo placeholder;
  placeholder.rssi = 0;
  placeholder.isEncrypted = true;  // Treated as encrypted; an empty password still connects open APs
  placeholder.hasSavedPassword = false;
  placeholder.isHiddenPlaceholder = true;
  networks.push_back(std::move(placeholder));
}

// Derives networkStatuses/networkRowItems from `networks`. Called whenever
// `networks` changes (both branches of processWifiScanResults()) so
// buildListScreen() reuses the cached rows on every repaint instead of
// re-deriving a "+ * ||||" status string per network each time.
void WifiSelectionActivity::rebuildNetworkRowItems() {
  networkStatuses.assign(networks.size(), std::string());
  networkRowItems.clear();
  networkRowItems.reserve(networks.size());
  for (size_t i = 0; i < networks.size(); i++) {
    const auto& network = networks[i];
    if (cf::active()) {
      // The CrossFade look has no legend for the stock marks: a saved or an open network says so in words.
      if (!network.isHiddenPlaceholder && (network.hasSavedPassword || !network.isEncrypted)) {
        networkStatuses[i] = network.hasSavedPassword ? tr(STR_CF_LE_SAVED) : tr(STR_OPEN);
      }
    } else if (!network.isHiddenPlaceholder) {
      networkStatuses[i] = std::string(network.hasSavedPassword ? "+ " : "") + (network.isEncrypted ? "* " : "") +
                           getSignalStrengthIndicator(network.rssi);
    }
    fui::ListItem item;
    item.label = network.isHiddenPlaceholder ? tr(STR_ADD_HIDDEN_NETWORK) : network.ssid.c_str();
    if (!networkStatuses[i].empty()) item.value = networkStatuses[i].c_str();
    item.actionValue = static_cast<int16_t>(i);
    networkRowItems.push_back(item);
  }
}

void WifiSelectionActivity::selectNetwork(const int index) {
  if (index < 0 || index >= static_cast<int>(networks.size())) {
    return;
  }

  const auto& network = networks[index];

  // Synthetic "Add hidden network..." entry: prompt the user to type the SSID first
  if (network.isHiddenPlaceholder) {
    promptHiddenSsid();
    return;
  }

  selectedSSID = network.ssid;
  selectedRequiresPassword = network.isEncrypted;
  usedSavedPassword = false;
  enteredPassword.clear();
  autoConnecting = false;

  // Check if we have saved credentials for this network
  const auto savedCred = WIFI_STORE.findCredential(selectedSSID);
  if (savedCred && !savedCred->password.empty()) {
    // Use saved password - connect directly
    enteredPassword = savedCred->password;
    usedSavedPassword = true;
    LOG_DBG("WiFi", "Using saved password for %s, length: %zu", selectedSSID.c_str(), enteredPassword.size());
    attemptConnection();
    return;
  }

  if (selectedRequiresPassword) {
    promptPasswordEntry();
  } else {
    // Connect directly for open networks
    attemptConnection();
  }
}

void WifiSelectionActivity::promptPasswordEntry() {
  // Show password entry
  state = WifiSelectionState::PASSWORD_ENTRY;
  // Don't allow screen updates while changing activity
  // The CrossFade look titles the page with the network's name, labels the field and masks it (with show / hide).
  const bool cfLook = cf::active();
  auto keyboard = std::make_unique<KeyboardEntryActivity>(
      renderer, mappedInput, cfLook ? selectedSSID : std::string(tr(STR_ENTER_WIFI_PASSWORD)),
      "",  // No initial text
      64,  // Max password length
      cfLook ? InputType::Password : InputType::Text);
  if (cfLook) keyboard->setFieldLabel(tr(STR_PASSWORD));
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      state = WifiSelectionState::NETWORK_LIST;
    } else {
      enteredPassword = std::get<KeyboardResult>(result.data).text;
      // state will be updated in next loop iteration
    }
  });
}

void WifiSelectionActivity::promptHiddenSsid() {
  selectedSSID.clear();
  selectedRequiresPassword = true;  // Hidden networks are usually encrypted; empty password still joins open APs
  usedSavedPassword = false;
  enteredPassword.clear();
  autoConnecting = false;

  // Suppress rendering during the activity transition (see render()).
  state = WifiSelectionState::HIDDEN_SSID_ENTRY;
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_ENTER_WIFI_SSID),
                                                                 "",  // No initial text
                                                                 32,  // Max SSID length (IEEE 802.11: 32 bytes)
                                                                 InputType::Text),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) {
                             state = WifiSelectionState::NETWORK_LIST;
                             return;
                           }
                           selectedSSID = std::get<KeyboardResult>(result.data).text;
                           if (selectedSSID.empty()) {
                             state = WifiSelectionState::NETWORK_LIST;
                           }
                           // Otherwise stay in HIDDEN_SSID_ENTRY; loop() continues the flow.
                         });
}

bool WifiSelectionActivity::hasAttemptedAutoSsid(const std::string& ssid) const {
  return std::find(autoAttemptedSsids.begin(), autoAttemptedSsids.end(), ssid) != autoAttemptedSsids.end();
}

bool WifiSelectionActivity::tryAutoConnectCredential(const WifiCredential& cred) {
  if (hasAttemptedAutoSsid(cred.ssid)) {
    return false;
  }

  LOG_DBG("WIFI", "Attempting saved network: %s", cred.ssid.c_str());
  autoAttemptedSsids.push_back(cred.ssid);
  selectedSSID = cred.ssid;
  enteredPassword = cred.password;
  selectedRequiresPassword = !cred.password.empty();
  usedSavedPassword = true;
  autoConnecting = true;
  manualNetworkListRequested = false;
  attemptConnection();
  requestUpdate();
  return true;
}

bool WifiSelectionActivity::tryNextSavedNetworkFromScan() {
  for (const auto& network : networks) {
    if (!network.hasSavedPassword || hasAttemptedAutoSsid(network.ssid)) {
      continue;
    }

    const auto cred = WIFI_STORE.findCredential(network.ssid);
    if (cred && tryAutoConnectCredential(*cred)) {
      return true;
    }
  }
  return false;
}

void WifiSelectionActivity::handleAutoConnectFailure() {
  LOG_DBG("WIFI", "Saved network failed: %s", selectedSSID.c_str());
  WiFi.disconnect();

  if (!networks.empty()) {
    if (tryNextSavedNetworkFromScan()) {
      return;
    }
    autoConnecting = false;
    state = WifiSelectionState::NETWORK_LIST;
    selectedNetworkIndex = 0;
    requestUpdate();
    return;
  }

  startWifiScan(true);
}

void WifiSelectionActivity::showNetworkListFromAutoConnect() {
  LOG_DBG("WIFI", "User requested manual network list");
  WiFi.disconnect();
  autoConnecting = false;
  manualNetworkListRequested = true;

  if (networks.empty()) {
    startWifiScan(false);
    manualNetworkListRequested = true;
    return;
  }

  state = WifiSelectionState::NETWORK_LIST;
  selectedNetworkIndex = 0;
  requestUpdate();
}

void WifiSelectionActivity::attemptConnection() {
  state = autoConnecting ? WifiSelectionState::AUTO_CONNECTING : WifiSelectionState::CONNECTING;
  connectionStartTime = millis();
  connectedIP.clear();
  connectionError.clear();
  requestUpdate();

  WiFi.persistent(false);  // Credentials are managed by WifiCredentialStore; suppress SDK NVS auto-connect
  if (!stationModeOn()) return;
  // Abort any in-progress SDK auto-connect and clear NVS-saved SSID. CrossFade 6o-3: Wi-Fi stays on (was
  // disconnect(true, true)): switching it off here made every page set Wi-Fi up a second time for the join, in a
  // heap the first set-up had already split (largest block 31,732 on the Picco).
  WiFi.disconnect(false, true);
  delay(100);

  // Scan all channels so networks with multiple APs use the strongest matching
  // BSSID instead of the first match found by the framework's default fast scan.
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);

  // Set hostname so routers show "CrossFade-Reader-AABBCCDDEEFF" (CrossPoint's boards: "CrossPoint-Reader-...")
  // instead of "esp32-XXXXXXXXXXXX".
  net::applyWifiHostname();

  if (selectedRequiresPassword && !enteredPassword.empty()) {
    WiFi.begin(selectedSSID.c_str(), enteredPassword.c_str());
  } else {
    WiFi.begin(selectedSSID.c_str());
  }
}

void WifiSelectionActivity::checkConnectionStatus() {
  if (state != WifiSelectionState::CONNECTING && state != WifiSelectionState::AUTO_CONNECTING) {
    return;
  }

  const wl_status_t status = WiFi.status();

  if (status == WL_CONNECTED) {
    // Successfully connected
    IPAddress ip = WiFi.localIP();
    char ipStr[16];
    snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    connectedIP = ipStr;
    autoConnecting = false;

#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
    uint8_t connectedBssid[6] = {};
    WiFi.BSSID(connectedBssid);
    LOG_DBG("WIFI", "Connected BSSID: %02x:%02x:%02x:%02x:%02x:%02x, channel: %d, RSSI: %d dBm",
            static_cast<unsigned>(connectedBssid[0]), static_cast<unsigned>(connectedBssid[1]),
            static_cast<unsigned>(connectedBssid[2]), static_cast<unsigned>(connectedBssid[3]),
            static_cast<unsigned>(connectedBssid[4]), static_cast<unsigned>(connectedBssid[5]), WiFi.channel(),
            WiFi.RSSI());
#endif

    // Sync RTC from NTP on the first successful WiFi connection only. The DS3231
    // drifts ~2 ppm so one sync is enough; users can force a re-sync from
    // Settings > System > Clock > Sync clock now.
    if (halClock.isAvailable() && !SETTINGS.clockHasBeenSynced) {
      if (halClock.syncFromNTP()) {
        SETTINGS.clockHasBeenSynced = 1;
        SETTINGS.saveToFile();
      }
    }

    // Every station join is a chance to snap the loan-clock floor to real
    // time (non-blocking; see TrustedTime).
    trustedtime::startSync();

    // Save this as the last connected network - SD card operations need lock as
    // we use SPI for both
    {
      RenderLock lock(*this);
      WIFI_STORE.setLastConnectedSsid(selectedSSID);
    }

    // Every station join is a window where plugin senders are deliverable, so
    // drain the plugin outboxes here (web server up and sleep entry are the
    // other such moments). Cheap no-op when nothing is queued.
    pluginevents::drain(&renderer);

    // If we entered a new password, ask if user wants to save it
    // Otherwise, immediately complete so parent can start web server
    if (!usedSavedPassword && !enteredPassword.empty()) {
      state = WifiSelectionState::SAVE_PROMPT;
      savePromptSelection = 0;  // Default to "Yes"
      requestUpdate();
    } else {
      // Using saved password or open network - complete immediately
      LOG_DBG("WIFI",
              "Connected with saved/open credentials, "
              "completing immediately");
      onComplete(true);
    }
    return;
  }

  if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL) {
    connectionError = tr(STR_ERROR_GENERAL_FAILURE);
    if (status == WL_NO_SSID_AVAIL) {
      connectionError = tr(STR_ERROR_NETWORK_NOT_FOUND);
    }
    if (autoConnecting) {
      handleAutoConnectFailure();
      return;
    }
    state = WifiSelectionState::CONNECTION_FAILED;
    requestUpdate();
    return;
  }

  // Check for timeout
  const unsigned long timeoutMs = autoConnecting ? AUTO_CONNECTION_TIMEOUT_MS : CONNECTION_TIMEOUT_MS;
  if (millis() - connectionStartTime > timeoutMs) {
    WiFi.disconnect();
    connectionError = tr(STR_ERROR_CONNECTION_TIMEOUT);
    if (autoConnecting) {
      handleAutoConnectFailure();
      return;
    }
    state = WifiSelectionState::CONNECTION_FAILED;
    requestUpdate();
    return;
  }
}

void WifiSelectionActivity::loop() {
  // Keys in the CrossFade look (8a): Confirm and Back act when let go, pressed on this screen (cfArmKeys()).
  const bool keys = cfKeysShown();
  if (keys) cfArmKeys();
  const auto backKey = [this, keys] {
    return keys ? cfReleased(MappedInputManager::Button::Back)
                : mappedInput.wasPressed(MappedInputManager::Button::Back);
  };

  // Check scan progress
  if (state == WifiSelectionState::SCANNING) {
    if (backKey()) {
      WiFi.scanDelete();
      onComplete(false);
      return;
    }
    if (autoConnecting && mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      autoConnecting = false;
      manualNetworkListRequested = true;
      requestUpdate();
    }
    processWifiScanResults();
    return;
  }

  // Check connection progress
  if (state == WifiSelectionState::CONNECTING || state == WifiSelectionState::AUTO_CONNECTING) {
    if (state == WifiSelectionState::AUTO_CONNECTING) {
      if (backKey()) {
        WiFi.disconnect();
        onComplete(false);
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
        showNetworkListFromAutoConnect();
        return;
      }
    }
    checkConnectionStatus();
    return;
  }

  // Reached once the hidden-network SSID has been entered (and was non-empty).
  if (state == WifiSelectionState::HIDDEN_SSID_ENTRY) {
    const auto savedCred = WIFI_STORE.findCredential(selectedSSID);
    if (savedCred && !savedCred->password.empty()) {
      // We already know this hidden network - connect with the saved password
      enteredPassword = savedCred->password;
      usedSavedPassword = true;
      LOG_DBG("WiFi", "Using saved password for hidden network %s", selectedSSID.c_str());
      attemptConnection();
    } else {
      // Prompt for the password (empty password connects to open hidden APs)
      promptPasswordEntry();
    }
    return;
  }

  if (state == WifiSelectionState::PASSWORD_ENTRY) {
    // Reach here once password entry finished in subactivity
    attemptConnection();
    return;
  }

  // Handle save prompt state
  if (state == WifiSelectionState::SAVE_PROMPT) {
    // Touch goes through the FreeInkApp: render() registered the dialog
    // button hit rects; route the snapshot and let onPromptEvent dispatch.
    const auto route = routeTouch(mappedInput);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onPromptEvent

    // Keys in the CrossFade look: the ring moves over the card's buttons as they are drawn.
    if (keys) cfPromptKeys(savePromptSelection, false);
    if (!keys && (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
                  mappedInput.wasPressed(MappedInputManager::Button::Left))) {
      if (savePromptSelection > 0) {
        savePromptSelection--;
        requestUpdate();
      }
    } else if (!keys && (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
                         mappedInput.wasPressed(MappedInputManager::Button::Right))) {
      if (savePromptSelection < 1) {
        savePromptSelection++;
        requestUpdate();
      }
    } else if (keys ? cfReleased(MappedInputManager::Button::Confirm)
                    : mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (savePromptSelection == 0) {
        // User chose "Yes" - save the password
        RenderLock lock(*this);
        WIFI_STORE.addCredential(selectedSSID, enteredPassword);
      }
      // Complete - parent will start web server
      onComplete(true);
    } else if (backKey()) {
      // Skip saving, complete anyway
      onComplete(true);
    }
    return;
  }

  // Handle forget prompt state (connection failed with saved credentials)
  if (state == WifiSelectionState::FORGET_PROMPT) {
    // Touch goes through the FreeInkApp: render() registered the dialog
    // button hit rects; route the snapshot and let onPromptEvent dispatch.
    const auto route = routeTouch(mappedInput);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onPromptEvent

    if (keys) cfPromptKeys(forgetPromptSelection, true);
    if (!keys && (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
                  mappedInput.wasPressed(MappedInputManager::Button::Left))) {
      if (forgetPromptSelection > 0) {
        forgetPromptSelection--;
        requestUpdate();
      }
    } else if (!keys && (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
                         mappedInput.wasPressed(MappedInputManager::Button::Right))) {
      if (forgetPromptSelection < 1) {
        forgetPromptSelection++;
        requestUpdate();
      }
    } else if (keys ? cfReleased(MappedInputManager::Button::Confirm)
                    : mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (forgetPromptSelection == 1) {
        RenderLock lock(*this);
        // User chose "Forget network" - forget the network
        WIFI_STORE.removeCredential(selectedSSID);
        // Update the network list to reflect the change
        const auto network = find_if(networks.begin(), networks.end(),
                                     [this](const WifiNetworkInfo& net) { return net.ssid == selectedSSID; });
        if (network != networks.end()) {
          network->hasSavedPassword = false;
        }
      }
      // Go back to network list (whether Cancel or Forget network was selected)
      startWifiScan();
    } else if (backKey()) {
      // Skip forgetting, go back to network list
      startWifiScan();
    }
    return;
  }

  // Handle connected state (should not normally be reached - connection
  // completes immediately)
  if (state == WifiSelectionState::CONNECTED) {
    // Safety fallback - immediately complete
    onComplete(true);
    return;
  }

  // Handle connection failed state
  if (state == WifiSelectionState::CONNECTION_FAILED) {
    int tapX = 0;
    int tapY = 0;
    // The CrossFade page: "Try again" joins the same network again, "Choose another network" goes to the list. Keys:
    // Confirm on the ringed one, as a tap on it (cfFailedKeys()).
    const int keyHit = keys ? cfFailedKeys() : 0;
    if (keyHit != 0 || (!keys && cf::active() && mappedInput.wasScreenTapped(tapX, tapY))) {
      int hit = keyHit;
      if (!keys) {
        RenderLock lock(*this);
        const cf::ui::Hit* h = cfHits.find(tapX, tapY);
        hit = h ? h->id : 0;
      }
      if (hit == 1 && wifiNeedsRestart) {
        // Frees the memory the earbuds and audio left in pieces. 6o: a quiet restart, which goes back to where the
        // Wi-Fi screen was opened from and plays on what it paused (net::holdBeforeRestart(), in silentRestart()).
        silentRestart();
        return;
      }
      if (hit == 1) {
        autoConnecting = false;
        const auto it = std::find_if(networks.begin(), networks.end(),
                                     [this](const WifiNetworkInfo& n) { return n.ssid == selectedSSID; });
        if (it != networks.end()) {
          selectNetwork(static_cast<int>(it - networks.begin()));
        } else {
          state = WifiSelectionState::NETWORK_LIST;
        }
        requestUpdate();
        return;
      }
      if (hit == 2) {
        autoConnecting = false;
        state = WifiSelectionState::NETWORK_LIST;
        requestUpdate();
        return;
      }
    }
    if (keys ? cfReleased(MappedInputManager::Button::Back)
             : (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
                mappedInput.wasPressed(MappedInputManager::Button::Confirm))) {
      // If we were auto-connecting or using a saved credential, offer to forget
      // the network
      if (autoConnecting || usedSavedPassword) {
        autoConnecting = false;
        state = WifiSelectionState::FORGET_PROMPT;
        forgetPromptSelection = 0;  // Default to "Cancel"
      } else {
        // Go back to network list on failure for non-saved credentials
        state = WifiSelectionState::NETWORK_LIST;
      }
      requestUpdate();
      return;
    }
  }

  // Handle network list state
  if (state == WifiSelectionState::NETWORK_LIST) {
    if (manualNetworkListRequested) {
      if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
        manualNetworkListRequested = false;
      }
      return;
    }

    // Check for Back button to exit (cancel)
    if (backKey()) {
      onComplete(false);
      return;
    }

    // Keys in the CrossFade look: as every other list (cfListKeys()).
    if (keys) {
      cfListKeys();
      return;
    }

    // Check for Confirm button to select network or rescan
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (!networks.empty()) {
        selectNetwork(selectedNetworkIndex);
      } else {
        startWifiScan();
      }
      return;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      startWifiScan();
      return;
    }

    const bool leftPressed = mappedInput.wasPressed(MappedInputManager::Button::Left);
    if (leftPressed) {
      const bool hasSavedPassword = !networks.empty() && networks[selectedNetworkIndex].hasSavedPassword;
      if (hasSavedPassword) {
        selectedSSID = networks[selectedNetworkIndex].ssid;
        state = WifiSelectionState::FORGET_PROMPT;
        forgetPromptSelection = 0;  // Default to "Cancel"
        requestUpdate();
        return;
      }
    }

    // Touch goes through the FreeInkApp: render() registered the row hit
    // rects; route the snapshot and let onRowEvent dispatch. Long-press on a
    // network row fires "forget" while the finger is down.
    const auto route = routeTouch(mappedInput, /*withLongPress=*/true);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onRowEvent

    if (!networks.empty()) {
      // Swipes scroll the viewport; the selection stays put and button
      // navigation pulls the view back to it.
      const auto swipe = mappedInput.wasSwipe();
      if ((swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) && cf::active()) {
        cfPager.request(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
        requestUpdate();
        return;
      }
      if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
        const int delta = swipe == MappedInputManager::SwipeDir::Up ? listNav.visibleRows : -listNav.visibleRows;
        if (listNav.scrollBy(delta, static_cast<int>(networks.size()))) requestUpdate();
        return;
      }
    }

    const auto moveSelection = [this](const int index) {
      selectedNetworkIndex = static_cast<size_t>(index);
      listNav.selected = index;
      listNav.follow(static_cast<int>(networks.size()));
      requestUpdate();
    };
    buttonNavigator.onNext(
        [this, &moveSelection] { moveSelection(ButtonNavigator::nextIndex(selectedNetworkIndex, networks.size())); });
    buttonNavigator.onPrevious([this, &moveSelection] {
      moveSelection(ButtonNavigator::previousIndex(selectedNetworkIndex, networks.size()));
    });
  }
}

// --- 8a: the keys (the CrossFade look on a reader without a touchscreen) -------------------------------------------

namespace {
// Confirm held this long on a saved network asks to forget it, as a long touch on its row does (the Library's hold).
constexpr unsigned long kForgetHoldMs = 1000;
constexpr uint8_t kArmConfirm = 1;
constexpr uint8_t kArmBack = 2;
constexpr uint8_t armBit(const MappedInputManager::Button button) {
  return button == MappedInputManager::Button::Confirm ? kArmConfirm
         : button == MappedInputManager::Button::Back  ? kArmBack
                                                       : 0;
}
}  // namespace

bool WifiSelectionActivity::cfKeysShown() {
#if CROSSFADE_AUDIO
  return cf::active() && cf::ui::focusShown();
#else
  return false;
#endif
}

// Every pass, keys only: Confirm and Back pressed in this state of the screen. Their release acts (cfReleased());
// one pressed on the screen before this one, or in a state of this one that has gone (a prompt answered on a press,
// the keyboard), does not.
void WifiSelectionActivity::cfArmKeys() {
  if (state != cfArmedState) {
    cfArmed = 0;
    cfArmedState = state;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) cfArmed |= kArmConfirm;
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) cfArmed |= kArmBack;
}

bool WifiSelectionActivity::cfReleased(const MappedInputManager::Button button) {
  const uint8_t bit = armBit(button);
  if ((cfArmed & bit) == 0 || !mappedInput.wasReleased(button)) return false;
  cfArmed &= ~bit;
  return true;
}

// As every other list (UiListActivity::cfFocusKeys): Up/Down a row, the page following it; Left/Right the page, the
// ring on its first row (a press goes round, a held key stops at the ends); Confirm joins the ringed network. Confirm
// held on a saved network asks to forget it, as a long touch on its row does; held on any other row it joins, as a
// short one. A rescan is where the touch screen has it: opening the screen again.
void WifiSelectionActivity::cfListKeys() {
#if CROSSFADE_AUDIO
  using Kind = cf::ui::FocusKey::Kind;
  const cf::ui::FocusKey key = cfKeys.pollHeld(mappedInput, millis(), kForgetHoldMs);
  if (key.kind == Kind::None || key.kind == Kind::Back) return;
  // Confirm let go joins only when it was pressed here (cfArmKeys()); held, it acts at once (its release is none).
  const bool confirm = key.kind == Kind::Confirm && (key.repeat || (cfArmed & kArmConfirm) != 0);
  if (key.kind == Kind::Confirm) cfArmed &= ~kArmConfirm;
  if (key.kind == Kind::Confirm && !confirm) return;
  const int count = static_cast<int>(networks.size());
  if (count == 0) {
    if (confirm) startWifiScan();
    return;
  }
  int row = 0;
  {
    // The ring's row: a key's page turn moves it on the render task (CfListPager::sync).
    RenderLock lock(*this);
    row = std::max(0, std::min(count - 1, listNav.selected.load()));
    selectedNetworkIndex = static_cast<size_t>(row);
  }
  switch (key.kind) {
    case Kind::Up:
    case Kind::Down: {
      const int delta = key.kind == Kind::Down ? 1 : -1;
      const int next = cf::ui::focusStep(row, count, delta, !key.repeat);
      if (next < 0 || next == row) return;
      {
        RenderLock lock(*this);
        cfPager.noteFocusMove(delta, key.repeat);
        selectedNetworkIndex = static_cast<size_t>(next);
        listNav.requestSelection(next);
      }
      requestUpdate();
      return;
    }
    case Kind::Left:
    case Kind::Right: {
      const int step = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      cfPager.requestFocusPage(key.repeat ? step
                                          : (step > 0 ? CfListPager::kNextWrapping : CfListPager::kPreviousWrapping));
      requestUpdate();
      return;
    }
    case Kind::Confirm:
      if (key.repeat && networks[row].hasSavedPassword) {
        selectedSSID = networks[row].ssid;
        state = WifiSelectionState::FORGET_PROMPT;
        forgetPromptSelection = 0;  // Default to "Cancel"
        requestUpdate();
        return;
      }
      selectNetwork(row);
      return;
    default:
      return;
  }
#endif
}

// The "could not join" page: Up/Down move the ring between its two ways on ("Try again" or "Restart", then "Choose
// another network"); Confirm let go is a tap on the ringed one (its id, else 0). Back stays as it was (loop()).
int WifiSelectionActivity::cfFailedKeys() {
#if CROSSFADE_AUDIO
  using Kind = cf::ui::FocusKey::Kind;
  if (cfReleased(MappedInputManager::Button::Confirm)) {
    RenderLock lock(*this);
    const int at = cfFailFocus.find(cfHits);
    return at >= 0 ? cfHits.at(at).id : 0;
  }
  const cf::ui::FocusKey key = cfKeys.poll(mappedInput, millis());
  if (key.kind != Kind::Up && key.kind != Kind::Down) return 0;
  bool moved = false;
  {
    RenderLock lock(*this);
    moved = cfFailFocus.move(cfHits, key.kind == Kind::Down ? cf::ui::FocusDir::Down : cf::ui::FocusDir::Up,
                             !key.repeat) >= 0;
  }
  if (moved) requestUpdate();
#endif
  return 0;
}

// The save and forget cards: the way out (No, Cancel) first from the start edge, the action after it. Left/Right move
// the ring the way they point (right to left too); Up/Down step through them as well, a press going round. Confirm
// and Back stay as they were (loop()).
void WifiSelectionActivity::cfPromptKeys(int& selection, const bool isForget) {
#if CROSSFADE_AUDIO
  using Kind = cf::ui::FocusKey::Kind;
  const cf::ui::FocusKey key = cfKeys.poll(mappedInput, millis());
  int delta = 0;
  bool wrap = false;
  if (key.kind == Kind::Left || key.kind == Kind::Right) {
    delta = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
  } else if (key.kind == Kind::Up || key.kind == Kind::Down) {
    delta = key.kind == Kind::Down ? 1 : -1;
    wrap = !key.repeat;
  }
  if (delta == 0) return;
  // A selection's place on the card: save Yes 0 / No 1 sit No, Yes; forget Cancel 0 / Forget 1 sit as they are.
  // The mapping is its own inverse.
  const auto place = [isForget](const int value) { return isForget ? value : 1 - value; };
  const int at = place(selection);
  const int next = cf::ui::focusStep(at, 2, delta, wrap);
  if (next < 0 || next == at) return;
  {
    RenderLock lock(*this);
    selection = place(next);
  }
  requestUpdate();
#else
  (void)selection;
  (void)isForget;
#endif
}

std::string WifiSelectionActivity::getSignalStrengthIndicator(const int32_t rssi) {
  // Convert RSSI to signal bars representation
  if (rssi >= -50) {
    return "||||";  // Excellent
  }
  if (rssi >= -60) {
    return " |||";  // Good
  }
  if (rssi >= -70) {
    return "  ||";  // Fair
  }
  return "   |";  // Very weak
}

void WifiSelectionActivity::render(RenderLock&&) {
  // Don't render if we're in a keyboard-entry state - we're just transitioning
  // from the keyboard subactivity back to the main activity
  if (state == WifiSelectionState::PASSWORD_ENTRY || state == WifiSelectionState::HIDDEN_SSID_ENTRY) {
    return;
  }

  renderer.clearScreen();

  auto& theme = UITheme::getInstance();
  auto metrics = theme.getMetrics();
  Rect screen = theme.getScreenSafeArea(renderer, true, false);

  // Draw header
  // STR_NETWORKS_FOUND is ~37 bytes once the Arabic translation is substituted,
  // so 32 truncated it. See ClockSyncActivity for the same class of bug.
  char countStr[64];
  snprintf(countStr, sizeof(countStr), tr(STR_NETWORKS_FOUND), realNetworkCount);
  // drawHeader self-insets by the board's viewable margins, so it takes the
  // full-width rect at metrics.topPadding that every other caller uses; the
  // safe-area `screen` would inset it twice.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_WIFI_NETWORKS), countStr);
  if (!cf::active()) {
    GUI.drawSubHeader(renderer,
                      Rect{screen.x, metrics.topPadding + metrics.headerHeight, screen.width, metrics.tabBarHeight},
                      cachedMacAddress.c_str());
  }

  switch (state) {
    case WifiSelectionState::AUTO_CONNECTING:
      renderConnecting(&screen, &metrics);
      break;
    case WifiSelectionState::SCANNING:
      renderConnecting(&screen, &metrics);  // Reuse connecting screen with different message
      break;
    case WifiSelectionState::NETWORK_LIST:
      renderNetworkList(&screen, &metrics);
      break;
    case WifiSelectionState::HIDDEN_SSID_ENTRY:
      // Transitioning to/from the SSID keyboard subactivity - nothing to draw
      break;
    case WifiSelectionState::CONNECTING:
      renderConnecting(&screen, &metrics);
      break;
    case WifiSelectionState::CONNECTED:
      renderConnected(&screen, &metrics);
      break;
    case WifiSelectionState::SAVE_PROMPT:
    case WifiSelectionState::FORGET_PROMPT: {
      // The app's screen builder draws the option dialog panel itself.
      renderUi();
      const auto labels =
          mappedInput.mapLabels(state == WifiSelectionState::SAVE_PROMPT ? tr(STR_CANCEL) : tr(STR_BACK),
                                tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      break;
    }
    case WifiSelectionState::CONNECTION_FAILED:
      // Keys: the page opens with the ring on its first way on.
      if (cfDrawnState != WifiSelectionState::CONNECTION_FAILED) cfFailFocus.reset();
      renderConnectionFailed(&screen, &metrics);
      break;
  }
  cfDrawnState = state;

  renderer.displayBuffer();
}

void WifiSelectionActivity::listScreen(UiScreen& screen, void* user) {
  static_cast<WifiSelectionActivity*>(user)->buildListScreen(screen);
}

void WifiSelectionActivity::buildListScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  // Content below the header + MAC sub-band, above the legend line.
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight +
                           metrics.verticalSpacing),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.verticalSpacing * 2),
      static_cast<int16_t>(safe.x)});

  if (state == WifiSelectionState::SAVE_PROMPT || state == WifiSelectionState::FORGET_PROMPT) {
    buildPromptDialog(screen);
    return;
  }

  if (networks.empty()) {
    screen.centeredText(tr(STR_NO_NETWORKS), screen.theme().bodyText);
    if (mappedInput.hasTouch()) {
      // Touch has no OK button to rescan with; offer the retry on screen instead
      // of the "Press OK" hint renderNetworkList draws for button boards.
      const auto& theme = screen.theme();
      const fui::Rect body = screen.body();
      const int16_t buttonWidth = static_cast<int16_t>(body.width / 2);
      const fui::Rect buttonRect{static_cast<int16_t>(body.x + (body.width - buttonWidth) / 2),
                                 static_cast<int16_t>(body.y + body.height * 2 / 3), buttonWidth, theme.rowHeight};
      fui::ButtonProps scan;
      scan.label = tr(STR_RETRY);
      scan.action = ACTION_SCAN;
      scan.inputMask = fui::InputTouch;
      scan.text = theme.bodyText;
      fui::button(screen.frame(), buttonRect, scan);
    }
    return;
  }

  // networkStatuses/networkRowItems are built once per processWifiScanResults()
  // call (see rebuildNetworkRowItems()) and reused here on every repaint.
  fui::ListProps props;
  props.items = networkRowItems.data();
  props.count = static_cast<uint16_t>(networkRowItems.size());
  props.action = ACTION_ROW;
  // Tap opens; long-press a saved network forgets it (physical buttons stay in loop()).
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.valueInset = 8;  // air between the signal bars and the row edge
  // Long SSIDs grow their row to a second line; the trailing value is
  // just the short status glyphs, so skip the balanced 60%-band wrap cap.
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.balanceWrappedLabelWithValue = false;
  listNav.selected = static_cast<int>(selectedNetworkIndex);
  props.partialTrailingRow = true;
#if CROSSFADE_AUDIO
  if (cf::active()) {
    cfPager.sync(props, listNav, cf::ui::kListTop, cf::ui::screenH() - 8);
    // Keys: a page turned by a key put the ring on its first row; the selection is that row now.
    if (cf::ui::focusShown()) selectedNetworkIndex = static_cast<size_t>(std::max(0, listNav.selected.load()));
    cfPager.draw(screen, props, listNav, cf::ui::kListTop, CfListPager::RowInfo{}, ACTION_CF_PAGE);
    return;
  }
#endif
  screen.syncListViewport(listNav, props, static_cast<int>(networks.size()));
  screen.list(props);
}

void WifiSelectionActivity::onCfPageEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  self->app.clearTapFlash();
  self->cfPager.request(CfListPager::kNextWrapping);
  self->requestUpdate();
}

void WifiSelectionActivity::buildPromptDialog(UiScreen& screen) {
  const bool isForget = state == WifiSelectionState::FORGET_PROMPT;

  // Owned for the duration of the draw; the dialog wraps long SSIDs itself.
  const std::string ssidInfo = std::string(tr(STR_NETWORK_PREFIX)) + selectedSSID;

#if CROSSFADE_AUDIO
  if (cf::active()) {
    // The CrossFade card: the network, the question, the way out outlined first and the action filled.
    // Option values: forget = Cancel 0, Forget 1; save = Yes 0, No 1.
    cf::ui::DialogButton buttons[2];
    const int16_t values[2] = {0, static_cast<int16_t>(1)};
    const int16_t saveValues[2] = {1, 0};
    buttons[0].label = isForget ? tr(STR_CANCEL) : tr(STR_NO);
    buttons[1].label = isForget ? tr(STR_FORGET_NETWORK) : tr(STR_YES);
    buttons[1].filled = true;
    cf::ui::dialogCard(renderer, isForget ? tr(STR_FORGET_NETWORK) : tr(STR_CONNECTED), selectedSSID.c_str(),
                       isForget ? tr(STR_FORGET_AND_REMOVE) : tr(STR_SAVE_PASSWORD), buttons, 2);
    for (int i = 0; i < 2; ++i) {
      screen.frame().hit(fui::Rect{static_cast<int16_t>(buttons[i].x), static_cast<int16_t>(buttons[i].y),
                                   static_cast<int16_t>(buttons[i].w), static_cast<int16_t>(buttons[i].h)},
                         ACTION_PROMPT, isForget ? values[i] : saveValues[i], fui::InputTouch);
    }
    if (cf::ui::focusShown()) {
      // Keys: the ring on the chosen button (save: Yes is the second one drawn).
      const int selection = isForget ? forgetPromptSelection : savePromptSelection;
      const cf::ui::DialogButton& b = buttons[isForget ? selection : 1 - selection];
      cf::ui::focusRing(renderer, b.x, b.y, b.w, b.h, cf::ui::kFocusOut);
    }
    return;
  }
#endif
  const int selection = isForget ? forgetPromptSelection : savePromptSelection;
  fui::DialogOption options[2];
  options[0].label = isForget ? tr(STR_CANCEL) : tr(STR_YES);
  options[1].label = isForget ? tr(STR_FORGET_NETWORK) : tr(STR_NO);
  for (int i = 0; i < 2; i++) {
    options[i].action = ACTION_PROMPT;
    options[i].value = static_cast<int16_t>(i);
    options[i].state = selection == i ? fui::StateFocused : fui::StateNormal;
  }

  fui::OptionDialogProps props;
  props.title = isForget ? tr(STR_FORGET_NETWORK) : tr(STR_CONNECTED);
  props.headline = ssidInfo.c_str();
  props.message = isForget ? tr(STR_FORGET_AND_REMOVE) : tr(STR_SAVE_PASSWORD);
  props.options = options;
  props.optionCount = 2;
  // Stacked full-width options (matching OptionPopup): side-by-side halves
  // truncate the long "Forget network" label.
  props.verticalOptions = true;
  props.titleText = screen.theme().smallText;
  props.titleText.bold = true;
  // TextStyle defaults to maxLines=1 (ellipsis truncation); let the SSID
  // headline and the question wrap. optionDialogHeight measures with the same
  // styles, so the dialog grows to fit the wrapped lines.
  props.headlineText = screen.theme().bodyText;
  props.headlineText.maxLines = 2;
  props.messageText = screen.theme().smallText;
  props.messageText.maxLines = 3;
  props.buttonText = screen.theme().smallText;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // defaultPopupStyles() (fui::optionDialog's fallback when styles is left
  // unset) has no border; opt one in explicitly using the theme's popup frame
  // metrics, matching OptionPopup::render().
  const auto& metrics = UITheme::getInstance().getMetrics();
  props.styles = fui::defaultPopupStyles();
  props.styles.normal.border = fui::Paint::solid(fui::Color::Black);
  props.styles.normal.borderWidth = static_cast<uint8_t>(metrics.popupFrameThickness);
  props.styles.normal.radius = static_cast<uint8_t>(metrics.popupCornerRadius);
  props.styles.selected = props.styles.normal;
  props.styles.focused = props.styles.normal;
  props.styles.active = props.styles.normal;
  props.styles.disabled = props.styles.normal;

  const fui::Rect body = screen.body();
  int16_t width = static_cast<int16_t>(renderer.getScreenWidth() * 3 / 4);
  if (width > body.width) width = body.width;
  const int16_t height = fui::optionDialogHeight(screen.target(), props, width);
  fui::optionDialog(screen.frame(), fui::centeredRect(body, fui::Size{width, height}), props);
}

void WifiSelectionActivity::renderNetworkList(const Rect* screen, const ThemeMetrics* metrics) {
  renderUi();
  if (networks.empty() && !mappedInput.hasTouch()) {
    // Below the centered "no networks" line the app drew. Touch boards get an
    // on-screen Retry button from the screen builder instead of this hint.
    const auto height = renderer.getLineHeight(UI_10_FONT_ID);
    const auto top = screen->y + (screen->height - height) / 2;
    UITheme::drawCenteredText(renderer, *screen, SMALL_FONT_ID, top + height + 10, tr(STR_PRESS_OK_SCAN));
  }

  if (!cf::active()) {
    GUI.drawHelpText(renderer,
                     Rect{screen->x, screen->y + screen->height - metrics->contentSidePadding - 15, screen->width, 20},
                     tr(STR_NETWORK_LEGEND));
  }

  const bool hasSavedPassword = !networks.empty() && networks[selectedNetworkIndex].hasSavedPassword;
  const char* forgetLabel = hasSavedPassword ? tr(STR_FORGET_BUTTON) : "";

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_CONNECT), forgetLabel, tr(STR_RETRY));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void WifiSelectionActivity::renderConnecting(const Rect* screen, const ThemeMetrics* metrics) const {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    if (state == WifiSelectionState::SCANNING) {
      cf::ui::messageBlock(renderer, cf::ui::kListTop + 8, cf::ui::MessageIcon::Wifi,
                           autoConnecting ? tr(STR_FINDING_SAVED_WIFI) : tr(STR_SCANNING), nullptr);
    } else {
      cf::ui::messageBlock(renderer, cf::ui::kListTop + 8, cf::ui::MessageIcon::Wifi,
                           autoConnecting ? tr(STR_CONNECTING_SAVED_WIFI) : tr(STR_CONNECTING), selectedSSID.c_str());
    }
    return;
  }
#endif
  constexpr int MAX_STATUS_LINES = 2;
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = screen->y + (screen->height - height) / 2;
  const int statusX = screen->x + metrics->contentSidePadding;
  const int statusWidth = screen->width - metrics->contentSidePadding * 2;

  if (state == WifiSelectionState::SCANNING) {
    const char* statusText = autoConnecting ? tr(STR_FINDING_SAVED_WIFI) : tr(STR_SCANNING);
    const Rect statusBounds{statusX, screen->y, statusWidth, screen->height};
    UITheme::drawCenteredWrappedText(renderer, statusBounds, UI_10_FONT_ID, statusText, MAX_STATUS_LINES);
    if (autoConnecting) {
      const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), tr(STR_SHOW_NETWORKS), "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
  } else {
    const char* statusText = autoConnecting ? tr(STR_CONNECTING_SAVED_WIFI) : tr(STR_CONNECTING);
    const Rect statusBounds{statusX, screen->y, statusWidth, top - metrics->verticalSpacing - screen->y};
    UITheme::drawCenteredWrappedText(renderer, statusBounds, UI_12_FONT_ID, statusText, MAX_STATUS_LINES, true,
                                     EpdFontFamily::BOLD, UITheme::TextVerticalAlignment::BOTTOM);

    const std::string ssidInfo =
        renderer.truncatedText(UI_10_FONT_ID, (std::string(tr(STR_TO_PREFIX)) + selectedSSID).c_str(), statusWidth);
    UITheme::drawCenteredText(renderer, *screen, UI_10_FONT_ID, top, ssidInfo.c_str());
    if (autoConnecting) {
      const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), tr(STR_SHOW_NETWORKS), "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
  }
}

void WifiSelectionActivity::renderConnected(const Rect* screen, const ThemeMetrics* metrics) const {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    const std::string note = selectedSSID + " \xC2\xB7 " + connectedIP;
    cf::ui::messageBlock(renderer, cf::ui::kListTop + 8, cf::ui::MessageIcon::Wifi, tr(STR_CF_RS_JOINED), note.c_str());
    return;
  }
#endif
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = screen->y + (screen->height - height * 4) / 2;

  UITheme::drawCenteredText(renderer, *screen, UI_12_FONT_ID, top - 30, tr(STR_CONNECTED), true, EpdFontFamily::BOLD);

  const std::string ssidInfo =
      renderer.truncatedText(UI_10_FONT_ID, (std::string(tr(STR_NETWORK_PREFIX)) + selectedSSID).c_str(),
                             screen->width - metrics->contentSidePadding * 2);
  UITheme::drawCenteredText(renderer, *screen, UI_10_FONT_ID, top + 10, ssidInfo.c_str());

  const std::string ipInfo = std::string(tr(STR_IP_ADDRESS_PREFIX)) + connectedIP;
  UITheme::drawCenteredText(renderer, *screen, UI_10_FONT_ID, top + 40, ipInfo.c_str());

  // Use centralized button hints
  const auto labels = mappedInput.mapLabels("", tr(STR_DONE), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void WifiSelectionActivity::renderConnectionFailed(const Rect* screen, const ThemeMetrics* metrics) const {
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // E1: the network that could not be joined, why, then "Try again" and "Choose another network".
    cf::ui::HitTable& hits = cfHits;
    hits.clear();
    char line[96];
    if (wifiNeedsRestart) {
      snprintf(line, sizeof(line), "%s", tr(STR_CF_WIFI_NOT_STARTED));
    } else {
      snprintf(line, sizeof(line), tr(STR_CF_RS_COULD_NOT_JOIN), selectedSSID.c_str());
    }
    int y = cf::ui::messageBlock(renderer, cf::ui::kListTop + 8, cf::ui::MessageIcon::WifiOff, line,
                                 connectionError.c_str());
    y += 16;
    const cf::ui::Box retry =
        cf::ui::messageButton(renderer, y, wifiNeedsRestart ? tr(STR_CF_RESTART) : tr(STR_CF_RS_TRY_AGAIN));
    hits.add(retry.x, retry.y, retry.w, retry.h, 1);
    y += retry.h + 12;
    if (!wifiNeedsRestart) {  // else no other network would start either
      const int rowH = cf::ui::itemRowHeight(false);
      cf::hairline(renderer, cf::ui::kSide, y, cf::ui::contentW());
      cf::ui::chevronRow(renderer, y + 1, rowH, tr(STR_CF_RS_CHOOSE_ANOTHER), nullptr, true);
      hits.add(cf::ui::kSide, y, cf::ui::contentW(), rowH, 2);
    }
    if (cf::ui::focusShown()) {
      // Keys: the ring on the way on the keys are on (the first one each time the page comes up: render()).
      // The button framed kFocusOut px outside its own frame (it is as wide as a row), the row as a row.
      const int at = cfFailFocus.settle(hits);
      if (at >= 0 && hits.at(at).id == 1) {
        cf::ui::focusRing(renderer, retry.x, retry.y, retry.w, retry.h, cf::ui::kFocusOut);
      } else if (at >= 0) {
        cf::ui::ringOn(renderer, hits.at(at));
      }
    }
    return;
  }
#endif
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = screen->y + (screen->height - height * 2) / 2;

  UITheme::drawCenteredText(renderer, *screen, UI_12_FONT_ID, top - 20, tr(STR_CONNECTION_FAILED), true,
                            EpdFontFamily::BOLD);
  UITheme::drawCenteredText(renderer, *screen, UI_10_FONT_ID, top + 20, connectionError.c_str());

  // Use centralized button hints
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_DONE), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void WifiSelectionActivity::onComplete(const bool connected) {
  ActivityResult result;
  result.isCancelled = !connected;
  if (connected) {
    result.data = WifiResult{true, selectedSSID, connectedIP};
  }
  setResult(std::move(result));
  finish();
}
