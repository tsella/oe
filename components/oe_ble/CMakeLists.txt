idf_component_register(
    SRCS "src/oe_ble.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_timer nvs_flash
    PRIV_REQUIRES bt
)
