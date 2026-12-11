#pragma once
#include <cstdint>
#include <cstring>

#include "esp_err.h"
#include "esp_heap_caps.h"

inline void esp_restart() {}
typedef enum { ESP_MAC_WIFI_STA = 0, ESP_MAC_WIFI_SOFTAP = 1, ESP_MAC_BT = 2, ESP_MAC_ETH = 3 } esp_mac_type_t;
inline esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t) {
  static const uint8_t v[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
  memcpy(mac, v, 6);
  return ESP_OK;
}
typedef enum {
  ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
  ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO
} esp_reset_reason_t;
inline esp_reset_reason_t esp_reset_reason() { return ESP_RST_POWERON; }
