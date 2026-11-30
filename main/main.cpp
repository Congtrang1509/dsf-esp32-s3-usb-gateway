#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string>
#include <ctime>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "NimBLEDevice.h"

#include "usb/cdc_acm_host.h"
#include "usb/cdc_host_types.h"
#include "usb/usb_host.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"

#include "gateway_config.h"
#include "gateway_ble_sample.h"
#include "gateway_live_sample.h"
#include "ds18b20_codec.h"
#include "sample_change_policy.h"
#include "sample_spool.h"
#include "sht40_protocol.h"
#include "soil_modbus_registers.h"

extern "C" {
extern const uint8_t provisioning_bg_start[] asm("_binary_provisioning_bg_jpg_start");
extern const uint8_t provisioning_bg_end[] asm("_binary_provisioning_bg_jpg_end");
}

namespace {

constexpr char TAG[] = "DSF-GATEWAY";
constexpr int USB_HOST_PRIORITY = 20;
constexpr int USB_TX_TIMEOUT_MS = 1000;
constexpr int MODBUS_POLL_INTERVAL_MS = 2000;
constexpr size_t RX_CAPACITY = 256;
constexpr uint8_t USB_HUB_DEVICE_CLASS = 0x09;
constexpr gpio_num_t WIFI_SETUP_BUTTON_GPIO = GPIO_NUM_0;
constexpr gpio_num_t SHT40_SDA_GPIO = GPIO_NUM_4;
constexpr gpio_num_t SHT40_SCL_GPIO = GPIO_NUM_5;
constexpr uint32_t WIFI_SETUP_BUTTON_HOLD_MS = 5000;
constexpr uint8_t SHT40_PRIMARY_ADDRESS = 0x44;
constexpr uint8_t SHT40_SECONDARY_ADDRESS = 0x45;
constexpr uint8_t SHT40_TERTIARY_ADDRESS = 0x46;

constexpr char NUS_SERVICE_UUID[] = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
constexpr char NUS_RX_UUID[]      = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
constexpr char NUS_TX_UUID[]      = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

constexpr EventBits_t WIFI_CONNECTED_BIT = BIT0;
constexpr EventBits_t WIFI_FAILED_BIT = BIT1;
constexpr char NVS_NAMESPACE[] = "dsf_gateway";
constexpr char NVS_WIFI_SSID[] = "wifi_ssid";
constexpr char NVS_WIFI_PASSWORD[] = "wifi_password";
constexpr char NVS_API_KEY[] = "api_key";
constexpr char NVS_SAMPLE_SEQUENCE[] = "sample_seq";
constexpr char NVS_FORCE_PROVISIONING[] = "force_prov";

struct SensorReading {
  float temperature_c = 0;
  float moisture_percent = 0;
  uint16_t ec_us_cm = 0;
  float ph = 0;
  uint16_t nitrogen_mg_kg = 0;
  uint16_t phosphorus_mg_kg = 0;
  uint16_t potassium_mg_kg = 0;
  uint16_t fertility = 0;
  bool has_fertility = false;
  float air_temperature_c = 0;
  float air_humidity_percent = 0;
  float branch_temperature_c = 0;
  TickType_t soil_updated_at = 0;
  TickType_t air_updated_at = 0;
  TickType_t branch_updated_at = 0;
  bool has_air_reading = false;
  bool has_branch_reading = false;
  bool valid = false;
  uint32_t sequence = 0;
};

struct ProvisioningConfig {
  std::string wifi_ssid;
  std::string wifi_password;
  std::string api_key;
};

enum class AppMessageId {
  UsbConnected,
  UsbDisconnected,
};

struct AppMessage {
  AppMessageId id;
  uint16_t vid;
  uint16_t pid;
};

QueueHandle_t app_queue = nullptr;
SemaphoreHandle_t cdc_mutex = nullptr;
SemaphoreHandle_t reading_mutex = nullptr;
EventGroupHandle_t wifi_events = nullptr;
httpd_handle_t provisioning_server = nullptr;
i2c_master_bus_handle_t sht40_bus = nullptr;
i2c_master_dev_handle_t sht40_device = nullptr;
portMUX_TYPE ds18b20_timing_mux = portMUX_INITIALIZER_UNLOCKED;
dsf_sample_spool::SampleSpool sample_spool;
uint32_t sample_sequence = 0;
bool sntp_started = false;
bool sample_spool_ready = false;

cdc_acm_dev_hdl_t cdc_device = nullptr;
NimBLECharacteristic *ble_tx_characteristic = nullptr;

uint8_t rx_buffer[RX_CAPACITY] = {};
size_t rx_size = 0;
SensorReading latest_reading;
volatile uint8_t detected_register_count = 0;

// Một số cảm biến JXBS-3001 không có 7 thanh ghi liền nhau:
// block 0x0000/4 chứa nhiệt độ, ẩm, EC, pH và block 0x001E/3 chứa N/P/K.
// Hai cờ này chỉ được dùng trong callback USB, sau đó ghép thành một reading.
SensorReading split_reading;
bool split_environment_received = false;
bool split_nutrients_received = false;

bool nvs_read_string(nvs_handle_t handle, const char *key, std::string &out) {
  size_t length = 0;
  if (nvs_get_str(handle, key, nullptr, &length) != ESP_OK || length < 2) {
    return false;
  }
  std::string value(length, '\0');
  if (nvs_get_str(handle, key, value.data(), &length) != ESP_OK) return false;
  value.resize(length > 0 ? length - 1 : 0);
  out = value;
  return !out.empty();
}

bool load_provisioning_config(ProvisioningConfig &config) {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;
  const bool loaded =
      nvs_read_string(handle, NVS_WIFI_SSID, config.wifi_ssid) &&
      nvs_read_string(handle, NVS_WIFI_PASSWORD, config.wifi_password) &&
      nvs_read_string(handle, NVS_API_KEY, config.api_key);
  nvs_close(handle);
  return loaded;
}

bool save_provisioning_config(const ProvisioningConfig &config) {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
  esp_err_t error = nvs_set_str(handle, NVS_WIFI_SSID, config.wifi_ssid.c_str());
  if (error == ESP_OK) error = nvs_set_str(handle, NVS_WIFI_PASSWORD, config.wifi_password.c_str());
  if (error == ESP_OK) error = nvs_set_str(handle, NVS_API_KEY, config.api_key.c_str());
  if (error == ESP_OK) error = nvs_set_u8(handle, NVS_FORCE_PROVISIONING, 0);
  if (error == ESP_OK) error = nvs_commit(handle);
  nvs_close(handle);
  return error == ESP_OK;
}

bool force_provisioning_requested() {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;
  uint8_t requested = 0;
  const bool force =
      nvs_get_u8(handle, NVS_FORCE_PROVISIONING, &requested) == ESP_OK &&
      requested == 1;
  nvs_close(handle);
  return force;
}

bool set_force_provisioning(bool requested) {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
  esp_err_t error =
      nvs_set_u8(handle, NVS_FORCE_PROVISIONING, requested ? 1 : 0);
  if (error == ESP_OK) error = nvs_commit(handle);
  nvs_close(handle);
  return error == ESP_OK;
}

void serial_command_task(void *) {
  char command[32] = {};
  size_t command_length = 0;
  ESP_LOGI(TAG, "Lenh console: go wifi-setup, wifi-cancel hoac help");

  while (true) {
    const int character = std::getchar();
    if (character == EOF) {
      std::clearerr(stdin);
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    if (character == '\r' || character == '\n') {
      command[command_length] = '\0';
      if (std::strcmp(command, "wifi-setup") == 0) {
        if (!set_force_provisioning(true)) {
          ESP_LOGE(TAG, "Khong luu duoc yeu cau mo portal Wi-Fi");
        } else {
          ESP_LOGW(TAG, "Se mo portal DURIAN-SMART-SENSOR; dang khoi dong lai");
          vTaskDelay(pdMS_TO_TICKS(300));
          esp_restart();
        }
      } else if (std::strcmp(command, "wifi-cancel") == 0) {
        if (!set_force_provisioning(false)) {
          ESP_LOGE(TAG, "Khong huy duoc yeu cau mo portal Wi-Fi");
        } else {
          ESP_LOGI(TAG, "Da huy portal; dang khoi dong lai voi Wi-Fi da luu");
          vTaskDelay(pdMS_TO_TICKS(300));
          esp_restart();
        }
      } else if (std::strcmp(command, "help") == 0) {
        ESP_LOGI(TAG, "wifi-setup: mo portal; wifi-cancel: quay lai Wi-Fi da luu");
      } else if (command_length > 0) {
        ESP_LOGW(TAG, "Lenh khong ro; go help de xem lenh ho tro");
      }
      command_length = 0;
      command[0] = '\0';
      continue;
    }

    if (character == '\b' || character == 0x7f) {
      if (command_length > 0) command[--command_length] = '\0';
      continue;
    }
    if (character >= 32 && character <= 126 &&
        command_length < sizeof(command) - 1) {
      command[command_length++] = static_cast<char>(character);
      command[command_length] = '\0';
    }
  }
}

void wifi_setup_button_task(void *) {
  gpio_config_t button_config = {};
  button_config.pin_bit_mask = 1ULL << WIFI_SETUP_BUTTON_GPIO;
  button_config.mode = GPIO_MODE_INPUT;
  button_config.pull_up_en = GPIO_PULLUP_ENABLE;
  button_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  button_config.intr_type = GPIO_INTR_DISABLE;
  const esp_err_t gpio_error = gpio_config(&button_config);
  if (gpio_error != ESP_OK) {
    ESP_LOGE(TAG, "Khong the doc nut BOOT de mo portal: %s",
             esp_err_to_name(gpio_error));
    vTaskDelete(nullptr);
    return;
  }

  ESP_LOGI(TAG,
           "Mo portal tren dien thoai: giu BOOT 5 giay, tha nut va cho may khoi dong lai");
  TickType_t pressed_at = 0;
  bool tracking_press = false;
  const TickType_t hold_ticks = pdMS_TO_TICKS(WIFI_SETUP_BUTTON_HOLD_MS);
  const TickType_t poll_ticks = pdMS_TO_TICKS(50);

  while (true) {
    if (gpio_get_level(WIFI_SETUP_BUTTON_GPIO) == 0) {
      if (!tracking_press) {
        tracking_press = true;
        pressed_at = xTaskGetTickCount();
      } else if (xTaskGetTickCount() - pressed_at >= hold_ticks) {
        ESP_LOGW(TAG, "Da giu BOOT 5 giay; tha nut de mo portal Wi-Fi");
        while (gpio_get_level(WIFI_SETUP_BUTTON_GPIO) == 0) {
          vTaskDelay(poll_ticks);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
        if (gpio_get_level(WIFI_SETUP_BUTTON_GPIO) == 0) {
          tracking_press = false;
          continue;
        }

        ProvisioningConfig saved_config;
        const bool return_to_saved_wifi =
            force_provisioning_requested() &&
            load_provisioning_config(saved_config);
        if (!set_force_provisioning(!return_to_saved_wifi)) {
          ESP_LOGE(TAG, "Khong cap nhat duoc che do portal Wi-Fi");
          tracking_press = false;
          continue;
        }
        if (return_to_saved_wifi) {
          ESP_LOGI(TAG, "Dang huy portal va quay lai Wi-Fi da luu");
        } else {
          ESP_LOGW(TAG, "Dang khoi dong lai de phat DURIAN-SMART-SENSOR");
        }
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
      }
    } else {
      tracking_press = false;
    }
    vTaskDelay(poll_ticks);
  }
}

bool save_sample_sequence(uint32_t sequence) {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
  esp_err_t error = nvs_set_u32(handle, NVS_SAMPLE_SEQUENCE, sequence);
  if (error == ESP_OK) error = nvs_commit(handle);
  nvs_close(handle);
  return error == ESP_OK;
}

void initialize_sample_sequence() {
  nvs_handle_t handle = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
    nvs_get_u32(handle, NVS_SAMPLE_SEQUENCE, &sample_sequence);
    nvs_close(handle);
  }
  if (static_cast<int32_t>(sample_spool.lastSequence() - sample_sequence) > 0) {
    sample_sequence = sample_spool.lastSequence();
    if (!save_sample_sequence(sample_sequence)) {
      ESP_LOGW(TAG, "Khong luu duoc so thu tu mau vao NVS");
    }
  }
}

bool next_sample_sequence(uint32_t &sequence) {
  sequence = sample_sequence + 1;
  if (sequence == 0) sequence = 1;
  if (!save_sample_sequence(sequence)) return false;
  sample_sequence = sequence;
  return true;
}

uint64_t current_utc_seconds() {
  const time_t now = std::time(nullptr);
  if (now < 1577836800 || now > 4102444800) return 0;
  return static_cast<uint64_t>(now);
}

uint16_t modbus_crc16(const uint8_t *data, size_t length) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) ? static_cast<uint16_t>((crc >> 1U) ^ 0xA001U)
                       : static_cast<uint16_t>(crc >> 1U);
    }
  }
  return crc;
}

size_t build_modbus_poll(uint8_t out[8], uint16_t start_register,
                         uint8_t register_count) {
  out[0] = DSF_MODBUS_ADDRESS;
  out[1] = 0x03;
  out[2] = static_cast<uint8_t>(start_register >> 8);
  out[3] = static_cast<uint8_t>(start_register & 0xFF);
  out[4] = 0;
  out[5] = register_count;
  const uint16_t crc = modbus_crc16(out, 6);
  out[6] = static_cast<uint8_t>(crc & 0xFF);
  out[7] = static_cast<uint8_t>(crc >> 8);
  return 8;
}

uint16_t read_register(const uint8_t *frame, int index) {
  const size_t offset = 3 + static_cast<size_t>(index) * 2;
  return static_cast<uint16_t>(
      (static_cast<uint16_t>(frame[offset]) << 8) | frame[offset + 1]);
}

enum class ModbusFrameKind {
  Invalid,
  Full,
  Environment,
  Nutrients,
};

ModbusFrameKind parse_modbus_frame(const uint8_t *frame, size_t length,
                                   SensorReading &out) {
  if (length < 11 || frame[0] != DSF_MODBUS_ADDRESS || frame[1] != 0x03) {
    return ModbusFrameKind::Invalid;
  }

  const uint8_t byte_count = frame[2];
  const size_t expected_length = static_cast<size_t>(byte_count) + 5;
  if (length != expected_length ||
      (byte_count != 0x06 && byte_count != 0x08 &&
       byte_count != 0x0E && byte_count != 0x10)) {
    return ModbusFrameKind::Invalid;
  }

  const uint16_t expected_crc = modbus_crc16(frame, length - 2);
  const uint16_t received_crc =
      static_cast<uint16_t>(frame[length - 2]) |
      (static_cast<uint16_t>(frame[length - 1]) << 8);
  if (expected_crc != received_crc) return ModbusFrameKind::Invalid;

  out = SensorReading{};
  // Register order used by the supported probes is:
  // temperature, moisture, EC, pH, N, P, K, fertility.
  if (byte_count >= 0x08) {
    const dsf_soil_modbus::EnvironmentReading environment =
        dsf_soil_modbus::decodeEnvironment(read_register(frame, 0),
                                           read_register(frame, 1));
    out.temperature_c = environment.temperature_c;
    out.moisture_percent = environment.moisture_percent;
    out.ec_us_cm = read_register(frame, 2);
    out.ph = read_register(frame, 3) / 10.0F;
  }
  if (byte_count >= 0x0E) {
    out.nitrogen_mg_kg = read_register(frame, 4);
    out.phosphorus_mg_kg = read_register(frame, 5);
    out.potassium_mg_kg = read_register(frame, 6);
    out.has_fertility = byte_count == 0x10;
    out.fertility = out.has_fertility ? read_register(frame, 7) : 0;
  } else if (byte_count == 0x06) {
    out.nitrogen_mg_kg = read_register(frame, 0);
    out.phosphorus_mg_kg = read_register(frame, 1);
    out.potassium_mg_kg = read_register(frame, 2);
  }

  // Dải vật lý của cảm biến đang được Sensor App hỗ trợ.
  if (byte_count == 0x08 || byte_count >= 0x0E) {
    if (out.temperature_c < -40 || out.temperature_c > 85 ||
        out.moisture_percent < 0 || out.moisture_percent > 100 ||
        out.ec_us_cm > 2000 || out.ph < 0 || out.ph > 14) {
      return ModbusFrameKind::Invalid;
    }
  }

  // Payload mặc định khi đầu dò chưa cắm vào đất, không phải phép đo thật.
  if (byte_count >= 0x08 &&
      out.temperature_c <= -19.5F &&
      out.moisture_percent >= 99.5F &&
      out.ec_us_cm == 0 &&
      out.ph == 4.0F &&
      out.nitrogen_mg_kg == 0 &&
      out.phosphorus_mg_kg == 0 &&
      out.potassium_mg_kg == 0) {
    ESP_LOGW(TAG, "Cam bien chua san sang/khong cam vao dat");
    return ModbusFrameKind::Invalid;
  }

  if (byte_count == 0x10 || byte_count == 0x0E) {
    detected_register_count = byte_count == 0x10 ? 8 : 7;
    out.valid = true;
    return ModbusFrameKind::Full;
  }
  if (byte_count == 0x08) return ModbusFrameKind::Environment;
  return ModbusFrameKind::Nutrients;
}

void reading_to_ble_json(const SensorReading &reading, char *out, size_t capacity) {
  dsf_gateway_ble::Sample sample{};
  sample.temperature_c = reading.temperature_c;
  sample.moisture_percent = reading.moisture_percent;
  sample.ec_us_cm = reading.ec_us_cm;
  sample.ph = reading.ph;
  sample.nitrogen_mg_kg = reading.nitrogen_mg_kg;
  sample.phosphorus_mg_kg = reading.phosphorus_mg_kg;
  sample.potassium_mg_kg = reading.potassium_mg_kg;
  sample.fertility = reading.fertility;
  sample.has_air =
      reading.has_air_reading &&
      static_cast<uint32_t>(xTaskGetTickCount() - reading.air_updated_at) *
              portTICK_PERIOD_MS <=
          DSF_SHT40_MAX_AGE_MS;
  sample.air_temperature_c = reading.air_temperature_c;
  sample.air_humidity_percent = reading.air_humidity_percent;
  sample.has_branch_temperature =
      reading.has_branch_reading &&
      static_cast<uint32_t>(xTaskGetTickCount() - reading.branch_updated_at) *
              portTICK_PERIOD_MS <=
          DSF_BRANCH_TEMPERATURE_MAX_AGE_MS;
  sample.branch_temperature_c = reading.branch_temperature_c;
  if (!dsf_gateway_ble::serialize(sample, out, capacity)) {
    ESP_LOGW(TAG, "Khong tao duoc JSON BLE cho mau gateway");
  }
}

bool reading_to_server_json(const dsf_sample_spool::QueuedSample &reading,
                            char *out, size_t capacity) {
  if (out == nullptr || capacity == 0) return false;

  char recorded_at[25] = {};
  char timestamp_json[32] = "null";
  if (reading.recorded_at_seconds > 0) {
    const time_t timestamp = static_cast<time_t>(reading.recorded_at_seconds);
    struct tm utc_time = {};
    if (gmtime_r(&timestamp, &utc_time) != nullptr) {
      std::strftime(recorded_at, sizeof(recorded_at), "%Y-%m-%dT%H:%M:%SZ",
                    &utc_time);
    }
  }
  if (recorded_at[0]) {
    std::snprintf(timestamp_json, sizeof(timestamp_json), "\"%s\"", recorded_at);
  }

  char soil_moisture_json[16] = "null";
  char soil_temperature_json[16] = "null";
  char soil_ph_json[16] = "null";
  char soil_ec_json[16] = "null";
  char air_temperature_json[16] = "null";
  char air_humidity_json[16] = "null";
  char branch_temperature_json[16] = "null";
  char fertility_json[16] = "null";
  char depths_json[256] = "[]";

  if (reading.has_soil) {
    std::snprintf(soil_moisture_json, sizeof(soil_moisture_json), "%.1f",
                  reading.moisture_percent);
    std::snprintf(soil_temperature_json, sizeof(soil_temperature_json), "%.1f",
                  reading.temperature_c);
    std::snprintf(soil_ph_json, sizeof(soil_ph_json), "%.1f", reading.ph);
    std::snprintf(soil_ec_json, sizeof(soil_ec_json), "%u",
                  static_cast<unsigned>(reading.ec_us_cm));
    if (reading.has_fertility) {
      std::snprintf(fertility_json, sizeof(fertility_json), "%u",
                    static_cast<unsigned>(reading.fertility));
    }
    std::snprintf(
        depths_json, sizeof(depths_json),
        "[{\"depth\":15,\"moisture\":%.1f,\"temperature\":%.1f,"
        "\"ec\":%u,\"ph\":%.1f,\"n\":%u,\"p\":%u,\"k\":%u}]",
        reading.moisture_percent, reading.temperature_c,
        static_cast<unsigned>(reading.ec_us_cm), reading.ph,
        static_cast<unsigned>(reading.nitrogen_mg_kg),
        static_cast<unsigned>(reading.phosphorus_mg_kg),
        static_cast<unsigned>(reading.potassium_mg_kg));
  }
  if (reading.has_air) {
    std::snprintf(air_temperature_json, sizeof(air_temperature_json), "%.1f",
                  reading.air_temperature_c);
    std::snprintf(air_humidity_json, sizeof(air_humidity_json), "%.1f",
                  reading.air_humidity_percent);
  }
  if (reading.has_branch_temperature) {
    std::snprintf(branch_temperature_json, sizeof(branch_temperature_json),
                  "%.2f", reading.branch_temperature_c);
  }
  const int written = std::snprintf(
      out, capacity,
      "{\"readingId\":\"%s\",\"recordedAt\":%s,"
      "\"soilMoisture\":%s,\"soilTemperature\":%s,"
      "\"soilPh\":%s,\"soilEc\":%s,\"airTemperature\":%s,"
      "\"airHumidity\":%s,\"branchTemperature\":%s,"
      "\"fertility\":%s,\"depths\":%s}",
      reading.id, timestamp_json, soil_moisture_json, soil_temperature_json,
      soil_ph_json, soil_ec_json, air_temperature_json, air_humidity_json,
      branch_temperature_json, fertility_json, depths_json);
  return written >= 0 && static_cast<size_t>(written) < capacity;
}

void publish_reading(const SensorReading &parsed) {
  SensorReading reading = parsed;
  xSemaphoreTake(reading_mutex, portMAX_DELAY);
  reading.air_temperature_c = latest_reading.air_temperature_c;
  reading.air_humidity_percent = latest_reading.air_humidity_percent;
  reading.air_updated_at = latest_reading.air_updated_at;
  reading.has_air_reading = latest_reading.has_air_reading;
  reading.branch_temperature_c = latest_reading.branch_temperature_c;
  reading.branch_updated_at = latest_reading.branch_updated_at;
  reading.has_branch_reading = latest_reading.has_branch_reading;
  reading.soil_updated_at = xTaskGetTickCount();
  reading.sequence = latest_reading.sequence + 1;
  latest_reading = reading;
  xSemaphoreGive(reading_mutex);

  char json[256];
  reading_to_ble_json(reading, json, sizeof(json));
  ESP_LOGI(TAG, "Reading #%lu: %s",
           static_cast<unsigned long>(reading.sequence), json);

  if (ble_tx_characteristic != nullptr) {
    // Sensor App ghép các notification vào bộ đệm cho tới dấu xuống dòng.
    // Chia 18 byte để vẫn chạy với MTU BLE mặc định 23 byte.
    const auto *bytes = reinterpret_cast<const uint8_t *>(json);
    const size_t length = std::strlen(json);
    constexpr size_t safe_payload = 18;
    for (size_t offset = 0; offset < length; offset += safe_payload) {
      const size_t chunk_length = std::min(safe_payload, length - offset);
      if (!ble_tx_characteristic->notify(bytes + offset, chunk_length)) {
        ESP_LOGD(TAG, "BLE chua co client dang nhan notification");
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(12));
    }
  }
}

void publish_air_reading(float temperature_c, float humidity_percent) {
  xSemaphoreTake(reading_mutex, portMAX_DELAY);
  latest_reading.air_temperature_c = temperature_c;
  latest_reading.air_humidity_percent = humidity_percent;
  latest_reading.air_updated_at = xTaskGetTickCount();
  latest_reading.has_air_reading = true;
  latest_reading.sequence += 1;
  const uint32_t sequence = latest_reading.sequence;
  xSemaphoreGive(reading_mutex);

  ESP_LOGI(TAG, "SHT40 #%lu: nhiet do khong khi tan cay %.1f C, do am %.1f %%",
           static_cast<unsigned long>(sequence), temperature_c,
           humidity_percent);
}

void publish_branch_temperature(float temperature_c) {
  xSemaphoreTake(reading_mutex, portMAX_DELAY);
  latest_reading.branch_temperature_c = temperature_c;
  latest_reading.branch_updated_at = xTaskGetTickCount();
  latest_reading.has_branch_reading = true;
  latest_reading.sequence += 1;
  const uint32_t sequence = latest_reading.sequence;
  xSemaphoreGive(reading_mutex);

  ESP_LOGI(TAG, "DS18B20 #%lu: nhiet do be mat canh %.2f C",
           static_cast<unsigned long>(sequence), temperature_c);
}

bool initialize_branch_temperature_probe() {
  gpio_config_t config{};
  config.pin_bit_mask = 1ULL << DSF_BRANCH_TEMPERATURE_GPIO;
  config.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  const esp_err_t error = gpio_config(&config);
  if (error != ESP_OK) {
    ESP_LOGE(TAG, "Khong cau hinh duoc DS18B20 GPIO%d: %s",
             DSF_BRANCH_TEMPERATURE_GPIO, esp_err_to_name(error));
    return false;
  }
  gpio_set_level(static_cast<gpio_num_t>(DSF_BRANCH_TEMPERATURE_GPIO), 1);
  ESP_LOGI(TAG, "DS18B20 nhiet do be mat canh san sang tren GPIO%d",
           DSF_BRANCH_TEMPERATURE_GPIO);
  return true;
}

bool ds18b20_reset_and_detect() {
  const gpio_num_t pin =
      static_cast<gpio_num_t>(DSF_BRANCH_TEMPERATURE_GPIO);
  bool presence_detected = false;
  portENTER_CRITICAL(&ds18b20_timing_mux);
  gpio_set_level(pin, 0);
  esp_rom_delay_us(480);
  gpio_set_level(pin, 1);
  esp_rom_delay_us(70);
  presence_detected = gpio_get_level(pin) == 0;
  esp_rom_delay_us(410);
  portEXIT_CRITICAL(&ds18b20_timing_mux);
  return presence_detected;
}

void ds18b20_write_byte(uint8_t value) {
  const gpio_num_t pin =
      static_cast<gpio_num_t>(DSF_BRANCH_TEMPERATURE_GPIO);
  for (uint8_t bit = 0; bit < 8; ++bit) {
    portENTER_CRITICAL(&ds18b20_timing_mux);
    gpio_set_level(pin, 0);
    if ((value & 0x01U) != 0) {
      esp_rom_delay_us(6);
      gpio_set_level(pin, 1);
      esp_rom_delay_us(64);
    } else {
      esp_rom_delay_us(60);
      gpio_set_level(pin, 1);
      esp_rom_delay_us(10);
    }
    portEXIT_CRITICAL(&ds18b20_timing_mux);
    value >>= 1;
  }
}

uint8_t ds18b20_read_byte() {
  const gpio_num_t pin =
      static_cast<gpio_num_t>(DSF_BRANCH_TEMPERATURE_GPIO);
  uint8_t value = 0;
  for (uint8_t bit = 0; bit < 8; ++bit) {
    portENTER_CRITICAL(&ds18b20_timing_mux);
    gpio_set_level(pin, 0);
    esp_rom_delay_us(3);
    gpio_set_level(pin, 1);
    esp_rom_delay_us(10);
    const bool bit_value = gpio_get_level(pin) != 0;
    esp_rom_delay_us(53);
    portEXIT_CRITICAL(&ds18b20_timing_mux);
    if (bit_value) value |= static_cast<uint8_t>(1U << bit);
  }
  return value;
}

bool read_branch_temperature(float &temperature_c) {
  if (!ds18b20_reset_and_detect()) return false;
  ds18b20_write_byte(0xCC);  // Skip ROM: one DS18B20 on this data pin.
  ds18b20_write_byte(0x44);  // Convert temperature.
  vTaskDelay(pdMS_TO_TICKS(DSF_BRANCH_TEMPERATURE_READ_TIMEOUT_MS));

  if (!ds18b20_reset_and_detect()) return false;
  ds18b20_write_byte(0xCC);
  ds18b20_write_byte(0xBE);  // Read scratchpad.
  uint8_t scratchpad[9] = {};
  for (uint8_t &byte : scratchpad) byte = ds18b20_read_byte();
  return dsf_ds18b20::decode_scratchpad(scratchpad, temperature_c);
}

void ds18b20_read_task(void *) {
  if (!initialize_branch_temperature_probe()) {
    vTaskDelete(nullptr);
    return;
  }

  bool missing_sensor_reported = false;
  while (true) {
    float temperature_c = 0;
    if (read_branch_temperature(temperature_c)) {
      missing_sensor_reported = false;
      publish_branch_temperature(temperature_c);
    } else if (!missing_sensor_reported) {
      ESP_LOGW(TAG,
               "Chua doc duoc DS18B20; kiem tra DQ GPIO%d va dien tro 4.7k "
               "len 3V3",
               DSF_BRANCH_TEMPERATURE_GPIO);
      missing_sensor_reported = true;
    }
    vTaskDelay(pdMS_TO_TICKS(DSF_BRANCH_TEMPERATURE_READ_INTERVAL_MS));
  }
}

bool init_sht40_bus() {
  if (sht40_bus != nullptr) return true;

  i2c_master_bus_config_t bus_config = {};
  bus_config.i2c_port = I2C_NUM_0;
  bus_config.sda_io_num = SHT40_SDA_GPIO;
  bus_config.scl_io_num = SHT40_SCL_GPIO;
  bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
  bus_config.glitch_ignore_cnt = 7;
  bus_config.flags.enable_internal_pullup = true;
  const esp_err_t error = i2c_new_master_bus(&bus_config, &sht40_bus);
  if (error != ESP_OK) {
    ESP_LOGE(TAG, "Khong khoi tao duoc I2C cho SHT40: %s",
             esp_err_to_name(error));
    sht40_bus = nullptr;
    return false;
  }

  ESP_LOGI(TAG, "I2C SHT40 san sang: SDA GPIO4, SCL GPIO5, 100 kHz");
  return true;
}

bool connect_sht40() {
  if (sht40_bus == nullptr) return false;
  const uint8_t addresses[] = {
      SHT40_PRIMARY_ADDRESS,
      SHT40_SECONDARY_ADDRESS,
      SHT40_TERTIARY_ADDRESS,
  };
  for (uint8_t address : addresses) {
    const esp_err_t probe_error =
        i2c_master_probe(sht40_bus, address, 100);
    if (probe_error != ESP_OK) continue;

    i2c_device_config_t device_config = {};
    device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    device_config.device_address = address;
    device_config.scl_speed_hz = 100000;
    const esp_err_t add_error =
        i2c_master_bus_add_device(sht40_bus, &device_config, &sht40_device);
    if (add_error == ESP_OK) {
      ESP_LOGI(TAG, "Da tim thay SHT40 tai dia chi I2C 0x%02X", address);
      return true;
    }
    ESP_LOGW(TAG, "Tim thay SHT40 nhung khong them duoc I2C device: %s",
             esp_err_to_name(add_error));
  }
  return false;
}

void sht40_read_task(void *) {
  bool missing_sensor_reported = false;
  while (true) {
    if (!init_sht40_bus()) {
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }

    if (sht40_device == nullptr && !connect_sht40()) {
      if (!missing_sensor_reported) {
        ESP_LOGW(TAG,
                 "Chua tim thay SHT40; kiem tra 3.3V, GND, SDA GPIO4, SCL GPIO5");
        missing_sensor_reported = true;
      }
      vTaskDelay(pdMS_TO_TICKS(DSF_SHT40_READ_INTERVAL_MS));
      continue;
    }
    missing_sensor_reported = false;

    const uint8_t command = 0xFD;
    uint8_t response[6] = {};
    esp_err_t error =
        i2c_master_transmit(sht40_device, &command, sizeof(command), 100);
    if (error == ESP_OK) {
      vTaskDelay(pdMS_TO_TICKS(10));
      error = i2c_master_receive(sht40_device, response, sizeof(response), 100);
    }

    if (error != ESP_OK) {
      ESP_LOGW(TAG, "Doc SHT40 that bai: %s; se thu ket noi lai",
               esp_err_to_name(error));
      i2c_master_bus_rm_device(sht40_device);
      sht40_device = nullptr;
      missing_sensor_reported = true;
      vTaskDelay(pdMS_TO_TICKS(DSF_SHT40_READ_INTERVAL_MS));
      continue;
    }

    float temperature_c = 0;
    float humidity_percent = 0;
    if (!dsf_sht40::decodeMeasurement(response, temperature_c,
                                      humidity_percent)) {
      ESP_LOGW(TAG, "SHT40 tra CRC khong hop le; bo qua mau nay");
      vTaskDelay(pdMS_TO_TICKS(DSF_SHT40_READ_INTERVAL_MS));
      continue;
    }

    publish_air_reading(temperature_c, humidity_percent);
    vTaskDelay(pdMS_TO_TICKS(DSF_SHT40_READ_INTERVAL_MS));
  }
}

void consume_rx_buffer() {
  while (rx_size >= 5) {
    size_t start = 0;
    while (start < rx_size &&
           !(rx_buffer[start] == DSF_MODBUS_ADDRESS &&
             start + 1 < rx_size &&
             (rx_buffer[start + 1] == 0x03 ||
              rx_buffer[start + 1] == 0x83))) {
      ++start;
    }

    if (start > 0) {
      std::memmove(rx_buffer, rx_buffer + start, rx_size - start);
      rx_size -= start;
    }
    if (rx_size < 5) return;

    // Log exception frames instead of silently discarding them.  This makes
    // a wrong register map / slave address visible in the serial monitor.
    if (rx_buffer[1] == 0x83) {
      const uint16_t expected_crc = modbus_crc16(rx_buffer, 3);
      const uint16_t received_crc =
          static_cast<uint16_t>(rx_buffer[3]) |
          (static_cast<uint16_t>(rx_buffer[4]) << 8);
      if (expected_crc == received_crc) {
        ESP_LOGW(TAG, "Cam bien tu choi Modbus: ma loi 0x%02X",
                 rx_buffer[2]);
        std::memmove(rx_buffer, rx_buffer + 5, rx_size - 5);
        rx_size -= 5;
        continue;
      }
    }

    if (rx_buffer[1] != 0x03) {
      std::memmove(rx_buffer, rx_buffer + 1, --rx_size);
      continue;
    }

    const uint8_t byte_count = rx_buffer[2];
    if (byte_count != 0x06 && byte_count != 0x08 &&
        byte_count != 0x0E && byte_count != 0x10) {
      std::memmove(rx_buffer, rx_buffer + 1, --rx_size);
      continue;
    }

    const size_t frame_length = static_cast<size_t>(byte_count) + 5;
    if (rx_size < frame_length) return;

    SensorReading parsed;
    const ModbusFrameKind kind =
        parse_modbus_frame(rx_buffer, frame_length, parsed);
    if (kind == ModbusFrameKind::Full) {
      split_environment_received = false;
      split_nutrients_received = false;
      ESP_LOGI(TAG, "Nhan khung Modbus day du: %u thanh ghi", byte_count / 2);
      publish_reading(parsed);
    } else if (kind == ModbusFrameKind::Environment) {
      split_reading.moisture_percent = parsed.moisture_percent;
      split_reading.temperature_c = parsed.temperature_c;
      split_reading.ec_us_cm = parsed.ec_us_cm;
      split_reading.ph = parsed.ph;
      split_environment_received = true;
      ESP_LOGI(TAG, "Nhan block 0x0000: am=%.1f nhiet=%.1f EC=%u pH=%.1f",
               parsed.moisture_percent, parsed.temperature_c,
               parsed.ec_us_cm, parsed.ph);
    } else if (kind == ModbusFrameKind::Nutrients) {
      split_reading.nitrogen_mg_kg = parsed.nitrogen_mg_kg;
      split_reading.phosphorus_mg_kg = parsed.phosphorus_mg_kg;
      split_reading.potassium_mg_kg = parsed.potassium_mg_kg;
      split_reading.has_fertility = false;
      split_reading.fertility = 0;
      split_nutrients_received = true;
      ESP_LOGI(TAG, "Nhan block 0x001E: N=%u P=%u K=%u",
               parsed.nitrogen_mg_kg, parsed.phosphorus_mg_kg,
               parsed.potassium_mg_kg);
    } else {
      ESP_LOGW(TAG, "Khung Modbus sai CRC/dinh dang; bo 1 byte");
      std::memmove(rx_buffer, rx_buffer + 1, --rx_size);
      continue;
    }

    if (split_environment_received && split_nutrients_received) {
      split_reading.valid = true;
      publish_reading(split_reading);
      split_environment_received = false;
      split_nutrients_received = false;
    }

    std::memmove(rx_buffer, rx_buffer + frame_length, rx_size - frame_length);
    rx_size -= frame_length;
  }
}

bool handle_usb_rx(const uint8_t *data, size_t data_length, void *) {
  if (data_length == 0) return true;

  const size_t free_space = RX_CAPACITY - rx_size;
  if (data_length > free_space) {
    ESP_LOGW(TAG, "Tran bo dem USB; xoa khung cu");
    rx_size = 0;
  }

  const size_t copy_length = std::min(data_length, RX_CAPACITY - rx_size);
  std::memcpy(rx_buffer + rx_size, data, copy_length);
  rx_size += copy_length;
  consume_rx_buffer();
  return true;
}

void handle_usb_event(const cdc_acm_host_dev_event_data_t *event, void *) {
  if (event->type == CDC_ACM_HOST_DEVICE_DISCONNECTED && app_queue != nullptr) {
    const AppMessage message{AppMessageId::UsbDisconnected, 0, 0};
    xQueueSend(app_queue, &message, 0);
  } else if (event->type == CDC_ACM_HOST_ERROR) {
    ESP_LOGE(TAG, "USB CDC error: %d", event->data.error);
  }
}

void handle_new_usb_device(usb_device_handle_t usb_device) {
  const usb_device_desc_t *descriptor = nullptr;
  if (usb_host_get_device_descriptor(usb_device, &descriptor) != ESP_OK) return;

  if (descriptor->bDeviceClass == USB_HUB_DEVICE_CLASS) {
    ESP_LOGI(TAG, "Da nhan USB hub: VID=0x%04X PID=0x%04X; cho cam bien o cong downstream",
             descriptor->idVendor, descriptor->idProduct);
    return;
  }

  ESP_LOGI(TAG, "Thiet bi USB: VID=0x%04X PID=0x%04X class=0x%02X",
           descriptor->idVendor, descriptor->idProduct,
           descriptor->bDeviceClass);
  if (app_queue != nullptr) {
    const AppMessage message{
        AppMessageId::UsbConnected, descriptor->idVendor, descriptor->idProduct};
    xQueueSend(app_queue, &message, 0);
  }
}

cdc_acm_dev_hdl_t open_usb_serial(uint16_t vid, uint16_t pid) {
  cdc_acm_host_device_config_t config = {
      .connection_timeout_ms = 5000,
      .out_buffer_size = 64,
      .in_buffer_size = 512,
      .event_cb = handle_usb_event,
      .data_cb = handle_usb_rx,
      .user_arg = nullptr,
  };

  cdc_acm_dev_hdl_t handle = nullptr;
  esp_err_t error = ESP_FAIL;
  switch (vid) {
    case FTDI_VID:
      error = ftdi_vcp_open(pid, 0, &config, &handle);
      break;
    case NANJING_QINHENG_MICROE_VID:
      error = ch34x_vcp_open(pid, 0, &config, &handle);
      break;
    case SILICON_LABS_VID:
      error = cp210x_vcp_open(pid, 0, &config, &handle);
      break;
    default:
      error = cdc_acm_host_open(vid, pid, 0, &config, &handle);
      break;
  }

  if (error != ESP_OK) {
    ESP_LOGE(TAG, "Khong mo duoc USB VID=0x%04X PID=0x%04X: %s",
             vid, pid, esp_err_to_name(error));
    return nullptr;
  }

  cdc_acm_line_coding_t line_coding = {
      .dwDTERate = DSF_SENSOR_BAUD_RATE,
      .bCharFormat = 0,
      .bParityType = 0,
      .bDataBits = 8,
  };
  error = cdc_acm_host_line_coding_set(handle, &line_coding);
  if (error != ESP_OK && error != ESP_ERR_NOT_SUPPORTED) {
    ESP_LOGW(TAG, "Khong dat duoc 9600 8N1: %s", esp_err_to_name(error));
  }

  cdc_acm_host_set_control_line_state(handle, true, false);
  ESP_LOGI(TAG, "Da mo cam bien USB o %d baud, 8N1", DSF_SENSOR_BAUD_RATE);
  return handle;
}

void usb_host_task(void *main_task) {
  // ESP-IDF 6 adds fields to usb_host_config_t. Zero-initialize the whole
  // structure first so -Wmissing-field-initializers does not fail the build.
  usb_host_config_t host_config{};
  host_config.skip_phy_setup = false;
  host_config.intr_flags = ESP_INTR_FLAG_LOWMED;
  ESP_ERROR_CHECK(usb_host_install(&host_config));

  const cdc_acm_host_driver_config_t driver_config = {
      .driver_task_stack_size = 4096,
      .driver_task_priority = USB_HOST_PRIORITY + 1,
      .xCoreID = 0,
      .new_dev_cb = handle_new_usb_device,
  };
  ESP_ERROR_CHECK(cdc_acm_host_install(&driver_config));
  xTaskNotifyGive(static_cast<TaskHandle_t>(main_task));

  while (true) {
    uint32_t event_flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
  }
}

void modbus_poll_task(void *) {
  uint8_t query[8];
  struct PollQuery {
    uint16_t start_register;
    uint8_t register_count;
    const char *label;
  };
  constexpr PollQuery probe_queries[] = {
      {DSF_MODBUS_START_REG, DSF_MODBUS_REGISTER_COUNT, "full 8"},
      {DSF_MODBUS_START_REG, 7, "full 7"},
      {DSF_MODBUS_START_REG, DSF_MODBUS_ENV_REGISTER_COUNT, "block am/n hiet/EC/pH"},
      {DSF_MODBUS_NPK_START_REG, DSF_MODBUS_NPK_REGISTER_COUNT, "block N/P/K"},
  };
  size_t probe_index = 0;

  while (true) {
    PollQuery query_config;
    if (detected_register_count == 7 || detected_register_count == 8) {
      query_config = {DSF_MODBUS_START_REG, detected_register_count,
                      detected_register_count == 8 ? "full 8" : "full 7"};
    } else {
      query_config = probe_queries[probe_index];
      probe_index = (probe_index + 1) % (sizeof(probe_queries) / sizeof(probe_queries[0]));
    }

    const size_t query_length = build_modbus_poll(
        query, query_config.start_register, query_config.register_count);
    xSemaphoreTake(cdc_mutex, portMAX_DELAY);
    cdc_acm_dev_hdl_t handle = cdc_device;
    if (handle != nullptr) {
      ESP_LOGI(TAG, "Gui poll: reg=0x%04X count=%u (%s)",
               query_config.start_register, query_config.register_count,
               query_config.label);
      const esp_err_t error = cdc_acm_host_data_tx_blocking(
          handle, query, query_length, USB_TX_TIMEOUT_MS);
      if (error != ESP_OK) {
        ESP_LOGW(TAG, "Gui lenh Modbus that bai: %s", esp_err_to_name(error));
      }
    }
    xSemaphoreGive(cdc_mutex);
    vTaskDelay(pdMS_TO_TICKS(MODBUS_POLL_INTERVAL_MS));
  }
}

class GatewayServerCallbacks final : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *, NimBLEConnInfo &) override {
    ESP_LOGI(TAG, "Dien thoai da ket noi BLE");
  }

  void onDisconnect(NimBLEServer *server, NimBLEConnInfo &, int) override {
    ESP_LOGI(TAG, "Dien thoai da ngat BLE");
    server->startAdvertising();
  }
};

void init_ble() {
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_BT);
  char name[24];
  std::snprintf(name, sizeof(name), "DURIAN-SENSOR-%02X%02X", mac[4], mac[5]);

  NimBLEDevice::init(name);
  // Set the GAP/GATT device name explicitly as well as the advertising name.
  // iOS may display the Generic Access name instead of the scan-response name.
  NimBLEDevice::setDeviceName(name);
  NimBLEDevice::setMTU(247);

  NimBLEServer *server = NimBLEDevice::createServer();
  server->setCallbacks(new GatewayServerCallbacks());

  NimBLEService *service = server->createService(NUS_SERVICE_UUID);
  ble_tx_characteristic = service->createCharacteristic(
      NUS_TX_UUID, NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ);
  service->createCharacteristic(
      NUS_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  if (!server->start()) {
    ESP_LOGE(TAG, "Khong khoi dong duoc BLE GATT server");
    return;
  }

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
  advertising->addServiceUUID(NUS_SERVICE_UUID);
  advertising->setName(name);
  advertising->enableScanResponse(true);
  advertising->start();
  ESP_LOGI(TAG, "BLE san sang: %s", name);
}

int hex_digit(char value) {
  if (value >= '0' && value <= '9') return value - '0';
  if (value >= 'a' && value <= 'f') return value - 'a' + 10;
  if (value >= 'A' && value <= 'F') return value - 'A' + 10;
  return -1;
}

std::string url_decode(const std::string &encoded) {
  std::string decoded;
  decoded.reserve(encoded.size());
  for (size_t i = 0; i < encoded.size(); ++i) {
    if (encoded[i] == '+') {
      decoded.push_back(' ');
    } else if (encoded[i] == '%' && i + 2 < encoded.size()) {
      const int high = hex_digit(encoded[i + 1]);
      const int low = hex_digit(encoded[i + 2]);
      if (high >= 0 && low >= 0) {
        decoded.push_back(static_cast<char>((high << 4) | low));
        i += 2;
      } else {
        decoded.push_back(encoded[i]);
      }
    } else {
      decoded.push_back(encoded[i]);
    }
  }
  return decoded;
}

bool get_form_field(const std::string &body, const char *field,
                    std::string &value) {
  const std::string prefix = std::string(field) + "=";
  size_t start = 0;
  while (start < body.size()) {
    const size_t end = body.find('&', start);
    const size_t length = end == std::string::npos ? body.size() - start : end - start;
    if (body.compare(start, prefix.size(), prefix) == 0) {
      value = url_decode(body.substr(start + prefix.size(), length - prefix.size()));
      return true;
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return false;
}

constexpr char PROVISIONING_PAGE[] = R"html(
<!doctype html><html lang="vi"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#f0fdf4">
<title>Cấu hình Wi-Fi | Durian Smart Farm</title>
<style>
:root{
  --background:#f0fdf4;--foreground:#052e16;--card:#fff;
  --primary:#059669;--primary-foreground:#ecfdf5;--muted:#d1fae5;
  --muted-foreground:#065f46;--border:#a7f3d0;--input:#a7f3d0;
}
*{box-sizing:border-box}
html,body{margin:0;min-height:100%;font-family:Arial,sans-serif}
body{min-height:100vh;padding:26px 16px 28px;background:var(--background);color:var(--foreground)}
.wrap{width:100%;max-width:430px;margin:0 auto}
.brand{display:flex;align-items:center;gap:11px;min-height:44px}
.brand-mark{display:grid;width:44px;height:44px;flex:none;place-items:center;
  border-radius:13px;background:var(--muted);color:var(--primary)}
.brand-copy{min-width:0}
.brand-name{margin:0;font-size:14px;font-weight:700;letter-spacing:-.01em}
.brand-subtitle{margin:3px 0 0;color:var(--muted-foreground);font-size:12px}
.status{display:inline-flex;align-items:center;gap:6px;margin-left:auto;padding:6px 10px;
  border-radius:999px;background:var(--muted);color:var(--muted-foreground);
  font-size:11px;font-weight:700;white-space:nowrap}
.status-dot{width:7px;height:7px;border-radius:50%;background:var(--primary)}
.panel{margin-top:22px;padding:20px;border:1px solid var(--border);border-radius:14px;
  background:var(--card);box-shadow:0 2px 8px rgba(5,46,22,.06)}
.section-label{display:flex;align-items:center;gap:8px;margin-bottom:13px;color:var(--primary);
  font-size:11px;font-weight:700;letter-spacing:.1em;text-transform:uppercase}
.section-icon{display:grid;width:24px;height:24px;place-items:center;border-radius:7px;background:var(--muted)}
h1{margin:0;font-size:24px;line-height:1.2;letter-spacing:-.035em}
.subtitle{margin:8px 0 20px;color:var(--muted-foreground);font-size:14px;line-height:1.5}
.field{margin-top:15px}
.field:first-child{margin-top:0}
.field-heading{display:flex;align-items:center;justify-content:space-between;gap:8px}
label{display:block;color:var(--foreground);font-size:13px;font-weight:700}
.hint{display:block;margin-top:5px;color:var(--muted-foreground);font-size:11px;line-height:1.4}
input{display:block;width:100%;height:46px;margin-top:7px;padding:0 12px;
  border:1px solid var(--input);border-radius:9px;background:var(--card);color:var(--foreground);
  font:400 15px Arial,sans-serif;outline:none}
input::placeholder{color:#52715f}
input:focus{border-color:var(--primary);box-shadow:0 0 0 3px rgba(5,150,105,.14)}
input[readonly]{background:var(--background);color:var(--muted-foreground);font-weight:700}
.qr-badge{display:none;align-items:center;gap:4px;color:var(--primary);font-size:10px;font-weight:700}
.qr-badge.visible{display:inline-flex}
.button{display:flex;width:100%;min-height:48px;align-items:center;justify-content:center;gap:9px;
  margin-top:20px;padding:12px;border:1px solid var(--primary);border-radius:9px;
  background:var(--primary);color:var(--primary-foreground);font-size:14px;font-weight:700}
.button:focus-visible{outline:3px solid rgba(5,150,105,.24);outline-offset:2px}
.button:active{background:#047857}
.privacy{display:flex;align-items:flex-start;gap:9px;margin-top:15px;padding:11px;
  border-radius:9px;background:var(--muted);color:var(--muted-foreground);
  font-size:11px;line-height:1.45}
.privacy svg{flex:none;margin-top:1px;color:var(--primary)}
.footer{margin:14px 0 0;color:var(--muted-foreground);font-size:11px;line-height:1.45;text-align:center}
@media(max-width:360px){body{padding:18px 12px 24px}.panel{padding:16px}h1{font-size:22px}}
</style></head><body><div class="wrap">
<header class="brand">
  <div class="brand-mark" aria-hidden="true">
    <svg width="22" height="22" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
      <path d="M5 9a11 11 0 0 1 14 0"/><path d="M8 12a6.5 6.5 0 0 1 8 0"/>
      <path d="M10.5 15a2.5 2.5 0 0 1 3 0"/><path d="M12 19h.01"/>
    </svg>
  </div>
  <div class="brand-copy"><p class="brand-name">Durian Smart Farm</p>
    <p class="brand-subtitle">Gateway cảm biến 8 trong 1</p></div>
  <span class="status"><span class="status-dot"></span>Cấu hình</span>
</header>
<main class="panel">
  <div class="section-label"><span class="section-icon" aria-hidden="true">
    <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
      <rect x="4" y="10" width="16" height="11" rx="2"/><path d="M8 10V7a4 4 0 1 1 8 0v3"/><path d="M12 14v3"/>
    </svg></span>Thiết lập kết nối</div>
  <h1>Kết nối Wi-Fi tại vườn</h1>
  <p class="subtitle">Chọn mạng Wi-Fi 2.4 GHz có Internet để gateway gửi số đo lên hệ thống.</p>
  <form method="post" action="/save">
    <div class="field">
      <label for="ssid">Tên Wi-Fi</label>
      <input id="ssid" name="ssid" maxlength="32" required autocomplete="off" placeholder="Ví dụ: WiFi Vuon Sau Rieng">
    </div>
    <div class="field">
      <label for="password">Mật khẩu Wi-Fi</label>
      <input id="password" name="password" type="password" maxlength="64" autocomplete="off" placeholder="Để trống nếu mạng không có mật khẩu">
    </div>
    <div class="field">
      <div class="field-heading"><label for="api-key">Mã kết nối thiết bị</label>
        <span id="qr-badge" class="qr-badge">
          <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
            <path d="M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3z"/><path d="M14 14h3v3h-3zM20 14v2M17 20h4M20 18v3"/>
          </svg>Đã nhận từ QR
        </span>
      </div>
      <input id="api-key" name="api_key" maxlength="64" required autocomplete="off" placeholder="Tự điền khi mở từ tem QR">
      <span class="hint">Mã trên tem QR được giữ nguyên; không cần nhập lại.</span>
    </div>
    <button class="button" type="submit">
      <svg width="17" height="17" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
        <path d="M5 9a11 11 0 0 1 14 0"/><path d="M8 12a6.5 6.5 0 0 1 8 0"/>
        <path d="M10.5 15a2.5 2.5 0 0 1 3 0"/><path d="M12 19h.01"/>
      </svg>Lưu cấu hình và kết nối
    </button>
  </form>
  <div class="privacy">
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
      <path d="M12 22s8-4 8-11V5l-8-3-8 3v6c0 7 8 11 8 11z"/><path d="m9 12 2 2 4-4"/>
    </svg>
    <span>Thông tin được lưu trong gateway và chỉ dùng để kết nối Wi-Fi, gửi dữ liệu cảm biến của vườn.</span>
  </div>
</main>
<p class="footer">Có thể cấu hình lại bằng cách kết nối vào Wi-Fi của gateway.</p>
</div>
<script>
const key=new URLSearchParams(location.search).get("api_key");
if(key&&/^[A-Za-z0-9_-]{4,64}$/.test(key)){
  const input=document.getElementById("api-key");
  input.value=key;input.readOnly=true;
  document.getElementById("qr-badge").classList.add("visible");
}
</script></body></html>
)html";

esp_err_t provisioning_background_handler(httpd_req_t *request) {
  const size_t image_size =
      static_cast<size_t>(provisioning_bg_end - provisioning_bg_start);
  httpd_resp_set_type(request, "image/jpeg");
  httpd_resp_set_hdr(request, "Cache-Control", "public, max-age=86400");
  return httpd_resp_send(
      request, reinterpret_cast<const char *>(provisioning_bg_start), image_size);
}

esp_err_t provisioning_index_handler(httpd_req_t *request) {
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  return httpd_resp_send(request, PROVISIONING_PAGE, HTTPD_RESP_USE_STRLEN);
}

esp_err_t provisioning_save_handler(httpd_req_t *request) {
  if (request->content_len <= 0 || request->content_len > 1024) {
    httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Form khong hop le");
    return ESP_FAIL;
  }

  std::string body(static_cast<size_t>(request->content_len), '\0');
  size_t received = 0;
  while (received < body.size()) {
    const int count = httpd_req_recv(
        request, body.data() + received, body.size() - received);
    if (count <= 0) {
      httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Khong doc duoc form");
      return ESP_FAIL;
    }
    received += static_cast<size_t>(count);
  }
  body.resize(received);

  ProvisioningConfig config;
  if (!get_form_field(body, "ssid", config.wifi_ssid) ||
      !get_form_field(body, "password", config.wifi_password) ||
      !get_form_field(body, "api_key", config.api_key) ||
      config.wifi_ssid.empty() || config.api_key.empty()) {
    httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                        "Can nhap SSID va API key");
    return ESP_FAIL;
  }

  if (!save_provisioning_config(config)) {
    httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Khong luu duoc cau hinh");
    return ESP_FAIL;
  }

  const char response[] =
      "<html><meta charset=\"utf-8\"><body><h2>Đã lưu cấu hình</h2>"
      "<p>Gateway đang khởi động lại. Hãy kết nối điện thoại về Wi-Fi "
      "của vườn rồi mở Sensor App.</p></body></html>";
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_send(request, response, HTTPD_RESP_USE_STRLEN);
  vTaskDelay(pdMS_TO_TICKS(1200));
  esp_restart();
  return ESP_OK;
}

void start_provisioning_portal() {
  ESP_LOGW(TAG, "Chua co cau hinh. Mo Wi-Fi %s de cai dat",
           DSF_PROVISION_AP_SSID);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_ap();

  wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));

  wifi_config_t ap_config = {};
  std::strncpy(reinterpret_cast<char *>(ap_config.ap.ssid),
               DSF_PROVISION_AP_SSID, sizeof(ap_config.ap.ssid) - 1);
  ap_config.ap.ssid_len = std::strlen(DSF_PROVISION_AP_SSID);
  ap_config.ap.channel = 1;
  ap_config.ap.max_connection = 4;
  ap_config.ap.authmode = WIFI_AUTH_OPEN;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
  ESP_ERROR_CHECK(esp_wifi_start());

  httpd_config_t server_config = HTTPD_DEFAULT_CONFIG();
  server_config.max_uri_handlers = 4;
  ESP_ERROR_CHECK(httpd_start(&provisioning_server, &server_config));
  const httpd_uri_t index_uri = {
      .uri = "/", .method = HTTP_GET, .handler = provisioning_index_handler,
      .user_ctx = nullptr};
  const httpd_uri_t save_uri = {
      .uri = "/save", .method = HTTP_POST, .handler = provisioning_save_handler,
      .user_ctx = nullptr};
  const httpd_uri_t background_uri = {
      .uri = "/background.jpg", .method = HTTP_GET,
      .handler = provisioning_background_handler, .user_ctx = nullptr};
  ESP_ERROR_CHECK(httpd_register_uri_handler(provisioning_server, &index_uri));
  ESP_ERROR_CHECK(httpd_register_uri_handler(provisioning_server, &save_uri));
  ESP_ERROR_CHECK(
      httpd_register_uri_handler(provisioning_server, &background_uri));

  ESP_LOGI(TAG, "Ket noi Wi-Fi %s, mo http://192.168.4.1",
           DSF_PROVISION_AP_SSID);
  while (true) vTaskDelay(pdMS_TO_TICKS(1000));
}

void wifi_event_handler(void *, esp_event_base_t event_base, int32_t event_id,
                        void *) {
  if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_DISCONNECTED) {
    xEventGroupClearBits(wifi_events, WIFI_CONNECTED_BIT);
    xEventGroupSetBits(wifi_events, WIFI_FAILED_BIT);
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    xEventGroupClearBits(wifi_events, WIFI_FAILED_BIT);
    xEventGroupSetBits(wifi_events, WIFI_CONNECTED_BIT);
    if (!sntp_started) {
      esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
      esp_sntp_setservername(0, "pool.ntp.org");
      esp_sntp_init();
      sntp_started = true;
      ESP_LOGI(TAG, "Da bat dong bo gio UTC qua NTP");
    }
    ESP_LOGI(TAG, "Wi-Fi da ket noi");
  }
}

bool init_wifi(const ProvisioningConfig &provisioning) {
  wifi_events = xEventGroupCreate();
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_sta();

  wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init_config));
  ESP_ERROR_CHECK(esp_event_handler_register(
      WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(
      IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, nullptr));

  wifi_config_t wifi_config = {};
  std::strncpy(reinterpret_cast<char *>(wifi_config.sta.ssid),
               provisioning.wifi_ssid.c_str(), sizeof(wifi_config.sta.ssid) - 1);
  std::strncpy(reinterpret_cast<char *>(wifi_config.sta.password),
               provisioning.wifi_password.c_str(),
               sizeof(wifi_config.sta.password) - 1);
  wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
  ESP_ERROR_CHECK(esp_wifi_start());
  return true;
}

bool upload_to_server(const dsf_sample_spool::QueuedSample &reading,
                      const std::string &api_key) {
  char body[640];
  if (!reading_to_server_json(reading, body, sizeof(body))) {
    ESP_LOGE(TAG, "Payload mau queued vuot kich thuoc cho phep");
    return false;
  }

  esp_http_client_config_t config = {};
  config.url = DSF_API_URL;
  config.method = HTTP_METHOD_POST;
  config.timeout_ms = 15000;
  config.crt_bundle_attach = esp_crt_bundle_attach;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) return false;

  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_header(client, "x-api-key", api_key.c_str());
  esp_http_client_set_post_field(client, body, std::strlen(body));

  const esp_err_t error = esp_http_client_perform(client);
  const int status = error == ESP_OK ? esp_http_client_get_status_code(client) : 0;
  esp_http_client_cleanup(client);

  if (error == ESP_OK && status >= 200 && status < 300) {
    ESP_LOGI(TAG, "Da gui du lieu len Durian Smart Farm (HTTP %d)", status);
    return true;
  }

  ESP_LOGW(TAG, "Upload that bai: %s, HTTP %d", esp_err_to_name(error), status);
  return false;
}

bool publish_live_sample_to_server(const SensorReading &reading,
                                   bool air_fresh,
                                   bool branch_temperature_fresh,
                                   const std::string &api_key) {
  dsf_gateway_live::Sample sample{};
  sample.temperature_c = reading.temperature_c;
  sample.moisture_percent = reading.moisture_percent;
  sample.ec_us_cm = reading.ec_us_cm;
  sample.ph = reading.ph;
  sample.nitrogen_mg_kg = reading.nitrogen_mg_kg;
  sample.phosphorus_mg_kg = reading.phosphorus_mg_kg;
  sample.potassium_mg_kg = reading.potassium_mg_kg;
  sample.has_fertility = reading.has_fertility;
  sample.fertility = reading.fertility;
  sample.has_air = air_fresh;
  sample.air_temperature_c = reading.air_temperature_c;
  sample.air_humidity_percent = reading.air_humidity_percent;
  sample.has_branch_temperature = branch_temperature_fresh;
  sample.branch_temperature_c = reading.branch_temperature_c;

  char body[384];
  if (!dsf_gateway_live::serialize(sample, body, sizeof(body))) {
    ESP_LOGE(TAG, "Khong tao duoc payload gateway live");
    return false;
  }

  esp_http_client_config_t config = {};
  config.url = DSF_GATEWAY_LIVE_URL;
  config.method = HTTP_METHOD_POST;
  config.timeout_ms = 5000;
  config.crt_bundle_attach = esp_crt_bundle_attach;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) return false;

  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_header(client, "x-api-key", api_key.c_str());
  esp_http_client_set_post_field(client, body, std::strlen(body));

  const esp_err_t error = esp_http_client_perform(client);
  const int status = error == ESP_OK ? esp_http_client_get_status_code(client) : 0;
  esp_http_client_cleanup(client);

  if (error == ESP_OK && status >= 200 && status < 300) {
    ESP_LOGD(TAG, "Da phat mau live len dashboard (HTTP %d)", status);
    return true;
  }

  ESP_LOGW(TAG, "Phat mau live that bai: %s, HTTP %d",
           esp_err_to_name(error), status);
  return false;
}

uint32_t milliseconds_until(TickType_t deadline) {
  const TickType_t now = xTaskGetTickCount();
  if (static_cast<int32_t>(now - deadline) >= 0) return 0;
  return static_cast<uint32_t>(deadline - now) * portTICK_PERIOD_MS;
}

uint32_t milliseconds_since(TickType_t start) {
  return static_cast<uint32_t>(xTaskGetTickCount() - start) *
         portTICK_PERIOD_MS;
}

dsf_sample_change::Snapshot to_change_snapshot(
    const SensorReading &reading, bool soil_fresh, bool air_fresh,
    bool branch_temperature_fresh) {
  dsf_sample_change::Snapshot snapshot{};
  snapshot.has_soil = soil_fresh;
  snapshot.moisture_percent = reading.moisture_percent;
  snapshot.temperature_c = reading.temperature_c;
  snapshot.ec_us_cm = reading.ec_us_cm;
  snapshot.ph = reading.ph;
  snapshot.nitrogen_mg_kg = reading.nitrogen_mg_kg;
  snapshot.phosphorus_mg_kg = reading.phosphorus_mg_kg;
  snapshot.potassium_mg_kg = reading.potassium_mg_kg;
  snapshot.has_air = air_fresh;
  snapshot.air_temperature_c = reading.air_temperature_c;
  snapshot.air_humidity_percent = reading.air_humidity_percent;
  snapshot.has_branch_temperature = branch_temperature_fresh;
  snapshot.branch_temperature_c = reading.branch_temperature_c;
  return snapshot;
}

void wifi_upload_task(void *) {
  ProvisioningConfig provisioning;
  if (!sample_spool_ready) {
    ESP_LOGE(TAG, "Flash queue chua san sang; dung upload de tranh mat mau");
    vTaskDelete(nullptr);
    return;
  }
  if (!load_provisioning_config(provisioning) || !init_wifi(provisioning)) {
    vTaskDelete(nullptr);
    return;
  }

  uint32_t reconnect_delay_ms = 2000;
  uint32_t upload_retry_delay_ms = 1000;
  TickType_t next_heartbeat_at = xTaskGetTickCount();
  TickType_t next_capture_retry_at = xTaskGetTickCount();
  TickType_t next_wifi_retry_at =
      xTaskGetTickCount() + pdMS_TO_TICKS(reconnect_delay_ms);
  TickType_t next_live_publish_at = xTaskGetTickCount();
  TickType_t last_sample_capture_at = 0;
  uint32_t last_processed_reading_sequence = 0;
  uint32_t last_captured_reading_sequence = 0;
  bool has_captured_reading = false;
  bool capture_retry_pending = false;
  dsf_sample_change::SampleChangePolicy change_policy;

  while (true) {
    SensorReading current_reading;
    xSemaphoreTake(reading_mutex, portMAX_DELAY);
    current_reading = latest_reading;
    xSemaphoreGive(reading_mutex);

    const bool soil_fresh = current_reading.valid &&
        milliseconds_since(current_reading.soil_updated_at) <=
            DSF_SOIL_READING_MAX_AGE_MS;
    const bool air_fresh = current_reading.has_air_reading &&
        milliseconds_since(current_reading.air_updated_at) <=
            DSF_SHT40_MAX_AGE_MS;
    const bool branch_temperature_fresh =
        current_reading.has_branch_reading &&
        milliseconds_since(current_reading.branch_updated_at) <=
            DSF_BRANCH_TEMPERATURE_MAX_AGE_MS;
    const dsf_sample_change::Snapshot snapshot =
        to_change_snapshot(current_reading, soil_fresh, air_fresh,
                           branch_temperature_fresh);
    const bool has_fresh_sensor_data =
        soil_fresh || air_fresh || branch_temperature_fresh;
    bool stable_change_detected = false;
    if (has_fresh_sensor_data &&
        current_reading.sequence != last_processed_reading_sequence) {
      last_processed_reading_sequence = current_reading.sequence;
      stable_change_detected = change_policy.observe(snapshot);
    }

    const TickType_t now = xTaskGetTickCount();
    const bool fresh_reading =
        has_fresh_sensor_data &&
        current_reading.sequence != last_captured_reading_sequence;
    const bool heartbeat_due =
        milliseconds_until(next_heartbeat_at) == 0;
    const bool event_cooldown_complete =
        !has_captured_reading ||
        milliseconds_since(last_sample_capture_at) >=
            DSF_SAMPLE_CHANGE_MIN_INTERVAL_MS;
    const bool sample_due =
        fresh_reading &&
        (!has_captured_reading || heartbeat_due ||
         (stable_change_detected && event_cooldown_complete));

    if (heartbeat_due && !fresh_reading) {
      next_heartbeat_at = now + pdMS_TO_TICKS(1000);
    }

    if (sample_due &&
        milliseconds_until(next_capture_retry_at) == 0) {
      uint32_t sequence = 0;
      bool stored = false;
      if (next_sample_sequence(sequence)) {
        dsf_sample_spool::SensorSample sample{};
        sample.has_soil = snapshot.has_soil;
        sample.moisture_percent = current_reading.moisture_percent;
        sample.temperature_c = current_reading.temperature_c;
        sample.ph = current_reading.ph;
        sample.ec_us_cm = current_reading.ec_us_cm;
        sample.nitrogen_mg_kg = current_reading.nitrogen_mg_kg;
        sample.phosphorus_mg_kg = current_reading.phosphorus_mg_kg;
        sample.potassium_mg_kg = current_reading.potassium_mg_kg;
        sample.fertility = current_reading.fertility;
        sample.has_fertility =
            snapshot.has_soil && current_reading.has_fertility;
        sample.has_air = snapshot.has_air;
        sample.air_temperature_c = current_reading.air_temperature_c;
        sample.air_humidity_percent = current_reading.air_humidity_percent;
        sample.has_branch_temperature = snapshot.has_branch_temperature;
        sample.branch_temperature_c = current_reading.branch_temperature_c;
        const uint64_t recorded_at = current_utc_seconds();
        if (recorded_at == 0) {
          ESP_LOGW(TAG, "Chua dong bo gio; mau se dung thoi diem may chu nhan");
        }
        stored = sample_spool.append(sample, sequence, recorded_at);
        if (stored) {
          ESP_LOGI(TAG, "Da luu mau #%lu vao hang doi (%lu mau cho gui)",
                   static_cast<unsigned long>(sequence),
                   static_cast<unsigned long>(sample_spool.pendingCount()));
          last_captured_reading_sequence = current_reading.sequence;
          last_sample_capture_at = now;
          has_captured_reading = true;
          change_policy.markStored(snapshot);
          next_heartbeat_at =
              now + pdMS_TO_TICKS(DSF_HISTORY_HEARTBEAT_INTERVAL_MS);
          next_capture_retry_at = now;
          capture_retry_pending = false;
        } else {
          ESP_LOGE(TAG, "Khong luu duoc mau #%lu vao flash queue",
                   static_cast<unsigned long>(sequence));
        }
      } else {
        ESP_LOGE(TAG, "Khong cap nhat duoc sequence trong NVS; se thu lai");
      }
      if (!stored) {
        next_capture_retry_at = now + pdMS_TO_TICKS(5000);
        capture_retry_pending = true;
      }
    }

    EventBits_t bits = xEventGroupGetBits(wifi_events);
    if ((bits & WIFI_CONNECTED_BIT) == 0) {
      const uint32_t capture_wait_ms =
          milliseconds_until(next_heartbeat_at);
      const uint32_t retry_wait_ms = milliseconds_until(next_wifi_retry_at);
      uint32_t wait_ms = std::min<uint32_t>(retry_wait_ms, 2000U);
      if (capture_wait_ms > 0) {
        wait_ms = std::min(wait_ms, capture_wait_ms);
      }
      if (capture_retry_pending) {
        wait_ms = std::min(
            wait_ms, milliseconds_until(next_capture_retry_at));
      }
      // Wait for reconnection instead of sleeping blindly. A Wi-Fi event can
      // restore the connection during the backoff; calling esp_wifi_connect()
      // afterward while already connected produces a misleading driver warning.
      const EventBits_t wait_bits = wait_ms > 0
          ? xEventGroupWaitBits(wifi_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE,
                                pdMS_TO_TICKS(wait_ms))
          : xEventGroupGetBits(wifi_events);
      if ((wait_bits & WIFI_CONNECTED_BIT) != 0) {
        reconnect_delay_ms = 2000;
        next_wifi_retry_at =
            xTaskGetTickCount() + pdMS_TO_TICKS(reconnect_delay_ms);
        continue;
      }
      if (retry_wait_ms > 0) continue;
      ESP_LOGW(TAG, "Wi-Fi mat ket noi; thu lai sau %lu giay",
               static_cast<unsigned long>(reconnect_delay_ms / 1000));
      xEventGroupClearBits(wifi_events, WIFI_FAILED_BIT);
      const esp_err_t connect_error = esp_wifi_connect();
      if (connect_error != ESP_OK && connect_error != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "Khong goi lai duoc Wi-Fi: %s",
                 esp_err_to_name(connect_error));
      }
      next_wifi_retry_at =
          xTaskGetTickCount() + pdMS_TO_TICKS(reconnect_delay_ms);
      reconnect_delay_ms = std::min<uint32_t>(reconnect_delay_ms * 2, 60000);
      continue;
    }
    reconnect_delay_ms = 2000;
    next_wifi_retry_at = xTaskGetTickCount() +
        pdMS_TO_TICKS(reconnect_delay_ms);

    if (soil_fresh && milliseconds_until(next_live_publish_at) == 0) {
      publish_live_sample_to_server(current_reading, air_fresh,
                                     branch_temperature_fresh,
                                    provisioning.api_key);
      next_live_publish_at = xTaskGetTickCount() +
          pdMS_TO_TICKS(DSF_GATEWAY_LIVE_PUBLISH_INTERVAL_MS);
    }

    dsf_sample_spool::QueuedSample queued_sample;
    if (sample_spool.peekOldest(queued_sample)) {
      if (upload_to_server(queued_sample, provisioning.api_key)) {
        if (sample_spool.acknowledgeOldest(queued_sample.id)) {
          ESP_LOGI(TAG, "Da xac nhan mau %s; con %lu mau",
                   queued_sample.id,
                   static_cast<unsigned long>(sample_spool.pendingCount()));
        } else {
          ESP_LOGE(TAG, "May chu da nhan mau %s nhung khong xoa duoc khoi queue",
                   queued_sample.id);
        }
        upload_retry_delay_ms = 1000;
        vTaskDelay(pdMS_TO_TICKS(250));
      } else {
        const uint32_t capture_wait_ms =
            milliseconds_until(next_heartbeat_at);
        uint32_t wait_ms =
            std::min<uint32_t>(upload_retry_delay_ms, 2000U);
        if (capture_wait_ms > 0) {
          wait_ms = std::min(wait_ms, capture_wait_ms);
        }
        if (capture_retry_pending) {
          wait_ms = std::min(
              wait_ms, milliseconds_until(next_capture_retry_at));
        }
        if (wait_ms > 0) {
          xEventGroupWaitBits(wifi_events, WIFI_FAILED_BIT, pdFALSE, pdFALSE,
                              pdMS_TO_TICKS(wait_ms));
        }
        upload_retry_delay_ms =
            std::min<uint32_t>(upload_retry_delay_ms * 2, 60000);
      }
      continue;
    }

    const uint32_t capture_wait_ms =
        milliseconds_until(next_heartbeat_at);
    uint32_t wait_ms = 2000;
    if (capture_wait_ms > 0) {
      wait_ms = std::min(wait_ms, capture_wait_ms);
    }
    if (capture_retry_pending) {
      wait_ms = std::min(
          wait_ms, milliseconds_until(next_capture_retry_at));
    }
    if (wait_ms == 0) wait_ms = 1000;
    xEventGroupWaitBits(
        wifi_events, WIFI_FAILED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(wait_ms));
  }
}

void init_nvs() {
  esp_err_t error = nvs_flash_init();
  if (error == ESP_ERR_NVS_NO_FREE_PAGES ||
      error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    error = nvs_flash_init();
  }
  ESP_ERROR_CHECK(error);
}

}  // namespace

extern "C" void app_main() {
  ESP_LOGI(TAG, "Khoi dong DSF ESP32-S3 USB Gateway");
  ESP_LOGI(TAG, "Cam sensor vao cong USB&OTG; nap/log qua cong CH343P");
  ESP_LOGI(TAG, "Ly do reset ESP32 (esp_reset_reason): %d",
           static_cast<int>(esp_reset_reason()));
#if CONFIG_USB_HOST_HUBS_SUPPORTED
  ESP_LOGI(TAG, "Cau hinh build: USB hub ngoai 1 tang ENABLED");
#else
  ESP_LOGE(TAG, "Cau hinh build: USB hub DISABLED; xoa sdkconfig va build lai");
#endif

  init_nvs();

  configASSERT(xTaskCreate(serial_command_task, "serial_cmd", 3072, nullptr,
                           2, nullptr) == pdPASS);
  configASSERT(xTaskCreate(wifi_setup_button_task, "wifi_setup_btn", 3072,
                           nullptr, 3, nullptr) == pdPASS);

  // BLE cần được phát ngay cả khi thiết bị chưa được provision Wi-Fi/API.
  init_ble();

  ProvisioningConfig provisioning;
  if (force_provisioning_requested() ||
      !load_provisioning_config(provisioning)) {
    start_provisioning_portal();
    return;
  }

  ESP_LOGI(TAG, "Da tim thay cau hinh Wi-Fi/API key trong NVS");
  app_queue = xQueueCreate(8, sizeof(AppMessage));
  cdc_mutex = xSemaphoreCreateMutex();
  reading_mutex = xSemaphoreCreateMutex();
  configASSERT(app_queue && cdc_mutex && reading_mutex);

  // SampleSpool clamps this to the usable record count of its flash partition.
  sample_spool_ready = sample_spool.init(0xFFFFFFFFU);
  if (sample_spool_ready) {
    initialize_sample_sequence();
  } else {
    ESP_LOGE(TAG, "Khong the bat flash queue; du lieu BLE van hoat dong");
  }

  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  configASSERT(xTaskCreate(usb_host_task, "usb_host", 6144, current_task,
                           USB_HOST_PRIORITY, nullptr) == pdPASS);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

  configASSERT(xTaskCreate(modbus_poll_task, "modbus_poll", 4096, nullptr,
                           10, nullptr) == pdPASS);
  configASSERT(xTaskCreate(ds18b20_read_task, "ds18b20_read", 4096, nullptr,
                           9, nullptr) == pdPASS);
  configASSERT(xTaskCreate(sht40_read_task, "sht40_read", 4096, nullptr,
                           9, nullptr) == pdPASS);
  configASSERT(xTaskCreate(wifi_upload_task, "wifi_upload", 8192, nullptr,
                           8, nullptr) == pdPASS);

  while (true) {
    AppMessage message;
    if (xQueueReceive(app_queue, &message, portMAX_DELAY) != pdTRUE) continue;

    if (message.id == AppMessageId::UsbConnected) {
      xSemaphoreTake(cdc_mutex, portMAX_DELAY);
      if (cdc_device == nullptr) {
        cdc_device = open_usb_serial(message.vid, message.pid);
      }
      xSemaphoreGive(cdc_mutex);
    } else if (message.id == AppMessageId::UsbDisconnected) {
      xSemaphoreTake(cdc_mutex, portMAX_DELAY);
      if (cdc_device != nullptr) {
        cdc_acm_host_close(cdc_device);
        cdc_device = nullptr;
      }
      rx_size = 0;
      xSemaphoreGive(cdc_mutex);

      xSemaphoreTake(reading_mutex, portMAX_DELAY);
      latest_reading.valid = false;
      xSemaphoreGive(reading_mutex);
      detected_register_count = 0;
      split_reading = SensorReading{};
      split_environment_received = false;
      split_nutrients_received = false;

      ESP_LOGW(TAG, "Cam bien USB da rut");
    }
  }
}