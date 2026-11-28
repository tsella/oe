idf_component_register(
    SRCS "src/oe_qmi8658.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio oe_i2c_bus oe_hal
    PRIV_REQUIRES esp_timer
)
