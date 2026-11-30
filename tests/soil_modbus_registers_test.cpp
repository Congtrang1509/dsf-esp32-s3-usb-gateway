#include <cassert>
#include <cmath>

#include "soil_modbus_registers.h"

int main() {
  const auto measured = dsf_soil_modbus::decodeEnvironment(263, 840);
  assert(std::fabs(measured.temperature_c - 26.3F) < 0.01F);
  assert(std::fabs(measured.moisture_percent - 84.0F) < 0.01F);

  const uint16_t negative_temperature =
      static_cast<uint16_t>(static_cast<int16_t>(-125));
  const auto cold = dsf_soil_modbus::decodeEnvironment(
      negative_temperature, 420);
  assert(std::fabs(cold.temperature_c - (-12.5F)) < 0.01F);
  assert(std::fabs(cold.moisture_percent - 42.0F) < 0.01F);
  return 0;
}
