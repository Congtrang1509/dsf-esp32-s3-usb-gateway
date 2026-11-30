idf_component_register(
  SRCS "main.cpp" "sample_spool.cpp"
  INCLUDE_DIRS "."
  EMBED_FILES "provisioning-bg.jpg"
  REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_http_client esp_http_server
           mbedtls spi_flash esp_hw_support esp_driver_gpio esp_driver_i2c esp_rom lwip
)