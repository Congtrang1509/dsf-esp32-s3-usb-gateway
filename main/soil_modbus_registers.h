#pragma once

#include <cstdint>

namespace dsf_soil_modbus {

struct EnvironmentReading {
  float temperature_c;
  float moisture_percent;
};

// The supported probe returns temperature first, then moisture.
inline EnvironmentReading decodeEnvironment(uint16_t temperature_raw,
                                            uint16_t moisture_raw) {
  return {
      static_cast<int16_t>(temperature_raw) / 10.0F,
      moisture_raw / 10.0F,
  };
}

}  // namespace dsf_soil_modbus
