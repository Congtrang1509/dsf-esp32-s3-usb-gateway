#pragma once

#include <cstddef>
#include <cstdio>

namespace dsf_gateway_ble {

struct Sample {
  float temperature_c = 0;
  float moisture_percent = 0;
  unsigned ec_us_cm = 0;
  float ph = 0;
  unsigned nitrogen_mg_kg = 0;
  unsigned phosphorus_mg_kg = 0;
  unsigned potassium_mg_kg = 0;
  unsigned fertility = 0;
  bool has_air = false;
  float air_temperature_c = 0;
  float air_humidity_percent = 0;
  bool has_branch_temperature = false;
  float branch_temperature_c = 0;
};

inline bool serialize(const Sample &sample, char *out, size_t capacity) {
  if (out == nullptr || capacity == 0) return false;

  char air_temperature_json[16] = "null";
  char air_humidity_json[16] = "null";
  char branch_temperature_json[16] = "null";
  if (sample.has_air) {
    std::snprintf(air_temperature_json, sizeof(air_temperature_json), "%.1f",
                  sample.air_temperature_c);
    std::snprintf(air_humidity_json, sizeof(air_humidity_json), "%.1f",
                  sample.air_humidity_percent);
  }
  if (sample.has_branch_temperature) {
    std::snprintf(branch_temperature_json, sizeof(branch_temperature_json),
                  "%.2f", sample.branch_temperature_c);
  }

  const int length = std::snprintf(
      out, capacity,
      "{\"temperature\":%.1f,\"moisture\":%.1f,\"ec\":%u,"
      "\"ph\":%.1f,\"nitrogen\":%u,\"phosphorus\":%u,"
      "\"potassium\":%u,\"fertility\":%u,\"airTemperature\":%s,"
      "\"airHumidity\":%s,\"branchTemperature\":%s}\n",
      sample.temperature_c, sample.moisture_percent, sample.ec_us_cm,
      sample.ph, sample.nitrogen_mg_kg, sample.phosphorus_mg_kg,
      sample.potassium_mg_kg, sample.fertility, air_temperature_json,
      air_humidity_json, branch_temperature_json);
  return length >= 0 && static_cast<size_t>(length) < capacity;
}

}  // namespace dsf_gateway_ble
