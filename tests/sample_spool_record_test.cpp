#include <cassert>
#include <cstring>

#include "../main/sample_spool_record.h"

using namespace dsf_sample_spool;

int main() {
  DiskRecord record{};
  record.sequence = 42;
  record.recorded_at_seconds = 1'800'000'000;
  record.moisture_percent = 52.5F;
  record.temperature_c = 26.75F;
  record.ph = 6.8F;
  record.ec_us_cm = 930;
  record.flags = 1;
  for (uint8_t i = 0; i < sizeof(record.sample_id); ++i) {
    record.sample_id[i] = i;
  }

  finalizeRecord(record);
  assert(isRecordValid(record));
  assert(record.state == kPendingState);

  record.state = kAcknowledgedState;
  assert(isRecordValid(record));

  record.temperature_c += 1.0F;
  assert(!isRecordValid(record));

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
