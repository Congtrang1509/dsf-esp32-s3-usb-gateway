#include <cassert>
#include <cstdint>

#include "../main/sample_change_policy.h"

using dsf_sample_change::SampleChangePolicy;
using dsf_sample_change::Snapshot;

Snapshot baseline() {
  Snapshot value{};
  value.has_soil = true;
  value.moisture_percent = 50.0f;
  value.temperature_c = 25.0f;
  value.ec_us_cm = 500;
  value.ph = 6.5f;
  value.nitrogen_mg_kg = 200;
  value.phosphorus_mg_kg = 100;
  value.potassium_mg_kg = 300;
  return value;
}

int main() {
  SampleChangePolicy policy;
  Snapshot stored = baseline();
  assert(policy.observe(stored));
  policy.markStored(stored);

  Snapshot sensor_noise = stored;
  sensor_noise.moisture_percent += 0.5f;
  sensor_noise.temperature_c += 0.1f;
  sensor_noise.ec_us_cm += 10;
  sensor_noise.ph += 0.1f;
  assert(!policy.observe(sensor_noise));

  Snapshot changed = stored;
  changed.moisture_percent += 2.1f;
  assert(!policy.observe(changed));
  assert(!policy.observe(changed));
  assert(policy.observe(changed));

  policy.markStored(changed);
  assert(!policy.observe(changed));

  Snapshot nutrient_change = changed;
  nutrient_change.nitrogen_mg_kg += 25;
  assert(!policy.observe(nutrient_change));
  assert(!policy.observe(nutrient_change));
  assert(policy.observe(nutrient_change));
  policy.markStored(nutrient_change);

  Snapshot temporary_spike = nutrient_change;
  temporary_spike.temperature_c += 1.0f;
  assert(!policy.observe(temporary_spike));
  assert(!policy.observe(nutrient_change));
  assert(!policy.observe(nutrient_change));
  assert(!policy.observe(temporary_spike));
  assert(!policy.observe(temporary_spike));
  assert(policy.observe(temporary_spike));
  policy.markStored(temporary_spike);

  Snapshot canopy = temporary_spike;
  canopy.has_air = true;
  canopy.air_temperature_c = 26.0f;
  canopy.air_humidity_percent = 80.0f;
  assert(!policy.observe(canopy));
  assert(!policy.observe(canopy));
  assert(policy.observe(canopy));
  policy.markStored(canopy);

  Snapshot humidity_change = canopy;
  humidity_change.air_humidity_percent += 3.1f;
  assert(!policy.observe(humidity_change));
  assert(!policy.observe(humidity_change));
  assert(policy.observe(humidity_change));

  SampleChangePolicy air_only_policy;
  Snapshot air_only{};
  air_only.has_air = true;
  air_only.air_temperature_c = 27.0f;
  air_only.air_humidity_percent = 76.0f;
  assert(air_only_policy.observe(air_only));
  air_only_policy.markStored(air_only);
  air_only.air_temperature_c += 0.6f;
  assert(!air_only_policy.observe(air_only));
  assert(!air_only_policy.observe(air_only));
  assert(air_only_policy.observe(air_only));

  SampleChangePolicy branch_policy;
  Snapshot branch{};
  branch.has_branch_temperature = true;
  branch.branch_temperature_c = 27.0f;
  assert(branch_policy.observe(branch));
  branch_policy.markStored(branch);
  branch.branch_temperature_c += 0.6f;
  assert(!branch_policy.observe(branch));
  assert(!branch_policy.observe(branch));
  assert(branch_policy.observe(branch));
  return 0;
}
