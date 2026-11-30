#pragma once

#define DSF_API_URL "https://duriansmartfarm.com/api/sensor/data"
#define DSF_GATEWAY_LIVE_URL "https://duriansmartfarm.com/api/sensor/gateway/live"
#define DSF_PROVISION_AP_SSID "DURIAN-SMART-SENSOR"

// Cảm biến 7/8 thông số mà Sensor App đang hỗ trợ.
#define DSF_MODBUS_ADDRESS       0x01
#define DSF_MODBUS_START_REG     0x0000
#define DSF_MODBUS_REGISTER_COUNT 8
#define DSF_MODBUS_ENV_REGISTER_COUNT 4
#define DSF_MODBUS_NPK_START_REG 0x001E
#define DSF_MODBUS_NPK_REGISTER_COUNT 3
#define DSF_SENSOR_BAUD_RATE     9600

// Lưu khi biến động đủ lớn và ổn định; tối thiểu 2 phút giữa hai mẫu.
// Nếu ổn định, vẫn lưu một mẫu dự phòng mỗi 30 phút.
#define DSF_SAMPLE_CHANGE_MIN_INTERVAL_MS (2 * 60 * 1000)
#define DSF_HISTORY_HEARTBEAT_INTERVAL_MS (30 * 60 * 1000)
#define DSF_SHT40_READ_INTERVAL_MS (10 * 1000)
#define DSF_SHT40_MAX_AGE_MS (30 * 1000)
#define DSF_BRANCH_TEMPERATURE_GPIO 18
#define DSF_BRANCH_TEMPERATURE_READ_INTERVAL_MS (10 * 1000)
#define DSF_BRANCH_TEMPERATURE_READ_TIMEOUT_MS 750
#define DSF_BRANCH_TEMPERATURE_MAX_AGE_MS (30 * 1000)
#define DSF_SOIL_READING_MAX_AGE_MS (10 * 1000)
#define DSF_GATEWAY_LIVE_PUBLISH_INTERVAL_MS (10 * 1000)