#pragma once

#include <cstddef>
#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;
constexpr uint8_t ESP_PARTITION_TYPE_DATA = 1;
constexpr uint8_t ESP_PARTITION_SUBTYPE_ANY = 0xFF;

struct esp_partition_t {
  size_t size;
};

const esp_partition_t *esp_partition_find_first(
    uint8_t type, uint8_t subtype, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset,
                             void *destination, size_t size);
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset,
                              const void *source, size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t *partition,
                                    size_t offset, size_t size);
const char *esp_err_to_name(esp_err_t error);
