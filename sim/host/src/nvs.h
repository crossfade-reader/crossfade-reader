#pragma once
// Host stub of ESP-IDF NVS: an in-memory blob store, lost on exit.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#include "esp_err.h"

typedef int nvs_handle_t;
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
#define ESP_ERR_NVS_NOT_FOUND ESP_ERR_NOT_FOUND

inline std::map<std::string, std::string>& simNvs() {
  static std::map<std::string, std::string> m;
  return m;
}
inline esp_err_t nvs_open(const char*, nvs_open_mode_t, nvs_handle_t* h) { *h = 1; return ESP_OK; }
inline void nvs_close(nvs_handle_t) {}
inline esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
inline esp_err_t nvs_get_blob(nvs_handle_t, const char* k, void* out, size_t* len) {
  auto it = simNvs().find(k);
  if (it == simNvs().end()) return ESP_ERR_NOT_FOUND;
  if (out) memcpy(out, it->second.data(), *len < it->second.size() ? *len : it->second.size());
  *len = it->second.size();
  return ESP_OK;
}
inline esp_err_t nvs_set_blob(nvs_handle_t, const char* k, const void* v, size_t len) {
  simNvs()[k] = std::string(static_cast<const char*>(v), len);
  return ESP_OK;
}
