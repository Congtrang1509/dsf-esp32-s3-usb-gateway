#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace dsf_sht40 {

inline uint8_t crc8(const uint8_t *data, size_t length) {
  uint8_t crc = 0xFF;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x31)
                         : static_cast<uint8_t>(crc << 1);
    }
  }
  return crc;
}

inline bool decodeMeasurement(const uint8_t response[6],
                              float &temperature_c,
                              float &humidity_percent) {
  if (response == nullptr || crc8(response, 2) != response[2] ||
      crc8(response + 3, 2) != response[5]) {
    return false;
  }

  const uint16_t temperature_ticks =
      (static_cast<uint16_t>(response[0]) << 8) | response[1];
  const uint16_t humidity_ticks =
      (static_cast<uint16_t>(response[3]) << 8) | response[4];
  temperature_c =
      -45.0f + 175.0f * static_cast<float>(temperature_ticks) / 65535.0f;
  humidity_percent = std::clamp(
      -6.0f + 125.0f * static_cast<float>(humidity_ticks) / 65535.0f,
      0.0f, 100.0f);
  return true;
}

}  // namespace dsf_sht40
