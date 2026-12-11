#pragma once

#include "esp_err.h"
#include "esp_system.h"

enum wifi_ps_type_t {
  WIFI_PS_NONE = 0,
  WIFI_PS_MIN_MODEM = 1,
  WIFI_PS_MAX_MODEM = 2,
};

inline esp_err_t esp_wifi_set_ps(wifi_ps_type_t) { return ESP_OK; }
inline esp_err_t esp_wifi_get_ps(wifi_ps_type_t* t) {
  if (t) *t = WIFI_PS_NONE;
  return ESP_OK;
}
inline esp_err_t esp_wifi_stop() { return ESP_OK; }
inline esp_err_t esp_wifi_set_max_tx_power(int8_t) { return ESP_OK; }
inline esp_err_t esp_wifi_get_max_tx_power(int8_t* p) {
  if (p) *p = 80;
  return ESP_OK;
}
