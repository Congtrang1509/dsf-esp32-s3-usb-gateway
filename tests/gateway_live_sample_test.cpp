#include <cassert>
#include <cstring>

#include "../main/gateway_live_sample.h"

using dsf_gateway_live::Sample;

int main() {
  Sample sample{};
  sample.temperature_c = 25.2F;
  sample.moisture_percent = 54.7F;
  sample.ec_us_cm = 900;
  sample.ph = 6.9F;
  sample.nitrogen_mg_kg = 321;
  sample.phosphorus_mg_kg = 216;
  sample.potassium_mg_kg = 392;
  sample.has_fertility = true;
  sample.fertility = 68;
  sample.has_air = true;
  sample.air_temperature_c = 27.4F;
  sample.air_humidity_percent = 81.2F;
  sample.has_branch_temperature = true;
  sample.branch_temperature_c = 29.12F;

  char body[256];
  assert(dsf_gateway_live::serialize(sample, body, sizeof(body)));
  assert(std::strstr(body, "\"temperature\":25.2") != nullptr);
  assert(std::strstr(body, "\"moisture\":54.7") != nullptr);
  assert(std::strstr(body, "\"ec\":900") != nullptr);
  assert(std::strstr(body, "\"fertility\":68") != nullptr);
  assert(std::strstr(body, "\"airTemperature\":27.4") != nullptr);
  assert(std::strstr(body, "\"airHumidity\":81.2") != nullptr);
  assert(std::strstr(body, "\"branchTemperature\":29.12") != nullptr);
  assert(std::strstr(body, "\"sessionId\":\"gateway_live\"") != nullptr);

  sample.has_fertility = false;
  sample.has_air = false;
  sample.has_branch_temperature = false;
  assert(dsf_gateway_live::serialize(sample, body, sizeof(body)));
  assert(std::strstr(body, "\"fertility\":null") != nullptr);
  assert(std::strstr(body, "\"airTemperature\":null") != nullptr);
  assert(std::strstr(body, "\"airHumidity\":null") != nullptr);
  assert(std::strstr(body, "\"branchTemperature\":null") != nullptr);

  char too_small[8];
  assert(!dsf_gateway_live::serialize(sample, too_small, sizeof(too_small)));
  assert(!dsf_gateway_live::serialize(sample, nullptr, sizeof(body)));
  assert(!dsf_gateway_live::serialize(sample, body, 0));
  return 0;
}
