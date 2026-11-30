#include <cassert>
#include <cstring>

#include "../main/sample_spool_record.h"

using namespace dsf_sample_spool;

int main() {
  DiskRecord record{};
  record.sequence = 42;
  record.recorded_at_seconds = 1'800'000'000;
  record.moisture_percent_x10 = 525;
  record.soil_temperature_c_x10 = 268;
  record.soil_ph_x10 = 68;
  record.soil_ec_us_cm = 930;
  record.air_temperature_c_x10 = 265;
  record.air_humidity_percent_x10 = 547;
  record.flags = 7;
  assert(storeBranchTemperature(record, 29.12F));
  for (uint8_t i = 0; i < sizeof(record.sample_id); ++i) {
    record.sample_id[i] = i;
  }

  finalizeRecord(record);
  assert(isRecordValid(record));
  assert(hasBranchTemperature(record));
  assert(loadBranchTemperature(record) == 29.12F);
  assert(record.state == kPendingState);

  record.state = kAcknowledgedState;
  assert(isRecordValid(record));

  record.soil_temperature_c_x10 += 10;
  assert(!isRecordValid(record));

  DiskRecord invalid_branch{};
  assert(!storeBranchTemperature(invalid_branch, 130.0F));
  assert(!hasBranchTemperature(invalid_branch));

  DiskRecord negative_branch{};
  assert(storeBranchTemperature(negative_branch, -10.25F));
  assert(loadBranchTemperature(negative_branch) == -10.25F);

  DiskRecordV1 legacy{};
  legacy.sequence = 41;
  legacy.recorded_at_seconds = 1'799'999'700;
  legacy.moisture_percent = 52.5F;
  legacy.temperature_c = 26.7F;
  legacy.ph = 6.8F;
  legacy.ec_us_cm = 930;
  legacy.flags = 1;
  finalizeRecordV1(legacy);
  assert(isRecordValidV1(legacy));
  legacy.state = kAcknowledgedState;
  assert(isRecordValidV1(legacy));

  DiskRecord blank;
  std::memset(&blank, 0xFF, sizeof(blank));
  assert(isErased(blank));

  char formatted_id[37] = {};
  formatSampleId(record.sample_id, formatted_id);
  assert(std::strlen(formatted_id) == 36);
  assert(formatted_id[14] == '4');
  assert(formatted_id[19] == '8');
  return 0;
}
