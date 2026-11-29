#include <cassert>
#include <cstring>

#include "../main/sample_spool.h"

using namespace dsf_sample_spool;

static SensorSample sample(float moisture) {
  SensorSample value;
  value.moisture_percent = moisture;
  value.temperature_c = 26.5F;
  value.ph = 6.8F;
  value.ec_us_cm = 930;
  value.nitrogen_mg_kg = 321;
  value.phosphorus_mg_kg = 216;
  value.potassium_mg_kg = 392;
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

  assert(afterRestart.append(sample(53), 4, 1'800'000'900));
  assert(afterRestart.pendingCount() == 3);
  assert(afterRestart.append(sample(54), 5, 1'800'001'200));
  assert(afterRestart.pendingCount() == 3);

  QueuedSample retained_oldest;
  assert(afterRestart.peekOldest(retained_oldest));
  assert(retained_oldest.sequence == 3);
  return 0;
}
