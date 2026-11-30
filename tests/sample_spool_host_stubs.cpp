#include <algorithm>
#include <array>
#include <cstring>

#include "esp_partition.h"
#include "esp_random.h"
#include "sample_spool_host_test.h"

namespace {

constexpr size_t kSectorSize = 4096;
constexpr size_t kSectorCount = 3;
std::array<uint8_t, kSectorSize * kSectorCount> flash;
const esp_partition_t partition{kSectorSize * kSectorCount};
uint8_t next_random_byte = 0;
bool initialized = false;

void initialize_flash() {
  if (initialized) return;
  flash.fill(0xFF);
  initialized = true;
}

}  // namespace

void hostResetFlash() {
  flash.fill(0xFF);
  next_random_byte = 0;
  initialized = true;
}

void hostWriteFlash(size_t offset, const void *data, size_t size) {
  initialize_flash();
  if (offset + size > flash.size()) return;
  std::memcpy(flash.data() + offset, data, size);
}

const esp_partition_t *esp_partition_find_first(
    uint8_t, uint8_t, const char *label) {
  initialize_flash();
  return label && std::strcmp(label, "sample_queue") == 0 ? &partition : nullptr;
}

esp_err_t esp_partition_read(const esp_partition_t *part, size_t offset,
                             void *destination, size_t size) {
  initialize_flash();
  if (part != &partition || offset + size > flash.size()) return ESP_FAIL;
  std::memcpy(destination, flash.data() + offset, size);
  return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t *part, size_t offset,
                              const void *source, size_t size) {
  initialize_flash();
  if (part != &partition || offset + size > flash.size() ||
      offset % 4 != 0 || size % 4 != 0) {
    return ESP_FAIL;
  }
  const auto *bytes = static_cast<const uint8_t *>(source);
  for (size_t i = 0; i < size; ++i) {
    if ((flash[offset + i] & bytes[i]) != bytes[i]) return ESP_FAIL;
  }
  for (size_t i = 0; i < size; ++i) flash[offset + i] &= bytes[i];
  return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *part,
                                    size_t offset, size_t size) {
  initialize_flash();
  if (part != &partition || offset + size > flash.size() ||
      offset % kSectorSize != 0 || size % kSectorSize != 0) {
    return ESP_FAIL;
  }
  std::fill(flash.begin() + offset, flash.begin() + offset + size, 0xFF);
  return ESP_OK;
}

const char *esp_err_to_name(esp_err_t error) {
  return error == ESP_OK ? "ESP_OK" : "ESP_FAIL";
}

void esp_fill_random(void *destination, size_t size) {
  auto *bytes = static_cast<uint8_t *>(destination);
  for (size_t i = 0; i < size; ++i) bytes[i] = next_random_byte++;
}
