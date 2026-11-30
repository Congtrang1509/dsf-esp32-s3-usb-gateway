#include <cassert>
#include <cmath>
#include <cstdint>

#include "../main/ds18b20_codec.h"

int main() {
  uint8_t positive[9] = {
      0x50, 0x05, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x00,
  };
  positive[8] = dsf_ds18b20::crc8(positive, 8);
  float temperature = 0;
  assert(dsf_ds18b20::decode_scratchpad(positive, temperature));
  assert(std::fabs(temperature - 85.0f) < 0.01f);

  uint8_t negative[9] = {
      0x60, 0xFF, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x00,
  };
  negative[8] = dsf_ds18b20::crc8(negative, 8);
  assert(dsf_ds18b20::decode_scratchpad(negative, temperature));
  assert(std::fabs(temperature + 10.0f) < 0.01f);

  positive[8] ^= 0x01;
  assert(!dsf_ds18b20::decode_scratchpad(positive, temperature));
  return 0;
}
