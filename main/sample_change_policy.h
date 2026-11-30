#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dsf_sample_change {

struct Snapshot {
  bool has_soil = false;
  float moisture_percent = 0;
  float temperature_c = 0;
  uint16_t ec_us_cm = 0;
  float ph = 0;
  uint16_t nitrogen_mg_kg = 0;
  uint16_t phosphorus_mg_kg = 0;
  uint16_t potassium_mg_kg = 0;
  bool has_air = false;
  float air_temperature_c = 0;
  float air_humidity_percent = 0;
  bool has_branch_temperature = false;
  float branch_temperature_c = 0;
};

constexpr uint8_t kRequiredStableReadings = 3;
constexpr float kMoistureChangePercent = 2.0f;
constexpr float kTemperatureChangeC = 0.5f;
constexpr float kPhChange = 0.2f;
constexpr uint16_t kEcChangeUsCm = 50;
constexpr float kAirHumidityChangePercent = 3.0f;
constexpr float kBranchTemperatureChangeC = 0.5f;
constexpr uint16_t kNutrientMinimumChangeMgKg = 20;
constexpr uint16_t kNutrientChangePercent = 10;

inline bool nutrientChanged(uint16_t previous, uint16_t current) {
  const uint16_t difference = previous > current
      ? previous - current
      : current - previous;
  const uint16_t reference = std::max(previous, current);
  const uint16_t relative_threshold = static_cast<uint16_t>(
      (static_cast<uint32_t>(reference) * kNutrientChangePercent + 99) / 100);
  const uint16_t threshold =
      std::max(kNutrientMinimumChangeMgKg, relative_threshold);
  return difference >= threshold;
}

inline bool materiallyChanged(const Snapshot &previous,
                              const Snapshot &current) {
  if (previous.has_soil != current.has_soil ||
      previous.has_air != current.has_air ||
      previous.has_branch_temperature != current.has_branch_temperature) {
    return true;
  }

  const bool soil_changed = current.has_soil &&
      (std::fabs(current.moisture_percent - previous.moisture_percent) >=
           kMoistureChangePercent ||
       std::fabs(current.temperature_c - previous.temperature_c) >=
           kTemperatureChangeC ||
       std::fabs(current.ph - previous.ph) >= kPhChange ||
       (current.ec_us_cm > previous.ec_us_cm
            ? current.ec_us_cm - previous.ec_us_cm
            : previous.ec_us_cm - current.ec_us_cm) >= kEcChangeUsCm ||
       nutrientChanged(previous.nitrogen_mg_kg, current.nitrogen_mg_kg) ||
       nutrientChanged(previous.phosphorus_mg_kg,
                       current.phosphorus_mg_kg) ||
       nutrientChanged(previous.potassium_mg_kg,
                       current.potassium_mg_kg));
  const bool air_changed = current.has_air &&
      (std::fabs(current.air_temperature_c - previous.air_temperature_c) >=
           kTemperatureChangeC ||
       std::fabs(current.air_humidity_percent -
                 previous.air_humidity_percent) >=
           kAirHumidityChangePercent);
  const bool branch_temperature_changed =
      current.has_branch_temperature &&
      std::fabs(current.branch_temperature_c -
                previous.branch_temperature_c) >= kBranchTemperatureChangeC;
  return soil_changed || air_changed || branch_temperature_changed;
}

class SampleChangePolicy {
 public:
  bool observe(const Snapshot &current) {
    if (!has_baseline_) return true;
    if (!materiallyChanged(baseline_, current)) {
      stable_readings_ = 0;
      return false;
    }
    if (stable_readings_ < kRequiredStableReadings) ++stable_readings_;
    return stable_readings_ >= kRequiredStableReadings;
  }

  void markStored(const Snapshot &stored) {
    baseline_ = stored;
    has_baseline_ = true;
    stable_readings_ = 0;
  }

 private:
  Snapshot baseline_{};
  uint8_t stable_readings_ = 0;
  bool has_baseline_ = false;
};

}  // namespace dsf_sample_change
