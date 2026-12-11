#pragma once

// The name the reader gives itself on a Wi-Fi network (DHCP), so that a router lists "CrossFade-Reader-AABBCCDDEEFF"
// rather than "esp32s3-XXXXXX". CrossFade builds use CrossFade's name; CrossPoint's own boards keep theirs. Set
// before each join (WiFi.begin()).

#include <Logging.h>
#include <WiFi.h>
#include <esp_mac.h>

#include <cstdio>

#include "audio/AudioConfig.h"

namespace net {

#if CROSSFADE_AUDIO
constexpr const char* kHostnamePrefix = "CrossFade-Reader-";
#else
constexpr const char* kHostnamePrefix = "CrossPoint-Reader-";
#endif

inline void applyWifiHostname() {
  uint8_t mac[6] = {};
  const esp_err_t macResult = esp_read_mac(mac, ESP_MAC_WIFI_STA);
  if (macResult != ESP_OK) {
    LOG_ERR("WIFI", "Failed to read station MAC for hostname (err=%d)", static_cast<int>(macResult));
    return;
  }
  char hostname[32];
  snprintf(hostname, sizeof(hostname), "%s%02X%02X%02X%02X%02X%02X", kHostnamePrefix, mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  WiFi.setHostname(hostname);
}

}  // namespace net
