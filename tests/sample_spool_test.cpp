#include <cassert>
#include <cmath>
#include <cstring>

#include "../main/sample_spool.h"
#include "sample_spool_host_test.h"

using namespace dsf_sample_spool;

static SensorSample sample(float moisture) {
  SensorSample value;
  value.has_soil = true;
  value.moisture_percent = moisture;
  value.temperature_c = 26.5F;
  value.ph = 6.8F;
  value.ec_us_cm = 930;
  value.nitrogen_mg_kg = 321;
  value.phosphorus_mg_kg = 216;
  value.potassium_mg_kg = 392;
  value.has_air = true;
  value.air_temperature_c = 28.2F;
  value.air_humidity_percent = 70.4F;
  value.has_branch_temperature = true;
  value.branch_temperature_c = 29.12F;
  return value;
}

int main() {
  SampleSpool spool;
  assert(spool.init(3));
  assert(spool.pendingCount() == 0);

  assert(spool.append(sample(50), 1, 1'800'000'000));
  assert(spool.append(sample(51), 2, 1'800'000'300));
  assert(spool.append(sample(52), 3, 1'800'000'600));
  assert(spool.pendingCount() == 3);

  QueuedSample first;
  assert(spool.peekOldest(first));
  assert(first.sequence == 1);
  assert(first.moisture_percent == 50);
  assert(first.has_soil);
  assert(first.has_air);
  assert(std::fabs(first.air_temperature_c - 28.2F) < 0.01F);
  assert(std::fabs(first.air_humidity_percent - 70.4F) < 0.01F);
  assert(first.has_branch_temperature);
  assert(std::fabs(first.branch_temperature_c - 29.12F) < 0.01F);
  assert(first.recorded_at_seconds == 1'800'000'000);
  assert(std::strlen(first.id) == 36);

  assert(spool.acknowledgeOldest(first.id));
  assert(spool.pendingCount() == 2);

  SampleSpool afterRestart;
  assert(afterRestart.init(3));
  assert(afterRestart.pendingCount() == 2);
  QueuedSample second;
  assert(afterRestart.peekOldest(second));
  assert(second.sequence == 2);
  assert(second.moisture_percent == 51);
  assert(second.has_branch_temperature);
  assert(std::fabs(second.branch_temperature_c - 29.12F) < 0.01F);

  assert(afterRestart.append(sample(53), 4, 1'800'000'900));
  assert(afterRestart.pendingCount() == 3);
  assert(afterRestart.append(sample(54), 5, 1'800'001'200));
  assert(afterRestart.pendingCount() == 3);

  QueuedSample retained_oldest;
  assert(afterRestart.peekOldest(retained_oldest));
  assert(retained_oldest.sequence == 3);

  hostResetFlash();
  DiskRecordV1 legacy{};
  legacy.sequence = 77;
  legacy.recorded_at_seconds = 1'800'001'500;
  legacy.moisture_percent = 61.4F;
  legacy.temperature_c = 24.8F;
  legacy.ph = 6.7F;
  legacy.ec_us_cm = 820;
  legacy.nitrogen_mg_kg = 250;
  legacy.phosphorus_mg_kg = 180;
  legacy.potassium_mg_kg = 360;
  legacy.fertility = 74;
  legacy.flags = 1;
  for (uint8_t i = 0; i < sizeof(legacy.sample_id); ++i) {
    legacy.sample_id[i] = static_cast<uint8_t>(i + 20);
  }
  finalizeRecordV1(legacy);
  hostWriteFlash(0, &legacy, sizeof(legacy));

  SampleSpool migrated;
  assert(migrated.init(10));
  assert(migrated.pendingCount() == 1);
  QueuedSample migrated_sample;
  assert(migrated.peekOldest(migrated_sample));
  assert(migrated_sample.sequence == 77);
  assert(migrated_sample.has_soil);
  assert(!migrated_sample.has_air);
  assert(!migrated_sample.has_branch_temperature);
  assert(std::fabs(migrated_sample.moisture_percent - 61.4F) < 0.01F);
  assert(std::fabs(migrated_sample.temperature_c - 24.8F) < 0.01F);
  assert(migrated_sample.has_fertility);
  assert(migrated_sample.recorded_at_seconds == 1'800'001'500);
  assert(migrated.acknowledgeOldest(migrated_sample.id));

  hostResetFlash();
  SampleSpool airOnlySpool;
  assert(airOnlySpool.init(10));
  SensorSample airOnly;
  airOnly.has_air = true;
  airOnly.air_temperature_c = 27.6F;
  airOnly.air_humidity_percent = 83.2F;
  assert(airOnlySpool.append(airOnly, 1, 1'800'001'800));
  QueuedSample airOnlyQueued;
  assert(airOnlySpool.peekOldest(airOnlyQueued));
  assert(!airOnlyQueued.has_soil);
  assert(airOnlyQueued.has_air);
  assert(!airOnlyQueued.has_branch_temperature);
  assert(std::fabs(airOnlyQueued.air_temperature_c - 27.6F) < 0.01F);
  assert(std::fabs(airOnlyQueued.air_humidity_percent - 83.2F) < 0.01F);
  return 0;
}
