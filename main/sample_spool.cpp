#include "sample_spool.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

#include "esp_log.h"
#include "esp_random.h"

namespace dsf_sample_spool {
namespace {

constexpr char TAG[] = "DSF-SPOOL";
constexpr size_t kFlashSectorSize = 4096;

uint16_t toUnsignedTenths(float value, float maximum) {
  const long scaled = std::lround(value * 10.0f);
  const long max_scaled = std::lround(maximum * 10.0f);
  return static_cast<uint16_t>(std::clamp(scaled, 0L, max_scaled));
}

int16_t toSignedTenths(float value, float minimum, float maximum) {
  const long scaled = std::lround(value * 10.0f);
  const long min_scaled = std::lround(minimum * 10.0f);
  const long max_scaled = std::lround(maximum * 10.0f);
  return static_cast<int16_t>(std::clamp(scaled, min_scaled, max_scaled));
}

bool sequenceLess(uint32_t left, uint32_t right) {
  return static_cast<int32_t>(left - right) < 0;
}

}  // namespace

bool SampleSpool::init(uint32_t max_pending) {
  partition_ = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "sample_queue");
  if (partition_ == nullptr || partition_->size < kFlashSectorSize ||
      partition_->size % kFlashSectorSize != 0 ||
      kFlashSectorSize % sizeof(DiskRecord) != 0) {
    ESP_LOGE(TAG, "Flash partition sample_queue missing or has invalid size");
    return false;
  }

  slot_count_ = partition_->size / sizeof(DiskRecord);
  slots_per_sector_ = kFlashSectorSize / sizeof(DiskRecord);
  max_pending_ = std::min(max_pending, slot_count_ - slots_per_sector_);
  if (max_pending_ == 0) {
    ESP_LOGE(TAG, "Offline queue limit is zero");
    return false;
  }

  bool found_newest = false;
  uint32_t newest_slot = 0;
  for (uint32_t slot = 0; slot < slot_count_; ++slot) {
    DiskRecord record{};
    if (!readRecord(slot, record)) return false;
    if (!isRecordValid(record)) continue;

    if (!found_newest || sequenceLess(last_sequence_, record.sequence)) {
      found_newest = true;
      last_sequence_ = record.sequence;
      newest_slot = slot;
    }
    if (record.state == kPendingState) {
      pending_.push_back({slot, record.sequence});
    }
  }

  if (found_newest) next_slot_ = (newest_slot + 1) % slot_count_;
  sortPending();
  pruneToLimit();
  ESP_LOGI(TAG, "Flash queue ready: %lu pending, max %lu",
           static_cast<unsigned long>(pending_.size()),
           static_cast<unsigned long>(max_pending_));
  return true;
}

bool SampleSpool::append(const SensorSample &sample, uint32_t sequence,
                         uint64_t recorded_at_seconds) {
  if (partition_ == nullptr || sequence == 0) return false;
  pruneToLimit();
  while (pending_.size() >= max_pending_) {
    ESP_LOGW(TAG, "Queue is full; dropping its oldest pending sample");
    if (!markAcknowledged(pending_.front().slot)) return false;
    pending_.erase(pending_.begin());
  }

  uint32_t slot = 0;
  if (!findWritableSlot(slot)) {
    ESP_LOGE(TAG, "No reclaimable flash sector; sample was not queued");
    return false;
  }

  DiskRecord record{};
  record.sequence = sequence;
  record.recorded_at_seconds = recorded_at_seconds;
  esp_fill_random(record.sample_id, sizeof(record.sample_id));
  record.sample_id[6] = (record.sample_id[6] & 0x0F) | 0x40;
  record.sample_id[8] = (record.sample_id[8] & 0x3F) | 0x80;
  record.moisture_percent_x10 =
      toUnsignedTenths(sample.moisture_percent, 100.0f);
  record.soil_temperature_c_x10 =
      toSignedTenths(sample.temperature_c, -40.0f, 125.0f);
  record.soil_ph_x10 =
      static_cast<uint8_t>(toUnsignedTenths(sample.ph, 14.0f));
  record.soil_ec_us_cm = sample.ec_us_cm;
  record.nitrogen_mg_kg = sample.nitrogen_mg_kg;
  record.phosphorus_mg_kg = sample.phosphorus_mg_kg;
  record.potassium_mg_kg = sample.potassium_mg_kg;
  record.fertility = sample.fertility;
  record.air_temperature_c_x10 =
      toSignedTenths(sample.air_temperature_c, -40.0f, 125.0f);
  record.air_humidity_percent_x10 =
      toUnsignedTenths(sample.air_humidity_percent, 100.0f);
  record.flags = (sample.has_fertility ? kHasFertilityFlag : 0) |
                 (sample.has_soil ? kHasSoilFlag : 0) |
                 (sample.has_air ? kHasAirFlag : 0);
  if (sample.has_branch_temperature &&
      !storeBranchTemperature(record, sample.branch_temperature_c)) {
    ESP_LOGE(TAG, "Branch temperature is outside the DS18B20 range");
    return false;
  }
  finalizeRecord(record);

  if (!writeRecord(slot, record)) return false;
  pending_.push_back({slot, sequence});
  sortPending();
  next_slot_ = (slot + 1) % slot_count_;
  last_sequence_ = sequence;
  return true;
}

bool SampleSpool::peekOldest(QueuedSample &sample) {
  if (pending_.empty()) return false;
  const PendingRef ref = pending_.front();
  DiskRecord record{};
  if (!readRecord(ref.slot, record) || !isRecordValid(record) ||
      record.state != kPendingState) {
    ESP_LOGE(TAG, "Oldest queued sample is corrupt");
    return false;
  }

  sample.sequence = record.sequence;
  sample.recorded_at_seconds = record.recorded_at_seconds;
  sample.has_soil = (record.flags & kHasSoilFlag) != 0;
  sample.moisture_percent =
      static_cast<float>(record.moisture_percent_x10) / 10.0f;
  sample.temperature_c =
      static_cast<float>(record.soil_temperature_c_x10) / 10.0f;
  sample.ph = static_cast<float>(record.soil_ph_x10) / 10.0f;
  sample.ec_us_cm = record.soil_ec_us_cm;
  sample.nitrogen_mg_kg = record.nitrogen_mg_kg;
  sample.phosphorus_mg_kg = record.phosphorus_mg_kg;
  sample.potassium_mg_kg = record.potassium_mg_kg;
  sample.fertility = record.fertility;
  sample.has_fertility = (record.flags & kHasFertilityFlag) != 0;
  sample.has_air = (record.flags & kHasAirFlag) != 0;
  sample.air_temperature_c =
      static_cast<float>(record.air_temperature_c_x10) / 10.0f;
  sample.air_humidity_percent =
      static_cast<float>(record.air_humidity_percent_x10) / 10.0f;
  sample.has_branch_temperature = hasBranchTemperature(record);
  sample.branch_temperature_c = sample.has_branch_temperature
      ? loadBranchTemperature(record)
      : 0;
  formatSampleId(record.sample_id, sample.id);
  return true;
}

bool SampleSpool::acknowledgeOldest(const char *sample_id) {
  if (pending_.empty() || sample_id == nullptr) return false;
  QueuedSample oldest;
  if (!peekOldest(oldest) || std::strcmp(oldest.id, sample_id) != 0) {
    ESP_LOGE(TAG, "Refusing to acknowledge a sample other than the queue head");
    return false;
  }
  if (!markAcknowledged(pending_.front().slot)) return false;
  pending_.erase(pending_.begin());
  return true;
}

uint32_t SampleSpool::pendingCount() const {
  return static_cast<uint32_t>(pending_.size());
}

uint32_t SampleSpool::lastSequence() const {
  return last_sequence_;
}

bool SampleSpool::readRecord(uint32_t slot, DiskRecord &record) const {
  if (partition_ == nullptr || slot >= slot_count_) return false;
  uint8_t bytes[sizeof(DiskRecord)] = {};
  if (esp_partition_read(partition_, slot * sizeof(DiskRecord), bytes,
                         sizeof(bytes)) != ESP_OK) {
    return false;
  }

  uint32_t magic = 0;
  std::memcpy(&magic, bytes, sizeof(magic));
  if (magic == kRecordMagic) {
    std::memcpy(&record, bytes, sizeof(record));
    return true;
  }
  if (magic != kRecordMagicV1) {
    std::memcpy(&record, bytes, sizeof(record));
    return true;
  }

  DiskRecordV1 legacy{};
  std::memcpy(&legacy, bytes, sizeof(legacy));
  if (!isRecordValidV1(legacy)) {
    std::memcpy(&record, bytes, sizeof(record));
    return true;
  }

  record = {};
  record.sequence = legacy.sequence;
  record.recorded_at_seconds = legacy.recorded_at_seconds;
  std::memcpy(record.sample_id, legacy.sample_id, sizeof(record.sample_id));
  record.moisture_percent_x10 =
      toUnsignedTenths(legacy.moisture_percent, 100.0f);
  record.soil_temperature_c_x10 =
      toSignedTenths(legacy.temperature_c, -40.0f, 125.0f);
  record.soil_ph_x10 =
      static_cast<uint8_t>(toUnsignedTenths(legacy.ph, 14.0f));
  record.soil_ec_us_cm = legacy.ec_us_cm;
  record.nitrogen_mg_kg = legacy.nitrogen_mg_kg;
  record.phosphorus_mg_kg = legacy.phosphorus_mg_kg;
  record.potassium_mg_kg = legacy.potassium_mg_kg;
  record.fertility = legacy.fertility;
  record.flags = (legacy.flags & 1) | kHasSoilFlag;
  record.state = legacy.state;
  finalizeRecord(record);
  record.state = legacy.state;
  return true;
}

bool SampleSpool::writeRecord(uint32_t slot, const DiskRecord &record) const {
  if (partition_ == nullptr || slot >= slot_count_) return false;
  return esp_partition_write(partition_, slot * sizeof(DiskRecord), &record,
                             sizeof(record)) == ESP_OK;
}

bool SampleSpool::markAcknowledged(uint32_t slot) {
  const uint32_t acknowledged = kAcknowledgedState;
  const size_t offset = slot * sizeof(DiskRecord) + offsetof(DiskRecord, state);
  const esp_err_t error = esp_partition_write(
      partition_, offset, &acknowledged, sizeof(acknowledged));
  if (error != ESP_OK) {
    ESP_LOGE(TAG, "Could not persist queue acknowledgement: %s",
             esp_err_to_name(error));
    return false;
  }
  return true;
}

bool SampleSpool::sectorHasPending(uint32_t sector_index) const {
  const uint32_t first_slot = sector_index * slots_per_sector_;
  const uint32_t end_slot = first_slot + slots_per_sector_;
  return std::any_of(pending_.begin(), pending_.end(),
                     [first_slot, end_slot](const PendingRef &ref) {
                       return ref.slot >= first_slot && ref.slot < end_slot;
                     });
}

bool SampleSpool::findWritableSlot(uint32_t &slot) {
  std::vector<bool> checked_sectors(
      partition_->size / kFlashSectorSize, false);
  for (uint32_t distance = 0; distance < slot_count_; ++distance) {
    const uint32_t candidate = (next_slot_ + distance) % slot_count_;
    const uint32_t sector_index = candidate / slots_per_sector_;

    DiskRecord record{};
    if (!readRecord(candidate, record)) return false;
    if (isErased(record)) {
      slot = candidate;
      return true;
    }

    if (!checked_sectors[sector_index]) {
      checked_sectors[sector_index] = true;
      if (!sectorHasPending(sector_index)) {
        const uint32_t sector_offset =
            sector_index * static_cast<uint32_t>(kFlashSectorSize);
        const esp_err_t erase_error =
            esp_partition_erase_range(partition_, sector_offset,
                                      kFlashSectorSize);
        if (erase_error == ESP_OK) {
          slot = sector_index * slots_per_sector_;
          return true;
        }
        ESP_LOGW(TAG, "Could not erase queue sector %lu: %s",
                 static_cast<unsigned long>(sector_index),
                 esp_err_to_name(erase_error));
      }
    }
  }
  return false;
}

void SampleSpool::sortPending() {
  std::sort(pending_.begin(), pending_.end(),
            [](const PendingRef &left, const PendingRef &right) {
              return sequenceLess(left.sequence, right.sequence);
            });
}

void SampleSpool::pruneToLimit() {
  while (pending_.size() > max_pending_) {
    if (!markAcknowledged(pending_.front().slot)) return;
    pending_.erase(pending_.begin());
  }
}

}  // namespace dsf_sample_spool
