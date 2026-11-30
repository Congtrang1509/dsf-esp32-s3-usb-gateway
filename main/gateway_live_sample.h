#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace dsf_gateway_live {

struct Sample {
  float temperature_c = 0;
  float moisture_percent = 0;
  uint16_t ec_us_cm = 0;
  float ph = 0;
  uint16_t nitrogen_mg_kg = 0;
  uint16_t phosphorus_mg_kg = 0;
  uint16_t potassium_mg_kg = 0;
  bool has_fertility = false;
  uint16_t fertility = 0;
  bool has_air = false;
  float air_temperature_c = 0;
  float air_humidity_percent = 0;
  bool has_branch_temperature = false;
  float branch_temperature_c = 0;
};

inline bool serialize(const Sample &sample, char *out, size_t capacity) {
  if (out == nullptr || capacity == 0) return false;

  char fertility_json[16] = "null";
  char air_temperature_json[16] = "null";
  char air_humidity_json[16] = "null";
  char branch_temperature_json[16] = "null";
  if (sample.has_fertility) {
    std::snprintf(fertility_json, sizeof(fertility_json), "%u",
                  static_cast<unsigned>(sample.fertility));
  }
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
      "{\"temperature\":%.1f,\"moisture\":%.1f,\"ec\":%u,\"ph\":%.1f,"
      "\"nitrogen\":%u,\"phosphorus\":%u,\"potassium\":%u,"
      "\"fertility\":%s,\"airTemperature\":%s,\"airHumidity\":%s,"
      "\"branchTemperature\":%s,"
      "\"sessionId\":\"gateway_live\"}",
      sample.temperature_c, sample.moisture_percent,
      static_cast<unsigned>(sample.ec_us_cm), sample.ph,
      static_cast<unsigned>(sample.nitrogen_mg_kg),
      static_cast<unsigned>(sample.phosphorus_mg_kg),
      static_cast<unsigned>(sample.potassium_mg_kg), fertility_json,
      air_temperature_json, air_humidity_json, branch_temperature_json);
  return length >= 0 && static_cast<size_t>(length) < capacity;
}

}  // namespace dsf_gateway_live
