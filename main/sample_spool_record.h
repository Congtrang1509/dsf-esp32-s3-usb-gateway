#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace dsf_sample_spool {

constexpr uint32_t kRecordMagicV1 = 0x44534651;  // "DSFQ"
constexpr uint32_t kRecordMagic = 0x44534632;    // "DSF2"
constexpr uint32_t kPendingState = 0xFFFFFFFF;
constexpr uint32_t kAcknowledgedState = 0xFFFFFFFE;

#pragma pack(push, 1)
struct DiskRecordV1 {
  uint32_t magic;
  uint32_t sequence;
  uint64_t recorded_at_seconds;
  uint8_t sample_id[16];
  float moisture_percent;
  float temperature_c;
  float ph;
  uint16_t ec_us_cm;
  uint16_t nitrogen_mg_kg;
  uint16_t phosphorus_mg_kg;
  uint16_t potassium_mg_kg;
  uint16_t fertility;
  uint8_t flags;
  uint8_t reserved;
  uint32_t crc;
  uint32_t state;
};

struct DiskRecord {
  uint32_t magic;
  uint32_t sequence;
  uint64_t recorded_at_seconds;
  uint8_t sample_id[16];
  uint16_t moisture_percent_x10;
  int16_t soil_temperature_c_x10;
  uint8_t soil_ph_x10;
  uint16_t soil_ec_us_cm;
  uint16_t nitrogen_mg_kg;
  uint16_t phosphorus_mg_kg;
  uint16_t potassium_mg_kg;
  uint16_t fertility;
  int16_t air_temperature_c_x10;
  uint16_t air_humidity_percent_x10;
  uint8_t flags;
  uint8_t reserved[4];
  uint32_t crc;
  uint32_t state;
};
#pragma pack(pop)

static_assert(sizeof(DiskRecordV1) == 64,
              "legacy sample spool records must stay 64 bytes");
static_assert(sizeof(DiskRecord) == 64, "sample spool records must stay 64 bytes");
static_assert(offsetof(DiskRecord, state) % 4 == 0,
              "flash state updates must be word-aligned");
static_assert(offsetof(DiskRecord, crc) == offsetof(DiskRecordV1, crc),
              "sample spool versions must keep the CRC offset");
static_assert(offsetof(DiskRecord, state) == offsetof(DiskRecordV1, state),
              "sample spool versions must keep the state offset");

inline uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = 0xFFFFFFFF;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
  }
  return ~crc;
}

inline void finalizeRecord(DiskRecord &record) {
  record.magic = kRecordMagic;
  record.state = kPendingState;
  record.crc = crc32(reinterpret_cast<const uint8_t *>(&record),
                     offsetof(DiskRecord, crc));
}

inline void finalizeRecordV1(DiskRecordV1 &record) {
  record.magic = kRecordMagicV1;
  record.state = kPendingState;
  record.crc = crc32(reinterpret_cast<const uint8_t *>(&record),
                     offsetof(DiskRecordV1, crc));
}

inline bool isRecordValid(const DiskRecord &record) {
  return record.magic == kRecordMagic &&
         (record.state == kPendingState ||
          record.state == kAcknowledgedState) &&
         record.crc == crc32(reinterpret_cast<const uint8_t *>(&record),
                             offsetof(DiskRecord, crc));
}

inline bool isRecordValidV1(const DiskRecordV1 &record) {
  return record.magic == kRecordMagicV1 &&
         (record.state == kPendingState ||
          record.state == kAcknowledgedState) &&
         record.crc == crc32(reinterpret_cast<const uint8_t *>(&record),
                             offsetof(DiskRecordV1, crc));
}

inline bool isErased(const DiskRecord &record) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(&record);
  for (size_t i = 0; i < sizeof(record); ++i) {
    if (bytes[i] != 0xFF) return false;
  }
  return true;
}

inline void formatSampleId(const uint8_t id[16], char out[37]) {
  std::snprintf(
      out, 37,
      "%02x%02x%02x%02x-%02x%02x-4%01x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      id[0], id[1], id[2], id[3], id[4], id[5], id[6] & 0x0F,
      id[7], (id[8] & 0x3F) | 0x80, id[9], id[10], id[11], id[12], id[13],
      id[14], id[15]);
}

}  // namespace dsf_sample_spool
