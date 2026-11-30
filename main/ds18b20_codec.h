#pragma once

#include <cstddef>
#include <cstdint>

namespace dsf_ds18b20 {

inline uint8_t crc8(const uint8_t *data, size_t length) {
  uint8_t crc = 0;
  for (size_t index = 0; index < length; ++index) {
    uint8_t value = data[index];
    for (int bit = 0; bit < 8; ++bit) {
      const uint8_t mix = static_cast<uint8_t>((crc ^ value) & 0x01U);
      crc >>= 1;
      if (mix != 0) crc ^= 0x8CU;
      value >>= 1;
    }
  }
  return crc;
}

inline bool decode_scratchpad(const uint8_t scratchpad[9],
                              float &temperature_c) {
  if (scratchpad == nullptr || crc8(scratchpad, 8) != scratchpad[8]) {
    return false;
  }

  const uint16_t raw =
      static_cast<uint16_t>(scratchpad[0]) |
      (static_cast<uint16_t>(scratchpad[1]) << 8);
  const int32_t signed_raw =
      raw >= 0x8000U ? static_cast<int32_t>(raw) - 65536
                     : static_cast<int32_t>(raw);
  const float decoded = static_cast<float>(signed_raw) / 16.0f;
  if (decoded < -55.0f || decoded > 125.0f) return false;
  temperature_c = decoded;
  return true;
}

}  // namespace dsf_ds18b20
