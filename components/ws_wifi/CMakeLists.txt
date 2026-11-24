idf_component_register(
    SRCS "src/ws_wifi.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi esp_netif esp_event esp_timer nvs_flash ws_i2c_bus
)
