idf_component_register(
    SRCS "src/oe_ble.cpp" "src/oe_ble_ext.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_timer nvs_flash
    PRIV_REQUIRES bt
)
