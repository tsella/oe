idf_component_register(
    SRCS "src/oe_ext_io.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_i2c_bus esp_driver_gpio esp_driver_uart
    PRIV_REQUIRES esp_driver_ledc esp_adc
)
