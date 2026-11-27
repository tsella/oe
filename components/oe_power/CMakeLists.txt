idf_component_register(
    SRCS "src/oe_power.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_pm esp_timer oe_i2c_bus oe_co5300 oe_qmi8658
    PRIV_REQUIRES oe_es7210 oe_ble
)
