idf_component_register(
    SRCS "src/oe_wifi.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi esp_netif esp_event esp_timer oe_hal
)
