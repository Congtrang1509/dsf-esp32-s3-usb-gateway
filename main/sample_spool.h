#pragma once

#include <cstdint>
#include <vector>

#include "esp_partition.h"
#include "sample_spool_record.h"

namespace dsf_sample_spool {

struct SensorSample {
  bool has_soil = false;
  float moisture_percent = 0;
  float temperature_c = 0;
  float ph = 0;
  uint16_t ec_us_cm = 0;
  uint16_t nitrogen_mg_kg = 0;
  uint16_t phosphorus_mg_kg = 0;
  uint16_t potassium_mg_kg = 0;
  uint16_t fertility = 0;
  bool has_fertility = false;
  bool has_air = false;
  float air_temperature_c = 0;
  float air_humidity_percent = 0;
  bool has_branch_temperature = false;
  float branch_temperature_c = 0;
};

struct QueuedSample : SensorSample {
  char id[37] = {};
  uint32_t sequence = 0;
  uint64_t recorded_at_seconds = 0;
};

class SampleSpool {
 public:
  bool init(uint32_t max_pending);
  bool append(const SensorSample &sample, uint32_t sequence,
              uint64_t recorded_at_seconds);
  bool peekOldest(QueuedSample &sample);
  bool acknowledgeOldest(const char *sample_id);
  uint32_t pendingCount() const;
  uint32_t lastSequence() const;

 private:
  struct PendingRef {
    uint32_t slot;
    uint32_t sequence;
  };

  bool readRecord(uint32_t slot, DiskRecord &record) const;
  bool writeRecord(uint32_t slot, const DiskRecord &record) const;
  bool markAcknowledged(uint32_t slot);
  bool findWritableSlot(uint32_t &slot);
  bool sectorHasPending(uint32_t sector_index) const;
  void sortPending();
  void pruneToLimit();

  const esp_partition_t *partition_ = nullptr;
  uint32_t slot_count_ = 0;
  uint32_t slots_per_sector_ = 0;
  uint32_t max_pending_ = 0;
  uint32_t last_sequence_ = 0;
  uint32_t next_slot_ = 0;
  std::vector<PendingRef> pending_;
};

}  // namespace dsf_sample_spool
