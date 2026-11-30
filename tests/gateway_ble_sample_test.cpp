#include <cassert>
#include <cstring>

#include "../main/gateway_ble_sample.h"

int main() {
  dsf_gateway_ble::Sample sample{};
  sample.temperature_c = 26.3F;
  sample.moisture_percent = 84.0F;
  sample.ec_us_cm = 1152;
  sample.ph = 7.1F;
  sample.nitrogen_mg_kg = 377;
  sample.phosphorus_mg_kg = 255;
  sample.potassium_mg_kg = 460;
  sample.fertility = 938;
  sample.has_air = true;
  sample.air_temperature_c = 28.4F;
  sample.air_humidity_percent = 73.2F;
  sample.has_branch_temperature = true;
  sample.branch_temperature_c = 27.56F;

  char body[256];
  assert(dsf_gateway_ble::serialize(sample, body, sizeof(body)));
  assert(std::strstr(body, "\"temperature\":26.3") != nullptr);
  assert(std::strstr(body, "\"moisture\":84.0") != nullptr);
  assert(std::strstr(body, "\"airTemperature\":28.4") != nullptr);
  assert(std::strstr(body, "\"airHumidity\":73.2") != nullptr);
  assert(std::strstr(body, "\"branchTemperature\":27.56") != nullptr);

  sample.has_air = false;
  sample.has_branch_temperature = false;
  assert(dsf_gateway_ble::serialize(sample, body, sizeof(body)));
  assert(std::strstr(body, "\"airTemperature\":null") != nullptr);
  assert(std::strstr(body, "\"airHumidity\":null") != nullptr);
  assert(std::strstr(body, "\"branchTemperature\":null") != nullptr);

  char too_small[8];
  assert(!dsf_gateway_ble::serialize(sample, too_small, sizeof(too_small)));
  return 0;
}
