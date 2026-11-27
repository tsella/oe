idf_component_register(
    SRCS "src/oe_wifi.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi esp_netif esp_event esp_timer nvs_flash oe_i2c_bus oe_hal
)
