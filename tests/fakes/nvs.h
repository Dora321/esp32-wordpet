#pragma once

#include "Preferences.h"
#include "esp_partition.h"

using nvs_handle_t = int;
inline constexpr int NVS_READONLY = 0;
inline constexpr esp_err_t ESP_ERR_NVS_NOT_FOUND = 1;
inline esp_err_t nvs_open(const char* name, int, nvs_handle_t* handle) {
  *handle = 0;
  return Preferences::namespaces.count(name) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline void nvs_close(nvs_handle_t) {}
