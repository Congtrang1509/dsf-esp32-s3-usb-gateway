#include <cassert>
#include <cmath>
#include <cstdint>

#include "../main/sht40_protocol.h"

using namespace dsf_sht40;

static void writeWord(uint8_t *frame, size_t offset, uint16_t value) {
  frame[offset] = static_cast<uint8_t>(value >> 8);
  frame[offset + 1] = static_cast<uint8_t>(value & 0xFF);
  frame[offset + 2] = crc8(frame + offset, 2);
}

int main() {
  const uint8_t beef[] = {0xBE, 0xEF};
  assert(crc8(beef, sizeof(beef)) == 0x92);

  uint8_t response[6] = {};
  writeWord(response, 0, 26214);
  writeWord(response, 3, 29360);
  float temperature_c = 0;
  float humidity_percent = 0;
  assert(decodeMeasurement(response, temperature_c, humidity_percent));
  assert(std::fabs(temperature_c - 25.0f) < 0.01f);
  assert(std::fabs(humidity_percent - 50.0f) < 0.02f);

  response[2] ^= 0x01;
  assert(!decodeMeasurement(response, temperature_c, humidity_percent));

  writeWord(response, 0, 0);
  writeWord(response, 3, 0);
  assert(decodeMeasurement(response, temperature_c, humidity_percent));
  assert(humidity_percent == 0);

  writeWord(response, 3, 65535);
  assert(decodeMeasurement(response, temperature_c, humidity_percent));
  assert(humidity_percent == 100);
  return 0;
}
