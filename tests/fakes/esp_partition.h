#pragma once

#include <cstddef>

using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
inline constexpr int ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_DATA_SPIFFS = 0x82;
struct esp_partition_t { size_t size; };
inline const esp_partition_t* esp_partition_find_first(int, int, const char*) { return nullptr; }
inline esp_err_t esp_partition_read(const esp_partition_t*, size_t, void*, size_t) { return -1; }
